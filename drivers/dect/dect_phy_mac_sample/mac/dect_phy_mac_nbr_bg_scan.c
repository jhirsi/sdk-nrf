/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/sys/byteorder.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <modem/nrf_modem_lib.h>

#include "dect_phy_mac_sample_log.h"

#include "dect_app_time.h"
#include "dect_common.h"
#include "dect_common_utils.h"
#include "dect_common_settings.h"

#include "dect_phy_api_scheduler.h"

#include "dect_phy_ctrl.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nbr_bg_scan.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_radio.h"

#define DECT_PHY_MAC_NBR_BG_SCAN_DURATION_SLOTS 15

extern struct k_work_q dect_phy_ctrl_work_q;

struct dect_phy_mac_nbr_bg_scan_metrics_data {
	uint32_t scan_started_ok_count;
	uint32_t scan_start_fail_count;
	uint32_t scan_info_updated_count;
	uint32_t scan_info_time_shift_updated_count;
	int64_t scan_info_time_shift_last_value;
};

struct dect_phy_mac_nbr_bg_scan_data {
	bool running;
	bool degraded;
	struct dect_phy_mac_nbr_bg_scan_params params;
	struct dect_phy_mac_nbr_bg_scan_metrics_data metrics;

	uint64_t last_updated_rcv_time_mdm_ticks;
	uint64_t first_frame_time;
	uint64_t last_submitted_frame_time;
	uint32_t generation;
	dect_phy_mac_radio_token_t reservation;
	struct dect_phy_mac_radio_window reservation_window;
	uint64_t last_completed_frame_time;
	uint64_t interval_mdm_ticks;
	uint8_t missed_beacons;
	bool phase_probe;
	uint32_t requested_duration;
	struct k_work loss_work;
	bool loss_work_initialized;
	uint32_t loss_generation;

	/* Parent RX channel and its first occurrence; earlier ones stay on the old channel. */
	uint16_t channel;
	uint64_t channel_frame_time;
	/* Channel where the parent was lost, nonzero while searching the band for it. */
	uint16_t search_home;
	/* Band order position of the searched channel from search_home. */
	uint16_t search_count;
};

static struct dect_phy_mac_nbr_bg_scan_data nbr_bg_scan_data[DECT_PHY_MAC_MAX_PARENTS];
static struct k_spinlock scan_lock;
/* Serializes radio window replans of the RX and work queue threads. */
static K_MUTEX_DEFINE(scan_channel_mutex);

bool dect_phy_mac_nbr_bg_scan_loss_is_current(uint32_t handle, uint32_t generation)
{
	k_spinlock_key_t key = k_spin_lock(&scan_lock);
	bool current = false;

	for (int i = 0; i < ARRAY_SIZE(nbr_bg_scan_data); i++) {
		uint8_t limit = nbr_bg_scan_data[i].params.max_beacon_rx_failures;

		if (nbr_bg_scan_data[i].running &&
		    nbr_bg_scan_data[i].params.phy_op_handle == handle &&
		    nbr_bg_scan_data[i].generation == generation && limit &&
		    nbr_bg_scan_data[i].missed_beacons >= limit) {
			current = true;
			break;
		}
	}
	k_spin_unlock(&scan_lock, key);
	return current;
}

bool dect_phy_mac_nbr_bg_scan_parent_missed(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&scan_lock);
	bool missed = false;

	for (int i = 0; i < ARRAY_SIZE(nbr_bg_scan_data); i++) {
		if (nbr_bg_scan_data[i].running &&
		    nbr_bg_scan_data[i].params.target_long_rd_id == long_rd_id &&
		    nbr_bg_scan_data[i].missed_beacons >= 2) {
			missed = true;
			break;
		}
	}
	k_spin_unlock(&scan_lock, key);
	return missed;
}

/* Next channel of the search pass in band order, or home when the pass is complete. */
static uint16_t bg_scan_search_next(uint16_t band, uint16_t home, uint16_t channel)
{
	uint16_t minimum = dect_common_utils_channel_min_on_band(band);
	uint16_t maximum = dect_common_utils_channel_max_on_band(band);
	uint16_t next = channel;

	if (!minimum || home < minimum || home > maximum || channel < minimum ||
	    channel > maximum) {
		return home;
	}
	/* Cluster migration moves only to channels of the harmonized standard. */
	do {
		next = next >= maximum ? minimum : next + 1;
	} while (next != home && !dect_common_utils_channel_is_supported(band, next, true));
	return next;
}

