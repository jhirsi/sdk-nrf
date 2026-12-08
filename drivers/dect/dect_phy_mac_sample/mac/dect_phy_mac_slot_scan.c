/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_app_time.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_ops.h"
#include "dect_phy_api_scheduler.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_radio.h"
#include "dect_phy_mac_sa.h"
#include "dect_phy_mac_slot_scan.h"

extern struct k_work_q dect_phy_ctrl_work_q;

/* Below a quarter of the scheduler window, so the scheduler flow control does not defer it */
#define SCAN_LEAD_MS 50
/* The longest cluster beacon period is 4000 ms, which is the cycle of the frames to search */
#define SCAN_SEARCH_SPAN_MS 4000
#define SCAN_RETRY_MS 100
#define SCAN_IDLE_MAX_MS 30000
#define SCAN_IDLE_MIN_MS 1000
/* The slots that no frame could give are tried again after this time */
#define SCAN_EXCLUDE_RETRY_MS 60000
#define SCAN_MAX_RUN_SLOTS DECT_PHY_MAC_SLOT_STATUS_SLOTS

static struct {
	struct k_spinlock lock;
	bool active;
	bool stopping;
	bool pending;
	bool completed;
	bool invalid;
	int status;
	uint16_t channel;
	uint16_t band;
	uint32_t handle;
	uint8_t first_slot;
	uint8_t slot_count;
	uint64_t window_start;
	uint32_t symbols;
	uint32_t expected_symbols;
	uint32_t excluded_mask;
	int64_t excluded_at_ms;
	uint32_t measurements;
	uint32_t failures;
	int8_t highs[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];
} scan;
static uint32_t next_scan_handle = DECT_PHY_MAC_SLOT_SCAN_HANDLE_START;

static void scan_worker(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(scan_work, scan_worker);

static void scan_work_schedule(uint32_t delay_ms)
{
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &scan_work, K_MSEC(delay_ms));
}

static void scan_watchdog(struct k_work *work)
{
	k_spinlock_key_t key = k_spin_lock(&scan.lock);
	bool missing = scan.active && scan.pending && !scan.completed;
	uint32_t handle = scan.handle;

	if (missing) {
		scan.stopping = true;
	}
	k_spin_unlock(&scan.lock, key);
	if (missing) {
		dect_mac_error("Slot scan %u completion missing", handle);
		int ret = nrf_modem_dect_phy_cancel(handle);

		if (ret) {
			dect_mac_warn("Cannot cancel slot scan %u: %d", handle, ret);
		}
	}
}

static K_WORK_DELAYABLE_DEFINE(scan_watchdog_work, scan_watchdog);

static void scan_complete(struct dect_phy_common_op_completed_params *params, uint64_t frame_time)
{
	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	if (scan.active && scan.pending && params->handle == scan.handle) {
		scan.status = params->status ? -EIO : 0;
		scan.completed = true;
		scan_work_schedule(0);
	}
	k_spin_unlock(&scan.lock, key);
}

bool dect_phy_mac_slot_scan_rssi(const struct nrf_modem_dect_phy_rssi_event *event)
{
	if (event->handle < DECT_PHY_MAC_SLOT_SCAN_HANDLE_START ||
	    event->handle > DECT_PHY_MAC_SLOT_SCAN_HANDLE_END) {
		return false;
	}
	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	if (scan.active && scan.pending && scan.handle == event->handle && !scan.completed &&
	    !scan.stopping) {
		uint64_t expected = scan.window_start +
				    (uint64_t)scan.symbols * NRF_MODEM_DECT_SYMBOL_DURATION;

		if (event->carrier != scan.channel || event->meas_start_time != expected ||
		    !event->meas || !event->meas_len ||
		    event->meas_len > scan.expected_symbols - scan.symbols) {
			scan.invalid = true;
		} else {
			for (int i = 0; i < event->meas_len; i++) {
				int8_t value = event->meas[i];
				int subslot = scan.symbols / DECT_RADIO_SUBSLOT_SYMBOL_COUNT;

				if (value == NRF_MODEM_DECT_PHY_RSSI_NOT_MEASURED) {
					scan.invalid = true;
				} else {
					/* A positive value is a saturated receiver, which the
					 * status takes as busy.
					 */
					scan.highs[subslot] = MAX(scan.highs[subslot], value);
				}
				scan.symbols++;
			}
		}
	}
	k_spin_unlock(&scan.lock, key);
	return true;
}

static void scan_finish(void)
{
	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	scan.active = false;
	scan.pending = false;
	scan.stopping = false;
	k_spin_unlock(&scan.lock, key);
	k_work_cancel_delayable(&scan_work);
	k_work_cancel_delayable(&scan_watchdog_work);
	dect_phy_mac_slot_status_stop();
	dect_mac_print("Slot scan stopped");
}

/* Admits the run of slots in the first frame of the cycle that has room and queues the RSSI
 * operation. Returns -EBUSY when no frame has room and -EAGAIN when the cluster time is not known
 * or the operation could not be queued.
 */