/* Caller holds scan_channel_mutex. Operations already in the modem keep their channel. */
static int bg_scan_channel_apply(struct dect_phy_mac_nbr_bg_scan_data *scan, uint16_t channel)
{
	uint64_t first = UINT64_MAX;
	int err;

	if (scan->reservation) {
		struct dect_phy_mac_radio_window window = scan->reservation_window;

		window.channel = channel;
		err = dect_phy_mac_radio_replan(scan->reservation, &window);
		if (err) {
			return err;
		}
		scan->reservation_window = window;
	}
	if (dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
		    scan->params.phy_op_handle, channel, &first) <= 0) {
		return -ENOENT;
	}
	k_spinlock_key_t key = k_spin_lock(&scan_lock);

	scan->channel = channel;
	scan->channel_frame_time = first;
	k_spin_unlock(&scan_lock, key);
	return 0;
}

/*
 * The parent may have moved without an announcement received here: search the channels
 * that follow the lost one in band order, at most max_search_channels positions.
 */
static bool bg_scan_search_step(struct dect_phy_mac_nbr_bg_scan_data *scan)
{
	uint16_t band = dect_common_settings_ref_get()->common.band_nbr;
	k_spinlock_key_t key = k_spin_lock(&scan_lock);
	uint16_t home = scan->search_home ? scan->search_home : scan->channel;
	uint16_t searched = scan->search_home ? scan->search_count : 0;
	uint16_t max_channels = scan->params.max_search_channels;
	uint16_t next = scan->channel;
	uint32_t generation = scan->generation;
	uint8_t limit = scan->params.max_beacon_rx_failures;

	k_spin_unlock(&scan_lock, key);
	for (next = bg_scan_search_next(band, home, next); next != home && searched < max_channels;
	     next = bg_scan_search_next(band, home, next)) {
		int err;

		searched++;
		err = bg_scan_channel_apply(scan, next);
		if (err) {
			dect_mac_warn("Parent %u: cannot search channel %u: %d",
				      scan->params.target_long_rd_id, next, err);
			continue;
		}
		key = k_spin_lock(&scan_lock);
		/* A beacon received meanwhile ends the search; its channel is followed. */
		if (scan->running && scan->generation == generation &&
		    scan->missed_beacons >= limit) {
			scan->search_home = home;
			scan->search_count = searched;
		}
		k_spin_unlock(&scan_lock, key);
		dect_mac_warn("Parent %u lost on channel %u; searching channel %u (%u/%u)",
			      scan->params.target_long_rd_id, home, next, searched, max_channels);
		return true;
	}
	return false;
}

static void dect_phy_mac_nbr_bg_scan_loss_worker(struct k_work *work)
{
	struct dect_phy_mac_nbr_bg_scan_data *scan =
		CONTAINER_OF(work, struct dect_phy_mac_nbr_bg_scan_data, loss_work);
	bool searching;

	k_mutex_lock(&scan_channel_mutex, K_FOREVER);
	k_spinlock_key_t key = k_spin_lock(&scan_lock);
	uint8_t limit = scan->params.max_beacon_rx_failures;

	if (!scan->running || scan->loss_generation != scan->generation ||
	    !limit || scan->missed_beacons < limit) {
		k_spin_unlock(&scan_lock, key);
		k_mutex_unlock(&scan_channel_mutex);
		return;
	}
	k_spin_unlock(&scan_lock, key);
	searching = bg_scan_search_step(scan);
	k_mutex_unlock(&scan_channel_mutex);
	if (searching) {
		return;
	}
	key = k_spin_lock(&scan_lock);
	if (!scan->running || scan->loss_generation != scan->generation ||
	    scan->missed_beacons < limit) {
		k_spin_unlock(&scan_lock, key);
		return;
	}
	struct dect_phy_mac_nbr_bg_scan_op_completed_info info = {
		.cause = DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_UNREACHABLE,
		.phy_op_handle = scan->params.phy_op_handle,
		.target_long_rd_id = scan->params.target_long_rd_id,
		.generation = scan->generation,
		.missed_beacons = scan->missed_beacons,
	};
	dect_phy_mac_nbr_scan_completed_cb_t callback = scan->params.cb_op_completed;

	k_spin_unlock(&scan_lock, key);
	if (callback) {
		callback(&info);
	}
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* Retain overlapping in-flight and completed scan windows for failure diagnostics. */
static struct {
	struct k_spinlock lock;
	struct dect_phy_mac_nbr_bg_scan_timing windows[4 * DECT_PHY_MAC_MAX_PARENTS];
	uint8_t next;
} bg_scan_timing;

bool dect_phy_mac_nbr_bg_scan_timing_get(uint32_t handle, uint64_t time,
				      struct dect_phy_mac_nbr_bg_scan_timing *out)
{
	k_spinlock_key_t key = k_spin_lock(&bg_scan_timing.lock);
	uint64_t nearest = UINT64_MAX;
	bool found = false;

	for (int i = 0; i < ARRAY_SIZE(bg_scan_timing.windows); i++) {
		const struct dect_phy_mac_nbr_bg_scan_timing *window = &bg_scan_timing.windows[i];

		if (handle == 0 || window->handle != handle) {
			continue;
		}
		uint64_t distance = time < window->start ? window->start - time :
			(time > window->end ? time - window->end : 0);

		if (!found || distance < nearest) {
			*out = *window;
			nearest = distance;
			found = true;
		}
	}
	k_spin_unlock(&bg_scan_timing.lock, key);
	return found;
}
#endif

static struct dect_phy_mac_nbr_bg_scan_data *
dect_mac_nbr_bg_scan_free_list_item_get(uint32_t handle)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (!nbr_bg_scan_data[i].running &&
		    nbr_bg_scan_data[i].params.phy_op_handle == handle) {
			return &nbr_bg_scan_data[i];
		}
	}
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (!nbr_bg_scan_data[i].running && !nbr_bg_scan_data[i].params.phy_op_handle) {
			return &nbr_bg_scan_data[i];
		}
	}
	return NULL;
}

static struct dect_phy_mac_nbr_bg_scan_data *
dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(uint32_t phy_op_handle)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (nbr_bg_scan_data[i].running &&
		    nbr_bg_scan_data[i].params.phy_op_handle == phy_op_handle) {
			return &nbr_bg_scan_data[i];
		}
	}
	return NULL;
}

static struct dect_phy_mac_nbr_bg_scan_data *
dect_mac_nbr_bg_scan_list_item_by_nbr_long_rd_id_get(uint32_t long_rd_id)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (nbr_bg_scan_data[i].running &&
		    nbr_bg_scan_data[i].params.target_long_rd_id == long_rd_id) {
			return &nbr_bg_scan_data[i];
		}
	}
	return NULL;
}

static uint32_t bg_scan_duration_get(uint32_t handle, uint64_t frame_time)
{
	uint32_t duration = 0;
	k_spinlock_key_t key = k_spin_lock(&scan_lock);
	struct dect_phy_mac_nbr_bg_scan_data *scan =
		dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(handle);
	bool probe = scan && scan->params.target_nbr && scan->missed_beacons >= 2 &&
		dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT;
	bool changed = scan && probe != scan->phase_probe;

	if (probe) {
		int period = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			scan->params.target_nbr->beacon_msg.cluster_beacon_period);

		if (period > 0) {
			uint64_t ticks = MS_TO_MODEM_TICKS((uint64_t)period);

			duration = ticks <= UINT32_MAX ? ticks : UINT32_MAX;
		} else {
			duration = UINT32_MAX;
		}
	}
	if (scan) {
		scan->phase_probe = probe;
		scan->requested_duration = duration;
	}
	k_spin_unlock(&scan_lock, key);
	if (changed && probe) {
		dect_mac_warn("Parent tracking %u: scanning a full beacon period after two misses",
			  handle);
	}
	return duration;
}

static void dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb(
	struct dect_phy_common_op_completed_params *params, uint64_t frame_time)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	uint32_t duration = DECT_PHY_MAC_NBR_BG_SCAN_DURATION_SLOTS *
		DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	k_spinlock_key_t scan_duration_key = k_spin_lock(&scan_lock);
	struct dect_phy_mac_nbr_bg_scan_data *duration_scan =
		dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(params->handle);

	if (duration_scan && duration_scan->generation == params->scheduler_generation &&
	    duration_scan->requested_duration) {
		duration = duration_scan->requested_duration;
	}
	k_spin_unlock(&scan_lock, scan_duration_key);
	k_spinlock_key_t key = k_spin_lock(&bg_scan_timing.lock);

	bg_scan_timing.windows[bg_scan_timing.next] = (struct dect_phy_mac_nbr_bg_scan_timing){
		.handle = params->handle,
		.generation = params->scheduler_generation,
		.start = params->time,
		.end = params->time + duration,
		.submission_status = params->status,
	};
	bg_scan_timing.next = (bg_scan_timing.next + 1) % ARRAY_SIZE(bg_scan_timing.windows);
	k_spin_unlock(&bg_scan_timing.lock, key);