static int scan_schedule(uint8_t first_slot, uint8_t slot_count)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item;
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
			      dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
	uint64_t lead = dect_phy_ctrl_modem_latency_for_next_op_get(false) +
			US_TO_MODEM_TICKS(settings->scheduler.scheduling_delay_us) +
			MS_TO_MODEM_TICKS(SCAN_LEAD_MS);
	uint64_t anchor = dect_phy_mac_cluster_beacon_last_tx_frame_time_get();
	uint64_t now = dect_app_modem_time_now();
	uint64_t first_frame;
	struct dect_phy_mac_radio_window window;
	dect_phy_mac_radio_token_t token;
	uint32_t handle;
	int ret;

	if (!anchor || margin > UINT32_MAX) {
		return -EAGAIN;
	}
	/* The first frame of the grid of the cluster that starts after the lead */
	first_frame = anchor;
	if (now + lead > anchor) {
		first_frame = anchor + DIV_ROUND_UP(now + lead - anchor, frame) * frame;
	}
	window = (struct dect_phy_mac_radio_window) {
		.owner = {.role = DECT_RADIO_RESOURCE_CTRL_SCHEDULED, .link_id = 0},
		.start = first_frame + first_slot * slot,
		.duration = slot_count * slot,
		.before = margin,
		.after = margin,
		.channel = scan.channel,
	};
	handle = dect_phy_ops_handle_next(&next_scan_handle, DECT_PHY_MAC_SLOT_SCAN_HANDLE_START,
					  DECT_PHY_MAC_SLOT_SCAN_HANDLE_END);
	window.owner.generation = handle;
	ret = dect_phy_mac_radio_reserve_next(&window,
					      window.start + MS_TO_MODEM_TICKS(SCAN_SEARCH_SPAN_MS),
					      frame, &token);
	if (ret) {
		return -EBUSY;
	}
	item = dect_phy_api_scheduler_list_item_alloc_rssi_element(&conf);
	if (!item) {
		dect_phy_mac_radio_release(token);
		return -EAGAIN;
	}
	item->phy_op_handle = handle;
	conf->frame_time = window.start;
	conf->channel = scan.channel;
	conf->subslot_used = true;
	conf->length_subslots = slot_count * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	conf->duration = window.duration;
	conf->cb_op_completed = scan_complete;
	conf->radio_reservation = token;
	conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
	conf->cb_radio_retire = dect_phy_mac_radio_retire;
	conf->cb_radio_release = dect_phy_mac_radio_release;
	conf->rssi.rssi_op_params = (struct nrf_modem_dect_phy_rssi_params) {
		.handle = handle,
		.start_time = window.start,
		.carrier = scan.channel,
		.duration = slot_count * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT,
		.reporting_interval = NRF_MODEM_DECT_PHY_RSSI_INTERVAL_24_SLOTS,
	};

	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	scan.handle = handle;
	scan.first_slot = first_slot;
	scan.slot_count = slot_count;
	scan.window_start = window.start;
	scan.symbols = 0;
	scan.expected_symbols = slot_count * DECT_RADIO_SLOT_SYMBOL_COUNT;
	scan.invalid = false;
	memset(scan.highs, INT8_MIN, sizeof(scan.highs));
	scan.pending = true;
	scan.completed = false;
	k_spin_unlock(&scan.lock, key);
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		key = k_spin_lock(&scan.lock);
		scan.pending = false;
		k_spin_unlock(&scan.lock, key);
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -EAGAIN;
	}
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &scan_watchdog_work,
		K_MSEC((window.start - now) / MS_TO_MODEM_TICKS(1) + 2000));
	return 0;
}

/* Records the result of the measurement that completed */
static void scan_result_record(void)
{
	int8_t highs[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];
	uint8_t first_slot;
	uint8_t slot_count;
	bool valid;
	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	valid = !scan.status && !scan.invalid && scan.symbols == scan.expected_symbols;
	first_slot = scan.first_slot;
	slot_count = scan.slot_count;
	memcpy(highs, scan.highs, sizeof(highs));
	scan.pending = false;
	scan.completed = false;
	if (valid) {
		scan.measurements++;
	} else {
		scan.failures++;
	}
	k_spin_unlock(&scan.lock, key);
	k_work_cancel_delayable(&scan_watchdog_work);
	if (valid) {
		(void)dect_phy_mac_slot_status_record(first_slot, slot_count, highs,
						      k_uptime_get());
	} else {
		dect_mac_warn("Slot scan of the slots %u to %u failed", first_slot,
			      first_slot + slot_count - 1);
	}
}