#endif
	k_spinlock_key_t scan_key = k_spin_lock(&scan_lock);
	struct dect_phy_mac_nbr_bg_scan_data *scan =
		dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(params->handle);

	if (!scan || params->scheduler_generation != scan->generation) {
		k_spin_unlock(&scan_lock, scan_key);
		return;
	}
	scan->last_submitted_frame_time = MAX(scan->last_submitted_frame_time, frame_time);
	k_spin_unlock(&scan_lock, scan_key);
	if (params->status == NRF_MODEM_DECT_PHY_SUCCESS) {
		dect_phy_ctrl_msgq_non_data_op_add(DECT_PHY_CTRL_OP_DEBUG_OFF);
	}
}

/*
 * Tracking windows elapsed since the previous counted window or the last reception. Windows
 * skipped by the scheduler, for example the one overlapped by a full-period probe, count too,
 * so loss is detected after the configured number of beacon periods. Windows before a channel
 * change listened to the previous channel and do not count.
 */
static uint8_t bg_scan_missed_windows_get(const struct dect_phy_mac_nbr_bg_scan_data *scan,
					  uint64_t frame_time)
{
	uint64_t interval = scan->interval_mdm_ticks;
	uint64_t channel_base =
		scan->channel_frame_time > interval ? scan->channel_frame_time - interval : 0;
	uint64_t base = MAX(MAX(scan->last_completed_frame_time,
				scan->last_updated_rcv_time_mdm_ticks), channel_base);
	uint64_t windows;

	if (!base || !interval || frame_time <= base) {
		return 1;
	}
	windows = (frame_time - base + interval / 2) / interval;
	return CLAMP(windows, 1, UINT8_MAX);
}

static void dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(
	struct dect_phy_common_op_completed_params *params, uint64_t tx_frame_time)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	k_spinlock_key_t key = k_spin_lock(&bg_scan_timing.lock);

	for (int i = 0; i < ARRAY_SIZE(bg_scan_timing.windows); i++) {
		struct dect_phy_mac_nbr_bg_scan_timing *window = &bg_scan_timing.windows[i];

		if (window->handle == params->handle && window->start == tx_frame_time &&
		    window->generation == params->scheduler_generation) {
			window->completed = true;
			window->completion_time = params->time;
			window->completion_status = params->status;
			break;
		}
	}
	k_spin_unlock(&bg_scan_timing.lock, key);
#endif
	k_spinlock_key_t scan_key = k_spin_lock(&scan_lock);
	struct dect_phy_mac_nbr_bg_scan_data *bg_scan_data =
		dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(params->handle);
	/* Stopping removes future work, but accepted operations may still complete. */
	if (!bg_scan_data || params->scheduler_generation != bg_scan_data->generation) {
		k_spin_unlock(&scan_lock, scan_key);
		return;
	}
	bool notify_loss = false;

	/* Update metrics */
	if (params->status == NRF_MODEM_DECT_PHY_SUCCESS) {
		bg_scan_data->metrics.scan_started_ok_count++;
		/* An occurrence prepared before a channel change did not listen to the parent. */
		if (tx_frame_time >= bg_scan_data->last_completed_frame_time &&
		    tx_frame_time >= bg_scan_data->channel_frame_time) {
			uint64_t received = bg_scan_data->last_updated_rcv_time_mdm_ticks;

			if (tx_frame_time > bg_scan_data->last_completed_frame_time &&
			    received < tx_frame_time) {
				uint32_t missed = bg_scan_data->missed_beacons +
					bg_scan_missed_windows_get(bg_scan_data, tx_frame_time);

				bg_scan_data->missed_beacons = MIN(missed, UINT8_MAX);
			}
			bg_scan_data->last_completed_frame_time = tx_frame_time;
			bg_scan_data->degraded = bg_scan_data->missed_beacons != 0;
			uint8_t limit = bg_scan_data->params.max_beacon_rx_failures;

			if (limit && bg_scan_data->missed_beacons >= limit) {
				bg_scan_data->loss_generation = bg_scan_data->generation;
				notify_loss = true;
			}
		}
	} else {
		bg_scan_data->metrics.scan_start_fail_count++;
	}
	k_spin_unlock(&scan_lock, scan_key);
	dect_phy_ctrl_msgq_non_data_op_add(DECT_PHY_CTRL_OP_DEBUG_ON);
	if (notify_loss) {
		int err = k_work_submit_to_queue(&dect_phy_ctrl_work_q, &bg_scan_data->loss_work);

		if (err < 0) {
			dect_mac_error("Cannot queue parent beacon-loss release: %d", err);
		}
	}
}

static int dect_phy_mac_nbr_bg_scan_schedule(struct dect_phy_mac_nbr_bg_scan_data *scan)
{
	struct dect_phy_mac_nbr_bg_scan_params *params = &scan->params;

	__ASSERT_NO_MSG(params && params->target_nbr);

	int err = 0;
	uint64_t time_now = dect_app_modem_time_now();
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint64_t beacon_received = params->target_nbr->time_rcvd_mdm_ticks;
	uint64_t first_possible_rx =
		time_now + (MS_TO_MODEM_TICKS(2 * DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS));
	uint64_t next_beacon_frame_start, beacon_interval_mdm_ticks;
	int32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		params->target_nbr->beacon_msg.cluster_beacon_period);
	struct dect_phy_api_scheduler_list_item_config *sche_list_item_conf;
	struct dect_phy_api_scheduler_list_item *sche_list_item;

	beacon_interval_mdm_ticks = MS_TO_MODEM_TICKS((uint64_t)beacon_interval_ms);
	/* Never reuse a frame already submitted by the previous scan incarnation. */
	first_possible_rx = MAX(first_possible_rx,
		scan->last_submitted_frame_time + 1 +
			5 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);

	sche_list_item = dect_phy_api_scheduler_list_item_alloc_rx_element(&sche_list_item_conf);
	if (!sche_list_item) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_rx_element failed",
			   (__func__));
		err = -ENOMEM;
		goto err_exit;
	}

	next_beacon_frame_start = beacon_received;
	while (next_beacon_frame_start < first_possible_rx) {
		next_beacon_frame_start += beacon_interval_mdm_ticks;
	}

	sche_list_item->phy_op_handle = params->phy_op_handle;
	sche_list_item->silent_fail = true;
	sche_list_item->priority = DECT_PRIORITY1_RX;

	sche_list_item_conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS;
	sche_list_item_conf->rx.network_id = current_settings->common.network_id;

	/* Set filter. Broadcast Beacons (with type 1) are always passing the filter. */
	sche_list_item_conf->rx.filter.is_short_network_id_used = true;
	sche_list_item_conf->rx.filter.short_network_id =
		(uint8_t)(current_settings->common.network_id & 0xFF);
	sche_list_item_conf->rx.filter.receiver_identity = current_settings->common.short_rd_id;

	/* Let there be some advance at both ends */
	sche_list_item_conf->frame_time =
		next_beacon_frame_start - (5 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	scan->first_frame_time = sche_list_item_conf->frame_time;
	sche_list_item_conf->duration = DECT_PHY_MAC_NBR_BG_SCAN_DURATION_SLOTS *
		DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	sche_list_item_conf->cb_rx_duration_get = bg_scan_duration_get;
	sche_list_item_conf->length_slots = 0;
	sche_list_item_conf->length_subslots = 0;
	sche_list_item_conf->start_slot = 0;

	sche_list_item_conf->channel = scan->channel;

	/* Note: this is not exactly compliant with the MAC spec (which requires for every beacon
	 * in release 1.x). Paging from the FT is received only within these beacons.
	 */
	sche_list_item_conf->interval_mdm_ticks =
		beacon_interval_mdm_ticks * CONFIG_DECT_PHY_MAC_SAMPLE_PT_BEACON_RX_INTERVAL;
	scan->interval_mdm_ticks = sche_list_item_conf->interval_mdm_ticks;

	sche_list_item_conf->cb_op_completed = dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb;
	sche_list_item_conf->cb_op_to_mdm = dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb;
	sche_list_item_conf->scheduler_generation = scan->generation;

	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		uint64_t margin = dect_phy_ctrl_modem_latency_min_margin_between_ops_get();

		if (margin > UINT32_MAX) {
			dect_mac_error("Parent tracking reservation margin overflow");
			dect_phy_api_scheduler_list_item_dealloc(sche_list_item);
			return -ERANGE;
		}
		scan->reservation_window = (struct dect_phy_mac_radio_window){
			.owner = {
				.role = DECT_PHY_MAC_RADIO_PARENT,
				.link_id = params->target_long_rd_id,
				.generation = scan->generation,
			},
			.start = sche_list_item_conf->frame_time,
			.duration = sche_list_item_conf->duration,
			.period = sche_list_item_conf->interval_mdm_ticks,
			.before = margin,
			.after = margin,
			.channel = sche_list_item_conf->channel,
		};
		err = dect_phy_mac_radio_reserve(&scan->reservation_window, &scan->reservation);
		if (err) {
			dect_phy_api_scheduler_list_item_dealloc(sche_list_item);
			return err;
		}
		sche_list_item_conf->radio_reservation = scan->reservation;
		sche_list_item_conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
		sche_list_item_conf->cb_radio_retire = dect_phy_mac_radio_retire;
	}
	if (!dect_phy_api_scheduler_list_item_add(sche_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add failed", (__func__));
		err = -EBUSY;
		dect_phy_api_scheduler_list_item_dealloc(sche_list_item);
		if (scan->reservation) {
			(void)dect_phy_mac_radio_cancel(scan->reservation);
			scan->reservation = 0;
		}
	}
err_exit:
	return err;
}