static void scan_worker(struct k_work *work)
{
	uint32_t valid_ms;
	uint32_t margin;
	uint32_t excluded;
	uint32_t stale;
	uint32_t delay;
	uint8_t first_slot;
	uint8_t slot_count;
	int64_t now_ms;
	bool completed;
	bool waiting;
	bool stopping;
	int ret;
	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	if (!scan.active) {
		k_spin_unlock(&scan.lock, key);
		return;
	}
	completed = scan.completed;
	waiting = scan.pending && !scan.completed;
	stopping = scan.stopping;
	k_spin_unlock(&scan.lock, key);
	if (waiting && !stopping) {
		return;
	}
	if (completed) {
		scan_result_record();
	}
	if (stopping || !dect_phy_mac_cluster_beacon_is_running() ||
	    dect_phy_mac_cluster_beacon_channel_get() != scan.channel ||
	    !dect_phy_mac_sa_profile_allowed()) {
		if (!waiting) {
			scan_finish();
		} else {
			/* Wait for the cancelled measurement to complete */
			scan_work_schedule(SCAN_RETRY_MS);
		}
		return;
	}

	now_ms = k_uptime_get();
	key = k_spin_lock(&scan.lock);
	if (scan.excluded_mask && now_ms - scan.excluded_at_ms >= SCAN_EXCLUDE_RETRY_MS) {
		scan.excluded_mask = 0;
	}
	excluded = scan.excluded_mask;
	k_spin_unlock(&scan.lock, key);

	valid_ms = dect_phy_mac_slot_status_scan_valid_ms(scan.band);
	margin = valid_ms / 10U;
	stale = dect_phy_mac_slot_status_stale_mask(now_ms, excluded, valid_ms - margin);
	slot_count = dect_phy_mac_slot_status_first_run(stale, SCAN_MAX_RUN_SLOTS, &first_slot);
	if (!slot_count) {
		/* Nothing to measure now: wait for the refresh or to try the excluded slots */
		delay = dect_phy_mac_slot_status_refresh_in_ms(now_ms, excluded);
		if (excluded) {
			delay = MIN(delay, SCAN_EXCLUDE_RETRY_MS);
		}
		delay = CLAMP(delay, SCAN_IDLE_MIN_MS, SCAN_IDLE_MAX_MS);
		scan_work_schedule(delay);
		return;
	}
	ret = scan_schedule(first_slot, slot_count);
	if (ret == -EBUSY) {
		/* No frame of the cycle has room, so the FT uses these slots itself */
		key = k_spin_lock(&scan.lock);
		if (!scan.excluded_mask) {
			scan.excluded_at_ms = now_ms;
		}
		scan.excluded_mask |= (BIT(slot_count) - 1U) << first_slot;
		k_spin_unlock(&scan.lock, key);
		scan_work_schedule(0);
	} else if (ret) {
		scan_work_schedule(SCAN_RETRY_MS);
	}
}

int dect_phy_mac_slot_scan_start(void)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint16_t channel = dect_phy_mac_cluster_beacon_channel_get();
	uint16_t band = settings->common.band_nbr;
	int free_threshold;
	int busy_threshold;
	k_spinlock_key_t key;

	if (!dect_phy_mac_sa_profile_allowed()) {
		return -EPERM;
	}
	if (!channel) {
		return -EINVAL;
	}
	key = k_spin_lock(&scan.lock);
	if (scan.active) {
		k_spin_unlock(&scan.lock, key);
		return -EALREADY;
	}
	scan.active = true;
	scan.stopping = false;
	scan.pending = false;
	scan.completed = false;
	scan.channel = channel;
	scan.band = band;
	scan.excluded_mask = 0;
	scan.measurements = 0;
	scan.failures = 0;
	k_spin_unlock(&scan.lock, key);
	free_threshold = MIN(settings->rssi_scan.free_threshold,
			     DECT_PHY_MAC_SLOT_STATUS_FREE_THRESHOLD_DBM);
	busy_threshold = MIN(settings->rssi_scan.busy_threshold,
			     dect_phy_mac_slot_status_busy_threshold(band,
				dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel(channel)));
	dect_phy_mac_slot_status_start(band, free_threshold, busy_threshold);
	dect_mac_print("Slot scan started on the channel %u", channel);
	scan_work_schedule(0);
	return 0;
}

void dect_phy_mac_slot_scan_stop(void)
{
	k_spinlock_key_t key = k_spin_lock(&scan.lock);
	bool active = scan.active;

	scan.stopping = true;
	k_spin_unlock(&scan.lock, key);
	if (active) {
		scan_work_schedule(0);
	}
}

bool dect_phy_mac_slot_scan_active(void)
{
	return scan.active;
}

void dect_phy_mac_slot_scan_info_get(struct dect_phy_mac_slot_scan_info *info)
{
	int64_t now_ms = k_uptime_get();
	k_spinlock_key_t key = k_spin_lock(&scan.lock);

	memset(info, 0, sizeof(*info));
	info->active = scan.active;
	info->channel = scan.channel;
	info->excluded_mask = scan.excluded_mask;
	info->measurements = scan.measurements;
	info->failures = scan.failures;
	k_spin_unlock(&scan.lock, key);
	info->scan_valid = dect_phy_mac_slot_status_scan_valid(now_ms, info->excluded_mask);
	info->refresh_in_ms = dect_phy_mac_slot_status_refresh_in_ms(now_ms, info->excluded_mask);
	for (int i = 0; i < DECT_PHY_MAC_SLOT_STATUS_SLOTS; i++) {
		static const char letters[] = {'U', 'F', 'P', 'B'};
		char letter = letters[dect_phy_mac_slot_status_class(i)];

		info->classes[i] = (info->excluded_mask & BIT(i)) ? letter + ('a' - 'A') : letter;
	}
}