int dect_phy_mac_nbr_bg_scan_start(struct dect_phy_mac_nbr_bg_scan_params *params)
{
	__ASSERT_NO_MSG(params && params->target_nbr);

	if (dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(params->phy_op_handle) ||
	    dect_phy_api_scheduler_list_item_running_by_phy_op_handle(params->phy_op_handle)) {
		/* Already running */
		dect_mac_warn("BG scan already running with phy op handle %u",
			      params->phy_op_handle);
		return -EBUSY;
	}
	struct dect_phy_mac_nbr_bg_scan_data *free_bg_scan_data_slot =
		dect_mac_nbr_bg_scan_free_list_item_get(params->phy_op_handle);
	int err;

	if (!free_bg_scan_data_slot) {
		dect_mac_error("No free BG scan data slot");
		return -ENOMEM;
	}
	k_spinlock_key_t key = k_spin_lock(&scan_lock);

	if (free_bg_scan_data_slot->generation == UINT32_MAX) {
		k_spin_unlock(&scan_lock, key);
		dect_mac_error("Parent tracking generation exhausted; reboot required");
		return -ERANGE;
	}
	free_bg_scan_data_slot->generation++;
	if (!free_bg_scan_data_slot->loss_work_initialized) {
		k_work_init(&free_bg_scan_data_slot->loss_work,
			    dect_phy_mac_nbr_bg_scan_loss_worker);
		free_bg_scan_data_slot->loss_work_initialized = true;
	}
	free_bg_scan_data_slot->missed_beacons = 0;
	free_bg_scan_data_slot->phase_probe = false;
	free_bg_scan_data_slot->requested_duration = 0;
	free_bg_scan_data_slot->last_completed_frame_time = 0;
	free_bg_scan_data_slot->channel = params->target_nbr->channel;
	free_bg_scan_data_slot->channel_frame_time = 0;
	free_bg_scan_data_slot->search_home = 0;
	free_bg_scan_data_slot->search_count = 0;
	free_bg_scan_data_slot->params = *params;
	free_bg_scan_data_slot->degraded = false;
	free_bg_scan_data_slot->last_updated_rcv_time_mdm_ticks =
		dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT ?
			params->target_nbr->time_rcvd_mdm_ticks : 0;
	memset(&free_bg_scan_data_slot->metrics, 0, sizeof(free_bg_scan_data_slot->metrics));
	free_bg_scan_data_slot->running = true;
	k_spin_unlock(&scan_lock, key);
	err = dect_phy_mac_nbr_bg_scan_schedule(free_bg_scan_data_slot);
	if (err) {
		key = k_spin_lock(&scan_lock);
		free_bg_scan_data_slot->running = false;
		k_spin_unlock(&scan_lock, key);
	}

	return err;
}

int dect_phy_mac_nbr_bg_scan_stop(uint32_t phy_op_handle)
{
	struct dect_phy_mac_nbr_bg_scan_data *bg_scan_data =
		dect_mac_nbr_bg_scan_list_item_by_phy_op_handle_get(phy_op_handle);

	if (!bg_scan_data) {
		dect_mac_warn("BG scan item not found for phy op handle %u", phy_op_handle);
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&scan_lock);

	bg_scan_data->running = false;
	k_spin_unlock(&scan_lock, key);
	k_work_cancel(&bg_scan_data->loss_work);
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(phy_op_handle);
	if (bg_scan_data->reservation) {
		(void)dect_phy_mac_radio_cancel(bg_scan_data->reservation);
		bg_scan_data->reservation = 0;
	}
	dect_phy_ctrl_msgq_non_data_op_add(DECT_PHY_CTRL_OP_DEBUG_ON);

	if (bg_scan_data->params.cb_op_completed) {
		struct dect_phy_mac_nbr_bg_scan_op_completed_info completed_info = {
			.cause = DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_USER_INITIATED,
			.phy_op_handle = phy_op_handle,
			.target_long_rd_id = bg_scan_data->params.target_long_rd_id,
		};

		bg_scan_data->params.cb_op_completed(&completed_info);
	}
	return 0;
}

void dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(uint32_t nbr_long_rd_id, uint64_t time_rcvd,
						    int64_t time_shift_mdm_ticks)
{
	/* Update frame_time due to possible time shift */
	struct dect_phy_mac_nbr_bg_scan_data *bg_scan_data =
		dect_mac_nbr_bg_scan_list_item_by_nbr_long_rd_id_get(nbr_long_rd_id);

	if (!bg_scan_data) {
		return;
	}

	k_spinlock_key_t key = k_spin_lock(&scan_lock);

	if (bg_scan_data->last_updated_rcv_time_mdm_ticks < time_rcvd) {
		bool cancel_probe = bg_scan_data->phase_probe;
		uint16_t search_home = bg_scan_data->search_home;
		uint16_t channel = bg_scan_data->channel;

		bg_scan_data->metrics.scan_info_updated_count++;
		bg_scan_data->last_updated_rcv_time_mdm_ticks = time_rcvd;
		bg_scan_data->degraded = false;
		bg_scan_data->missed_beacons = 0;
		bg_scan_data->phase_probe = false;
		bg_scan_data->requested_duration = 0;
		bg_scan_data->search_home = 0;
		k_spin_unlock(&scan_lock, key);

		if (search_home) {
			dect_mac_print("Parent %u found on channel %u after search from channel %u",
				       nbr_long_rd_id, channel, search_home);
		}
		if (cancel_probe) {
			int ret = nrf_modem_dect_phy_cancel(bg_scan_data->params.phy_op_handle);

			if (ret) {
				dect_mac_warn("Cannot stop parent phase probe %u after reception: %d",
					  bg_scan_data->params.phy_op_handle, ret);
			}
		}
		if (time_shift_mdm_ticks == 0) {
			return;
		}
		if (bg_scan_data->reservation) {
			k_mutex_lock(&scan_channel_mutex, K_FOREVER);
			struct dect_phy_mac_radio_window updated = bg_scan_data->reservation_window;
			uint64_t shift = time_shift_mdm_ticks < 0 ?
				(uint64_t)(-(time_shift_mdm_ticks + 1)) + 1 :
				(uint64_t)time_shift_mdm_ticks;

			if ((time_shift_mdm_ticks < 0 && shift > updated.start) ||
			    (time_shift_mdm_ticks > 0 && shift > UINT64_MAX - updated.start)) {
				k_mutex_unlock(&scan_channel_mutex);
				dect_mac_error("Parent tracking timing correction overflow");
				return;
			}
			updated.start = time_shift_mdm_ticks < 0 ?
				updated.start - shift : updated.start + shift;
			if (dect_phy_mac_radio_replan(bg_scan_data->reservation, &updated)) {
				k_mutex_unlock(&scan_channel_mutex);
				dect_mac_warn("Parent tracking timing correction conflicts; retaining plan");
				return;
			}
			bg_scan_data->reservation_window = updated;
			k_mutex_unlock(&scan_channel_mutex);
			dect_phy_mac_cluster_beacon_relay_follow(time_shift_mdm_ticks);
		}
		dect_phy_api_scheduler_list_item_sched_config_frame_time_update_by_phy_op_handle(
			bg_scan_data->params.phy_op_handle, time_shift_mdm_ticks);
		bg_scan_data->metrics.scan_info_time_shift_updated_count++;
		bg_scan_data->metrics.scan_info_time_shift_last_value = time_shift_mdm_ticks;
	} else {
		k_spin_unlock(&scan_lock, key);
	}
}

void dect_phy_mac_nbr_bg_scan_parent_channel_set(uint32_t long_rd_id, uint16_t channel)
{
	uint16_t band = dect_common_settings_ref_get()->common.band_nbr;
	struct dect_phy_mac_nbr_bg_scan_data *bg_scan_data;
	uint16_t old;
	int err;

	if (!dect_common_utils_channel_is_supported(band, channel, false)) {
		return;
	}
	k_mutex_lock(&scan_channel_mutex, K_FOREVER);
	bg_scan_data = dect_mac_nbr_bg_scan_list_item_by_nbr_long_rd_id_get(long_rd_id);
	old = bg_scan_data ? bg_scan_data->channel : channel;
	if (old == channel) {
		k_mutex_unlock(&scan_channel_mutex);
		return;
	}
	err = bg_scan_channel_apply(bg_scan_data, channel);
	k_mutex_unlock(&scan_channel_mutex);
	if (err) {
		dect_mac_warn("Parent %u: cannot follow cluster from channel %u to %u: %d",
			      long_rd_id, old, channel, err);
		return;
	}
	dect_mac_print("Parent %u: following cluster from channel %u to %u", long_rd_id, old,
		       channel);
}

bool dect_phy_mac_nbr_bg_scan_tracking_window_get(struct dect_phy_mac_radio_window *window)
{
	bool found = false;

	k_mutex_lock(&scan_channel_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(nbr_bg_scan_data); i++) {
		if (nbr_bg_scan_data[i].running && nbr_bg_scan_data[i].reservation) {
			*window = nbr_bg_scan_data[i].reservation_window;
			found = true;
			break;
		}
	}
	k_mutex_unlock(&scan_channel_mutex);
	return found;
}

bool dect_phy_mac_nbr_bg_scan_parent_ra_block_get(uint64_t *start, uint64_t *length)
{
	uint32_t long_rd_id = 0;
	bool found = false;

	k_mutex_lock(&scan_channel_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(nbr_bg_scan_data); i++) {
		if (nbr_bg_scan_data[i].running && nbr_bg_scan_data[i].reservation) {
			long_rd_id = nbr_bg_scan_data[i].params.target_long_rd_id;
			found = true;
			break;
		}
	}
	k_mutex_unlock(&scan_channel_mutex);
	if (!found) {
		return false;
	}

	const struct dect_phy_mac_nbr_info_list_item *parent =
		dect_phy_mac_nbr_info_get_by_long_rd_id(long_rd_id);
	uint64_t frames;

	if (!parent || !parent->time_rcvd_mdm_ticks) {
		return false;
	}
	switch (parent->ra_ie.repeat) {
	case DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE:
		frames = 1;
		break;
	case DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES:
	case DECT_PHY_MAC_RA_REPEAT_TYPE_SUBSLOTS:
		/* The last RA window starts in the frame validity frames after the first one */
		frames = (uint64_t)parent->ra_ie.validity + 1;
		break;
	default:
		return false;
	}
	*start = parent->time_rcvd_mdm_ticks;
	if (parent->ra_ie.sfn_included) {
		*start += (uint64_t)parent->ra_ie.system_frame_number *
			  DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	}
	if (parent->ra_ie.sfn_included && !parent->ra_ie.system_frame_number) {
		/* The resource is in the beacon frame, after the beacon, which the tracking of the
		 * parent receives
		 */
		*start += (uint64_t)parent->ra_ie.start_subslot *
			  DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	}
	*length = frames * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	return true;
}

void dect_phy_mac_nbr_bg_scan_status_print_for_target_long_rd_id(
	uint32_t long_rd_id, dect_phy_mac_print_fn print, const void *context)
{
	struct dect_phy_mac_nbr_bg_scan_data *bg_scan_data =
		dect_mac_nbr_bg_scan_list_item_by_nbr_long_rd_id_get(long_rd_id);

	print(context, "   Background scan status:");

	if (!bg_scan_data) {
		print(context, "     Running: false");
		return;
	}
	uint64_t time_now = dect_app_modem_time_now();
	int64_t time_from_last_received_ms =
		MODEM_TICKS_TO_MS(time_now - bg_scan_data->last_updated_rcv_time_mdm_ticks);

	print(context, "     Running: true");
	print(context, "     Channel:        %u", bg_scan_data->channel);
	if (bg_scan_data->search_home) {
		print(context, "     Searching parent lost on channel %u (%u/%u channels)",
		      bg_scan_data->search_home, bg_scan_data->search_count,
		      bg_scan_data->params.max_search_channels);
	}
	print(context, "     Consecutive missed beacons: %u (release threshold %u)",
		   bg_scan_data->missed_beacons,
		   bg_scan_data->params.max_beacon_rx_failures);
	print(context, "     Phy op handle:  %u", bg_scan_data->params.phy_op_handle);

	if (bg_scan_data->last_updated_rcv_time_mdm_ticks == 0) {
		print(context, "     Last seen: never");
	} else {
		print(context, "     Last seen:      %lld msecs ago",
				time_from_last_received_ms);
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			print(context, "     Last timestamp: %llu mdm ticks",
				bg_scan_data->last_updated_rcv_time_mdm_ticks);
		}
	}
	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		return;
	}
	print(context, "     Metrics:");
	print(context, "       Scan info updated count:            %u",
		bg_scan_data->metrics.scan_info_updated_count);
	print(context, "       Scan started ok count:              %u",
		bg_scan_data->metrics.scan_started_ok_count);
	print(context, "       Scan start fail count:              %u",
		bg_scan_data->metrics.scan_start_fail_count);
	print(context, "       Scan info time shift updated count: %u",
		bg_scan_data->metrics.scan_info_time_shift_updated_count);
	print(context, "       Scan info time shift last value:    %lld",
		bg_scan_data->metrics.scan_info_time_shift_last_value);
}
