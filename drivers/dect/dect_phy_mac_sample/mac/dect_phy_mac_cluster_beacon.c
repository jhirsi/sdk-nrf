/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/sys/byteorder.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/random/random.h>
#include <zephyr/logging/log.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_capture.h"

#include "dect_common.h"
#include "dect_phy_common.h"
#include "dect_common_utils.h"
#include "dect_common_settings.h"

#include "dect_phy_api_scheduler.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_scan.h"
#include "dect_phy_rx.h"

#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_liveness.h"

#include "dect_phy_mac_common.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_link.h"
#include "dect_phy_common_rx.h"
#include "dect_phy_mac_radio.h"
#include "dect_phy_mac_channel.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nbr_bg_scan.h"
#include "dect_phy_mac_nwb.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_ssr.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_nonce.h"
#include "dect_phy_mac_capability.h"
#include "dect_phy_mac_rd_id.h"
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#include "dect_phy_mac_sa.h"
#endif
#include "dect_phy_mac_stats.h"

LOG_MODULE_REGISTER(dect_phy_mac_cluster_beacon, LOG_LEVEL_INF);

/* Encoded Broadcast Indication IE for paging with a short RD ID, including MUX header */
#define DECT_PHY_MAC_CLUSTER_BEACON_PAGING_IE_LEN (2 + DECT_PHY_MAC_BROADCAST_IND_IE_MIN_LEN)

static struct dect_phy_mac_cluster_beacon_data {
	bool running;
	dect_phy_mac_radio_token_t reservation;

	uint8_t next_sfn;
	uint16_t tx_seq_nbr;

	uint8_t encoded_cluster_beacon_pdu[DECT_DATA_MAX_LEN];
	uint16_t encoded_cluster_beacon_pdu_len;

	dect_phy_mac_cluster_beacon_t last_cluster_beacon_msg;
	dect_phy_mac_random_access_resource_ie_t last_rach_ie;
	uint64_t last_tx_frame_time;
	uint64_t first_tx_frame_time;
	uint8_t scheduled_slots;
	/* The first Network Beacon and its length in slots, 0 slots when none is sent */
	uint64_t nw_first_tx_time;
	uint8_t nw_scheduled_slots;
	/* The channel of a fixed channel Network Beacon, 0 when it follows the Cluster Beacon */
	uint16_t nw_channel;
	/* The reservation of a fixed channel Network Beacon, with its own channel and period */
	dect_phy_mac_radio_token_t nw_reservation;
	/* The window of that reservation, with the margins of the modem */
	struct dect_phy_mac_radio_window nw_window;
	/* The announced 'DECT delay' of the RACH, fixed for the cluster */
	bool ra_dect_delay;
	/* RACH fill limit that fits a PT-FT relay cluster between parent windows, 0 for none */
	uint8_t relay_fill_percent;
	/* RACH fill limit that leaves room for a fixed channel Network Beacon, 0 for none */
	uint8_t nw_fill_percent;
	struct dect_phy_mac_radio_window reservation_window;

	struct dect_phy_mac_beacon_start_params start_params;
} beacon_data;

static uint32_t cluster_generation;
static bool cluster_paused;
static struct dect_phy_mac_beacon_start_params cluster_paused_params;
static uint64_t cluster_paused_first;
static struct {
	bool valid;
	uint32_t network;
	uint32_t local;
	uint16_t channel;
	uint32_t interval_ms;
	uint64_t start_time;
	uint64_t phase;
} ft_beacon_phase;
static void dect_phy_mac_cluster_beacon_direct_state_reset(void);

static int cluster_beacon_period_code(uint32_t interval_ms)
{
	switch (interval_ms) {
	case 0:
	case 2000:
		return DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS;
	case 500:
		return DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_500MS;
	case 1000:
		return DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS;
	case 1500:
		return DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1500MS;
	case 4000:
		return DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_4000MS;
	default:
		return -EINVAL;
	}
}

static uint32_t cluster_beacon_interval_ms(uint32_t interval_ms)
{
	return interval_ms ? interval_ms : DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS;
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_PERIOD_MS)
#define NW_BEACON_DEFAULT_PERIOD_MS CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_PERIOD_MS
#else
#define NW_BEACON_DEFAULT_PERIOD_MS 2000
#endif

/* The Network Beacon is sent while this is set. A cluster start sets it to the Kconfig default,
 * and the start and stop requests of the Network Beacon change it for the running cluster.
 */
static bool nw_beacon_active = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON);
/* The requested period, a setting that is read at each start of the Network Beacon */
static uint16_t nw_beacon_period_ms = NW_BEACON_DEFAULT_PERIOD_MS;

/* The Network Beacon goes in the frame before the Cluster Beacon, from this slot on. The slot
 * leaves time after the LMS of the frame before, and the guard slots keep time between the end of
 * the Network Beacon and the start of the Cluster Beacon.
 */
#define NW_BEACON_START_SLOT 4
#define NW_BEACON_GUARD_SLOTS 4
#define NW_BEACON_TO_CLUSTER_TICKS \
	(DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS - \
	 NW_BEACON_START_SLOT * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS)

/* TS 103 636-4 V2.2.1, Table 6.4.2.2-1: the code of a Network Beacon period is its index. */
static const uint16_t nw_beacon_periods_ms[] = {50, 100, 500, 1000, 1500, 2000, 4000};

/* The Network Beacon is sent once in a number of Cluster Beacon periods, so the period is a
 * multiple of the cluster period: the shortest coded period that is not shorter than the
 * requested one, or the longest multiple when the requested one is too long.
 * Returns the period code, or a negative value when no Network Beacon is sent.
 */
static int nw_beacon_period_code(uint32_t cluster_interval_ms)
{
	int code = -ENOTSUP;

	if (!nw_beacon_active) {
		return code;
	}
	for (int i = 0; i < ARRAY_SIZE(nw_beacon_periods_ms); i++) {
		if (nw_beacon_periods_ms[i] < cluster_interval_ms ||
		    nw_beacon_periods_ms[i] % cluster_interval_ms) {
			continue;
		}
		code = i;
		if (nw_beacon_periods_ms[i] >= nw_beacon_period_ms) {
			break;
		}
	}
	return code;
}

/* The code that the Cluster Beacon and the Association Request advertise */
static dect_phy_mac_nw_beacon_period_t nw_beacon_period_advertised(uint32_t interval_ms)
{
	int code = nw_beacon_period_code(cluster_beacon_interval_ms(interval_ms));

	return code < 0 ? DECT_PHY_MAC_NW_BEACON_PERIOD_50MS : code;
}

static uint8_t cluster_beacon_fill_percentage(void)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();

	uint8_t fill = settings->rach.fill_percentage;

	if (beacon_data.relay_fill_percent) {
		fill = MIN(fill, beacon_data.relay_fill_percent);
	}
	if (beacon_data.nw_fill_percent) {
		fill = MIN(fill, beacon_data.nw_fill_percent);
	}
	return fill;
}

static uint8_t cluster_beacon_ra_validity(uint32_t interval_ms)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();

	return dect_phy_mac_cluster_beacon_ra_validity(
		interval_ms, cluster_beacon_fill_percentage(), settings->rach.start_subslot,
		settings->rach.length_slots, settings->rach.response_window_length,
		beacon_data.ra_dect_delay);
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* The last frame of the cycle that the places of this cluster occur in, see
 * dect_phy_mac_sa_last_frame().
 */
static uint16_t cluster_sa_last_frame(uint32_t interval_ms)
{
	return dect_phy_mac_sa_last_frame(interval_ms / DECT_RADIO_FRAME_DURATION_MS,
					  cluster_beacon_ra_validity(interval_ms));
}
#endif

/* Time that the operations of the own cluster reach past the end of its radio envelope. The RA
 * is valid only for the minimum number of frames, and the envelope protects that block, while the
 * receptions of the places of the PTs occur in the whole cycle, up to the last frame of the
 * places. Those operations are checked one by one against every other window, as the places
 * are, and do not take the time of the cycle away from the PT of the relay.
 */
static uint32_t cluster_envelope_reach(uint32_t interval_ms)
{
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	struct dect_phy_settings *settings = dect_common_settings_ref_get();

	if (dect_phy_mac_sa_profile_allowed()) {
		uint64_t length = dect_phy_mac_cluster_beacon_radio_duration(
			interval_ms, settings->rach.start_subslot, settings->rach.length_slots,
			settings->rach.response_window_length, beacon_data.ra_dect_delay,
			cluster_beacon_fill_percentage());
		uint64_t places = (uint64_t)(2 + DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN +
					     cluster_sa_last_frame(interval_ms)) *
					  DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS +
				  dect_phy_mac_cluster_beacon_rach_tail_duration(
					  settings->rach.start_subslot, settings->rach.length_slots,
					  settings->rach.response_window_length,
					  beacon_data.ra_dect_delay);

		return (uint32_t)MIN(places > length ? places - length : 0, UINT32_MAX);
	}
#else
	ARG_UNUSED(interval_ms);
#endif
	return 0;
}

/* Selects one of several windows that a frame may have: the window of the RX item with the index,
 * or the last window that starts at or before the time at, or the first window of the frame.
 */
struct cluster_window_pick {
	uint64_t at;
	int index;
};

static uint64_t dect_phy_mac_cluster_beacon_ra_end_get(uint64_t frame_start,
						       const struct cluster_window_pick *pick);
static uint32_t cluster_beacon_ra_rx_duration_get(uint32_t handle, uint64_t frame_time);
static uint64_t dect_phy_mac_cluster_beacon_frame_start_get(uint64_t time);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static void cluster_sa_rx_reset(void);
static uint32_t cluster_fixed_parent_overlap(uint64_t beacon_time);
static void cluster_sa_dl_start(void);
static void cluster_sa_dl_stop(void);
#endif

#define CLUSTER_DIRECT_OP_COUNT 24
/* Beacon TX, LMS, HARQ, RA responses, and restarts share the direct-op pool. */
#define CLUSTER_RACH_PIPELINE_RESERVED 10
#define CLUSTER_RACH_SCHEDULER_INFLIGHT_MAX (CLUSTER_DIRECT_OP_COUNT - \
					     CLUSTER_RACH_PIPELINE_RESERVED)
/* Measured admission ~214 us + TX API 31 us + one app-clock tick ~31 us. */
#define DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US 300
/* Time from the RA request end to the response end that the modem latency info doesn't
 * cover: PDC delivery, decoding and MIC check, response encoding and the response airtime.
 * Derived from nRF9151 FT deadline misses of up to 958 us in standby, with a secured
 * association response at MCS 4, when the RA RX was still cancelled before the response.
 * TODO: re-measure without the cancellation.
 */
#define DECT_PHY_MAC_RA_RESP_PROCESSING_US 2600
/* The scheduled RA RX opens this much before the RA resource, so that its gain has settled
 * for a request at the first RA symbol. On hardware, strong requests at the RA start had
 * PDC CRC errors in about a third of the cases when the RX opened at the RA start.
 */
#define DECT_PHY_MAC_RA_RX_LEAD_IN (2 * NRF_MODEM_DECT_SYMBOL_DURATION)

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* The RA RX handles are the range of the RA RX item up to the restart handle. A scheduled access
 * window has its own periodic RX item, and each item rotates in its own small range, because two
 * items that share a range could take the same handle. The ranges are above the one of the RA
 * item, and they are all in the range of the RACH RX handles, so that the PCC and the completion
 * handling and the removal of the items by range work as for the RA item.
 */
#define CLUSTER_SA_RX_HANDLE_START 500
#define CLUSTER_SA_RX_HANDLES 8
/* The windows of the scheduled access PTs are the patterns of the share, so they are few */
#define CLUSTER_SA_RX_MAX 18
/* In the burst mode the RX of a window starts this many subslots after the window, so that it
 * is after the downlink TX of the FT in the frame before, when that frame has a place too. The
 * modem needs a margin of 375 us between two operations, and the RX opens 2 symbols early.
 */
#define CLUSTER_SA_RX_START_SUBSLOTS 3
/* The RX of a window in the burst mode ends this many subslots before the window ends, see
 * dect_phy_mac_cluster_beacon_ra_end_get().
 */
#define CLUSTER_SA_RX_END_SUBSLOTS 2
BUILD_ASSERT(CLUSTER_SA_RX_HANDLE_START + CLUSTER_SA_RX_MAX * CLUSTER_SA_RX_HANDLES <=
	     DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE);
#define CLUSTER_RA_RX_HANDLE_LAST (CLUSTER_SA_RX_HANDLE_START - 1)
#else
#define CLUSTER_RA_RX_HANDLE_LAST (DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE - 1)
#endif

static struct {
	dect_phy_mac_radio_token_t cookie;
	uint32_t handle;
	uint32_t logical_handle;
	bool submitting;
	bool cancel_requested;
} cluster_direct_ops[CLUSTER_DIRECT_OP_COUNT];
static struct k_spinlock cluster_direct_lock;
static uint32_t cluster_direct_next_handle = DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_START;
static atomic_t cluster_rach_scheduler_inflight;

static int cluster_beacon_rach_inflight_count(void)
{
	int count = atomic_get(&cluster_rach_scheduler_inflight);
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);

	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie &&
		    DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(
			    cluster_direct_ops[i].logical_handle)) {
			count++;
		}
	}
	k_spin_unlock(&cluster_direct_lock, key);
	return count;
}

bool dect_phy_mac_cluster_beacon_direct_active(void)
{
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);
	bool active = false;

	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		active |= cluster_direct_ops[i].cookie != 0;
	}
	k_spin_unlock(&cluster_direct_lock, key);
	return active || dect_phy_mac_channel_active() ||
	       dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_CLUSTER);
}

static uint32_t dect_phy_mac_cluster_beacon_direct_logical_handle(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);
	uint32_t logical = handle;

	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie && cluster_direct_ops[i].handle == handle) {
			logical = cluster_direct_ops[i].logical_handle;
			break;
		}
	}
	k_spin_unlock(&cluster_direct_lock, key);
	return logical;
}

/* Only a request received on an owned RA RX has a response window. Another RX, such as the
 * client RX of a PT-FT, can also receive a PDC addressed to this FT.
 */
static bool dect_phy_mac_cluster_beacon_ra_rx_owned(uint32_t rx_handle)
{
	return DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(
		dect_phy_mac_cluster_beacon_direct_logical_handle(rx_handle));
}

static int dect_phy_mac_cluster_beacon_direct_prepare(
	uint32_t *handle, uint64_t start, uint64_t duration, uint16_t channel,
	dect_phy_mac_radio_token_t *cookie)
{
	*cookie = 0;
	if (!(dect_common_settings_mac_device_type_get() & DECT_PHY_MAC_DEVICE_TYPE_FT)) {
		return -EACCES;
	}
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);
	int ret = -ENOMEM;

	if (!beacon_data.running || !beacon_data.reservation) {
		ret = -ESHUTDOWN;
		goto exit;
	}
	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		/* A restart RX stopped at a request PDC can complete after its successor is
		 * queued: ra_rx_restart keeps a single restart active.
		 */
		if (cluster_direct_ops[i].cookie &&
		    cluster_direct_ops[i].logical_handle == *handle &&
		    *handle != DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE) {
			ret = -EBUSY;
			goto exit;
		}
	}
	if (DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(*handle) &&
	    *handle != DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE &&
	    cluster_beacon_rach_inflight_count() >= CLUSTER_RACH_SCHEDULER_INFLIGHT_MAX) {
		ret = -EBUSY;
		goto exit;
	}
	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie) {
			continue;
		}
		uint32_t logical = *handle;
		uint32_t actual = dect_phy_ops_handle_next(&cluster_direct_next_handle,
							   DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_START,
							   DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_END);

		ret = dect_phy_mac_radio_prepare(beacon_data.reservation, actual, start,
						 duration, channel, cookie);
		if (!ret) {
			cluster_direct_ops[i].cookie = *cookie;
			cluster_direct_ops[i].handle = actual;
			cluster_direct_ops[i].logical_handle = logical;
			cluster_direct_ops[i].submitting = true;
			cluster_direct_ops[i].cancel_requested = false;
			*handle = actual;
		}
		break;
	}
exit:
	k_spin_unlock(&cluster_direct_lock, key);
	if (ret) {
		LOG_ERR("Direct cluster operation admission failed: %d", ret);
	}
	return ret;
}

static uint32_t dect_phy_mac_cluster_beacon_direct_complete(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);
	uint32_t logical = handle;

	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie && cluster_direct_ops[i].handle == handle) {
			logical = cluster_direct_ops[i].logical_handle;
			dect_phy_mac_radio_retire(cluster_direct_ops[i].cookie);
			cluster_direct_ops[i].cookie = 0;
			break;
		}
	}
	k_spin_unlock(&cluster_direct_lock, key);
	return logical;
}

static void dect_phy_mac_cluster_beacon_direct_cancel(uint32_t handle)
{
	int ret = nrf_modem_dect_phy_cancel(handle);

	if (ret) {
		LOG_ERR("Cannot cancel direct cluster operation %u: %d", handle, ret);
	}
}

static void dect_phy_mac_cluster_beacon_direct_submitted(
	dect_phy_mac_radio_token_t cookie, int status)
{
	if (!cookie) {
		return;
	}
	uint32_t cancel_handle = 0;
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);

	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie != cookie) {
			continue;
		}
		if (status) {
			dect_phy_mac_radio_retire(cookie);
			cluster_direct_ops[i].cookie = 0;
		} else {
			cluster_direct_ops[i].submitting = false;
			if (cluster_direct_ops[i].cancel_requested) {
				(void)dect_phy_mac_radio_cancel(cookie);
				cancel_handle = cluster_direct_ops[i].handle;
			}
		}
		break;
	}
	k_spin_unlock(&cluster_direct_lock, key);
	if (cancel_handle) {
		dect_phy_mac_cluster_beacon_direct_cancel(cancel_handle);
	}
}

static void dect_phy_mac_cluster_beacon_direct_stop(void)
{
	uint32_t handles[CLUSTER_DIRECT_OP_COUNT];
	int count = 0;
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);

	beacon_data.running = false;
	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (!cluster_direct_ops[i].cookie) {
			continue;
		}
		cluster_direct_ops[i].cancel_requested = true;
		if (!cluster_direct_ops[i].submitting) {
			(void)dect_phy_mac_radio_cancel(cluster_direct_ops[i].cookie);
			handles[count++] = cluster_direct_ops[i].handle;
		}
	}
	k_spin_unlock(&cluster_direct_lock, key);
	for (int i = 0; i < count; i++) {
		dect_phy_mac_cluster_beacon_direct_cancel(handles[i]);
	}
}

struct dect_phy_mac_cluster_beacon_lms_rssi_scan_data {
	int8_t busy_rssi_limit;
	int8_t free_rssi_limit;

	/* Cluster reservations in symbol resolution within a frame */
	bool cluster_beacon_reserved_symbols_in_frame[DECT_RADIO_FRAME_SYMBOL_COUNT];
	bool cluster_ra_reserved_symbols_in_frame[DECT_RADIO_FRAME_SYMBOL_COUNT];

	enum dect_phy_rssi_scan_data_result_verdict
		scan_result_symbols_in_frame[DECT_RADIO_FRAME_SYMBOL_COUNT];
} lms_rssi_scan_data;

extern struct k_work_q dect_phy_ctrl_work_q;

/* Serializes beacon re-encoding between the ctrl thread and the ctrl work queue */
static K_MUTEX_DEFINE(beacon_encode_mutex);

/* Busy-channel cluster migration (TS 103 636-4 V2.2.1, 5.1.3 LMS and 6.4.2.3 Next Channel).
 * A busy LMS skips that beacon occurrence. An LBT busy result of a cluster TX counts as a busy
 * result without skipping a beacon; this is a project-specific addition. After
 * CLUSTER_MIGRATION_BUSY_LIMIT consecutive busy results, the FT picks the best channel of a
 * background reselection survey and announces it with Next Channel. The cluster moves at the
 * end of the radio window of the announcing period, or unannounced after
 * CLUSTER_MIGRATION_ANNOUNCE_PERIODS periods without one.
 */
#define CLUSTER_MIGRATION_BUSY_LIMIT CONFIG_DECT_PHY_MAC_SAMPLE_CLUSTER_MIGRATION_BUSY_LIMIT
#define CLUSTER_MIGRATION_ANNOUNCE_PERIODS 3
/* Surveys in a row without a usable channel, after which the least busy channel is taken when
 * it is less busy than the current one. Zero keeps the cluster where it is.
 */
#define CLUSTER_MIGRATION_FALLBACK_SURVEYS \
	CONFIG_DECT_PHY_MAC_SAMPLE_CLUSTER_MIGRATION_FALLBACK_SURVEYS
#define CLUSTER_MIGRATION_FAILED_COUNT 4
/* Later than this before the TX, a beacon cancel could hit the next occurrence instead. */
#define CLUSTER_MIGRATION_CANCEL_GUARD MS_TO_MODEM_TICKS(2)
/* An LBT-triggered move is anchored to a beacon at least this far ahead. */
#define CLUSTER_MIGRATION_LBT_ANCHOR_GUARD (4 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS)

static struct k_spinlock migration_lock;
static struct {
	bool running;
	uint16_t channel;
	/* Latest LMS verdict, from modem event context to the control queue */
	bool lms_pending;
	bool lms_busy;
	uint64_t lms_tx_time;
	uint64_t skip_tx_time;
	uint8_t busy_streak;
	/* Surveys in a row that found no usable channel, until a move or a free channel */
	uint8_t no_usable;
	/* A busy LMS is part of the streak: only a free LMS resets it */
	bool streak_has_lms;
	/* LBT busy results of cluster TXs not yet counted by the control queue */
	uint8_t lbt_busy_pending;
	bool survey_started;
	uint64_t survey_tx_time;
	uint16_t next_channel;
	uint64_t decision_tx_time;
	uint64_t announce_frame;
	bool announced;
	uint64_t switch_tx_time;
	uint16_t failed[CLUSTER_MIGRATION_FAILED_COUNT];
	uint8_t failed_next;
	uint32_t skipped;
	uint32_t switches;
	uint32_t unannounced;
} migration;

static void cluster_migration_lms_worker(struct k_work *work);
static K_WORK_DEFINE(cluster_migration_lms_work, cluster_migration_lms_worker);
static void cluster_migration_lbt_worker(struct k_work *work);
static K_WORK_DEFINE(cluster_migration_lbt_work, cluster_migration_lbt_worker);
static void cluster_migration_switch_worker(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(cluster_migration_switch_work, cluster_migration_switch_worker);

static uint64_t cluster_migration_period(void)
{
	return MS_TO_MODEM_TICKS(
		cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms));
}

/* One frame after the radio window around the beacon at tx_time, including its RA tail. */
static uint64_t cluster_migration_window_end(uint64_t tx_time)
{
	return tx_time - 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS +
	       beacon_data.reservation_window.duration + beacon_data.reservation_window.after +
	       DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
}

static k_timeout_t cluster_migration_delay(uint64_t target)
{
	uint64_t now = dect_app_modem_time_now();

	return target > now ? K_MSEC(DIV_ROUND_UP(target - now, MS_TO_MODEM_TICKS(1))) :
		K_NO_WAIT;
}

/* Called with migration_lock held. */
static void cluster_migration_failed_push(uint16_t channel)
{
	migration.failed[migration.failed_next] = channel;
	migration.failed_next = (migration.failed_next + 1) % CLUSTER_MIGRATION_FAILED_COUNT;
}

static void cluster_migration_tx_cancel(uint64_t tx_time)
{
	/* The TX item already holds the next occurrence after this one has been sent. */
	if (dect_app_modem_time_now() + CLUSTER_MIGRATION_CANCEL_GUARD >= tx_time) {
		dect_mac_warn("Cluster beacon at %llu too close to cancel", tx_time);
		return;
	}
	int ret = nrf_modem_dect_phy_cancel(DECT_PHY_MAC_BEACON_TX_HANDLE);

	if (ret) {
		dect_mac_warn("Cannot cancel cluster beacon at %llu: %d", tx_time, ret);
	}
}

static void cluster_migration_start(uint16_t channel)
{
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	memset(&migration, 0, sizeof(migration));
	migration.channel = channel;
	migration.running = true;
	k_spin_unlock(&migration_lock, key);
}

static void cluster_migration_stop(void)
{
	k_spinlock_key_t key = k_spin_lock(&migration_lock);
	bool survey = migration.survey_started;

	migration.running = false;
	migration.lms_pending = false;
	migration.lbt_busy_pending = 0;
	migration.survey_started = false;
	migration.next_channel = 0;
	migration.announced = false;
	migration.busy_streak = 0;
	migration.streak_has_lms = false;
	k_spin_unlock(&migration_lock, key);
	(void)k_work_cancel(&cluster_migration_lms_work);
	(void)k_work_cancel(&cluster_migration_lbt_work);
	(void)k_work_cancel_delayable(&cluster_migration_switch_work);
	if (survey) {
		dect_phy_mac_channel_stop();
	}
}

static void dect_phy_mac_cluster_beacon_paging_refresh_worker(struct k_work *work_item);
static K_WORK_DEFINE(beacon_paging_refresh_work, dect_phy_mac_cluster_beacon_paging_refresh_worker);

static void dect_phy_mac_cluster_beacon_scheduler_list_items_remove(void);

static void dect_phy_mac_cluster_beacon_sdu_list_free(sys_dlist_t *sdu_list)
{
	sys_dnode_t *node;

	while ((node = sys_dlist_get(sdu_list)) != NULL) {
		dect_phy_mac_mem_free(CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode));
	}
}

static struct k_spinlock beacon_nonce_lock;
static uint32_t beacon_nonce;
static bool beacon_nonce_initialized;
static struct dect_phy_mac_nonce_window beacon_nonce_window;
static uint32_t beacon_nonce_age_ms = DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS;

/* TS 103 636-4 V2.2.1, clause 5.9.1.1: the initial value of a counter is a true random value
 * and the counter only increases. Without MAC security there are no keys, so the nonce starts
 * from a new random value after a reboot and is not stored.
 */
static int dect_phy_mac_cluster_beacon_nonce_next(uint32_t *nonce)
{
	uint32_t random_start = 0;
	k_spinlock_key_t key = k_spin_lock(&beacon_nonce_lock);
	bool initialized = beacon_nonce_initialized;

	k_spin_unlock(&beacon_nonce_lock, key);
	if (!initialized) {
		int err = sys_csrand_get(&random_start, sizeof(random_start));

		if (err) {
			dect_mac_error("Cannot create the Beacon Nonce: %d", err);
			return err;
		}
	}
	key = k_spin_lock(&beacon_nonce_lock);
	if (!beacon_nonce_initialized) {
		beacon_nonce = random_start;
		beacon_nonce_initialized = true;
	}
	*nonce = beacon_nonce++;
	dect_phy_mac_nonce_window_issue(&beacon_nonce_window, *nonce, k_uptime_get(),
					beacon_nonce_age_ms);
	k_spin_unlock(&beacon_nonce_lock, key);
	return 0;
}

/* The age that a Beacon Nonce is accepted for follows the beacon period of the cluster */
static void dect_phy_mac_cluster_beacon_nonce_age_update(uint32_t beacon_interval_ms)
{
	uint32_t age_ms = dect_phy_mac_nonce_age_ms(beacon_interval_ms);
	k_spinlock_key_t key = k_spin_lock(&beacon_nonce_lock);

	if (age_ms != beacon_nonce_age_ms) {
		/* The marks of the window depend on the age, so older nonces are forgotten */
		beacon_nonce_age_ms = age_ms;
		dect_phy_mac_nonce_window_reset(&beacon_nonce_window);
	}
	k_spin_unlock(&beacon_nonce_lock, key);
	dect_phy_mac_security_beacon_nonce_age_set(age_ms);
}

/* True when the nonce is a Beacon Nonce that this FT has put in a plain-text beacon not longer
 * ago than the age (TS 103 636-4 V2.2.1, clause 5.8.5).
 */
static bool dect_phy_mac_cluster_beacon_nonce_valid(uint32_t nonce)
{
	k_spinlock_key_t key = k_spin_lock(&beacon_nonce_lock);
	bool valid = dect_phy_mac_nonce_window_accepts(&beacon_nonce_window, nonce, k_uptime_get(),
						       beacon_nonce_age_ms);

	k_spin_unlock(&beacon_nonce_lock, key);
	return valid;
}

/* TS 103 636-4 V2.2.1, clause 5.8.5: the FT accepts an Association Request only with a Beacon
 * Nonce of one of its latest beacons. A PT that has no keys proves only that it has heard a
 * recent beacon, since a plain-text request has no integrity protection.
 */
static bool dect_phy_mac_cluster_beacon_association_nonce_ok(
	const dect_phy_mac_association_req_t *association_req,
	const dect_phy_mac_rd_capability_ie_t *capability, bool *waived)
{
	bool security = dect_phy_mac_security_enabled();

	*waived = false;
	if (!security && !IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN)) {
		return true;
	}
	if (!association_req->token_present) {
		/* The nonce exchange is a Release 2 procedure (TS 103 636-4 V2.2.1, clauses 5.8.4
		 * and 5.8.5). A Release 1 peer, as announced in its RD Capability IE (clause
		 * 6.4.3.5), has no Access Token IE to send. This is project-specific
		 * interoperability behavior.
		 */
		*waived = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ACCEPT_RELEASE1_WITHOUT_NONCE) &&
			  capability && capability->release < 2;
		return *waived;
	}
	return security ? dect_phy_mac_security_beacon_nonce_valid(association_req->token_nonce) :
			  dect_phy_mac_cluster_beacon_nonce_valid(association_req->token_nonce);
}

static int dect_phy_mac_cluster_beacon_encode(struct dect_phy_mac_beacon_start_params *params,
					      bool new_paging_round,
					      uint8_t **target_ptr, /* In/Out */
					      union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint8_t phy_tx_power = dect_common_utils_dbm_to_phy_tx_power(params->tx_power_dbm);
	struct dect_phy_ctrl_field_common header = {
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.header_format = DECT_PHY_HEADER_TYPE1, /* Type 1: beacon always with that */
		.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = 0,
		.transmit_power = phy_tx_power,
	};
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_BEACON,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_BEACON,
		.reset = 1,
		.seq_nbr = 0,
		.nw_id = ((current_settings->common.network_id >> 8) &
			  DECT_COMMON_UTILS_BIT_MASK_24BIT), /* 24 MSB bits */
		.transmitter_id = current_settings->common.transmitter_id,
	};
	uint8_t *pdu_ptr = *target_ptr;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	sys_dlist_t sdu_list;
	dect_phy_mac_sdu_t *beacon_sdu_list_item = dect_phy_mac_sdu_alloc(0);

	if (beacon_sdu_list_item == NULL) {
		return -ENOMEM;
	}
	k_spinlock_key_t migration_key = k_spin_lock(&migration_lock);
	uint16_t next_channel = migration.next_channel;

	k_spin_unlock(&migration_lock, migration_key);
	dect_phy_mac_mux_header_t mux_header1 = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON,
	};
	/* TS 103 636-4 V2.2.1, 6.4.2.3 and Table 6.4.2.3-1: Next Channel 1 announces a
	 * different cluster channel for the next cluster beacon period. Clusters Max TX
	 * Power is the unicast limit in the cluster (clause 5.1.6). Without the field, the
	 * PTs use the beacon Transmit Power, so a limit below the lowest code of
	 * Table 6.2.1-3b leaves the field out.
	 */
	bool cluster_max_included =
		params->cluster_max_tx_power_dbm >= DECT_PHY_MAC_CLUSTER_MAX_TX_POWER_MIN_DBM;
	dect_phy_mac_cluster_beacon_t cluster_beacon_msg = {
		.system_frame_number = beacon_data.next_sfn,
		.tx_pwr_bit = cluster_max_included,
		.pwr_const_bit = 0,
		.frame_offset_bit = 0,
		.next_channel_bit = next_channel != 0,
		.next_cluster_channel = next_channel,
		.time_to_next = 0,
		.nw_beacon_period = nw_beacon_period_advertised(params->beacon_interval_ms),
		.cluster_beacon_period = cluster_beacon_period_code(params->beacon_interval_ms),
		.count_to_trigger = 0,
		.relative_quality = 0,
		.min_quality = 0,
		.max_phy_tx_power = cluster_max_included ?
			dect_common_utils_dbm_to_phy_tx_power(params->cluster_max_tx_power_dbm) : 0,
	};

	/* Minimum 4 octets, the optional TX power octet and 2 octets for the next channel */
	mux_header1.payload_length = DECT_PHY_MAC_CLUSTER_BEACON_MIN_LEN +
				     (cluster_max_included ? 1 : 0) + (next_channel ? 2 : 0);
	beacon_sdu_list_item->mux_header = mux_header1;
	beacon_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON;
	beacon_sdu_list_item->message.cluster_beacon = cluster_beacon_msg;
	sys_dlist_init(&sdu_list);
	sys_dlist_append(&sdu_list, &beacon_sdu_list_item->dnode);

	/* RACH IE encoding */
	dect_phy_mac_sdu_t *rach_sdu_list_item = dect_phy_mac_sdu_alloc(0);

	if (rach_sdu_list_item == NULL) {
		dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
		return -ENOMEM;
	}
	dect_phy_mac_mux_header_t mux_header2 = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_RANDOM_ACCESS_RESOURCE_IE,
		.payload_length = 8,
	};
	/* ETSI TS 103 636-4 V1.5.1, 5.3.2 and 6.4.3.4: announce RA resources and CW.
	 * The resource layout and nonzero CW minimum below are local configuration choices.
	 */
	dect_phy_mac_random_access_resource_ie_t rach_ie = {
		.channel_included = false,
		.channel2_included = false,
		.sfn_included = true,
		.system_frame_number = DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN,
		.length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.length = current_settings->rach.length_slots,
		.start_subslot = current_settings->rach.start_subslot,
		.max_rach_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.max_rach_length = current_settings->rach.max_transmission_length_slots,
		.dect_delay = beacon_data.ra_dect_delay,
		.response_win = current_settings->rach.response_window_length,
		.validity = cluster_beacon_ra_validity(params->beacon_interval_ms),
		.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES,
		.repetition = current_settings->rach.repetition,
		.cw_min_sig = current_settings->rach.cw_min_sig,
		.cw_max_sig = current_settings->rach.cw_max_sig,
	};

	rach_sdu_list_item->mux_header = mux_header2;
	rach_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE;
	rach_sdu_list_item->message.rach_ie = rach_ie;
	sys_dlist_append(&sdu_list, &rach_sdu_list_item->dnode);

	dect_phy_mac_route_info_t route;

	if (dect_phy_mac_mesh_route_get(&route)) {
		dect_phy_mac_sdu_t *route_sdu = dect_phy_mac_sdu_alloc(0);

		if (!route_sdu) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return -ENOMEM;
		}
		route_sdu->mux_header = (dect_phy_mac_mux_header_t) {
			.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
			.ie_type = DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE,
			.payload_length = DECT_PHY_MAC_ROUTE_INFO_LEN,
		};
		route_sdu->message_type = DECT_PHY_MAC_MESSAGE_ROUTE_INFO;
		route_sdu->message.route_info = route;
		sys_dlist_append(&sdu_list, &route_sdu->dnode);
	}

	/* Paging of associated PTs that have data pending */
	uint16_t paged_short_rd_ids[CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_PER_BEACON];
	int max_paging = CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_PER_BEACON;

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* In burst mode, HARQ paging replies share one short RA window per beacon; page one PT
	 * per beacon round-robin so multiple PTs do not collide when answering Resource
	 * Allocation or other HARQ downlink pages.
	 */
	if (dect_phy_mac_sa_burst_enabled()) {
		max_paging = 1;
	}
#endif
	int paging_count = dect_phy_mac_ft_assoc_paging_rd_ids_get(
		paged_short_rd_ids, max_paging, new_paging_round);

	for (int i = 0; i < paging_count; i++) {
		dect_phy_mac_sdu_t *paging_sdu_list_item = dect_phy_mac_sdu_alloc(0);

		if (paging_sdu_list_item == NULL) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return -ENOMEM;
		}
		paging_sdu_list_item->mux_header = (dect_phy_mac_mux_header_t){
			.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
			.ie_type = DECT_PHY_MAC_IE_TYPE_BROADCAST_IND_IE,
			.payload_length = DECT_PHY_MAC_BROADCAST_IND_IE_MIN_LEN,
		};
		paging_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE;
		paging_sdu_list_item->message.broadcast_ind = (dect_phy_mac_broadcast_ind_ie_t){
			.indication_type = DECT_PHY_MAC_BROADCAST_IND_TYPE_PAGING,
			.long_id = false,
			.feedback = DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_NONE,
			.rd_id = paged_short_rd_ids[i],
		};
		sys_dlist_append(&sdu_list, &paging_sdu_list_item->dnode);
	}

	/* ETSI TS 103 636-4 V2.2.1, clause 5.6, sets no order among IEs. Release 2 IEs
	 * (Source Routing IE and Access Token IE) go last so that a Release 1 receiver that
	 * stops decoding at an IE type it does not know still gets the RACH, route, and paging
	 * IEs.
	 */
	dect_phy_mac_source_routing_t source_routing;
	bool source_routing_present = dect_phy_mac_ssr_info_get(&source_routing);

	if (source_routing_present) {
		dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

		if (!sdu) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return -ENOMEM;
		}
		sdu->mux_header = (dect_phy_mac_mux_header_t) {
			.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
			.ie_type = DECT_PHY_MAC_IE_TYPE_SOURCE_ROUTING,
			.payload_length = DECT_PHY_MAC_SOURCE_ROUTING_LEN,
		};
		sdu->message_type = DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING;
		sdu->message.source_routing = source_routing;
		sys_dlist_append(&sdu_list, &sdu->dnode);
	}

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN) &&
	    !dect_phy_mac_security_enabled()) {
		/* TS 103 636-4 V2.2.1, clause 5.8.2: a beacon without MAC security carries the
		 * Beacon Nonce in an Access Token IE.
		 */
		uint32_t nonce;
		int nonce_err = dect_phy_mac_cluster_beacon_nonce_next(&nonce);

		if (nonce_err) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return nonce_err;
		}
		nonce_err = dect_phy_mac_access_token_sdu_append(&sdu_list, nonce);
		if (nonce_err) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return nonce_err;
		}
	}

	pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);

	/* Length so far  */
	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	/* Reserve room for max paging and Next Cluster Channel so that the beacon length stays
	 * the same over updates.
	 */
	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length + (next_channel ? 0 : 2) +
			(IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR) &&
			 !source_routing_present ? 2 + DECT_PHY_MAC_SOURCE_ROUTING_LEN : 0) +
			((CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_PER_BEACON - paging_count) *
			 DECT_PHY_MAC_CLUSTER_BEACON_PAGING_IE_LEN),
		header.packet_length_type, header.df_mcs);
	if (header.packet_length < 0) {
		dect_mac_error("(%s): Phy pkt len calculation failed", (__func__));
		return -EINVAL;
	}
	int16_t total_byte_count =
		dect_common_utils_slots_in_bytes(header.packet_length, header.df_mcs);

	if (total_byte_count <= 0) {
		dect_mac_error("Unsupported slot/mcs combination");
		return -EINVAL;
	}

	/* Fill padding if needed */
	int16_t padding_need = total_byte_count - encoded_pdu_length;

	int err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list, padding_need);

	if (err) {
		dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__, err);
	}

	err = dect_phy_mac_security_tx(UINT32_MAX, *target_ptr, &pdu_ptr, false, false);
	if (err) {
		dect_mac_error("Cannot secure beacon: %d", err);
		return err;
	}
	*target_ptr = pdu_ptr;

	union nrf_modem_dect_phy_hdr phy_header;

	memcpy(out_phy_header, &header, sizeof(phy_header.type_1));
	beacon_data.last_cluster_beacon_msg = cluster_beacon_msg;
	beacon_data.last_rach_ie = rach_ie;

	return header.packet_length;
}

/* Start of the next Cluster Beacon after tx_start, from the times of the Cluster Beacons: the
 * first one and each cluster period after it.
 */
static uint64_t nw_beacon_next_cluster_beacon_time(
	const struct dect_phy_mac_beacon_start_params *params, uint64_t tx_start)
{
	uint64_t period = MS_TO_MODEM_TICKS(cluster_beacon_interval_ms(params->beacon_interval_ms));
	uint64_t first = beacon_data.first_tx_frame_time;

	return tx_start < first ? first : first + ((tx_start - first) / period + 1) * period;
}

/* Time to next of the Network Beacon in microseconds, relative to the start of its transmission.
 * TS 103 636-4 V2.2.1, Table 6.4.2.2-1: the time to the start of the next Cluster Beacon period.
 * A Network Beacon on the cluster channel is sent in the frame before the Cluster Beacon, so the
 * time is a constant. A Network Beacon on a fixed channel is not tied to a Cluster Beacon, so the
 * time comes from the Cluster Beacon times: the first one and each cluster period after it.
 * The length of the Network Beacon does not depend on the value, so tx_start is 0 when only the
 * length is needed.
 */
static uint32_t nw_beacon_time_to_next_us(const struct dect_phy_mac_beacon_start_params *params,
					  uint64_t tx_start)
{
	uint64_t ticks = NW_BEACON_TO_CLUSTER_TICKS;

	if (beacon_data.nw_channel && tx_start) {
		ticks = nw_beacon_next_cluster_beacon_time(params, tx_start) - tx_start;
	}
	return ticks * 1000 / NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
}

/* TS 103 636-4 V2.2.1, Table 6.4.2.2-1: Next Cluster Channel is the operating channel of the
 * cluster for the next cluster beacon period, which is the Cluster Beacon that Time to next
 * points to. A Network Beacon on a fixed channel is sent at any time, so that Cluster Beacon can
 * already be on the channel that a migration announced: the cluster moves right after the radio
 * window of the announcing Cluster Beacon, and every Cluster Beacon after it is on the new
 * channel. The announcing Cluster Beacon is known when its payload has been prepared, and until
 * then the current channel is sent. Tx_start is 0 when only the length is needed.
 */
static uint16_t nw_beacon_next_channel(const struct dect_phy_mac_beacon_start_params *params,
				       uint64_t tx_start)
{
	uint16_t channel = params->beacon_channel;
	k_spinlock_key_t key;

	if (!beacon_data.nw_channel || !tx_start) {
		return channel;
	}
	key = k_spin_lock(&migration_lock);
	if (migration.running && migration.next_channel &&
	    migration.announce_frame > migration.decision_tx_time &&
	    nw_beacon_next_cluster_beacon_time(params, tx_start) > migration.announce_frame) {
		channel = migration.next_channel;
	}
	k_spin_unlock(&migration_lock, key);
	return channel;
}

/* Encodes the Network Beacon. The Next Cluster Channel is the channel of the next Cluster Beacon
 * (see nw_beacon_next_channel()), and Time to next is the time to that Cluster Beacon. A Network
 * Beacon on the cluster channel is sent in the frame before the Cluster Beacon, and one on a
 * fixed channel at any time, see nw_beacon_time_to_next_us(). Returns the packet length field
 * like the cluster beacon encoder.
 */
static int cluster_nw_beacon_encode(const struct dect_phy_mac_beacon_start_params *params,
				    uint64_t tx_start, uint8_t **target_ptr, /* In/Out */
				    union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint8_t phy_tx_power = dect_common_utils_dbm_to_phy_tx_power(params->tx_power_dbm);
	int nw_period = nw_beacon_period_code(cluster_beacon_interval_ms(
		params->beacon_interval_ms));
	struct dect_phy_ctrl_field_common header = {
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.header_format = DECT_PHY_HEADER_TYPE1,
		.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = 0,
		.transmit_power = phy_tx_power,
	};
	/* TS 103 636-4 V2.2.1, clause 6.4.2.2: the Network Beacon has a Beacon Header. */
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0,
		.type = DECT_PHY_MAC_HEADER_TYPE_BEACON,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_BEACON,
		.reset = 1,
		.seq_nbr = 0,
		.nw_id = ((current_settings->common.network_id >> 8) &
			  DECT_COMMON_UTILS_BIT_MASK_24BIT),
		.transmitter_id = current_settings->common.transmitter_id,
	};
	/* The Clusters Max TX Power field is included under the rule of the Cluster Beacon. */
	bool cluster_max_included =
		params->cluster_max_tx_power_dbm >= DECT_PHY_MAC_CLUSTER_MAX_TX_POWER_MIN_DBM;
	dect_phy_mac_network_beacon_t nw_beacon = {
		.max_power_present = cluster_max_included,
		.power_constraint = false,
		.current_channel_present = false,
		.channel_count = 0,
		.network_period = nw_period,
		.cluster_period = cluster_beacon_period_code(params->beacon_interval_ms),
		.next_channel = nw_beacon_next_channel(params, tx_start),
		.time_to_next = nw_beacon_time_to_next_us(params, tx_start),
		.max_power = cluster_max_included ?
			dect_common_utils_dbm_to_phy_tx_power(params->cluster_max_tx_power_dbm) : 0,
	};
	uint8_t *pdu_ptr = *target_ptr;
	sys_dlist_t sdu_list;

	if (nw_period < 0) {
		return -ENOTSUP;
	}
	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	dect_phy_mac_sdu_t *nw_sdu = dect_phy_mac_sdu_alloc(0);

	if (nw_sdu == NULL) {
		return -ENOMEM;
	}
	nw_sdu->mux_header = (dect_phy_mac_mux_header_t) {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_NETWORK_BEACON,
		.payload_length = dect_phy_mac_pdu_network_beacon_length_get(&nw_beacon),
	};
	nw_sdu->message_type = DECT_PHY_MAC_MESSAGE_NETWORK_BEACON;
	nw_sdu->message.network_beacon = nw_beacon;
	sys_dlist_init(&sdu_list);
	sys_dlist_append(&sdu_list, &nw_sdu->dnode);

	/* TS 103 636-4 V2.2.1, clause 6.4.2.2: a Network Beacon in Mesh mode includes the Route
	 * Info IE. Room for it is always reserved, so that the length stays the same when the
	 * route appears.
	 */
	dect_phy_mac_route_info_t route;
	bool route_present = dect_phy_mac_mesh_route_get(&route);

	if (route_present) {
		dect_phy_mac_sdu_t *route_sdu = dect_phy_mac_sdu_alloc(0);

		if (!route_sdu) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return -ENOMEM;
		}
		route_sdu->mux_header = (dect_phy_mac_mux_header_t) {
			.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
			.ie_type = DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE,
			.payload_length = DECT_PHY_MAC_ROUTE_INFO_LEN,
		};
		route_sdu->message_type = DECT_PHY_MAC_MESSAGE_ROUTE_INFO;
		route_sdu->message.route_info = route;
		sys_dlist_append(&sdu_list, &route_sdu->dnode);
	}

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN) &&
	    !dect_phy_mac_security_enabled()) {
		/* TS 103 636-4 V2.2.1, clauses 5.6, 5.8.2 and Table 6.4.3.19-1: the Beacon Nonce
		 * is also in the Network Beacon, placed after the Release 1 IEs so a Release 1
		 * receiver that stops at an unknown IE type still decodes the Route Info IE.
		 */
		uint32_t nonce;
		int err = dect_phy_mac_cluster_beacon_nonce_next(&nonce);

		if (!err) {
			err = dect_phy_mac_access_token_sdu_append(&sdu_list, nonce);
		}
		if (err) {
			dect_phy_mac_cluster_beacon_sdu_list_free(&sdu_list);
			return err;
		}
	}
	pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);

	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length + (route_present ? 0 : 2 + DECT_PHY_MAC_ROUTE_INFO_LEN),
		header.packet_length_type, header.df_mcs);
	if (header.packet_length < 0) {
		dect_mac_error("(%s): Phy pkt len calculation failed", __func__);
		return -EINVAL;
	}
	int16_t total_byte_count =
		dect_common_utils_slots_in_bytes(header.packet_length, header.df_mcs);

	if (total_byte_count <= 0) {
		dect_mac_error("Unsupported slot/mcs combination");
		return -EINVAL;
	}
	int16_t padding_need = total_byte_count - encoded_pdu_length;
	int err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list, padding_need);

	if (err) {
		dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__, err);
	}
	err = dect_phy_mac_security_tx(UINT32_MAX, *target_ptr, &pdu_ptr, false, false);
	if (err) {
		dect_mac_error("Cannot secure Network Beacon: %d", err);
		return err;
	}
	*target_ptr = pdu_ptr;
	memcpy(out_phy_header, &header, sizeof(out_phy_header->type_1));
	return header.packet_length;
}

void dect_phy_mac_ctrl_lms_rssi_scan_data_init(int beacon_tx_slot_count)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	memset(&lms_rssi_scan_data, 0, sizeof(lms_rssi_scan_data));

	lms_rssi_scan_data.busy_rssi_limit = current_settings->rssi_scan.busy_threshold;
	lms_rssi_scan_data.free_rssi_limit = current_settings->rssi_scan.free_threshold;

	int beacon_tx_symbols =
		beacon_tx_slot_count * DECT_RADIO_SLOT_SYMBOL_COUNT;

	for (int i = 0; i < beacon_tx_symbols && i < DECT_RADIO_FRAME_SYMBOL_COUNT; i++) {
		lms_rssi_scan_data.cluster_beacon_reserved_symbols_in_frame[i] = true;
	}

	/* ETSI TS 103 636-4 V2.2.1, 6.4.3.4: Start subslot indexes the first RA subslot. */
	int beacon_ra_start_symbols = current_settings->rach.start_subslot *
				      DECT_RADIO_SUBSLOT_SYMBOL_COUNT;
	int beacon_ra_end_symbols =
		beacon_ra_start_symbols +
		(current_settings->rach.length_slots * DECT_RADIO_SLOT_SYMBOL_COUNT);

	for (int i = beacon_ra_start_symbols;
	     i < beacon_ra_end_symbols && i < DECT_RADIO_FRAME_SYMBOL_COUNT; i++) {
		lms_rssi_scan_data.cluster_ra_reserved_symbols_in_frame[i] = true;
	}
}

void dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(
	const struct nrf_modem_dect_phy_rssi_event *p_meas_results)
{
	/* Handle Last Minute Scan results. This assumes that start time was frame start. */
	bool busy_in_beacon_tx = false;
	bool busy_in_rach = false;

	if (p_meas_results->handle != DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE) {
		return;
	}
	for (int i = 0; i < p_meas_results->meas_len && i < DECT_RADIO_FRAME_SYMBOL_COUNT; i++) {
		int8_t curr_meas = p_meas_results->meas[i];
		enum dect_phy_rssi_scan_data_result_verdict current_verdict;

		/* TODO: Saturated and unmeasured symbols are ignored; invalid coverage does not
		 * gate beacon TX or RA announcements. See DESIGN_mac.rst, Open questions:
		 * bounded LMS failure handling (TS 103 636-4 V2.2.1, 5.1.3 and 5.3.2).
		 */
		if (curr_meas < 0) {
			if (curr_meas > lms_rssi_scan_data.busy_rssi_limit) {
				current_verdict = DECT_PHY_RSSI_SCAN_VERDICT_BUSY;
			} else if (curr_meas <= lms_rssi_scan_data.free_rssi_limit) {
				current_verdict = DECT_PHY_RSSI_SCAN_VERDICT_FREE;
			} else {
				current_verdict = DECT_PHY_RSSI_SCAN_VERDICT_POSSIBLE;
			}
			lms_rssi_scan_data.scan_result_symbols_in_frame[i] = current_verdict;

			if (current_verdict == DECT_PHY_RSSI_SCAN_VERDICT_BUSY) {
				if (lms_rssi_scan_data
					.cluster_beacon_reserved_symbols_in_frame[i]) {
					busy_in_beacon_tx = true;
				} else if (lms_rssi_scan_data
						.cluster_ra_reserved_symbols_in_frame[i]) {
					busy_in_rach = true;
				}
			}
		}
	}

	/* TS 103 636-4 V2.2.1, 5.1.3: the LMS gates both own transmission and announcing
	 * resources. The beacon announces the RA resource, so busy symbols in either skip this
	 * beacon occurrence. This runs in modem event context; the control queue does the rest.
	 */
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	if (!migration.running || p_meas_results->carrier != migration.channel) {
		/* Stale LMS of an old cluster or of the channel the cluster just left */
		k_spin_unlock(&migration_lock, key);
		return;
	}
	migration.lms_tx_time =
		p_meas_results->meas_start_time + 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	migration.lms_busy = busy_in_beacon_tx || busy_in_rach;
	migration.lms_pending = true;
	if (migration.lms_busy) {
		migration.skip_tx_time = migration.lms_tx_time;
	}
	k_spin_unlock(&migration_lock, key);
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &cluster_migration_lms_work);
}

static void dect_phy_mac_cluster_beacon_to_mdm_cb(
	struct dect_phy_common_op_completed_params *params, uint64_t frame_time)
{
	if (params->status == NRF_MODEM_DECT_PHY_SUCCESS) {
		beacon_data.last_tx_frame_time = frame_time;
	}
}

static void dect_phy_mac_cluster_beacon_tx_completed(
	struct dect_phy_common_op_completed_params *params, uint64_t frame_time)
{
	/* A rejected late payload completes as success without a TX, so require the modem
	 * acceptance of this very occurrence as well.
	 */
	if (params->status != NRF_MODEM_DECT_PHY_SUCCESS ||
	    beacon_data.last_tx_frame_time != frame_time) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	if (migration.running && migration.next_channel && !migration.announced &&
	    frame_time > migration.decision_tx_time && migration.announce_frame == frame_time) {
		migration.announced = true;
		migration.switch_tx_time = frame_time;
		k_spin_unlock(&migration_lock, key);
		/* Move right after the radio window of the announcing period. */
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_migration_switch_work,
					    cluster_migration_delay(
						    cluster_migration_window_end(frame_time)));
		return;
	}
	k_spin_unlock(&migration_lock, key);
}

uint64_t dect_phy_mac_cluster_beacon_last_tx_frame_time_get(void)
{
	return beacon_data.last_tx_frame_time;
}

void dect_phy_mac_cluster_beacon_association_fields_get(
	uint64_t tx_time, dect_phy_mac_association_req_t *request)
{
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);
	uint64_t first = 0;
	uint64_t period = 0;

	request->ft_mode_bit = beacon_data.running;
	request->current_cluster_channel_bit = 0;
	if (request->ft_mode_bit) {
		first = beacon_data.first_tx_frame_time;
		period = MS_TO_MODEM_TICKS(
			cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms));
		request->nw_beacon_period = nw_beacon_period_advertised(
			beacon_data.start_params.beacon_interval_ms);
		request->cluster_beacon_period =
			cluster_beacon_period_code(beacon_data.start_params.beacon_interval_ms);
		request->next_cluster_channel = beacon_data.start_params.beacon_channel;
	}
	k_spin_unlock(&cluster_direct_lock, key);
	if (request->ft_mode_bit) {
		uint64_t delta = tx_time < first ? first - tx_time :
			period - (tx_time - first) % period;

		request->time_to_next = delta * 1000 / NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
	}
}

static int cluster_beacon_rach_radio_prepare(uint64_t reservation, uint32_t handle,
					     uint64_t start, uint64_t duration, uint16_t channel,
					     uint64_t *cookie)
{
	if (atomic_get(&cluster_rach_scheduler_inflight) >= CLUSTER_RACH_SCHEDULER_INFLIGHT_MAX) {
		return -EBUSY;
	}
	int ret = dect_phy_mac_radio_prepare(reservation, handle, start, duration, channel, cookie);

	if (!ret) {
		atomic_inc(&cluster_rach_scheduler_inflight);
	}
	return ret;
}

static void cluster_beacon_rach_radio_retire(uint64_t cookie)
{
	atomic_dec(&cluster_rach_scheduler_inflight);
	dect_phy_mac_radio_retire(cookie);
}

static void dect_phy_mac_cluster_beacon_radio_bind(
	struct dect_phy_api_scheduler_list_item_config *conf)
{
	if (beacon_data.reservation) {
		conf->radio_reservation = beacon_data.reservation;
		conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
		conf->cb_radio_retire = dect_phy_mac_radio_retire;
	}
}

/* A fixed channel Network Beacon has its own reservation, because the cluster reservation is on
 * the cluster channel and spans only the cluster beacon period.
 */
static void cluster_nw_beacon_radio_bind(struct dect_phy_api_scheduler_list_item_config *conf)
{
	if (!beacon_data.nw_channel) {
		dect_phy_mac_cluster_beacon_radio_bind(conf);
	} else if (beacon_data.nw_reservation) {
		conf->radio_reservation = beacon_data.nw_reservation;
		conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
		conf->cb_radio_retire = dect_phy_mac_radio_retire;
	}
}

static void cluster_nw_beacon_reservation_cancel(void)
{
	if (beacon_data.nw_reservation) {
		(void)dect_phy_mac_radio_cancel(beacon_data.nw_reservation);
		beacon_data.nw_reservation = 0;
	}
}

static void dect_phy_mac_cluster_beacon_rach_radio_bind(
	struct dect_phy_api_scheduler_list_item_config *conf)
{
	if (beacon_data.reservation) {
		conf->radio_reservation = beacon_data.reservation;
		conf->cb_radio_prepare = cluster_beacon_rach_radio_prepare;
		conf->cb_radio_retire = cluster_beacon_rach_radio_retire;
	}
}

uint8_t dect_phy_mac_cluster_beacon_ra_sfn(void)
{
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS) &&
	    dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return 0;
	}

	return 1;
}

/* The own cluster envelope starts with the LMS that precedes the beacon TX. */
#define CLUSTER_RADIO_LMS_ADVANCE (2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS)

static uint64_t cluster_radio_margin(void)
{
	return MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
		   dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
}

static int dect_phy_mac_cluster_beacon_radio_plan(uint64_t *start, uint16_t channel)
{
	if (!(dect_common_settings_mac_device_type_get() & DECT_PHY_MAC_DEVICE_TYPE_FT)) {
		return -EACCES;
	}
	uint64_t margin = cluster_radio_margin();
	uint64_t lms_advance = CLUSTER_RADIO_LMS_ADVANCE;
	uint32_t interval_ms = beacon_data.start_params.beacon_interval_ms;
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t period = MS_TO_MODEM_TICKS(cluster_beacon_interval_ms(interval_ms));

	if (*start < lms_advance || margin > UINT32_MAX || cluster_generation == UINT32_MAX ||
	    *start > UINT64_MAX - period) {
		dect_mac_error("Invalid own-cluster radio timing/generation");
		return -ERANGE;
	}
	/* Include the response tail of a request in the last advertised RACH. */
	struct dect_phy_mac_radio_window window = {
		.owner = {
			.role = DECT_PHY_MAC_RADIO_CLUSTER,
			.generation = ++cluster_generation,
		},
		.start = *start - lms_advance,
		.duration = dect_phy_mac_cluster_beacon_radio_duration(
			interval_ms, settings->rach.start_subslot, settings->rach.length_slots,
			settings->rach.response_window_length, beacon_data.ra_dect_delay,
			cluster_beacon_fill_percentage()),
		.operation_reach = cluster_envelope_reach(interval_ms),
		.period = period,
		.before = margin,
		.after = margin,
		.channel = channel,
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		/* The PT of a relay sends in the places of its parent, in the time of this block,
		 * and dect_phy_mac_cluster_beacon_sa_time_clear() keeps those windows away from
		 * the beacon, the random access resource and the places of the own PTs.
		 */
		.yields_to_place = dect_common_settings_mac_device_type_get() ==
				   DECT_PHY_MAC_DEVICE_TYPE_PT_FT,
#endif
	};
	uint64_t latest = window.start + period;
	int ret = -EBUSY;

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* A relay has the places of its parent, in which its PT receives and sends. The phase of
	 * the cycle that the own beacon and random access frames meet the fewest slots of those
	 * places is taken, among the phases that the radio and the upstream service allow.
	 */
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		/* The frames of the own cluster start with the frames of the parent */
		uint64_t first_start = window.start +
			dect_phy_mac_client_sa_parent_frame_align(window.start);
		uint64_t best_start = 0;
		uint32_t best_overlap = UINT32_MAX;

		const uint64_t frame_ticks = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

		/* Search the first cycle; if a transient one-shot startup op blocks the
		 * zero-overlap phase, also check the next cycle before settling for overlap.
		 */
		for (uint8_t cycle = 0; cycle < 2 && best_overlap; cycle++) {
			uint64_t base = first_start + (uint64_t)cycle * period;

			for (uint64_t offset = 0; offset <= period - frame_ticks;
			     offset += frame_ticks) {
				window.start = base + offset;
				if (dect_phy_mac_radio_reserve_next(&window, window.start,
					DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
					&beacon_data.reservation)) {
					continue;
				}
				if (!dect_phy_mac_client_parent_service_check(
					    window.start + window.duration)) {
					uint32_t overlap = cluster_fixed_parent_overlap(
						window.start + lms_advance);

					if (!overlap) {
						/* Keep the already-admitted zero-overlap
						 * reservation so a cancel/re-reserve race cannot
						 * step the beacon onto a parent SA place.
						 */
						beacon_data.reservation_window = window;
						*start = window.start + lms_advance;
						return 0;
					}
					if (overlap < best_overlap) {
						best_overlap = overlap;
						best_start = window.start;
					}
				}
				(void)dect_phy_mac_radio_cancel(beacon_data.reservation);
				beacon_data.reservation = 0;
			}
		}
		if (best_overlap != UINT32_MAX) {
			/* Re-acquire the minimal-overlap phase, trying the next cycle at the same
			 * phase before falling back to linear frame stepping.
			 */
			for (uint8_t retry = 0; retry < 2; retry++) {
				window.start = best_start + (uint64_t)retry * period;
				if (dect_phy_mac_radio_reserve_next(&window, window.start,
					DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
					&beacon_data.reservation)) {
					continue;
				}
				if (!dect_phy_mac_client_parent_service_check(
					    window.start + window.duration)) {
					beacon_data.reservation_window = window;
					*start = window.start + lms_advance;
					return 0;
				}
				(void)dect_phy_mac_radio_cancel(beacon_data.reservation);
				beacon_data.reservation = 0;
			}
			window.start = best_start;
		} else {
			window.start = first_start;
		}
		latest = window.start + period;
	}
#endif
	while (true) {
		ret = dect_phy_mac_radio_reserve_next(&window, latest,
			DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, &beacon_data.reservation);
		if (ret) {
			break;
		}
		ret = dect_phy_mac_client_parent_service_check(window.start + window.duration);
		if (!ret) {
			beacon_data.reservation_window = window;
			*start = window.start + lms_advance;
			return 0;
		}
		(void)dect_phy_mac_radio_cancel(beacon_data.reservation);
		beacon_data.reservation = 0;
		if (ret != -EBUSY ||
		    latest - window.start < DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS) {
			break;
		}
		window.start += DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	}
	dect_mac_error("Own cluster cannot preserve parent tracking and upstream service: %d", ret);
	return ret;
}

/* The relay sends to its parent in the random access resource of the parent, so its own
 * cluster stays clear of that resource: the part of the beacon period from the start of the
 * parent tracking window to the end of the parent resource is taken. Returns this length, or 0
 * when the parent resource is not known or leaves no room for the own cluster of at least
 * needed ticks in the cycle. A parent that receives in the whole period, as a root FT with a
 * full RACH does, leaves no room, and the own cluster then shares the time only by the
 * configured share.
 */
static uint64_t cluster_relay_parent_ra_taken(const struct dect_phy_mac_radio_window *parent,
					      uint64_t cycle, uint64_t needed)
{
	uint64_t ra_start;
	uint64_t ra_length;
	uint64_t tracking_start;
	uint64_t offset;
	uint64_t taken;

	if (!parent->period || parent->start < parent->before ||
	    !dect_phy_mac_nbr_bg_scan_parent_ra_block_get(&ra_start, &ra_length)) {
		return 0;
	}
	tracking_start = parent->start - parent->before;
	/* The beacon grid of the parent: the resource starts after the beacon of any period */
	offset = (ra_start + parent->period - tracking_start % parent->period) % parent->period;
	taken = offset + ra_length;
	if (taken + needed >= cycle) {
		return 0;
	}
	return taken;
}

/* Limit the RACH fill of a PT-FT relay to a share of the time that is free between the parent
 * tracking windows, so that the own cluster fits and upstream traffic keeps the rest. The limit
 * also shapes the advertised random access validity. A cluster that cannot fit stays unlimited
 * and is rejected by the radio planning.
 */
static void cluster_relay_fill_limit(uint32_t interval_ms)
{
	struct dect_phy_mac_radio_window parent;
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t period = MS_TO_MODEM_TICKS(interval_ms);
	uint64_t margin = cluster_radio_margin();

	beacon_data.relay_fill_percent = 0;
	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	    !dect_phy_mac_nbr_bg_scan_tracking_window_get(&parent) || !parent.period ||
	    period > UINT32_MAX || parent.period > UINT32_MAX) {
		return;
	}

	uint64_t cycle = sys_gcd_u((uint32_t)period, (uint32_t)parent.period);
	uint64_t parent_length = parent.duration + parent.before + parent.after;
	uint64_t own_fixed = 2 * margin +
		dect_phy_mac_cluster_beacon_rach_tail_duration(
			settings->rach.start_subslot, settings->rach.length_slots,
			settings->rach.response_window_length, beacon_data.ra_dect_delay) +
		(2 + DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN) * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t ra_taken = cluster_relay_parent_ra_taken(
		&parent, cycle, own_fixed + 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);
	/* With the parent resource kept clear, the upstream traffic has that resource and the own
	 * cluster takes all the rest.
	 */
	bool clear_of_parent = ra_taken > parent_length;
	uint64_t fixed = (clear_of_parent ? ra_taken : parent_length) + own_fixed;

	if (fixed + 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS >= cycle) {
		dect_mac_warn("Relay cluster does not fit between parent tracking windows");
		return;
	}

	/* The largest validity with a total length below the cycle, then the configured share */
	uint32_t fit = (cycle - fixed - 1) / DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	/* The cluster follows the parent clock drift in small steps. A frame of the free time is
	 * kept as the room for the steps, and the parent tracking can move in the meantime.
	 */
	if (clear_of_parent && fit > 2) {
		fit--;
	}
	/* With scheduled access the places of the parent are not avoided by a share of the time:
	 * the windows of the places are in the places and yield the cluster block. The places of
	 * the children are valid up to the validity, so a share of the cycle would cut their
	 * downlink capacity to the same share.
	 */
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	bool places_in_use = dect_phy_mac_sa_profile_allowed();
#else
	bool places_in_use = false;
#endif
	/* The own block of time is as short as it can be, as the places of the children are not
	 * in the random access validity (dect_phy_mac_sa_last_frame()).
	 */
	uint32_t validity = places_in_use ? 2U : MAX(2U, clear_of_parent ? fit :
				    fit * CONFIG_DECT_PHY_MAC_SAMPLE_RELAY_CLUSTER_SHARE_PERCENT /
					    100U);
	uint32_t fill = validity * 100U / (interval_ms / DECT_RADIO_FRAME_DURATION_MS);

	beacon_data.relay_fill_percent = CLAMP(fill, 1U, 100U);
	if (beacon_data.relay_fill_percent < settings->rach.fill_percentage) {
		dect_mac_print("Relay cluster RACH fill limited to %u%% to fit between parent "
			       "tracking windows",
			       beacon_data.relay_fill_percent);
	}
}

/* A Network Beacon on a fixed channel is a periodic reservation, and its period is a multiple of
 * the Cluster Beacon period. The reservation check repeats the phases of both every Cluster
 * Beacon period, so the Network Beacon needs a free frame next to the cluster reservation in
 * every period, although it is sent only once in a number of them. A full RACH (the throughput
 * profile) leaves none. Limit the RACH fill only when the cluster reservation at the current
 * fill leaves too little time for the Network Beacon: its LBT, one frame of transmission, one
 * frame for the alignment to the frame grid and the margins.
 */
static void cluster_nw_fill_limit(uint32_t interval_ms)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t period = MS_TO_MODEM_TICKS(interval_ms);
	uint64_t margin = cluster_radio_margin();
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t nw_length = NRF_MODEM_DECT_LBT_PERIOD_MIN + 2 * frame + 2 * margin;
	uint64_t fixed = (2 + DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN) * frame + 2 * margin +
		dect_phy_mac_cluster_beacon_rach_tail_duration(
			settings->rach.start_subslot, settings->rach.length_slots,
			settings->rach.response_window_length, beacon_data.ra_dect_delay);
	uint64_t length;
	uint32_t validity;
	uint32_t fill;

	beacon_data.nw_fill_percent = 0;
	if (!dect_phy_mac_nwb_channel_get() || nw_beacon_period_code(interval_ms) < 0) {
		return;
	}
	length = dect_phy_mac_cluster_beacon_radio_duration(
			 interval_ms, settings->rach.start_subslot, settings->rach.length_slots,
			 settings->rach.response_window_length, beacon_data.ra_dect_delay,
			 cluster_beacon_fill_percentage()) + 2 * margin;
	if (length + nw_length < period) {
		return;
	}
	if (period <= fixed + nw_length + 2 * frame) {
		dect_mac_warn("No room for the Network Beacon next to the cluster");
		return;
	}
	/* The largest validity with room for the Network Beacon, at least the minimum of 2 */
	validity = (period - fixed - nw_length - 1) / frame;
	fill = validity * 100U / (interval_ms / DECT_RADIO_FRAME_DURATION_MS);
	beacon_data.nw_fill_percent = CLAMP(fill, 1U, 100U);
	dect_mac_print("RACH fill limited to %u%% to leave room for the Network Beacon",
		       beacon_data.nw_fill_percent);
}

/* A relay centers its cluster envelope in the free time between parent tracking windows,
 * like the reference MAC that starts a relay cluster in the middle of the parent period.
 * Parent RACH occasions before the envelope stay usable for upstream traffic and parent
 * clock drift has equal room on both sides.
 */
static int cluster_relay_phase_apply(uint32_t interval_ms, uint64_t *start)
{
	struct dect_phy_mac_radio_window parent;
	uint64_t period = MS_TO_MODEM_TICKS(interval_ms);
	uint64_t margin = cluster_radio_margin();
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t length = dect_phy_mac_cluster_beacon_radio_duration(
				  interval_ms, settings->rach.start_subslot,
				  settings->rach.length_slots,
				  settings->rach.response_window_length,
				  beacon_data.ra_dect_delay,
				  cluster_beacon_fill_percentage()) +
			  2 * margin;

	if (!dect_phy_mac_nbr_bg_scan_tracking_window_get(&parent) || !parent.period ||
	    period > UINT32_MAX || parent.period > UINT32_MAX || parent.start < parent.before) {
		return 0;
	}
	uint64_t cycle = sys_gcd_u((uint32_t)period, (uint32_t)parent.period);
	uint64_t parent_length = parent.duration + parent.before + parent.after;
	uint64_t ra_taken = cluster_relay_parent_ra_taken(&parent, cycle, length);

	if (ra_taken > parent_length) {
		parent_length = ra_taken;
	}
	if (length + parent_length >= cycle) {
		return 0;
	}
	uint64_t phase = ((parent.start - parent.before) % cycle + parent_length +
			  (cycle - length - parent_length) / 2 + margin +
			  CLUSTER_RADIO_LMS_ADVANCE) % cycle;
	uint64_t shift = (phase + cycle - *start % cycle) % cycle;

	if (*start > UINT64_MAX - shift) {
		return -ERANGE;
	}
	*start += shift;
	return 0;
}

/* The own cluster of a relay follows the clock drift of its parent. The parent beacon time is
 * measured on the clock of the relay, so the parent tracking window slides against the own
 * cluster by the crystal difference of the two devices. The tracking window follows the
 * parent, and the own cluster follows the tracking window in bounded steps: the beacon,
 * the LMS, the RA windows and the reservation move by the same amount, and the children see the
 * move in the beacon time like any drift of an FT. Occurrences that are already in the
 * modem keep their time.
 */
/* A child sends to the RA resource by the beacon time it has, until it receives the next
 * beacon. The RA receive window of the cluster opens DECT_PHY_MAC_RA_RX_LEAD_IN (about 83 us)
 * before the resource, so one step stays well below that.
 */
#define CLUSTER_FOLLOW_MIN_TICKS US_TO_MODEM_TICKS(15)
#define CLUSTER_FOLLOW_MAX_STEP_TICKS US_TO_MODEM_TICKS(25)
/* Parent shifts beyond this are not drift but a new phase of the parent, which the start of
 * the cluster handles.
 */
#define CLUSTER_FOLLOW_MAX_PENDING_TICKS DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS
/* Items nearer than this to the modem are left alone */
#define CLUSTER_FOLLOW_GUARD_TICKS (3 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS)

static void cluster_relay_follow_worker(struct k_work *work);
static K_WORK_DEFINE(cluster_relay_follow_work, cluster_relay_follow_worker);
static struct k_spinlock cluster_follow_lock;
static struct {
	int64_t pending;
	uint32_t steps;
	uint32_t blocked;
	int64_t total;
} cluster_follow;

static void cluster_follow_reset(void)
{
	k_spinlock_key_t key = k_spin_lock(&cluster_follow_lock);

	memset(&cluster_follow, 0, sizeof(cluster_follow));
	k_spin_unlock(&cluster_follow_lock, key);
}

void dect_phy_mac_cluster_beacon_relay_follow(int64_t parent_shift)
{
	k_spinlock_key_t key;
	bool submit;

	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_RELAY_CLUSTER_FOLLOW) || !parent_shift ||
	    dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return;
	}
	key = k_spin_lock(&cluster_follow_lock);
	cluster_follow.pending = CLAMP(cluster_follow.pending + parent_shift,
				       -(int64_t)CLUSTER_FOLLOW_MAX_PENDING_TICKS,
				       (int64_t)CLUSTER_FOLLOW_MAX_PENDING_TICKS);
	submit = cluster_follow.pending >= (int64_t)CLUSTER_FOLLOW_MIN_TICKS ||
		 cluster_follow.pending <= -(int64_t)CLUSTER_FOLLOW_MIN_TICKS;
	k_spin_unlock(&cluster_follow_lock, key);
	if (submit) {
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &cluster_relay_follow_work);
	}
}

/* Checks, and then makes, the move of the queued occurrences of the cluster */
static int cluster_follow_items_shift(int64_t shift, uint64_t not_before, bool apply)
{
	int ret = dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
		DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE,
		DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE, shift, not_before, apply);

	if (ret < 0) {
		return ret;
	}
	ret = dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
		DECT_PHY_MAC_BEACON_TX_HANDLE, DECT_PHY_MAC_BEACON_TX_HANDLE, shift, not_before,
		apply);
	if (ret < 0) {
		return ret;
	}
	ret = dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
		DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
		DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE - 1, shift, not_before, apply);
	if (ret < 0) {
		return ret;
	}
	/* Move the Network Beacon with the cluster so both cluster-channel and fixed-channel
	 * beacons keep their phase relative to the cluster and parent schedules.
	 */
	if (beacon_data.nw_scheduled_slots) {
		ret = dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			DECT_PHY_MAC_BEACON_NW_TX_HANDLE, DECT_PHY_MAC_BEACON_NW_TX_HANDLE, shift,
			not_before, apply);
		if (ret < 0) {
			return ret;
		}
	}
	return 0;
}

static void cluster_relay_follow_worker(struct k_work *work)
{
	struct dect_phy_mac_radio_window window;
	struct dect_phy_mac_radio_window nw_window;
	bool move_nw;
	k_spinlock_key_t key;
	int64_t pending;
	int64_t step;
	uint64_t not_before;
	bool busy;
	int ret;

	ARG_UNUSED(work);
	k_mutex_lock(&beacon_encode_mutex, K_FOREVER);
	key = k_spin_lock(&cluster_follow_lock);
	pending = cluster_follow.pending;
	k_spin_unlock(&cluster_follow_lock, key);
	if (pending < (int64_t)CLUSTER_FOLLOW_MIN_TICKS &&
	    pending > -(int64_t)CLUSTER_FOLLOW_MIN_TICKS) {
		goto exit;
	}
	key = k_spin_lock(&migration_lock);
	/* The times of a channel move are absolute: wait for its end */
	busy = migration.running && (migration.next_channel || migration.lms_pending);
	k_spin_unlock(&migration_lock, key);
	if (busy) {
		goto blocked;
	}
	if (!beacon_data.running || !beacon_data.reservation || cluster_paused ||
	    dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		key = k_spin_lock(&cluster_follow_lock);
		cluster_follow.pending = 0;
		k_spin_unlock(&cluster_follow_lock, key);
		goto exit;
	}
	step = CLAMP(pending, -(int64_t)CLUSTER_FOLLOW_MAX_STEP_TICKS,
		     (int64_t)CLUSTER_FOLLOW_MAX_STEP_TICKS);
	window = beacon_data.reservation_window;
	if (step < 0 && (uint64_t)(-step) > window.start) {
		goto blocked;
	}
	window.start += (uint64_t)step;
	move_nw = beacon_data.nw_scheduled_slots && beacon_data.nw_channel &&
		  beacon_data.nw_reservation;
	if (move_nw) {
		nw_window = beacon_data.nw_window;
		if (step < 0 && (uint64_t)(-step) > nw_window.start) {
			goto blocked;
		}
		nw_window.start += (uint64_t)step;
	}
	not_before = dect_app_modem_time_now() + CLUSTER_FOLLOW_GUARD_TICKS;
	if (cluster_follow_items_shift(step, not_before, false)) {
		goto blocked;
	}
	ret = dect_phy_mac_radio_replan(beacon_data.reservation, &window);
	if (ret) {
		goto blocked;
	}
	if (move_nw) {
		ret = dect_phy_mac_radio_replan(beacon_data.nw_reservation, &nw_window);
		if (ret) {
			window.start -= (uint64_t)step;
			(void)dect_phy_mac_radio_replan(beacon_data.reservation, &window);
			goto blocked;
		}
	}
	ret = cluster_follow_items_shift(step, not_before, true);
	if (ret) {
		/* Not expected after the check: return the reservations to the item times */
		if (move_nw) {
			nw_window.start -= (uint64_t)step;
			(void)dect_phy_mac_radio_replan(beacon_data.nw_reservation, &nw_window);
		}
		window.start -= (uint64_t)step;
		(void)dect_phy_mac_radio_replan(beacon_data.reservation, &window);
		goto blocked;
	}
	beacon_data.reservation_window = window;
	if (move_nw) {
		beacon_data.nw_window = nw_window;
	}
	key = k_spin_lock(&cluster_direct_lock);
	beacon_data.first_tx_frame_time += (uint64_t)step;
	if (beacon_data.nw_scheduled_slots) {
		beacon_data.nw_first_tx_time += (uint64_t)step;
	}
	k_spin_unlock(&cluster_direct_lock, key);
	key = k_spin_lock(&cluster_follow_lock);
	cluster_follow.pending -= step;
	cluster_follow.steps++;
	cluster_follow.total += step;
	k_spin_unlock(&cluster_follow_lock, key);
	dect_mac_print("Cluster follows the parent: step %lld ticks, total %lld ticks", step,
		       cluster_follow.total);
	goto exit;
blocked:
	key = k_spin_lock(&cluster_follow_lock);
	cluster_follow.blocked++;
	k_spin_unlock(&cluster_follow_lock, key);
exit:
	k_mutex_unlock(&beacon_encode_mutex);
}

static int dect_phy_mac_cluster_beacon_start_time_get(uint64_t now, uint16_t channel,
						     uint64_t *start)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint32_t interval_ms =
		cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms);
	uint64_t period = MS_TO_MODEM_TICKS(interval_ms);
	uint64_t delay = SECONDS_TO_MODEM_TICKS(1);

	if (now > UINT64_MAX - delay) {
		return -ERANGE;
	}
	*start = now + delay;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return cluster_relay_phase_apply(interval_ms, start);
	}
	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_FT ||
	    !ft_beacon_phase.valid || ft_beacon_phase.channel != channel ||
	    ft_beacon_phase.interval_ms != interval_ms || now < ft_beacon_phase.start_time ||
	    ft_beacon_phase.network != settings->common.network_id ||
	    ft_beacon_phase.local != settings->common.transmitter_id) {
		return 0;
	}
	uint64_t phase = *start % period;
	uint64_t shift = ft_beacon_phase.phase >= phase ? ft_beacon_phase.phase - phase :
		period - (phase - ft_beacon_phase.phase);

	if (*start > UINT64_MAX - shift) {
		return -ERANGE;
	}
	*start += shift;
	return 0;
}

static int cluster_beacon_payload_prepare(uint8_t *buffer, size_t capacity,
					 uint64_t start, size_t *length, void *context)
{
	static uint8_t prepared[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr header;
	uint8_t *end = prepared;
	uint8_t saved_sfn;
	dect_phy_mac_cluster_beacon_t saved_beacon;
	dect_phy_mac_random_access_resource_ie_t saved_rach;
	k_spinlock_key_t key;
	bool skip;
	int ret;

	ARG_UNUSED(context);
	/* Re-encoding from the control queue takes this lock before the scheduler lock.
	 * Never wait in the opposite direction from the scheduler dispatch callback.
	 */
	if (k_mutex_lock(&beacon_encode_mutex, K_NO_WAIT)) {
		return -EAGAIN;
	}
	/* The first time follows the parent of a relay in small steps, see
	 * cluster_relay_follow_worker(), so an occurrence within a frame of it is valid.
	 */
	if (!beacon_data.running ||
	    start + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS < beacon_data.first_tx_frame_time) {
		ret = -ESHUTDOWN;
		goto exit;
	}
	key = k_spin_lock(&migration_lock);
	skip = migration.running && migration.skip_tx_time == start;
	k_spin_unlock(&migration_lock, key);
	if (skip) {
		/* The LMS of this occurrence was busy and its cancel came before the submission. */
		ret = -ENODATA;
		goto exit;
	}
	saved_sfn = beacon_data.next_sfn;
	saved_beacon = beacon_data.last_cluster_beacon_msg;
	saved_rach = beacon_data.last_rach_ie;
	/* Rounded, as the grid of the first time may be a few ticks off an occurrence that was
	 * already in the modem when the cluster followed its parent.
	 */
	beacon_data.next_sfn = (start + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS / 2 -
				beacon_data.first_tx_frame_time) /
			       DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	/* Snapshot pending pages without advancing their round or consuming queued SDUs. */
	ret = dect_phy_mac_cluster_beacon_encode(&beacon_data.start_params, false,
						&end, &header);
	if (ret < 0) {
		goto restore;
	}
	if (ret + 1 != beacon_data.scheduled_slots || end - prepared > capacity) {
		ret = -EMSGSIZE;
		goto restore;
	}
	memcpy(buffer, prepared, end - prepared);
	*length = end - prepared;
	if (beacon_data.last_cluster_beacon_msg.next_channel_bit) {
		key = k_spin_lock(&migration_lock);
		migration.announce_frame = start;
		k_spin_unlock(&migration_lock, key);
	}
	ret = 0;
	goto exit;
restore:
	beacon_data.next_sfn = saved_sfn;
	beacon_data.last_cluster_beacon_msg = saved_beacon;
	beacon_data.last_rach_ie = saved_rach;
exit:
	k_mutex_unlock(&beacon_encode_mutex);
	return ret;
}

/* Builds a Network Beacon when the scheduler takes the occurrence to the modem */
static int cluster_nw_beacon_payload_prepare(uint8_t *buffer, size_t capacity, uint64_t start,
					     size_t *length, void *context)
{
	static uint8_t prepared[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr header;
	uint8_t *end = prepared;
	k_spinlock_key_t key;
	bool skip;
	int ret;

	ARG_UNUSED(context);
	/* Same lock order as the Cluster Beacon: never wait for it in the dispatch callback. */
	if (k_mutex_lock(&beacon_encode_mutex, K_NO_WAIT)) {
		return -EAGAIN;
	}
	if (!beacon_data.running || !beacon_data.nw_scheduled_slots ||
	    start < beacon_data.nw_first_tx_time) {
		ret = -ESHUTDOWN;
		goto exit;
	}
	key = k_spin_lock(&migration_lock);
	skip = !beacon_data.nw_channel && migration.running &&
	       migration.skip_tx_time == start + NW_BEACON_TO_CLUSTER_TICKS;
	k_spin_unlock(&migration_lock, key);
	if (skip) {
		/* The LMS before the Cluster Beacon was busy, so no beacon follows this one. */
		ret = -ENODATA;
		goto exit;
	}
	ret = cluster_nw_beacon_encode(&beacon_data.start_params, start, &end, &header);
	if (ret < 0) {
		goto exit;
	}
	if (ret + 1 != beacon_data.nw_scheduled_slots || end - prepared > capacity) {
		ret = -EMSGSIZE;
		goto exit;
	}
	memcpy(buffer, prepared, end - prepared);
	*length = end - prepared;
	ret = 0;
exit:
	k_mutex_unlock(&beacon_encode_mutex);
	return ret;
}

/* Announce the delayed RA response window when a response can't end within the normal
 * window (request end + 3 subslots + response window). The response path uses the RX stop
 * and scheduled TX startup latencies of the active radio mode from the modem latency info,
 * the minimum LBT and the submission guard. Settings and radio mode changes happen only
 * while the MAC is idle, so the cluster start sees the current radio mode.
 */
static bool dect_phy_mac_cluster_beacon_ra_dect_delay_needed(void)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t response_end = dect_phy_ctrl_modem_latency_rx_stop_get() +
				dect_phy_ctrl_modem_latency_for_next_op_get(true) +
				NRF_MODEM_DECT_LBT_PERIOD_MIN +
				US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US +
						  DECT_PHY_MAC_RA_RESP_PROCESSING_US);
	uint64_t window_end = (DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS +
			       settings->rach.response_window_length + 1) *
			      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	return response_end > window_end;
}

/* Reserves the radio for a Network Beacon on a fixed channel. The period of the reservation is
 * the Network Beacon period, and the window includes the LBT of the transmission. The first free
 * frame at or after the search start is taken, so the Network Beacon does not meet the cluster or
 * the parent reservations. Returns the start of the transmission in start_out.
 */
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static bool cluster_nw_beacon_overlaps_parent(const struct dect_phy_mac_sa_map *parent,
					      uint64_t beacon_time, uint64_t start, uint64_t end)
{
	const int64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	const int64_t cycle_slots = (int64_t)parent->frames * DECT_PHY_MAC_SA_FRAME_SLOTS;
	int64_t s_diff = (int64_t)(start - beacon_time);
	int64_t e_diff = (int64_t)(end - beacon_time) + slot - 1;
	int64_t first = (s_diff >= 0 ? s_diff / slot : -((-s_diff + slot - 1) / slot)) - 1;
	int64_t last = (e_diff >= 0 ? e_diff / slot : -((-e_diff + slot - 1) / slot)) + 1;

	for (int64_t idx = first; idx < last; idx++) {
		int64_t wrapped = ((idx % cycle_slots) + cycle_slots) % cycle_slots;

		if (parent->busy[wrapped / DECT_PHY_MAC_SA_FRAME_SLOTS] &
		    BIT(wrapped % DECT_PHY_MAC_SA_FRAME_SLOTS)) {
			return true;
		}
	}

	return false;
}
#endif

static int cluster_nw_beacon_reserve(uint64_t search_start, uint64_t period, uint8_t slot_count,
				     uint64_t *start_out)
{
	uint64_t margin = cluster_radio_margin();
	struct dect_phy_mac_radio_window window = {
		.owner = {
			.role = DECT_PHY_MAC_RADIO_CLUSTER,
			.link_id = DECT_PHY_MAC_BEACON_NW_TX_HANDLE,
			.generation = cluster_generation ? cluster_generation : 1,
		},
		.start = search_start - NRF_MODEM_DECT_LBT_PERIOD_MIN,
		.duration = NRF_MODEM_DECT_LBT_PERIOD_MIN +
			    slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
		.period = period,
		.before = margin,
		.after = margin,
		.channel = beacon_data.nw_channel,
	};
	int ret;

	if (margin > UINT32_MAX) {
		return -ERANGE;
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* On a PT-FT relay, avoid placing the periodic fixed-channel Network Beacon on top of
	 * the parent's scheduled access places or RA resource, where the relay PT receives burst
	 * downlink and sends control traffic.
	 */
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		struct dect_phy_mac_sa_map *parent = dect_phy_mac_mem_alloc(sizeof(*parent));
		uint32_t interval_ms =
			cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms);
		uint16_t cycle_frames = interval_ms / DECT_RADIO_FRAME_DURATION_MS;

		if (parent) {
			if (!dect_phy_mac_sa_map_init(parent, cycle_frames) &&
			    !dect_phy_mac_client_sa_map_busy_parents(parent, search_start)) {
				uint64_t latest = window.start + period;
				uint64_t step = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

				while (window.start < latest) {
					dect_phy_mac_radio_token_t *res =
						&beacon_data.nw_reservation;
					uint64_t win_start;
					uint64_t win_end;

					ret = dect_phy_mac_radio_reserve_next(&window, latest, step,
									      res);
					if (ret) {
						break;
					}
					win_start = window.start - window.before;
					win_end = window.start + window.duration + window.after;
					if (!cluster_nw_beacon_overlaps_parent(parent, search_start,
									       win_start,
									       win_end)) {
						dect_phy_mac_mem_free(parent);
						beacon_data.nw_window = window;
						*start_out = window.start +
							     NRF_MODEM_DECT_LBT_PERIOD_MIN;
						return 0;
					}
					(void)dect_phy_mac_radio_cancel(beacon_data.nw_reservation);
					beacon_data.nw_reservation = 0;
					window.start += step;
				}
				window.start = search_start - NRF_MODEM_DECT_LBT_PERIOD_MIN;
			}
			dect_phy_mac_mem_free(parent);
		}
	}
#endif
	ret = dect_phy_mac_radio_reserve_next(&window, window.start + period,
					      DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
					      &beacon_data.nw_reservation);
	if (ret) {
		dect_mac_warn("No free radio time for the Network Beacon on channel %u: %d",
			      beacon_data.nw_channel, ret);
		return ret;
	}
	beacon_data.nw_window = window;
	*start_out = window.start + NRF_MODEM_DECT_LBT_PERIOD_MIN;
	return 0;
}

/* Schedules the Network Beacon, and then once in every Network Beacon period. TS 103 636-4
 * V2.2.1, Annex A.2.1: an FT shall support the transmission of both beacons. Without a fixed
 * channel (nw_channel is 0), the first Network Beacon goes in the frame before the first
 * Cluster Beacon. On a fixed channel, with an LBT before each, it goes in the first free frame
 * after the first Cluster Beacon. A failure leaves the cluster running without a Network Beacon.
 */
static int cluster_nw_beacon_start(struct dect_phy_mac_beacon_start_params *params,
				   uint64_t beacon_frame_time, uint16_t nw_channel)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	int period_code = nw_beacon_period_code(cluster_beacon_interval_ms(
		params->beacon_interval_ms));
	uint8_t encoded_pdu[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t *pdu_ptr = encoded_pdu;
	int ret;

	beacon_data.nw_scheduled_slots = 0;
	beacon_data.nw_channel = nw_channel;
	cluster_nw_beacon_reservation_cancel();
	if (period_code < 0) {
		return 0;
	}
	memset(encoded_pdu, 0, sizeof(encoded_pdu));
	ret = cluster_nw_beacon_encode(params, 0, &pdu_ptr, &phy_header);
	if (ret < 0) {
		return ret;
	}
	uint8_t slot_count = ret + 1;

	uint64_t period_ticks = MS_TO_MODEM_TICKS(nw_beacon_periods_ms[period_code]);
	uint64_t fixed_start = 0;

	if (nw_channel) {
		if (slot_count > DECT_RADIO_FRAME_SLOT_COUNT) {
			return -ENOSPC;
		}
		ret = cluster_nw_beacon_reserve(beacon_frame_time, period_ticks, slot_count,
						&fixed_start);
		if (ret) {
			return ret;
		}
	} else if (NW_BEACON_START_SLOT + slot_count + NW_BEACON_GUARD_SLOTS >
		   DECT_RADIO_FRAME_SLOT_COUNT) {
		return -ENOSPC;
	}
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);

	if (!item) {
		cluster_nw_beacon_reservation_cancel();
		return -ENOMEM;
	}
	conf->address_info.network_id = current_settings->common.network_id;
	conf->address_info.transmitter_long_rd_id = current_settings->common.transmitter_id;
	conf->address_info.receiver_long_rd_id = DECT_LONG_RD_ID_BROADCAST;
	conf->cb_op_to_mdm = NULL;
	conf->cb_op_completed = NULL;
	conf->channel = nw_channel ? nw_channel : params->beacon_channel;
	if (nw_channel) {
		/* The transmission starts on a frame boundary, after the LBT of the window. */
		conf->frame_time = fixed_start;
		conf->start_slot = 0;
		conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
		conf->tx.phy_lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	} else {
		conf->frame_time = beacon_frame_time - DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
		conf->start_slot = NW_BEACON_START_SLOT;
		conf->tx.phy_lbt_period = 0;
	}
	conf->interval_mdm_ticks = period_ticks;
	conf->length_slots = slot_count;
	conf->length_subslots = 0;
	item->priority = DECT_PRIORITY1_TX;
	item->sched_config.tx.encoded_payload_pdu_size = pdu_ptr - encoded_pdu;
	item->sched_config.tx.cb_payload_prepare = cluster_nw_beacon_payload_prepare;
	item->sched_config.tx.payload_buffer_capacity = DECT_DATA_MAX_LEN;
	memcpy(item->sched_config.tx.encoded_payload_pdu, encoded_pdu,
	       item->sched_config.tx.encoded_payload_pdu_size);
	item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE1;
	memcpy(&item->sched_config.tx.phy_header.type_1, &phy_header.type_1,
	       sizeof(phy_header.type_1));
	item->phy_op_handle = DECT_PHY_MAC_BEACON_NW_TX_HANDLE;
	cluster_nw_beacon_radio_bind(conf);
	beacon_data.nw_first_tx_time = conf->frame_time + conf->start_slot *
				       DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	beacon_data.nw_scheduled_slots = slot_count;
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		beacon_data.nw_scheduled_slots = 0;
		cluster_nw_beacon_reservation_cancel();
		return -EBUSY;
	}
	dect_mac_print("Scheduled Network Beacon TX: period %u ms, %u slots, channel %u%s",
		       nw_beacon_periods_ms[period_code], slot_count, conf->channel,
		       nw_channel ? " (fixed)" : "");
	return 0;
}

static int cluster_beacon_start(struct dect_phy_mac_beacon_start_params *params,
				bool preserve_children)
{
	if (!params || !dect_phy_mac_cluster_beacon_interval_valid(params->beacon_interval_ms)) {
		return -EINVAL;
	}
	if (beacon_data.running || dect_phy_mac_cluster_beacon_direct_active()) {
		dect_mac_error("(%s): Beacon running or accepted cluster operations still draining",
			   __func__);
		return -EINVAL;
	}
	dect_phy_mac_cluster_beacon_direct_state_reset();
	if (!preserve_children) {
		nw_beacon_active = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON);
	}
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint32_t interval_ms = cluster_beacon_interval_ms(params->beacon_interval_ms);

	dect_phy_mac_cluster_beacon_nonce_age_update(interval_ms);
	cluster_follow_reset();
	uint32_t interval_mdm_ticks = MS_TO_MODEM_TICKS(interval_ms);
	uint8_t encoded_beacon_pdu[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t slot_count = 0;
	uint8_t *pdu_ptr = encoded_beacon_pdu;
	int ret;

	memset(encoded_beacon_pdu, 0, DECT_DATA_MAX_LEN);
	k_spinlock_key_t key = k_spin_lock(&cluster_direct_lock);
	uint8_t saved_sfn = beacon_data.next_sfn;
	uint16_t saved_seq_nbr = beacon_data.tx_seq_nbr;
	uint64_t saved_first = preserve_children ? cluster_paused_first : 0;

	memset(&beacon_data, 0, sizeof(struct dect_phy_mac_cluster_beacon_data));
	if (preserve_children) {
		beacon_data.next_sfn = saved_sfn;
		beacon_data.tx_seq_nbr = saved_seq_nbr;
	}
	k_spin_unlock(&cluster_direct_lock, key);
	if (!preserve_children) {
		dect_phy_mac_ft_assoc_clear_all();
	}

	/* The delayed window is announced to all PTs: the TS 103 636-4 V2.2.1 clause 6.4.3.4
	 * NOTE (informative) fallback to the normal window for PTs without D_Delay capability
	 * could not be met either.
	 */
	beacon_data.ra_dect_delay = dect_phy_mac_cluster_beacon_ra_dect_delay_needed();
	cluster_relay_fill_limit(cluster_beacon_interval_ms(params->beacon_interval_ms));
	cluster_nw_fill_limit(cluster_beacon_interval_ms(params->beacon_interval_ms));

	/* Encode cluster beacon */
	ret = dect_phy_mac_cluster_beacon_encode(params, false, &pdu_ptr, &phy_header);
	if (ret < 0) {
		dect_mac_error("(%s): Failed to encode beacon", __func__);
		return ret;
	}
	slot_count = ret + 1;
	beacon_data.scheduled_slots = slot_count;
	beacon_data.start_params = *params;

	dect_phy_mac_ctrl_lms_rssi_scan_data_init(slot_count);

	/* Schedule beaconing */
	uint64_t time_now = dect_app_modem_time_now();
	uint64_t start_time = 0;

	ret = dect_phy_mac_cluster_beacon_start_time_get(time_now, params->beacon_channel,
						       &start_time);
	if (ret) {
		dect_mac_error("Cannot schedule beacon start time: %d", ret);
		return ret;
	}
	if (preserve_children && saved_first) {
		uint64_t phase = saved_first % interval_mdm_ticks;
		uint64_t current_phase = start_time % interval_mdm_ticks;
		uint64_t shift = phase >= current_phase ? phase - current_phase :
			interval_mdm_ticks - (current_phase - phase);

		if (start_time > UINT64_MAX - shift) {
			return -ERANGE;
		}
		start_time += shift;
	}

	ret = dect_phy_mac_cluster_beacon_radio_plan(&start_time, params->beacon_channel);
	if (ret) {
		return ret;
	}
	/* Schedule Last Minute Scannings (LMS) before beacon TX and
	 * announcing random access resources.
	 * Due to scheduling delays and lack of stopping of a scheduled TX operation in phy api.
	 * LMS is done 2 frames before beacon TX but all slots at that frame are covered where
	 * we are TX/RA.
	 * Note: this is not exactly compliant with the LMS in MAC spec (which requires
	 * the scan to be 1 and/or 0.5 frames before resources being announced or own transmission).
	 */
	struct dect_phy_api_scheduler_list_item_config *rssi_list_item_conf;
	struct dect_phy_api_scheduler_list_item *rssi_list_item =
		dect_phy_api_scheduler_list_item_alloc_rssi_element(&rssi_list_item_conf);

	if (!rssi_list_item) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_tx_element failed: No "
			       "memory to TX a beacon",
			       __func__);
		ret = -ENOMEM;
		goto fail;
	}
	rssi_list_item->phy_op_handle = DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE;

	rssi_list_item_conf->channel = params->beacon_channel;
	rssi_list_item_conf->frame_time =
		start_time - (2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);
	rssi_list_item_conf->start_slot = 0;

	/* Let it run in intervals in a scheduler */
	rssi_list_item_conf->interval_mdm_ticks = interval_mdm_ticks;
	rssi_list_item_conf->rssi.rssi_op_params.start_time = rssi_list_item_conf->frame_time;
	rssi_list_item_conf->rssi.rssi_op_params.handle = rssi_list_item->phy_op_handle;
	rssi_list_item_conf->rssi.rssi_op_params.carrier = rssi_list_item_conf->channel;
	/* Only the symbols of the beacon and of the RA resource are evaluated, so the scan ends
	 * with the later of them. A scan of the whole frame blocks the places of the parent in
	 * that frame, as the modem rejects a RX that overlaps it.
	 */
	rssi_list_item_conf->rssi.rssi_op_params.duration =
		MIN(DECT_RADIO_FRAME_SUBSLOT_COUNT,
		    MAX((uint32_t)slot_count * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT,
			(uint32_t)dect_common_settings_ref_get()->rach.start_subslot +
				(uint32_t)dect_common_settings_ref_get()->rach.length_slots *
					DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT));
	rssi_list_item_conf->rssi.rssi_op_params.reporting_interval =
		NRF_MODEM_DECT_PHY_RSSI_INTERVAL_24_SLOTS;
	dect_phy_mac_cluster_beacon_radio_bind(rssi_list_item_conf);

	/* Add RSSI measurement operation to scheduler list */
	if (!dect_phy_api_scheduler_list_item_add(rssi_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add failed for RSSI "
			   "measurement -- continue",
			(__func__));
		dect_phy_api_scheduler_list_item_dealloc(rssi_list_item);
		if (beacon_data.reservation) {
			ret = -EBUSY;
			goto fail;
		}
	}

	struct dect_phy_api_scheduler_list_item_config *sched_list_item_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item =
		dect_phy_api_scheduler_list_item_alloc_tx_element(&sched_list_item_conf);
	uint64_t beacon_frame_time = start_time;

	if (!sched_list_item) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_tx_element failed: No "
			       "memory to TX a beacon",
			       __func__);
		ret = -ENOMEM;
		goto fail;
	}
	uint16_t encoded_pdu_length = pdu_ptr - encoded_beacon_pdu;

	sched_list_item_conf->address_info.network_id = current_settings->common.network_id;
	sched_list_item_conf->address_info.transmitter_long_rd_id =
		current_settings->common.transmitter_id;
	sched_list_item_conf->address_info.receiver_long_rd_id = DECT_LONG_RD_ID_BROADCAST;

	sched_list_item_conf->cb_op_to_mdm = dect_phy_mac_cluster_beacon_to_mdm_cb;
	sched_list_item_conf->cb_op_completed = dect_phy_mac_cluster_beacon_tx_completed;

	sched_list_item_conf->channel = params->beacon_channel;
	sched_list_item_conf->frame_time = start_time;
	beacon_frame_time = sched_list_item_conf->frame_time;

	sched_list_item_conf->start_slot = 0;

	/* Let it run in intervals in a scheduler */
	sched_list_item_conf->interval_mdm_ticks = interval_mdm_ticks;
	sched_list_item_conf->length_slots = slot_count;
	sched_list_item_conf->length_subslots = 0;

	sched_list_item_conf->tx.phy_lbt_period = 0;

	sched_list_item->priority = DECT_PRIORITY1_TX;

	sched_list_item->sched_config.tx.encoded_payload_pdu_size = encoded_pdu_length;
	sched_list_item->sched_config.tx.cb_payload_prepare = cluster_beacon_payload_prepare;
	sched_list_item->sched_config.tx.payload_buffer_capacity = DECT_DATA_MAX_LEN;
	memcpy(sched_list_item->sched_config.tx.encoded_payload_pdu, encoded_beacon_pdu,
	       sched_list_item->sched_config.tx.encoded_payload_pdu_size);

	memcpy(beacon_data.encoded_cluster_beacon_pdu, encoded_beacon_pdu, encoded_pdu_length);
	beacon_data.encoded_cluster_beacon_pdu_len = encoded_pdu_length;

	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE1;

	memcpy(&sched_list_item->sched_config.tx.phy_header.type_1, &phy_header.type_1,
	       sizeof(phy_header.type_1));

	sched_list_item->phy_op_handle = DECT_PHY_MAC_BEACON_TX_HANDLE;
	dect_phy_mac_cluster_beacon_radio_bind(sched_list_item_conf);

	/* Add beacon tx operation to scheduler list */
	if (!dect_phy_api_scheduler_list_item_add(sched_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add failed\n", (__func__));
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		ret = -EBUSY;
		goto fail;
	}

	/* Schedule RACH RXes. Note: no specific LMS for all of these, ie. not strictly
	 * as mac spec intended. However, LBT shall be used and is used in desh when sending
	 * to random access resource.
	 * One item repeats every RA repetition within the RA validity of each beacon interval.
	 * Rotating handles keep a pending completion from delaying the next occurrence; duration
	 * for each occurrence follows live RACH geometry through cb_rx_duration_get().
	 * The item frame time is the RA frame minus the RX lead-in, and the RX ends at the RA end.
	 */
	uint64_t rach_frame_time =
		beacon_frame_time +
		(DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS) -
		DECT_PHY_MAC_RA_RX_LEAD_IN;
	struct dect_phy_api_scheduler_list_item_config *rach_list_item_conf;
	struct dect_phy_api_scheduler_list_item *rach_list_item =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&rach_list_item_conf);

	if (!rach_list_item) {
		ret = -ENOMEM;
		goto fail;
	}

	rach_list_item_conf->cb_op_completed = NULL;

	rach_list_item_conf->channel = params->beacon_channel;
	rach_list_item_conf->frame_time = rach_frame_time;
	rach_list_item_conf->interval_mdm_ticks = current_settings->rach.repetition *
						  DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	rach_list_item_conf->interval_period_start = rach_frame_time;
	rach_list_item_conf->interval_period_mdm_ticks = interval_mdm_ticks;
	rach_list_item_conf->interval_window_mdm_ticks =
		DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS * cluster_beacon_ra_validity(interval_ms);
	rach_list_item_conf->phy_op_handle_range_used = true;
	rach_list_item_conf->phy_op_handle_range_start = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START;
	rach_list_item_conf->phy_op_handle_range_end = CLUSTER_RA_RX_HANDLE_LAST;
	rach_list_item_conf->cb_rx_duration_get = cluster_beacon_ra_rx_duration_get;

	rach_list_item_conf->start_slot = (current_settings->rach.start_subslot /
					   DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT);
	rach_list_item_conf->length_slots = current_settings->rach.length_slots;
	rach_list_item_conf->length_subslots = 0;

	/* The modem stops a semi-continuous RX after a unicast PDC, so that the response TX and
	 * the RX restart are queued after it without a cancellation. Continuous RX also doesn't
	 * receive header format 000 (HARQ) packets.
	 */
	rach_list_item_conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS;
	rach_list_item_conf->rx.expected_rssi_level = current_settings->rx.expected_rssi_level;
	rach_list_item_conf->duration = 0;
	rach_list_item_conf->rx.network_id = current_settings->common.network_id;

	/* Only receive the ones destinated to this beacon: */
	rach_list_item_conf->rx.filter.is_short_network_id_used = true;
	rach_list_item_conf->rx.filter.short_network_id =
		(uint8_t)(current_settings->common.network_id & 0xFF);
	rach_list_item_conf->rx.filter.receiver_identity = current_settings->common.short_rd_id;

	rach_list_item->priority = DECT_PRIORITY2_RX;
	rach_list_item->phy_op_handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START;
	dect_phy_mac_cluster_beacon_rach_radio_bind(rach_list_item_conf);

	if (!dect_phy_api_scheduler_list_item_add(rach_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add for RACH failed",
			   (__func__));
		ret = -EBUSY;
		dect_phy_api_scheduler_list_item_dealloc(rach_list_item);
		goto fail;
	}

	ret = cluster_nw_beacon_start(params, beacon_frame_time, dect_phy_mac_nwb_channel_get());
	if (ret) {
		dect_mac_error("Network Beacon is not sent: %d", ret);
	}

	key = k_spin_lock(&cluster_direct_lock);
	beacon_data.first_tx_frame_time = beacon_frame_time;
	beacon_data.running = true;
	k_spin_unlock(&cluster_direct_lock, key);
	cluster_migration_start(params->beacon_channel);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_cluster_beacon_sa_allocate_request();
#endif
	/* Retain only a successfully installed FT schedule, independently of stop cleanup. */
	ft_beacon_phase.valid =
		dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_FT;
	if (ft_beacon_phase.valid) {
		ft_beacon_phase.network = current_settings->common.network_id;
		ft_beacon_phase.local = current_settings->common.transmitter_id;
		ft_beacon_phase.channel = params->beacon_channel;
		ft_beacon_phase.interval_ms = interval_ms;
		ft_beacon_phase.start_time = beacon_frame_time;
		ft_beacon_phase.phase = beacon_frame_time % interval_mdm_ticks;
	}

	dect_mac_print("Scheduled beacon TX: "
		   "interval %dms, tx pwr %d dbm, cluster max tx pwr %d dbm, channel %d, "
		   "payload PDU byte count: %d",
		   interval_ms, params->tx_power_dbm, params->cluster_max_tx_power_dbm,
		   params->beacon_channel, encoded_pdu_length);
	dect_mac_print("Beacon timing: first modem start %llu, phase %llu ticks, period %u ticks",
		   beacon_frame_time, beacon_frame_time % interval_mdm_ticks, interval_mdm_ticks);

	return 0;
fail:
	dect_phy_mac_cluster_beacon_scheduler_list_items_remove();
	if (beacon_data.reservation) {
		(void)dect_phy_mac_radio_cancel(beacon_data.reservation);
		beacon_data.reservation = 0;
	}
	return ret;
}

int dect_phy_mac_cluster_beacon_tx_start(struct dect_phy_mac_beacon_start_params *params)
{
	if (cluster_paused) {
		return -EBUSY;
	}
	/* TS 103 636-4 V2.2.1, clause 5.1.2: a Short RD ID found in use by another RD is
	 * replaced before FT mode operation starts.
	 */
	dect_phy_mac_rd_id_short_refresh();
	return cluster_beacon_start(params, false);
}

static void dect_phy_mac_cluster_beacon_scheduler_list_items_remove(void)
{
	beacon_data.nw_scheduled_slots = 0;
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
		DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE);
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
		DECT_PHY_MAC_BEACON_TX_HANDLE);
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
		DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	cluster_nw_beacon_reservation_cancel();
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_range(
		DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START, DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	cluster_sa_rx_reset();
#endif
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static void cluster_sa_announce_cancel(void);
#endif

void dect_phy_mac_cluster_beacon_tx_stop(void)
{
	cluster_paused = false;
	cluster_migration_stop();
	dect_phy_mac_cluster_beacon_direct_stop();
	dect_phy_mac_cluster_beacon_scheduler_list_items_remove();
	if (beacon_data.reservation) {
		(void)dect_phy_mac_radio_cancel(beacon_data.reservation);
		beacon_data.reservation = 0;
	}
	dect_phy_mac_ft_assoc_clear_all();
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	cluster_sa_dl_stop();
	dect_phy_mac_sa_table_release_all();
	cluster_sa_announce_cancel();
#endif
}

int dect_phy_mac_cluster_beacon_pause(struct dect_phy_mac_beacon_start_params *saved_params)
{
	if (!saved_params) {
		return -EINVAL;
	}
	if (cluster_paused || !beacon_data.running) {
		return -EALREADY;
	}
	/* Standalone FT schedules do not bind every accepted scheduler operation. */
	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	    !beacon_data.reservation) {
		return -ENOTSUP;
	}
	cluster_paused_params = beacon_data.start_params;
	cluster_paused_first = beacon_data.first_tx_frame_time;
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	/* Children already follow an announced move, so resume on that channel. */
	if (migration.next_channel && migration.announced) {
		cluster_paused_params.beacon_channel = migration.next_channel;
	}
	k_spin_unlock(&migration_lock, key);
	*saved_params = cluster_paused_params;
	cluster_paused = true;
	cluster_migration_stop();
	dect_phy_mac_cluster_beacon_direct_stop();
	dect_phy_mac_cluster_beacon_scheduler_list_items_remove();
	(void)dect_phy_mac_radio_cancel(beacon_data.reservation);
	beacon_data.reservation = 0;
	return 0;
}

int dect_phy_mac_cluster_beacon_resume(void)
{
	if (!cluster_paused) {
		return -EALREADY;
	}
	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return -ENOTSUP;
	}
	if (dect_phy_mac_cluster_beacon_direct_active()) {
		return -EAGAIN;
	}
	int ret = cluster_beacon_start(&cluster_paused_params, true);

	if (!ret) {
		cluster_paused = false;
	}
	return ret;
}

bool dect_phy_mac_cluster_beacon_is_running(void)
{
	return beacon_data.running;
}

uint16_t dect_phy_mac_cluster_beacon_channel_get(void)
{
	return beacon_data.running ? beacon_data.start_params.beacon_channel : 0;
}

void dect_phy_mac_cluster_beacon_nw_period_set(uint16_t period_ms)
{
	nw_beacon_period_ms = period_ms;
}

bool dect_phy_mac_cluster_beacon_nw_running(void)
{
	return beacon_data.running && beacon_data.nw_scheduled_slots;
}

int dect_phy_mac_cluster_beacon_nw_start(uint16_t channel)
{
	uint64_t now;
	uint64_t earliest;
	uint64_t next;
	uint64_t period;
	int ret;

	k_mutex_lock(&beacon_encode_mutex, K_FOREVER);
	if (cluster_paused) {
		ret = -EBUSY;
		goto exit;
	}
	if (!beacon_data.running) {
		ret = -EINVAL;
		goto exit;
	}
	if (beacon_data.nw_scheduled_slots) {
		ret = -EALREADY;
		goto exit;
	}
	nw_beacon_active = true;
	if (nw_beacon_period_code(cluster_beacon_interval_ms(
		    beacon_data.start_params.beacon_interval_ms)) < 0) {
		nw_beacon_active = false;
		ret = -ENOTSUP;
		goto exit;
	}
	/* The first Network Beacon goes in the frame before a future Cluster Beacon, so that the
	 * Network Beacons keep the phase of the Cluster Beacons.
	 */
	period = MS_TO_MODEM_TICKS(cluster_beacon_interval_ms(
		beacon_data.start_params.beacon_interval_ms));
	now = dect_app_modem_time_now();
	earliest = now + SECONDS_TO_MODEM_TICKS(1) + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	next = MAX(beacon_data.first_tx_frame_time, beacon_data.last_tx_frame_time);
	if (next < earliest) {
		next += DIV_ROUND_UP(earliest - next, period) * period;
	}
	ret = cluster_nw_beacon_start(&beacon_data.start_params, next,
				      channel ? channel : dect_phy_mac_nwb_channel_get());
	if (ret) {
		nw_beacon_active = false;
	}
exit:
	k_mutex_unlock(&beacon_encode_mutex);
	return ret;
}

int dect_phy_mac_cluster_beacon_nw_stop(void)
{
	int ret = 0;

	k_mutex_lock(&beacon_encode_mutex, K_FOREVER);
	if (!beacon_data.running || !beacon_data.nw_scheduled_slots) {
		ret = -EALREADY;
		goto exit;
	}
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
		DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	cluster_nw_beacon_reservation_cancel();
	beacon_data.nw_scheduled_slots = 0;
	nw_beacon_active = false;
exit:
	k_mutex_unlock(&beacon_encode_mutex);
	return ret;
}

static void dect_phy_mac_cluster_beacon_reencode(bool new_round)
{
	uint8_t *pdu_ptr = beacon_data.encoded_cluster_beacon_pdu;
	union nrf_modem_dect_phy_hdr phy_header;

	k_mutex_lock(&beacon_encode_mutex, K_FOREVER);
	if (!beacon_data.running) {
		goto exit;
	}

	if (new_round) {
		beacon_data.next_sfn +=
			cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms) /
			DECT_RADIO_FRAME_DURATION_MS;
	}

	/* Re-encode cluster beacon */
	int ret = dect_phy_mac_cluster_beacon_encode(&beacon_data.start_params, new_round,
						     &pdu_ptr, &phy_header);
	if (ret < 0) {
		dect_mac_error("(%s): Failed to re-encode beacon", __func__);
		goto exit;
	}

	uint16_t encoded_pdu_length = pdu_ptr - beacon_data.encoded_cluster_beacon_pdu;

	beacon_data.encoded_cluster_beacon_pdu_len = encoded_pdu_length;
	dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle(
		DECT_PHY_MAC_BEACON_TX_HANDLE, beacon_data.encoded_cluster_beacon_pdu,
		beacon_data.encoded_cluster_beacon_pdu_len);
exit:
	k_mutex_unlock(&beacon_encode_mutex);
}

void dect_phy_mac_cluster_beacon_update(void)
{
	dect_phy_mac_cluster_beacon_reencode(true);
}

static void dect_phy_mac_cluster_beacon_paging_refresh_worker(struct k_work *work_item)
{
	ARG_UNUSED(work_item);

	/* Drop paging of PTs that were served after the next beacon was encoded, and add
	 * PTs that have new data since then
	 */
	dect_phy_mac_cluster_beacon_reencode(false);
}

void dect_phy_mac_cluster_beacon_paging_refresh(void)
{
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_paging_refresh_work);
}

/* The candidates of a migration survey are narrowed in steps when no candidate is left:
 * 0: all exclusions
 * 1: without the channels next to the clusters and the Network Beacon channel
 * 2: also without the recently left channels
 * 3: only the current channel and the parents
 */
#define CLUSTER_MIGRATION_EXCLUDE_LEVELS 4

static int cluster_migration_excluded_get(uint16_t band, uint16_t channel, int level,
					  const uint16_t *failed, uint16_t *excluded, int max)
{
	uint16_t centres[DECT_PHY_MAC_MAX_NEIGBORS + DECT_PHY_MAC_NWB_CHANNELS_MAX + 1];
	uint16_t nwb_channel = dect_phy_mac_nwb_channel_get();
	int centre_count;
	int count = 0;

	/* Keep away from the parent clusters this RD must still serve. */
	excluded[count++] = channel;
	count += dect_phy_mac_client_parent_channels_get(&excluded[count]);
	if (level == CLUSTER_MIGRATION_EXCLUDE_LEVELS - 1) {
		return count;
	}
	/* The other clusters of the network, and the Network Beacon channel, which carries the
	 * Network Beacons of the other FTs without knowing the random access of this cluster.
	 */
	count += dect_phy_mac_nwb_cluster_channels_get(&excluded[count],
						       DECT_PHY_MAC_NWB_CHANNELS_MAX,
						       k_uptime_get());
	centre_count = count - 1;
	memcpy(centres, &excluded[1], centre_count * sizeof(*centres));
	if (nwb_channel) {
		bool listed = false;

		for (int i = 0; i < count; i++) {
			listed |= excluded[i] == nwb_channel;
		}
		if (!listed) {
			excluded[count++] = nwb_channel;
		}
		centres[centre_count++] = nwb_channel;
	}
	if (level < 2) {
		for (int i = 0; i < CLUSTER_MIGRATION_FAILED_COUNT; i++) {
			if (failed[i]) {
				excluded[count++] = failed[i];
			}
		}
	}
	if (level < 1) {
		count = dect_common_utils_channel_guards_add(band, centres, centre_count, excluded,
							     count, max);
	}
	return count;
}

static int cluster_migration_survey_start(uint16_t channel)
{
	uint16_t excluded[1 + DECT_PHY_MAC_MAX_PARENTS + DECT_PHY_MAC_NWB_CHANNELS_MAX + 1 +
			  CLUSTER_MIGRATION_FAILED_COUNT +
			  4 * (DECT_PHY_MAC_MAX_PARENTS + DECT_PHY_MAC_NWB_CHANNELS_MAX + 1)];
	uint16_t failed[CLUSTER_MIGRATION_FAILED_COUNT];
	uint16_t band = dect_common_settings_ref_get()->common.band_nbr;
	bool has_failed = false;
	int ret = -ENODATA;

	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	memcpy(failed, migration.failed, sizeof(failed));
	k_spin_unlock(&migration_lock, key);
	for (int i = 0; i < CLUSTER_MIGRATION_FAILED_COUNT; i++) {
		has_failed |= failed[i] != 0;
	}

	for (int level = 0; level < CLUSTER_MIGRATION_EXCLUDE_LEVELS && ret == -ENODATA;
	     level++) {
		int count;

		if (level == 2 && has_failed) {
			/* Narrow band: the recently left channels are better than none. */
			key = k_spin_lock(&migration_lock);
			memset(migration.failed, 0, sizeof(migration.failed));
			k_spin_unlock(&migration_lock, key);
		}
		count = cluster_migration_excluded_get(band, channel, level, failed, excluded,
						       ARRAY_SIZE(excluded));
		ret = dect_phy_mac_channel_reselect_start(band, channel, excluded, count);
	}
	return ret;
}

/* Count one busy result of the cluster channel. tx_time is the beacon occurrence that anchors
 * the survey and the move. lms is true for a busy LMS, which also skips that beacon.
 */
static void cluster_migration_busy(uint64_t tx_time, bool lms)
{
	uint64_t period = cluster_migration_period();
	uint64_t switch_tx_time = 0;
	uint16_t channel;
	uint16_t next = 0;
	uint8_t streak;
	uint8_t surveys = 0;
	bool fallback = false;
	bool survey;
	bool decide;
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	if (!migration.running) {
		k_spin_unlock(&migration_lock, key);
		return;
	}
	channel = migration.channel;
	if (migration.next_channel) {
		/* Already moving: only skip busy occurrences until the switch. */
		migration.skipped += lms;
		k_spin_unlock(&migration_lock, key);
		if (lms) {
			cluster_migration_tx_cancel(tx_time);
		}
		return;
	}
	migration.skipped += lms;
	migration.streak_has_lms |= lms;
	if (migration.busy_streak < UINT8_MAX) {
		migration.busy_streak++;
	}
	streak = migration.busy_streak;
	survey = migration.survey_started;
	k_spin_unlock(&migration_lock, key);

	if (!survey) {
		int ret = cluster_migration_survey_start(channel);

		if (!ret) {
			key = k_spin_lock(&migration_lock);
			migration.survey_started = migration.running;
			migration.survey_tx_time = tx_time;
			survey = migration.survey_started;
			k_spin_unlock(&migration_lock, key);
		} else if (ret != -EBUSY) {
			dect_mac_warn("Cannot survey channels for cluster migration: %d", ret);
		}
	}
	if (lms) {
		dect_mac_warn("Cluster beacon skipped: channel %u busy at LMS (%u/%u)", channel,
			      streak, CLUSTER_MIGRATION_BUSY_LIMIT);
	} else {
		dect_mac_warn("Cluster TX hit LBT busy: channel %u (%u/%u)", channel, streak,
			      CLUSTER_MIGRATION_BUSY_LIMIT);
	}

	/* Decide only after the survey has run for the whole busy streak. */
	key = k_spin_lock(&migration_lock);
	decide = survey && streak >= CLUSTER_MIGRATION_BUSY_LIMIT &&
		 tx_time - migration.survey_tx_time >=
			 (CLUSTER_MIGRATION_BUSY_LIMIT - 1) * period;
	k_spin_unlock(&migration_lock, key);
	if (decide) {
		next = dect_phy_mac_channel_reselect_best();
		if (!next) {
			key = k_spin_lock(&migration_lock);
			if (migration.no_usable < UINT8_MAX) {
				migration.no_usable++;
			}
			surveys = migration.no_usable;
			k_spin_unlock(&migration_lock, key);
			if (CLUSTER_MIGRATION_FALLBACK_SURVEYS &&
			    surveys >= CLUSTER_MIGRATION_FALLBACK_SURVEYS) {
				next = dect_phy_mac_channel_reselect_least_busy();
				fallback = next != 0;
			}
		}
		key = k_spin_lock(&migration_lock);
		decide = migration.running;
		if (decide && next) {
			migration.no_usable = 0;
			migration.next_channel = next;
			migration.decision_tx_time = tx_time;
			migration.announced = false;
			switch_tx_time = tx_time + CLUSTER_MIGRATION_ANNOUNCE_PERIODS * period;
			migration.switch_tx_time = switch_tx_time;
		} else {
			next = 0;
		}
		/* Without a usable candidate, start a fresh survey at the next busy result. */
		migration.survey_started = false;
		migration.busy_streak = 0;
		migration.streak_has_lms = false;
		k_spin_unlock(&migration_lock, key);
		dect_phy_mac_channel_stop();
	}
	if (next) {
		dect_mac_print("Cluster moving from channel %u to %u, announced in next beacons%s",
			       channel, next,
			       fallback ? " (least busy, no usable channel)" : "");
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_migration_switch_work,
					    cluster_migration_delay(
						    cluster_migration_window_end(switch_tx_time)));
		dect_phy_mac_cluster_beacon_reencode(false);
	} else if (decide) {
		dect_mac_warn("No usable channel for cluster migration from %u (survey %u)",
			      channel, surveys);
	}
	/* Cancel after the decision: the next occurrence may be prepared right after. */
	if (lms) {
		cluster_migration_tx_cancel(tx_time);
	}
}

/* The channel is free again: reset the busy streak and stop the survey. */
static void cluster_migration_free(void)
{
	k_spinlock_key_t key = k_spin_lock(&migration_lock);
	uint16_t channel = migration.channel;
	uint8_t streak = migration.busy_streak;
	bool survey = migration.survey_started;

	migration.busy_streak = 0;
	migration.no_usable = 0;
	migration.streak_has_lms = false;
	migration.survey_started = false;
	k_spin_unlock(&migration_lock, key);
	if (survey) {
		dect_phy_mac_channel_stop();
	}
	if (streak) {
		dect_mac_print("Cluster channel %u free again after %u busy results", channel,
			       streak);
	}
}

static void cluster_migration_lms_worker(struct k_work *work)
{
	uint64_t tx_time;
	bool busy;

	ARG_UNUSED(work);
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	if (!migration.running || !migration.lms_pending) {
		k_spin_unlock(&migration_lock, key);
		return;
	}
	migration.lms_pending = false;
	tx_time = migration.lms_tx_time;
	busy = migration.lms_busy;
	if (!busy && migration.next_channel) {
		/* Already moving: a free LMS changes nothing. */
		k_spin_unlock(&migration_lock, key);
		return;
	}
	k_spin_unlock(&migration_lock, key);
	if (busy) {
		cluster_migration_busy(tx_time, true);
	} else {
		cluster_migration_free();
	}
}

/* The next beacon occurrence that is far enough ahead to anchor a move, or zero before the first
 * LMS has provided the beacon timing.
 */
static uint64_t cluster_migration_next_tx_time(void)
{
	uint64_t period = cluster_migration_period();
	uint64_t earliest = dect_app_modem_time_now() + CLUSTER_MIGRATION_LBT_ANCHOR_GUARD;
	k_spinlock_key_t key = k_spin_lock(&migration_lock);
	uint64_t base = migration.lms_tx_time;

	k_spin_unlock(&migration_lock, key);
	if (!base) {
		return 0;
	}
	return base >= earliest ? base : base + DIV_ROUND_UP(earliest - base, period) * period;
}

static void cluster_migration_lbt_worker(struct k_work *work)
{
	uint64_t tx_time = cluster_migration_next_tx_time();
	uint8_t count;

	ARG_UNUSED(work);
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	count = migration.running ? migration.lbt_busy_pending : 0;
	migration.lbt_busy_pending = 0;
	k_spin_unlock(&migration_lock, key);
	if (!tx_time) {
		return;
	}
	for (uint8_t i = 0; i < MIN(count, CLUSTER_MIGRATION_BUSY_LIMIT); i++) {
		cluster_migration_busy(tx_time, false);
	}
}

/* LBT result of a cluster TX: data, HARQ response, RA response or release to a child. */
static void cluster_migration_tx_lbt_result(uint32_t logical_handle, int status)
{
	bool tx = logical_handle == DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE ||
		  logical_handle == DECT_PHY_MAC_BEACON_TX_DATA_HANDLE ||
		  DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(logical_handle) ||
		  DECT_PHY_MAC_CHILD_RELEASE_HANDLE_IN_RANGE(logical_handle);
	k_spinlock_key_t key;

	if (!tx || (status != NRF_MODEM_DECT_PHY_SUCCESS &&
		    status != NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY)) {
		return;
	}
	key = k_spin_lock(&migration_lock);
	if (!migration.running || migration.next_channel) {
		k_spin_unlock(&migration_lock, key);
		return;
	}
	if (status == NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY) {
		if (migration.lbt_busy_pending < UINT8_MAX) {
			migration.lbt_busy_pending++;
		}
		k_spin_unlock(&migration_lock, key);
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &cluster_migration_lbt_work);
		return;
	}
	/* A TX that passed LBT ends an LBT-only streak; a busy LMS needs a free LMS. */
	if (migration.streak_has_lms || (!migration.busy_streak && !migration.lbt_busy_pending)) {
		k_spin_unlock(&migration_lock, key);
		return;
	}
	migration.lbt_busy_pending = 0;
	k_spin_unlock(&migration_lock, key);
	cluster_migration_free();
}

static void cluster_migration_switch_worker(struct k_work *work)
{
	struct dect_phy_mac_radio_window window;
	uint64_t period = cluster_migration_period();
	uint64_t queued = UINT64_MAX;
	uint64_t nw_queued;
	uint64_t switch_tx_time;
	uint16_t old;
	uint16_t next;
	bool announced;
	int ret;

	ARG_UNUSED(work);
	k_mutex_lock(&beacon_encode_mutex, K_FOREVER);
	k_spinlock_key_t key = k_spin_lock(&migration_lock);

	next = migration.running ? migration.next_channel : 0;
	old = migration.channel;
	switch_tx_time = migration.switch_tx_time;
	announced = migration.announced;
	k_spin_unlock(&migration_lock, key);
	if (!next || !beacon_data.running || !beacon_data.reservation) {
		k_mutex_unlock(&beacon_encode_mutex);
		return;
	}

	/* Operations already in the modem stay on the old channel until they complete. */
	window = beacon_data.reservation_window;
	window.channel = next;
	ret = dect_phy_mac_radio_replan(beacon_data.reservation, &window);
	if (ret) {
		key = k_spin_lock(&migration_lock);
		cluster_migration_failed_push(next);
		migration.next_channel = 0;
		migration.announced = false;
		k_spin_unlock(&migration_lock, key);
		k_mutex_unlock(&beacon_encode_mutex);
		dect_mac_warn("Cannot move cluster from channel %u to %u: %d", old, next, ret);
		dect_phy_mac_cluster_beacon_reencode(false);
		return;
	}
	beacon_data.reservation_window = window;
	(void)dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
		DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE, next, &queued);
	(void)dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range(
		DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START, DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END,
		next, &queued);
	ret = dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
		DECT_PHY_MAC_BEACON_TX_HANDLE, next, &queued);
	if (ret > 0 && queued != UINT64_MAX && queued > switch_tx_time + period) {
		/* With short periods, the next beacon already went to the modem. */
		cluster_migration_tx_cancel(queued - period);
	}

	/* The Network Beacon on the cluster channel follows the cluster to the new channel. */
	if (!beacon_data.nw_channel) {
		(void)dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
			DECT_PHY_MAC_BEACON_NW_TX_HANDLE, next, &nw_queued);
	}

	key = k_spin_lock(&cluster_direct_lock);
	beacon_data.start_params.beacon_channel = next;
	k_spin_unlock(&cluster_direct_lock, key);
	if (ft_beacon_phase.valid && ft_beacon_phase.channel == old) {
		ft_beacon_phase.channel = next;
	}

	key = k_spin_lock(&migration_lock);
	migration.channel = next;
	cluster_migration_failed_push(old);
	migration.switches++;
	migration.unannounced += !announced;
	migration.next_channel = 0;
	migration.announced = false;
	migration.busy_streak = 0;
	k_spin_unlock(&migration_lock, key);
	k_mutex_unlock(&beacon_encode_mutex);

	dect_mac_print("Cluster moved from channel %u to %u (%s)", old, next,
		       announced ? "announced" : "unannounced");
	dect_phy_mac_cluster_beacon_reencode(false);
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* Marks the slots that the subslots [start, end) of the frame take, which may go on to the next
 * frames of the cycle. A slot that is taken already stays taken.
 */
static void cluster_sa_busy_subslots(struct dect_phy_mac_sa_map *map, uint16_t frame,
				     uint16_t start, uint16_t end)
{
	for (uint16_t slot = start / 2; slot < (end + 1) / 2; slot++) {
		uint16_t slot_frame = (frame + slot / DECT_PHY_MAC_SA_FRAME_SLOTS) % map->frames;

		(void)dect_phy_mac_sa_map_reserve(map, slot_frame, 0,
						  slot % DECT_PHY_MAC_SA_FRAME_SLOTS, 1);
	}
}

static uint16_t cluster_sa_lms_subslots_get(void)
{
	const struct dect_phy_settings *settings =
		dect_common_settings_ref_get();
	uint32_t rach_end = settings->rach.start_subslot +
		settings->rach.length_slots *
			DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	uint32_t scan_subslots = MAX(
		(uint32_t)beacon_data.scheduled_slots *
			DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT,
		rach_end);

	return MIN((uint32_t)DECT_RADIO_FRAME_SUBSLOT_COUNT, scan_subslots);
}

/* The frame of the beacon and the random access resource of the cluster, with its response
 * window, in the map of a cycle of the beacon period. The beacon data has the settings of the
 * cluster before it runs.
 */
static int cluster_sa_map_fixed(struct dect_phy_mac_sa_map *map)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint32_t interval_ms = beacon_data.start_params.beacon_interval_ms ?
		beacon_data.start_params.beacon_interval_ms :
		DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS;
	uint16_t resp_offset;
	uint16_t ra_start;
	uint16_t ra_end;
	uint16_t ra_resp_end;
	uint8_t validity;
	int err;

	err = dect_phy_mac_sa_map_init(map, interval_ms / DECT_RADIO_FRAME_DURATION_MS);
	if (err) {
		return err;
	}
	err = dect_phy_mac_sa_map_reserve(map, 0, 0, 0, DECT_PHY_MAC_SA_FRAME_SLOTS);
	if (err) {
		return err;
	}
	validity = cluster_beacon_ra_validity(interval_ms);
	resp_offset = beacon_data.ra_dect_delay ?
		DECT_PHY_MAC_SA_FRAME_SUBSLOTS / 2 :
		DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS;
	ra_start = settings->rach.start_subslot;
	ra_end = ra_start + settings->rach.length_slots * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	ra_resp_end = ra_end + resp_offset + settings->rach.response_window_length + 1;
	for (uint16_t n = 0; n < validity; n += MAX(settings->rach.repetition, 1)) {
		uint16_t frame = DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN + n;

		if (frame >= map->frames) {
			break;
		}
		cluster_sa_busy_subslots(map, frame, ra_start, ra_resp_end);
	}
	/* LMS starts two frames before the beacon; guard the preceding slot. */
	if (map->frames > 3) {
		cluster_sa_busy_subslots(map, map->frames - 2, 0,
					 cluster_sa_lms_subslots_get());
		(void)dect_phy_mac_sa_map_reserve(map, map->frames - 3, 0,
						  DECT_PHY_MAC_SA_FRAME_SLOTS - 1, 1);
	}

	return 0;
}

/* A Network Beacon on a fixed channel has its own reservation, and a place does not take its
 * slots. The Network Beacon period is a multiple of the cycle, so its slots are taken in every
 * cycle.
 */
static void cluster_sa_map_busy_nw_beacon(struct dect_phy_mac_sa_map *map, uint64_t beacon_time)
{
	const struct dect_phy_mac_radio_window *nw = &beacon_data.nw_window;
	const uint64_t cycle = (uint64_t)map->frames * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t guard = MAX(cluster_radio_margin(),
				   DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);

	if (!beacon_data.nw_reservation || !nw->period || nw->start < nw->before + guard) {
		return;
	}

	/* Guard on each side covers the modem transition margin charged by
	 * dect_radio_resource_ctrl for SA operations against this foreign reservation.
	 */
	uint64_t start = nw->start - nw->before - guard;
	uint64_t length = nw->duration + nw->before + nw->after + 2 * guard;
	uint64_t offset = (start + cycle - beacon_time % cycle) % cycle;

	cluster_sa_busy_subslots(map, 0, offset / DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS,
				 DIV_ROUND_UP(offset + length,
					      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS));
}

/* The PT of a relay receives the beacon of its parent in the tracking window, in which the radio
 * is not for the places of the own PTs, while the places reach any frame of the cycle.
 */
static void cluster_sa_map_busy_tracking(struct dect_phy_mac_sa_map *map, uint64_t beacon_time)
{
	struct dect_phy_mac_radio_window window;
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t guard = MAX(cluster_radio_margin(),
				   DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);

	if (!dect_phy_mac_nbr_bg_scan_tracking_window_get(&window) || !window.period ||
	    window.period != map->frames * frame || window.start < window.before + guard) {
		return;
	}

	/* Guard on each side covers the modem transition margin charged by
	 * dect_radio_resource_ctrl for SA operations against the parent tracking reservation.
	 */
	uint64_t start = window.start - window.before - guard;
	uint64_t length = window.duration + window.before + window.after + 2 * guard;
	uint64_t offset = (start + window.period - beacon_time % window.period) % window.period;
	uint16_t first = offset / DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint16_t last = DIV_ROUND_UP(offset + length, DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);

	cluster_sa_busy_subslots(map, 0, first, last);
}

/* Builds the map of the cycle of the cluster beacon with the time that the FT keeps for its own
 * work: the frame of the beacon and the random access resource with its response window.
 * The random access resource is in the frames from the SFN of the Random Access Resource IE,
 * every 'repetition' frames while the validity lasts, and the response window of a request in its
 * last slot goes on after it (ETSI TS 103 636-4 V2.2.1, clause 6.4.3.4).
 * Frames are counted from the frame of the beacon, as the SFN of the Random Access Resource IE.
 * A relay has the places of its parents in the map too, as taken (ETSI TS 103 636-4 V2.2.1 does
 * not define this, it is the behaviour of the sample).
 */
static int cluster_sa_map_build(struct dect_phy_mac_sa_map *map)
{
	int err;

	if (!beacon_data.running) {
		return -EAGAIN;
	}
	if (!(dect_common_settings_mac_device_type_get() & DECT_PHY_MAC_DEVICE_TYPE_FT)) {
		return -ENOTSUP;
	}
	err = cluster_sa_map_fixed(map);
	if (err) {
		return err;
	}
	/* A relay is a PT of its parent too, and the places that the parent gave it are not for
	 * its own PTs.
	 */
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		err = dect_phy_mac_client_sa_map_busy_parents(map, beacon_data.last_tx_frame_time);
		if (err) {
			return err;
		}
		cluster_sa_map_busy_tracking(map, beacon_data.last_tx_frame_time);
	}
	cluster_sa_map_busy_nw_beacon(map, beacon_data.last_tx_frame_time);

	return 0;
}

/* The number of slots in which the own cluster, with the beacon at beacon_time, meets the places
 * that the parents of a relay gave it: the beacon frame and the random access frames with a slot
 * of margin. The PT of the relay receives and sends in those places and the radio does only one
 * thing at a time, so a place that meets the own cluster is lost. A cluster that is not a relay
 * has no such places.
 */
static uint32_t cluster_fixed_parent_overlap(uint64_t beacon_time)
{
	const uint32_t mask = BIT_MASK(DECT_PHY_MAC_SA_FRAME_SLOTS);
	struct dect_phy_mac_sa_map *fixed;
	struct dect_phy_mac_sa_map *parent;
	uint32_t overlap = 0;

	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return 0;
	}
	/* The maps are large, so they are in the MAC heap only while they are needed */
	fixed = dect_phy_mac_mem_alloc(2 * sizeof(*fixed));
	if (!fixed) {
		return 0;
	}
	parent = fixed + 1;
	if (cluster_sa_map_fixed(fixed) ||
	    dect_phy_mac_sa_map_init(parent, fixed->frames) ||
	    dect_phy_mac_client_sa_map_busy_parents(parent, beacon_time)) {
		goto out;
	}
	for (uint16_t f = 0; f < fixed->frames; f++) {
		uint32_t own = fixed->busy[f];
		uint32_t prev = fixed->busy[(f + fixed->frames - 1) % fixed->frames];
		uint32_t next = fixed->busy[(f + 1) % fixed->frames];
		uint32_t padded = (own | (own << 1) | (own >> 1) |
				   ((prev >> (DECT_PHY_MAC_SA_FRAME_SLOTS - 1)) & 1U) |
				   ((next & 1U) << (DECT_PHY_MAC_SA_FRAME_SLOTS - 1))) & mask;

		overlap += __builtin_popcount(padded & parent->busy[f]);
	}
out:
	dect_phy_mac_mem_free(fixed);

	return overlap;
}

/* A scheduled access window is the uplink part of a place of a PT of the table, in which the PT
 * sends its request. The FT receives in it like in the RA resource, so that the HARQ exchange and
 * the identification of the PT serve it as they are. The response of the FT is sent in the
 * downlink part of the place, which has no RX item, so the RX items of the frames next to each
 * other do not meet and the restart of the RX is not needed. The occurrences are in the frames
 * of the cycle up to the validity of the RA resource, which is the time that the reservation of
 * the cluster covers (frames are counted from the beacon frame).
 */
struct cluster_sa_rx_window {
	uint16_t first_frame;
	uint16_t period_frames;
	uint8_t start_slot;
	uint8_t end_slot;
};

static struct {
	struct k_spinlock lock;
	uint8_t count;
	struct cluster_sa_rx_window window[CLUSTER_SA_RX_MAX];
} cluster_sa_rx;

/* Index of the frame that starts at frame_start in the cycle, counted from the beacon frame */
static uint16_t cluster_frame_index_get(uint64_t frame_start)
{
	uint32_t cycle = cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms) /
			 DECT_RADIO_FRAME_DURATION_MS;
	int64_t diff = (int64_t)(frame_start - beacon_data.last_tx_frame_time);
	int64_t half = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS / 2;
	int64_t frames = diff >= 0 ?
		(diff + half) / DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS :
		-((-diff + half) / DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);

	return (uint16_t)(((frames % (int64_t)cycle) + cycle) % cycle);
}

/* The scheduled access window of the frame that starts at frame_start, in subslots of the frame.
 * Returns false when no scheduled access window is in the frame. Callable in the modem callback.
 */
static bool cluster_sa_window_get(uint64_t frame_start, const struct cluster_window_pick *pick,
				  uint16_t *start_subslot, uint16_t *end_subslot)
{
	uint32_t interval_ms = cluster_beacon_interval_ms(
		beacon_data.start_params.beacon_interval_ms);
	uint16_t index;
	uint16_t last_frame;
	bool found = false;
	bool best_started = false;
	k_spinlock_key_t key;

	if (!beacon_data.running || !cluster_sa_rx.count || !frame_start) {
		return false;
	}
	index = cluster_frame_index_get(frame_start);
	last_frame = cluster_sa_last_frame(interval_ms);
	key = k_spin_lock(&cluster_sa_rx.lock);
	for (uint8_t i = 0; i < cluster_sa_rx.count; i++) {
		const struct cluster_sa_rx_window *window = &cluster_sa_rx.window[i];

		if (index < window->first_frame || index > last_frame ||
		    (index - window->first_frame) % window->period_frames != 0) {
			continue;
		}
		if (pick && pick->index >= 0 && pick->index != i) {
			continue;
		}
		uint16_t start = window->start_slot * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
		uint64_t start_time = frame_start + (uint64_t)start *
				      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
		bool started = pick && pick->at && pick->at >= start_time;
		bool better;

		if (!found) {
			better = true;
		} else if (!pick || !pick->at) {
			better = false;
		} else if (best_started) {
			/* The last window that has started */
			better = started && start > *start_subslot;
		} else {
			/* No window has started: the first to start */
			better = started || start < *start_subslot;
		}
		if (better) {
			*start_subslot = start;
			*end_subslot = window->end_slot * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
			best_started = started;
			found = true;
		}
	}
	k_spin_unlock(&cluster_sa_rx.lock, key);

	return found;
}

static int64_t cluster_floor_div(int64_t value, int64_t divisor)
{
	int64_t quotient = value / divisor;

	return (value % divisor && value < 0) ? quotient - 1 : quotient;
}

/* Whether the own cluster uses the slot of the cycle, counted from the slot 0 of the frame of the
 * beacon: the frame of the beacon, the random access resource with its response window (the
 * same slots as in cluster_sa_map_build()) while it is valid, and the places of the own PTs up to
 * the last frame of the places.
 */
static bool cluster_sa_slot_busy(uint32_t slot_in_cycle, uint32_t cycle_slots, uint8_t validity,
				 uint16_t last_frame)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint32_t frame = slot_in_cycle / DECT_PHY_MAC_SA_FRAME_SLOTS;
	uint32_t slot = slot_in_cycle % DECT_PHY_MAC_SA_FRAME_SLOTS;
	uint32_t cycle_frames = cycle_slots / DECT_PHY_MAC_SA_FRAME_SLOTS;
	uint16_t resp_offset = beacon_data.ra_dect_delay ?
		DECT_PHY_MAC_SA_FRAME_SUBSLOTS / 2 :
		DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS;
	uint16_t ra_start = settings->rach.start_subslot;
	uint16_t ra_end = ra_start + settings->rach.length_slots *
				     DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	uint16_t ra_resp_end = ra_end + resp_offset + settings->rach.response_window_length + 1;
	uint32_t ra_first = ra_start / 2;
	uint32_t ra_length = (ra_resp_end + 1) / 2 - ra_first;
	uint32_t lms_slots =
		DIV_ROUND_UP(cluster_sa_lms_subslots_get(),
			     DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT);

	if (frame == 0) {
		return true;
	}
	if (cycle_frames > 3 && frame == cycle_frames - 3 &&
	    slot == DECT_PHY_MAC_SA_FRAME_SLOTS - 1) {
		return true;
	}
	if (cycle_frames > 2 && frame == cycle_frames - 2 && slot < lms_slots) {
		return true;
	}
	for (uint16_t n = 0; n < validity; n += MAX(settings->rach.repetition, 1)) {
		uint32_t begin = (DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN + n) *
				 DECT_PHY_MAC_SA_FRAME_SLOTS + ra_first;

		if ((slot_in_cycle + cycle_slots - begin % cycle_slots) % cycle_slots < ra_length) {
			return true;
		}
	}
	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);

		if (!entry) {
			break;
		}
		for (uint8_t p = 0; entry->allocated && p < entry->place_count; p++) {
			const struct dect_phy_mac_sa_place *place = &entry->places[p];
			uint8_t first_slot = MIN(place->alloc.ul_start_slot,
						 place->alloc.dl_start_slot);
			uint8_t end_slot = MAX(place->alloc.ul_start_slot +
					       place->service.ul_slots,
					       place->alloc.dl_start_slot +
					       place->service.dl_slots);

			if (frame >= place->alloc.first_frame && frame <= last_frame &&
			    (frame - place->alloc.first_frame) %
				    place->service.period_frames == 0 &&
			    slot >= first_slot && slot < end_slot) {
				return true;
			}
		}
	}

	return false;
}

bool dect_phy_mac_cluster_beacon_sa_time_clear(uint64_t start, uint64_t end)
{
	uint32_t interval_ms = cluster_beacon_interval_ms(
		beacon_data.start_params.beacon_interval_ms);
	uint32_t cycle_slots = interval_ms / DECT_RADIO_FRAME_DURATION_MS *
			       DECT_PHY_MAC_SA_FRAME_SLOTS;
	uint64_t beacon = beacon_data.last_tx_frame_time;
	int64_t slot_ticks = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint8_t validity = cluster_beacon_ra_validity(interval_ms);
	uint16_t last_frame = cluster_sa_last_frame(interval_ms);

	if (end <= start) {
		return false;
	}
	if (!beacon_data.running || !beacon || !cycle_slots) {
		/* The cluster has no places of its PTs yet, and its block yields to the window */
		return true;
	}
	/* A slot of margin before and after: the switch between two operations takes less.
	 * A fraction under an eighth of a slot is clock drift of the devices, matching
	 * dect_phy_mac_sa_map_busy_foreign().
	 */
	int64_t first = cluster_floor_div((int64_t)(start - beacon) + slot_ticks / 8,
					  slot_ticks) - 1;
	int64_t last = cluster_floor_div((int64_t)(end - beacon) - slot_ticks / 8 +
					 slot_ticks - 1, slot_ticks) + 1;

	if (last - first > DECT_PHY_MAC_SA_FRAME_SLOTS * 4) {
		return false;
	}
	for (int64_t index = first; index < last; index++) {
		if (cluster_sa_slot_busy((uint32_t)(((index % cycle_slots) + cycle_slots) %
						    cycle_slots), cycle_slots, validity,
					 last_frame)) {
			return false;
		}
	}

	return true;
}

/* The windows of the places of the PTs of the table: the uplink part of each place, where the PT
 * sends its request. The downlink part is left without an RX item, because the response of the FT
 * is sent in it. Places with the same first frame, period and start together.
 */
static uint8_t cluster_sa_rx_windows_build(struct cluster_sa_rx_window *window, uint8_t max)
{
	uint8_t count = 0;

	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);

		if (!entry) {
			break;
		}
		for (uint8_t p = 0; entry->allocated && p < entry->place_count; p++) {
			const struct dect_phy_mac_sa_place *place = &entry->places[p];
			uint8_t start = place->alloc.ul_start_slot;
			uint8_t end = start + place->service.ul_slots;
			uint8_t w;

			if (!place->service.ul_slots) {
				continue;
			}
			for (w = 0; w < count; w++) {
				if (window[w].first_frame == place->alloc.first_frame &&
				    window[w].period_frames == place->service.period_frames &&
				    window[w].start_slot == start) {
					window[w].end_slot = MAX(window[w].end_slot, end);
					break;
				}
			}
			if (w == count && count < max) {
				window[count++] = (struct cluster_sa_rx_window){
					.first_frame = place->alloc.first_frame,
					.period_frames = place->service.period_frames,
					.start_slot = start,
					.end_slot = end,
				};
			}
		}
	}

	return count;
}

/* The RX item of a scheduled access window: the RA RX item with the start and the length of the
 * window, repeating with the period of the window in the frames up to the validity of the RA
 * resource, and again from the first frame in the next cycle.
 */
static int cluster_sa_rx_item_add(uint8_t index, const struct cluster_sa_rx_window *window)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint32_t interval_ms = cluster_beacon_interval_ms(
		beacon_data.start_params.beacon_interval_ms);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t cycle = MS_TO_MODEM_TICKS(interval_ms);
	uint64_t period = window->period_frames * frame;
	uint64_t earliest = dect_app_modem_time_now() + 3 * frame;
	uint16_t last_frame = cluster_sa_last_frame(interval_ms);
	uint64_t first_time;
	uint64_t frame_time;
	uint64_t offset;
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item;

	if (window->first_frame > last_frame || window->end_slot <= window->start_slot ||
	    !beacon_data.last_tx_frame_time) {
		return -EINVAL;
	}
	if (dect_phy_mac_sa_burst_enabled() &&
	    (window->end_slot - window->start_slot) * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT <
		    CLUSTER_SA_RX_START_SUBSLOTS + CLUSTER_SA_RX_END_SUBSLOTS +
			    DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT) {
		/* The window leaves no 1-slot RX in burst mode. Its duration would be zero, and
		 * the scheduler would then keep the static length of the item (one subslot), which
		 * ends in the margin before the downlink TX that follows the window, so that this
		 * TX fails with the start time in the past.
		 */
		return 0;
	}
	/* The first occurrence of the cycle that the beacon time gives, which can be in the past */
	first_time = beacon_data.last_tx_frame_time + window->first_frame * frame -
		     DECT_PHY_MAC_RA_RX_LEAD_IN;
	frame_time = first_time;
	if (frame_time < earliest) {
		frame_time += DIV_ROUND_UP(earliest - frame_time, period) * period;
	}
	offset = (frame_time - first_time) % cycle;
	if (offset > (uint64_t)(last_frame - window->first_frame) * frame) {
		frame_time += cycle - offset;
	}
	item = dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);
	if (!item) {
		return -ENOMEM;
	}
	conf->cb_op_completed = NULL;
	conf->channel = beacon_data.start_params.beacon_channel;
	conf->frame_time = frame_time;
	conf->interval_mdm_ticks = period;
	conf->interval_period_start = first_time;
	conf->interval_period_mdm_ticks = cycle;
	conf->interval_window_mdm_ticks = (last_frame - window->first_frame) * frame;
	conf->phy_op_handle_range_used = true;
	conf->phy_op_handle_range_start = CLUSTER_SA_RX_HANDLE_START +
					  index * CLUSTER_SA_RX_HANDLES;
	conf->phy_op_handle_range_end = conf->phy_op_handle_range_start +
					CLUSTER_SA_RX_HANDLES - 1;
	conf->cb_rx_duration_get = cluster_beacon_ra_rx_duration_get;
	conf->start_slot = window->start_slot;
	conf->length_slots = window->end_slot - window->start_slot;
	conf->length_subslots = 0;
	if (dect_phy_mac_sa_burst_enabled()) {
		conf->subslot_used = true;
		conf->start_subslot = window->start_slot * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT +
				      CLUSTER_SA_RX_START_SUBSLOTS;
		conf->length_subslots = (window->end_slot - window->start_slot) *
					DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT -
					CLUSTER_SA_RX_START_SUBSLOTS;
	}
	/* The PDUs of the burst of a PT follow each other with a short gap, without HARQ, and a
	 * continuous RX receives them all (it does not receive the PDUs with HARQ).
	 */
	conf->rx.mode = dect_phy_mac_sa_burst_enabled() ?
		NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS : NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS;
	conf->rx.expected_rssi_level = settings->rx.expected_rssi_level;
	conf->duration = 0;
	conf->rx.network_id = settings->common.network_id;
	conf->rx.filter.is_short_network_id_used = true;
	conf->rx.filter.short_network_id = (uint8_t)(settings->common.network_id & 0xFF);
	conf->rx.filter.receiver_identity = settings->common.short_rd_id;
	item->priority = DECT_PRIORITY2_RX;
	item->phy_op_handle = conf->phy_op_handle_range_start;
	dect_phy_mac_cluster_beacon_rach_radio_bind(conf);
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -EBUSY;
	}

	return 0;
}

/* Forgets the windows, when the RX items were removed with the schedule of the cluster */
static void cluster_sa_rx_reset(void)
{
	k_spinlock_key_t key = k_spin_lock(&cluster_sa_rx.lock);

	cluster_sa_rx.count = 0;
	k_spin_unlock(&cluster_sa_rx.lock, key);
}

/* Makes the RX items of the scheduled access windows follow the places of the table. Items stay
 * as they are when the windows are the same. Runs in the work queue, ahead of the announcement of
 * the places.
 */
static void cluster_sa_rx_rebuild(void)
{
	struct cluster_sa_rx_window window[CLUSTER_SA_RX_MAX];
	uint8_t count;
	k_spinlock_key_t key;
	bool same;

	if (!beacon_data.running) {
		return;
	}
	cluster_sa_dl_start();
	count = cluster_sa_rx_windows_build(window, ARRAY_SIZE(window));
	same = count == cluster_sa_rx.count &&
	       memcmp(window, cluster_sa_rx.window, count * sizeof(window[0])) == 0;
	if (same) {
		return;
	}
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_range(
		CLUSTER_SA_RX_HANDLE_START, DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE - 1);
	key = k_spin_lock(&cluster_sa_rx.lock);
	cluster_sa_rx.count = count;
	memcpy(cluster_sa_rx.window, window, count * sizeof(window[0]));
	k_spin_unlock(&cluster_sa_rx.lock, key);
	for (uint8_t i = 0; i < count; i++) {
		int err = cluster_sa_rx_item_add(i, &window[i]);

		if (err) {
			dect_mac_warn("Scheduled access RX window %u not scheduled: %d", i, err);
		}
	}
	dect_mac_print("Scheduled access RX: %u windows", count);
}

/* The Resource Allocation IE of the place of the PT. The first place replaces the allocation
 * that the PT has and the next ones are additional (clause 5.11.2, Add 0 and 1), so the IEs of a
 * PT can be sent again at any time. The unicast IE is addressed by the header, so no Short RD ID.
 * The SFN counts from the frame of the beacon.
 */
static void cluster_sa_ie_build(const struct dect_phy_mac_sa_entry *entry, uint8_t index,
				dect_phy_mac_resource_alloc_ie_t *ie)
{
	const struct dect_phy_mac_sa_place *place = &entry->places[index];

	dect_phy_mac_sa_ie_build(&place->service, &place->alloc,
				 (uint8_t)place->alloc.first_frame, false, 0, ie);
	ie->add = index > 0;
}

/* Tells the associated PTs the places that they have now, when they are not the ones that they
 * were told: Resource Allocation IEs (clause 5.11.2, one for each place) go to the PT in its next
 * TX occasions, and the PT is paged for them. A PT that is not associated yet gets its places in
 * the association response, or in the first IEs of it and the rest from here.
 * The new IEs are sent as soon as the places change. The PT is not asked to confirm them first,
 * so a PT that has not received them yet can still use the old places for a short time.
 */
static void cluster_sa_announce_changes(void)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();

	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *found = dect_phy_mac_sa_table_at(i);
		struct dect_phy_mac_sa_entry entry;
		int err = 0;
		uint8_t sent;

		if (!found) {
			break;
		}
		entry = *found;
		if (dect_phy_mac_ft_assoc_sa_announce_retry_take(entry.long_rd_id)) {
			dect_phy_mac_sa_table_announced_clear(entry.long_rd_id);
			entry.announced = false;
		}
		if (!dect_phy_mac_sa_entry_announce_needed(&entry)) {
			continue;
		}
		for (sent = 0; sent < entry.place_count && !err; sent++) {
			dect_phy_mac_resource_alloc_ie_t ie;

			cluster_sa_ie_build(&entry, sent, &ie);
			err = dect_phy_mac_ft_assoc_tx_resource_alloc_add(entry.long_rd_id, &ie,
									  settings->tx.mcs,
									  settings->tx.power_dbm);
		}
		if (err == -ENOENT || err == -ESHUTDOWN) {
			/* Not associated: the association response tells the places */
			continue;
		}
		if (err) {
			dect_mac_warn("Scheduled access places of the child %u not queued: %d",
				      entry.long_rd_id, err);
			continue;
		}
		dect_phy_mac_sa_table_announced_set(entry.long_rd_id);
		dect_mac_print("Scheduled access places of the child %u queued: %u places, %u "
			       "slots of the cycle", entry.long_rd_id, entry.place_count,
			       dect_phy_mac_sa_entry_cycle_slots(&entry));
	}
}

static void cluster_sa_announce_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	cluster_sa_announce_changes();
}

static K_WORK_DELAYABLE_DEFINE(cluster_sa_announce_work, cluster_sa_announce_work_fn);

static void cluster_sa_announce_cancel(void)
{
	(void)k_work_cancel_delayable(&cluster_sa_announce_work);
}

/* Allocates the places of the PTs of the table that have none, and the share of the automatic
 * PTs. This builds the map of the cycle and searches it, which takes longer than the time that an
 * association response has, so it runs in the work queue ahead of the response, when a PT is set,
 * when the cluster starts and when a PT is released. A PT that does not get a place stays in the
 * random access time.
 * The share is what the places of the PTs that were set and everything else leave: the automatic
 * PTs get equal parts of it, so the first PT gets all of it and the next ones less. The share is
 * the one with the most slots in a cycle, which does not depend on the number of PTs, so that it
 * does not move when a PT comes or goes.
 */
void dect_phy_mac_cluster_beacon_sa_allocate(void)
{
	struct dect_phy_mac_sa_share share;
	struct dect_phy_mac_sa_map *map;
	int changed;
	int err;

	if (!dect_phy_mac_sa_profile_allowed()) {
		return;
	}
	/* The map is large, so it is in the MAC heap only while it is needed */
	map = dect_phy_mac_mem_alloc(sizeof(*map));
	if (!map) {
		dect_mac_warn("No scheduled access places: out of memory");
		return;
	}
	err = cluster_sa_map_build(map);
	if (err) {
		dect_phy_mac_mem_free(map);
		/* No cluster yet: the places are allocated when the cluster starts */
		return;
	}
	/* A PT that can operate also in the FT mode is a relay, and gets a part of the share
	 * only, from the start, so that the places do not change when its cluster starts
	 */
	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);

		if (!entry) {
			break;
		}
		if (dect_phy_mac_ft_assoc_pt_is_associated(entry->long_rd_id)) {
			(void)dect_phy_mac_sa_table_relay_set(
				entry->long_rd_id,
				dect_phy_mac_ft_assoc_peer_relay_capable(entry->long_rd_id));
		}
	}
	(void)dect_phy_mac_sa_table_reserve_allocated(map, 0);
	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);
		struct dect_phy_mac_sa_alloc alloc;
		uint32_t long_rd_id;

		if (!entry) {
			break;
		}
		if (entry->allocated || entry->automatic) {
			continue;
		}
		long_rd_id = entry->long_rd_id;
		err = dect_phy_mac_sa_table_allocate(map, long_rd_id, &alloc);
		if (err) {
			dect_mac_warn("No scheduled access place for the PT %u: %d", long_rd_id,
				      err);
			continue;
		}
		dect_mac_print("Scheduled access place for the PT %u: first in frame %u at slots "
			       "%u and %u", long_rd_id, alloc.first_frame, alloc.ul_start_slot,
			       alloc.dl_start_slot);
	}
	err = dect_phy_mac_sa_share_find(map, &share);
	dect_phy_mac_mem_free(map);
	if (err) {
		dect_phy_mac_sa_share_set(NULL);
		dect_mac_warn("No scheduled access share: %d", err);
	} else {
		dect_phy_mac_sa_share_set(&share);
	}
	{
		struct dect_phy_mac_sa_cap cap = {0};
		uint32_t cfg_ms = beacon_data.start_params.beacon_interval_ms;
		uint16_t cycle_frames =
			cluster_beacon_interval_ms(cfg_ms) / DECT_RADIO_FRAME_DURATION_MS;

		dect_phy_mac_client_sa_parent_cap_get(cycle_frames, &cap);
		dect_phy_mac_sa_cap_set(&cap);
	}
	changed = dect_phy_mac_sa_table_share_apply();
	if (!err && changed) {
		dect_mac_print("Scheduled access share: %u patterns, places of %d PTs changed",
			       share.count, changed);
	}
	/* The FT receives in the windows before the PTs are told to send in them */
	cluster_sa_rx_rebuild();
	cluster_sa_announce_changes();
}

static void cluster_sa_allocate_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);
	dect_phy_mac_cluster_beacon_sa_allocate();
}

static K_WORK_DEFINE(cluster_sa_allocate_work, cluster_sa_allocate_work_fn);

void dect_phy_mac_cluster_beacon_sa_allocate_request(void)
{
	(void)k_work_submit_to_queue(&dect_phy_ctrl_work_q, &cluster_sa_allocate_work);
}

/* The Resource Allocation IEs that the association response carries, at most. The response has
 * to fit its window (at most 6 subslots on a relay in the throughput profile), so any additional
 * places go to the PT after association in unicast Resource Allocation IEs.
 */
#define CLUSTER_SA_ASSOC_RESP_IES_MAX 4
/* Time after the association response for the PT to be in the table of the children */
#define CLUSTER_SA_ANNOUNCE_DELAY_MS 300

void dect_phy_mac_cluster_beacon_sa_announce_request(void)
{
	(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_sa_announce_work,
					  K_MSEC(CLUSTER_SA_ANNOUNCE_DELAY_MS));
}

/* Appends the Resource Allocation IEs of the scheduled access PT to the association response. This
 * runs in the modem callback with a deadline, so it only reads the places that were allocated
 * ahead, and for a PT that is not in the table it takes its part of the share that was found
 * ahead, without the map. A PT that has no place gets nothing and stays in the random access
 * time.
 */
static void cluster_sa_sdu_append(sys_dlist_t *sdu_list, uint32_t long_rd_id, bool relay,
				  bool mode_update)
{
	const struct dect_phy_mac_sa_entry *found = dect_phy_mac_sa_table_get(long_rd_id);
	struct dect_phy_mac_sa_entry entry;
	uint8_t count;

	if (!found) {
		/* A PT that is not in the table gets a part of the share of the automatic PTs.
		 * The places of the other PTs change with it, and are searched ahead again in the
		 * work queue.
		 */
		if (dect_phy_mac_sa_table_enrol(long_rd_id)) {
			return;
		}
		/* A relay gets its part of the share from the start */
		(void)dect_phy_mac_sa_table_relay_set(long_rd_id, relay);
		(void)dect_phy_mac_sa_table_share_apply();
		dect_phy_mac_cluster_beacon_sa_allocate_request();
		found = dect_phy_mac_sa_table_get(long_rd_id);
		if (!found) {
			return;
		}
	}
	entry = *found;
	if (!entry.allocated) {
		return;
	}
	/* On an operating-mode update, if the PT already holds its full unchanged allocation
	 * (which may exceed CLUSTER_SA_ASSOC_RESP_IES_MAX), omit Resource Allocation IEs so a
	 * truncated add = 0 list does not wipe places above 4 right before a relay plans its
	 * cluster phase (TS 103 636-4 V2.2.1, clause 6.4.2.5: Resource Allocation IE is optional).
	 */
	if (mode_update && entry.relay == relay && !dect_phy_mac_sa_entry_announce_needed(&entry)) {
		return;
	}
	count = MIN(entry.place_count, CLUSTER_SA_ASSOC_RESP_IES_MAX);
	for (uint8_t i = 0; i < count; i++) {
		dect_phy_mac_resource_alloc_ie_t ie;
		dect_phy_mac_sdu_t *sdu;

		cluster_sa_ie_build(&entry, i, &ie);
		sdu = dect_phy_mac_pdu_resource_alloc_sdu_alloc(&ie);
		if (!sdu) {
			dect_mac_warn("No scheduled access for the child %u: IE not built",
				      long_rd_id);
			return;
		}
		sys_dlist_append(sdu_list, &sdu->dnode);
	}
	if (count < entry.place_count) {
		/* The response carried only the first count places (with add = 0 on the first,
		 * clearing any prior places on a mode update or re-association), so mark the full
		 * set unannounced so cluster_sa_announce_work delivers all places.
		 */
		dect_phy_mac_sa_table_announced_clear(long_rd_id);
		(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_sa_announce_work,
						  K_MSEC(CLUSTER_SA_ANNOUNCE_DELAY_MS));
	} else {
		dect_phy_mac_sa_table_announced_set(long_rd_id);
	}
	dect_mac_print("Scheduled access for the child %u: %u places, %u slots of the cycle%s",
		       long_rd_id, entry.place_count, dect_phy_mac_sa_entry_cycle_slots(&entry),
		       count < entry.place_count ? ", the rest follows" : "");
}

#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS */

static int dect_phy_mac_cluster_beacon_association_resp_pdu_encode(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_req_t *association_req, uint32_t peer_long_rd_id,
	uint8_t **target_ptr /* In/Out */, union nrf_modem_dect_phy_hdr *out_phy_header,
	bool accepted, uint8_t peer_max_mcs, uint8_t reject_cause, uint8_t harq_tx, uint8_t harq_rx,
	bool peer_relay)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	/* TS 103 636-4 V2.2.1, clause 6.4.3.5: respect the receiver's PHY capability. */
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 1, /* calculated later based on needs */
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = MIN(rcv_params->rx_mcs, peer_max_mcs),
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_link_tx_power_get(
				common_header->transmitter_id,
				beacon_data.start_params.cluster_max_tx_power_dbm)),
		.receiver_identity_hi =
			(uint8_t)(rcv_params->last_received_pcc_transmitter_short_rd_id >> 8),
		.receiver_identity_lo =
			(uint8_t)(rcv_params->last_received_pcc_transmitter_short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	dect_phy_mac_type_header_t type_header_resp = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
	};
	dect_phy_mac_common_header_t common_header_resp = {
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
		.reset = association_req->setup_cause !=
			DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
		/* TS 103 636-4 V2.2.1, clause 6.3.3.3: the FT counts its own sequence numbers
		 * across all of its PDUs, instead of copying the number of the request.
		 */
		.seq_nbr = beacon_data.tx_seq_nbr++,
		.nw_id = current_settings->common.network_id,
		.transmitter_id = current_settings->common.transmitter_id,
		.receiver_id = common_header->transmitter_id,
	};
	uint8_t *pdu_ptr = *target_ptr;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header_resp, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header_resp, pdu_ptr);

	sys_dlist_t sdu_list;
	dect_phy_mac_sdu_t *data_sdu_list_item = dect_phy_mac_sdu_alloc(0);

	if (data_sdu_list_item == NULL) {
		return -ENOMEM;
	}
	bool modified = accepted &&
		(harq_tx > 1 || harq_rx > 1 ||
		 harq_tx != MAX(1, association_req->harq_rx_process_count) ||
		 harq_rx != MAX(1, association_req->harq_tx_process_count));
	uint16_t payload_data_len = DECT_PHY_MAC_ASSOCIATION_RESP_MIN_LEN + !accepted +
				    2 * modified;
	dect_phy_mac_mux_header_t mux_header1 = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ASSOCIATION_RESP,
		.payload_length = payload_data_len,
	};

	dect_phy_mac_association_resp_t association_resp = {
		.ack_bit = accepted,
		.group_bit = 0,
		.harq_conf_bit = modified,
		.harq_tx_process_count = harq_tx,
		.harq_rx_process_count = harq_rx,
		.max_harq_tx_retransmission_delay =
			association_req->max_harq_rx_retransmission_delay,
		.max_harq_rx_retransmission_delay =
			association_req->max_harq_tx_retransmission_delay,
		.flow_count = accepted ? 7 : 0, /* 0b111: all requested flows accepted */
		.reject_cause = reject_cause,
	};

	data_sdu_list_item->mux_header = mux_header1;
	data_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP;
	data_sdu_list_item->message.association_resp = association_resp;

	sys_dlist_init(&sdu_list);
	sys_dlist_append(&sdu_list, &data_sdu_list_item->dnode);

	int err = dect_phy_mac_capability_sdu_append(&sdu_list);

	if (err) {
		dect_phy_mac_mem_free(data_sdu_list_item);
		return err;
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (accepted) {
		bool mode_update = association_req->setup_cause ==
				   DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE;

		cluster_sa_sdu_append(&sdu_list, peer_long_rd_id, peer_relay, mode_update);
	}
#endif
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_CONTROL_IE) && accepted &&
	    association_req->control_present) {
		/* TS 103 636-4 V2.2.1, clause 6.4.3.18: the FT may modify the association
		 * maintenance period. This FT accepts the polling period of the PT.
		 */
		err = dect_phy_mac_association_control_sdu_append(&sdu_list,
								  &association_req->control);
		if (err) {
			dect_mac_warn("Association Control IE omitted from response: %d", err);
		}
	}
	if (dect_phy_mac_security_enabled() && association_req->token_present &&
	    rcv_params->security_info_present) {
		/* TS 103 636-4 V2.2.1, clause 5.8.5: the HPC of the Security Info IE of the
		 * request is the Association Nonce, which the PT checks.
		 */
		err = dect_phy_mac_access_token_sdu_append(&sdu_list,
							   rcv_params->security_info_hpc);
		if (err) {
			dect_phy_mac_pdu_sdu_list_free(&sdu_list);
			return err;
		}
	}
	pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);

	/* Length so far  */
	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length, header.packet_length_type, header.df_mcs);
	if (header.packet_length < 0) {
		printk("(%s): Phy pkt len calculation failed\n", (__func__));
		return -EINVAL;
	}
	int16_t total_byte_count =
		dect_common_utils_slots_in_bytes(header.packet_length, header.df_mcs);

	if (total_byte_count <= 0) {
		printk("Unsupported slot/mcs combination\n");
		return -EINVAL;
	}
	/* Fill padding if needed */
	int16_t padding_need = total_byte_count - encoded_pdu_length;

	err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list, padding_need);

	if (err) {
		dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__, err);
	}

	err = dect_phy_mac_security_tx(common_header->transmitter_id, *target_ptr, &pdu_ptr,
				      false, common_header_resp.reset);
	if (err) {
		dect_mac_error("Cannot secure association response: %d", err);
		return err;
	}
	*target_ptr = pdu_ptr;

	union nrf_modem_dect_phy_hdr phy_header;

	memcpy(out_phy_header, &header, sizeof(phy_header.type_2));

	return header.packet_length;
}

/* Start of the frame of time on the frame grid of the beacon, 0 before the first beacon. The
 * last beacon frame time is set when the modem accepts the beacon, which is before its
 * transmission, so time may be before it: that is a frame of the previous beacon period.
 */
static uint64_t dect_phy_mac_cluster_beacon_frame_start_get(uint64_t time)
{
	uint64_t frame_time = beacon_data.last_tx_frame_time;

	if (frame_time == 0) {
		return 0;
	}
	if (time < frame_time) {
		uint64_t frames = DIV_ROUND_UP(frame_time - time,
					       DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);

		return frames * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS < frame_time ?
			       frame_time - frames * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS : 0;
	}
	return frame_time + ((time - frame_time) / DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS) *
			    DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
}

/* The start and the length of the receive window of the frame that starts at frame_start: the RA
 * resource of the settings, or the scheduled access window in the frames that have one.
 */
static bool cluster_ra_window_get(uint64_t frame_start, const struct cluster_window_pick *pick,
				  uint16_t *start_subslot, uint16_t *length_slots)
{
	bool sa = false;

	struct dect_phy_settings *settings = dect_common_settings_ref_get();

	*start_subslot = settings->rach.start_subslot;
	*length_slots = settings->rach.length_slots;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	uint16_t start;
	uint16_t end;

	if (cluster_sa_window_get(frame_start, pick, &start, &end)) {
		*start_subslot = start;
		*length_slots = (end - start) / DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
		sa = true;
	}
#endif
	return sa;
}

static uint64_t dect_phy_mac_cluster_beacon_ra_end_get(uint64_t frame_start,
						       const struct cluster_window_pick *pick)
{
	uint16_t start_subslot;
	uint16_t length_slots;

	uint64_t end;
	bool sa = cluster_ra_window_get(frame_start, pick, &start_subslot, &length_slots);

	end = frame_start + start_subslot * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS +
	      length_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* The RX of the uplink part of a place ends two subslots early, which is more than the
	 * margin of the modem between two operations (375 us), so that the FT can start the TX
	 * of the downlink part that follows it.
	 */
	if (sa && dect_phy_mac_sa_burst_enabled()) {
		end -= CLUSTER_SA_RX_END_SUBSLOTS * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	}
#else
	ARG_UNUSED(sa);
#endif

	return end;
}

static uint32_t cluster_beacon_ra_rx_duration_get(uint32_t handle, uint64_t frame_time)
{
	uint16_t start_subslot;
	uint16_t length_slots;
	uint64_t ra_anchor = frame_time + DECT_PHY_MAC_RA_RX_LEAD_IN;
	struct cluster_window_pick pick = {
		.index = -1,
	};

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* A frame may have several windows: the item is for the window of its handle */
	if (handle >= CLUSTER_SA_RX_HANDLE_START) {
		pick.index = (handle - CLUSTER_SA_RX_HANDLE_START) / CLUSTER_SA_RX_HANDLES;
	}
#endif
	uint64_t ra_end = dect_phy_mac_cluster_beacon_ra_end_get(ra_anchor, &pick);

	bool sa = cluster_ra_window_get(ra_anchor, &pick, &start_subslot, &length_slots);
	uint64_t op_start = frame_time + (start_subslot /
					  DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT) *
					 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (sa && dect_phy_mac_sa_burst_enabled()) {
		op_start += CLUSTER_SA_RX_START_SUBSLOTS *
			    DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	}
#else
	ARG_UNUSED(sa);
#endif

	if (ra_end <= op_start) {
		return 0;
	}

	uint64_t duration = ra_end - op_start;

	return duration <= UINT32_MAX ? (uint32_t)duration : UINT32_MAX;
}

static uint64_t dect_phy_mac_cluster_beacon_ra_req_end_get(
	const struct dect_phy_commmon_op_pdc_rcv_params *rcv_params)
{
	uint64_t req_len = (rcv_params->last_received_pcc_phy_len_type ==
			    DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS)
				   ? ((rcv_params->last_received_pcc_phy_len + 1) *
				      DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS)
				   : ((rcv_params->last_received_pcc_phy_len + 1) *
				      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);

	return rcv_params->time + req_len;
}

/* The modem MAC PT truncates its response RX at the end of the RA resource and extends it by
 * one subslot: a later response is lost, and the PT would never learn of the association.
 * A delayed window is announced only when the radio mode latencies need it, and such a PT
 * is not served then.
 */
static uint64_t dect_phy_mac_cluster_beacon_ra_resp_window_end(
	const struct dect_phy_commmon_op_pdc_rcv_params *rcv_params)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();

	if (beacon_data.ra_dect_delay) {
		return rcv_params->time + DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAYED_WIN_START +
		       (settings->rach.response_window_length + 1) *
		       DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	}
	uint64_t window_end = dect_phy_mac_cluster_beacon_ra_req_end_get(rcv_params) +
		(DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS +
		 settings->rach.response_window_length + 1) *
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t frame_start = dect_phy_mac_cluster_beacon_frame_start_get(rcv_params->time);
	const struct cluster_window_pick pick = {
		.at = rcv_params->time,
		.index = -1,
	};
	uint64_t ra_end = dect_phy_mac_cluster_beacon_ra_end_get(frame_start, &pick);
	uint16_t window_start_subslot;
	uint16_t window_length_slots;

	bool sa = cluster_ra_window_get(frame_start, &pick, &window_start_subslot,
					&window_length_slots);

	/* The response of a request in a scheduled access window is in its downlink part, after
	 * the end of the window that the FT receives in.
	 */
	if (!sa && frame_start && rcv_params->time < ra_end &&
	    rcv_params->time + window_length_slots *
		    DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS >= ra_end) {
		window_end = MIN(window_end, ra_end + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	}
	return window_end;
}

/* ETSI TS 103 636-4 V1.5.1, 5.3.4: leave time to stop RX before the response.
 * The deadline is checked again at submission, after the response is encoded.
 */
static uint64_t dect_phy_mac_cluster_beacon_ra_resp_start_time_get(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params)
{
	uint64_t first_possible_tx = dect_app_modem_time_now() +
				     dect_phy_ctrl_modem_latency_rx_stop_get() +
				     dect_phy_ctrl_modem_latency_for_next_op_get(true);
	uint64_t minimum_start = beacon_data.ra_dect_delay ?
		rcv_params->time + DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAYED_WIN_START +
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS :
		dect_phy_mac_cluster_beacon_ra_req_end_get(rcv_params) +
			DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAY_SUBSLOTS *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t start_time = minimum_start;

	if (start_time < first_possible_tx) {
		start_time = first_possible_tx;
	}
	return start_time;
}

/* Owned by the serialized modem event callbacks. Keep RX recovery behind response TX. */
static struct {
	bool pending;
	bool submitted;
	bool association;
	bool association_peer_mesh;
	dect_phy_mac_rd_capability_ie_t association_peer_capability;
	bool association_nonce_waived;
	uint8_t association_harq_tx;
	uint8_t association_harq_rx;
	bool peer_mcs_update;
	bool peer_mcs_update_reserved;
	uint8_t peer_max_mcs;
	uint32_t association_long_rd_id;
	uint16_t association_short_rd_id;
	uint32_t peer_mcs_long_rd_id;
	uint16_t peer_mcs_short_rd_id;
	dect_phy_mac_association_req_t association_request;
	uint32_t tx_occasion_peer;
	uint32_t rx_handle;
	uint32_t release_handle;
	uint32_t harq_handle;
	uint64_t request_time;
	uint64_t window_end;
	struct nrf_modem_dect_phy_tx_params tx_op;
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t data[DECT_DATA_MAX_LEN];
} ra_resp_tx;

enum dect_phy_mac_ra_response_type {
	DECT_PHY_MAC_RA_RESPONSE_ASSOCIATION,
	DECT_PHY_MAC_RA_RESPONSE_MODE_UPDATE,
	DECT_PHY_MAC_RA_RESPONSE_KEEP_ALIVE_RELEASE,
	DECT_PHY_MAC_RA_RESPONSE_DATA,
};

struct dect_phy_mac_ra_response_timing {
	uint32_t handle;
	uint32_t rx_handle;
	enum dect_phy_mac_ra_response_type type;
	uint64_t request_time;
	uint64_t handled;
	uint64_t rx_completed;
	uint64_t original_start;
	uint64_t start;
	uint64_t submit_time;
	uint64_t submit_us;
	uint64_t startup;
	uint64_t rx_stop;
	uint64_t lbt;
	uint64_t completion_time;
	uint64_t completion_now;
	uint64_t request_end;
	uint64_t window_end;
	uint64_t pdc_received;
	uint64_t pdc_decoded;
	uint64_t end;
	uint64_t reserve_begin_us;
	uint64_t reserve_end_us;
	int64_t submit_margin_us;
	int status;
	bool submitted;
	bool association;
};

static struct dect_phy_mac_ra_response_timing ra_response_timing;
static uint32_t ra_response_handled_cycles;
static uint64_t ra_pdc_received;
static uint64_t ra_pdc_decoded;

void dect_phy_mac_cluster_beacon_ra_pdc_timing_set(uint64_t received, uint64_t decoded)
{
	ra_pdc_received = received;
	ra_pdc_decoded = decoded;
}

static void dect_phy_mac_cluster_beacon_ra_resp_failed(void)
{
	dect_phy_mac_ft_assoc_release_complete(ra_resp_tx.release_handle, false);
	if (ra_resp_tx.peer_mcs_update_reserved) {
		dect_phy_mac_ft_assoc_peer_mcs_update_cancel(ra_resp_tx.peer_mcs_long_rd_id);
	}
	ra_resp_tx.peer_mcs_update = false;
	ra_resp_tx.peer_mcs_update_reserved = false;
	if (ra_resp_tx.tx_occasion_peer) {
		dect_phy_mac_ft_assoc_tx_occasion_complete(ra_resp_tx.tx_occasion_peer);
		ra_resp_tx.tx_occasion_peer = 0;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	dect_phy_mac_harq_resp_complete(ra_resp_tx.harq_handle, false);
#endif
}

static uint64_t dect_phy_mac_cluster_beacon_ra_response_now(void)
{
	uint64_t now = dect_app_modem_time_now();

	if (ra_resp_tx.pending && ra_response_timing.handled) {
		/* Event delivery can re-anchor app modem time behind elapsed callback time. */
		uint64_t elapsed_us =
			k_cyc_to_us_floor64(k_cycle_get_32() - ra_response_handled_cycles);

		now = MAX(now, ra_response_timing.handled + US_TO_MODEM_TICKS(elapsed_us));
	}
	return now;
}

/* Earliest response TX start for a submission now.
 * Budget startup from the LBT start, not just from the packet's on-air start.
 */
static uint64_t dect_phy_mac_cluster_beacon_ra_resp_earliest_get(uint32_t lbt_period)
{
	return dect_phy_mac_cluster_beacon_ra_response_now() +
	       dect_phy_ctrl_modem_latency_for_next_op_get(true) + lbt_period +
	       US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US);
}

/* Slots of a response to the request that end within its response window, at most max_slots */
static uint8_t dect_phy_mac_cluster_beacon_ra_resp_slots_fit(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params, uint32_t lbt_period,
	uint8_t max_slots)
{
	uint64_t start = MAX(dect_phy_mac_cluster_beacon_ra_resp_start_time_get(rcv_params),
			     dect_phy_mac_cluster_beacon_ra_resp_earliest_get(lbt_period));
	uint64_t window_end = dect_phy_mac_cluster_beacon_ra_resp_window_end(rcv_params);

	if (window_end <= start) {
		return 0;
	}
	return MIN((window_end - start) / DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS, max_slots);
}

uint8_t dect_phy_mac_cluster_beacon_ra_resp_policy_max_slots(void)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();

	return dect_phy_mac_cluster_beacon_ra_resp_window_max_slots(
		settings->rach.response_window_length);
}

uint8_t dect_phy_mac_cluster_beacon_rach_advertised_max_tx_slots(
	const struct dect_phy_settings *settings)
{
	uint8_t cap = settings->rach.max_transmission_length_slots;

	if (cap == 0U) {
		cap = DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS;
	}
	cap = MIN(cap, settings->rach.length_slots);
	cap = MIN(cap, DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS);
	return MAX(cap, 1U);
}

uint8_t dect_phy_mac_cluster_beacon_ra_resp_max_data_slots(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params, uint32_t lbt_period)
{
	return dect_phy_mac_cluster_beacon_ra_resp_slots_fit(
		rcv_params, lbt_period, dect_phy_mac_cluster_beacon_ra_resp_policy_max_slots());
}

static const char *dect_phy_mac_cluster_beacon_ra_response_type_str(
	enum dect_phy_mac_ra_response_type type)
{
	switch (type) {
	case DECT_PHY_MAC_RA_RESPONSE_ASSOCIATION:
		return "association";
	case DECT_PHY_MAC_RA_RESPONSE_MODE_UPDATE:
		return "mode update";
	case DECT_PHY_MAC_RA_RESPONSE_KEEP_ALIVE_RELEASE:
		return "keep-alive release";
	case DECT_PHY_MAC_RA_RESPONSE_DATA:
		return "data";
	default:
		return "unknown";
	}
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG)
K_MSGQ_DEFINE(beacon_ra_response_timing_msgq,
	     sizeof(struct dect_phy_mac_ra_response_timing), 4, 4);
static atomic_t ra_response_timing_dropped;

static int64_t dect_phy_mac_cluster_beacon_ra_response_us(
	const struct dect_phy_mac_ra_response_timing *item, uint64_t time)
{
	return ((int64_t)(time - item->request_end) * 1000) /
	       NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
}

static void dect_phy_mac_cluster_beacon_ra_response_summary(
	const struct dect_phy_mac_ra_response_timing *item)
{
	dect_mac_print("RA response %s TX %u: status %d, request end %llu; relative to it (us): "
		       "PDC %lld, decoded %lld, handled %lld, submit %lld, start %lld, "
		       "end %lld, window end %lld; reserve %llu..%llu, submit margin %lld us",
		       dect_phy_mac_cluster_beacon_ra_response_type_str(item->type), item->handle,
		       item->status,
		       item->request_end,
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->pdc_received),
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->pdc_decoded),
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->handled),
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->submit_time),
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->start),
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->end),
		       dect_phy_mac_cluster_beacon_ra_response_us(item, item->window_end),
		       item->reserve_begin_us, item->reserve_end_us, item->submit_margin_us);
}

static void dect_phy_mac_cluster_beacon_ra_response_timing_worker(struct k_work *work)
{
	struct dect_phy_mac_ra_response_timing item;
	atomic_val_t dropped = atomic_set(&ra_response_timing_dropped, 0);

	if (dropped) {
		dect_mac_warn("RA response timing: dropped %ld reports", (long)dropped);
	}
	while (k_msgq_get(&beacon_ra_response_timing_msgq, &item, K_NO_WAIT) == 0) {
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS) || item.status) {
			dect_phy_mac_cluster_beacon_ra_response_summary(&item);
		}
		if (!item.status) {
			continue;
		}
		dect_mac_warn("RA response timing: TX %u, RX %u, status %d, submitted %u, "
			  "request %llu, handled %llu, RX completion event %llu",
			  item.handle, item.rx_handle, item.status, item.submitted,
			  item.request_time, item.handled, item.rx_completed);
		dect_mac_warn("RA response timing: original start %llu, start %llu, submit now %llu, "
			  "API %llu us, startup %llu, RX stop %llu, LBT %llu ticks",
			  item.original_start, item.start, item.submit_time, item.submit_us,
			  item.startup, item.rx_stop, item.lbt);
		dect_mac_warn("RA response timing: completion event %llu, completion now %llu",
			  item.completion_time, item.completion_now);
	}
}

static K_WORK_DEFINE(beacon_ra_response_timing_work,
		     dect_phy_mac_cluster_beacon_ra_response_timing_worker);
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG */

static void dect_phy_mac_cluster_beacon_ra_response_timing_report(int status)
{
	ra_response_timing.status = status;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG)
	if (k_msgq_put(&beacon_ra_response_timing_msgq, &ra_response_timing, K_NO_WAIT)) {
		atomic_inc(&ra_response_timing_dropped);
	}
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_ra_response_timing_work);
#else
	if (status) {
		dect_mac_warn("RA response %s TX %u failed: status %d",
			      dect_phy_mac_cluster_beacon_ra_response_type_str(
				      ra_response_timing.type),
			      ra_response_timing.handle, status);
	}
#endif
}

static uint64_t
dect_phy_mac_cluster_beacon_tx_duration_get(const union nrf_modem_dect_phy_hdr *phy_header)
{
	const struct dect_phy_header_type2_format1_t *header = (const void *)phy_header;

	return (header->packet_length + 1) *
	       ((header->packet_length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS)
			? DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS
			: DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
}

static uint64_t
dect_phy_mac_cluster_beacon_tx_end_get(const struct nrf_modem_dect_phy_tx_params *tx_op)
{
	return tx_op->start_time + dect_phy_mac_cluster_beacon_tx_duration_get(tx_op->phy_header);
}

static int dect_phy_mac_cluster_beacon_direct_tx(
	struct nrf_modem_dect_phy_tx_params *tx_op, bool harq)
{
	dect_phy_mac_radio_token_t cookie;
	bool response = !harq && ra_resp_tx.pending && tx_op == &ra_resp_tx.tx_op;

	if (DECT_PHY_MAC_CHILD_RELEASE_HANDLE_IN_RANGE(tx_op->handle) &&
	    !dect_phy_mac_ft_assoc_release_submitting(tx_op->handle)) {
		return -ESTALE;
	}
	if (tx_op->start_time < tx_op->lbt_period) {
		LOG_ERR("Direct response LBT starts before modem time zero");
		return -EINVAL;
	}
	uint32_t reserve_cycles = response ? k_cycle_get_32() : 0;

	if (response) {
		ra_response_timing.reserve_begin_us =
			k_cyc_to_us_floor64(reserve_cycles - ra_response_handled_cycles);
	}
	int ret = dect_phy_mac_cluster_beacon_direct_prepare(
		&tx_op->handle, tx_op->start_time - tx_op->lbt_period,
		dect_phy_mac_cluster_beacon_tx_end_get(tx_op) - tx_op->start_time +
			tx_op->lbt_period,
		tx_op->carrier, &cookie);

	if (response) {
		uint32_t reserve_done_cycles = k_cycle_get_32();

		ra_response_timing.reserve_end_us =
			k_cyc_to_us_floor64(reserve_done_cycles - ra_response_handled_cycles);
	}
	if (ret) {
		return ret;
	}

	if (response) {
		ra_response_timing.handle = tx_op->handle;
		ra_response_timing.start = tx_op->start_time;
		ra_response_timing.submit_time =
			dect_phy_mac_cluster_beacon_ra_response_now();
	}
	if (!harq) {
		uint64_t now = response ? dect_phy_mac_cluster_beacon_ra_response_now() :
					 dect_app_modem_time_now();

		if (tx_op->start_time < now + tx_op->lbt_period +
				       dect_phy_ctrl_modem_latency_for_next_op_get(true)) {
			dect_phy_mac_cluster_beacon_direct_submitted(cookie, -ETIME);
			LOG_ERR("Direct response submission budget exhausted (handle %u)",
				tx_op->handle);
			return -ETIME;
		}
	}
	const struct nrf_modem_dect_phy_tx_params *modem_tx = tx_op;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
	struct nrf_modem_dect_phy_tx_params limited = *tx_op;
	union nrf_modem_dect_phy_hdr header = *tx_op->phy_header;

	dect_phy_ctrl_tx_power_limit(tx_op->carrier, &header);
	limited.phy_header = &header;
	modem_tx = &limited;
#endif
	if (harq) {
		ret = nrf_modem_dect_phy_tx_harq(modem_tx);
	} else {
		if (response) {
			ra_response_timing.submit_time =
				dect_phy_mac_cluster_beacon_ra_response_now();
			uint64_t required = tx_op->lbt_period +
				dect_phy_ctrl_modem_latency_for_next_op_get(true);
			int64_t margin_ticks;

			if (tx_op->start_time >= ra_response_timing.submit_time) {
				uint64_t available =
					tx_op->start_time - ra_response_timing.submit_time;

				margin_ticks = (int64_t)available - (int64_t)required;
			} else {
				margin_ticks = -((int64_t)required +
					(int64_t)(ra_response_timing.submit_time -
						  tx_op->start_time));
			}
			ra_response_timing.submit_margin_us =
				margin_ticks * 1000 /
				NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
		}
		uint32_t cycles = k_cycle_get_32();

		ret = nrf_modem_dect_phy_tx(modem_tx);
		if (response) {
			ra_response_timing.submit_us =
				k_cyc_to_us_ceil64(k_cycle_get_32() - cycles);
			ra_response_timing.submitted = !ret;
		}
	}
	if (!ret) {
		dect_phy_mac_stats_mdm_op_submitted(modem_tx->handle, modem_tx->data_size);
		if (harq) {
			dect_phy_mac_capture_tx_harq(modem_tx);
		} else {
			dect_phy_mac_capture_tx(modem_tx);
		}
	}
	dect_phy_mac_cluster_beacon_direct_submitted(cookie, ret);
	return ret;
}

/* The RA RX is semi-continuous: the modem stops it after a received unicast PDC. It is restarted
 * from the modem event context for the rest of the RA window, after the TXs of the FT in the
 * window.
 */
/* Measured idle restarts missed by up to 97 us; retain headroom for event delivery and IPC. */
#define DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US 150

struct dect_phy_mac_ra_rx_tx_timing {
	uint32_t handle;
	uint64_t start;
	uint64_t end;
	uint64_t completion_time;
	int status;
	bool completed;
};

enum dect_phy_mac_ra_rx_report {
	DECT_PHY_MAC_RA_RX_FAILURE,
	DECT_PHY_MAC_RA_RX_RECOVERY_SUBMITTED,
	DECT_PHY_MAC_RA_RX_RECOVERY_COMPLETED,
	DECT_PHY_MAC_RA_RX_RECOVERY_NO_ROOM,
	DECT_PHY_MAC_RA_RX_RECOVERY_ONGOING,
};

struct dect_phy_mac_ra_rx_timing {
	uint64_t event_time;
	uint64_t now;
	uint64_t busy_until;
	uint64_t start;
	uint64_t end;
	uint64_t margin;
	uint64_t tx_to_rx;
	uint64_t rx_to_rx;
	uint64_t submit_us;
	uint64_t completion_time;
	uint32_t sequence;
	uint32_t recovery_sequence;
	uint64_t pcc_time;
	uint16_t pcc_peer;
	enum dect_phy_mac_ra_rx_report report;
	int status;
	bool submit_complete;
	bool response_pending;
	bool response_submitted;
	bool retry_used;
	bool retry_allowed;
	struct dect_phy_mac_ra_rx_tx_timing harq_tx;
	struct dect_phy_mac_ra_rx_tx_timing response_tx;
};

static struct {
	struct k_spinlock lock;
	bool ongoing;
	uint32_t handle;
	uint64_t busy_until;
	uint64_t recovery_window_end;
	bool recovery_retried;
	uint32_t recovery_sequence;
	struct dect_phy_mac_ra_rx_tx_timing harq_tx;
	struct dect_phy_mac_ra_rx_tx_timing response_tx;
	struct dect_phy_mac_ra_rx_timing timing;
	/* Modem handle of the last failed restart; its failure is reported here */
	uint32_t failed_handle;
} ra_rx_restart;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG)
K_MSGQ_DEFINE(beacon_ra_rx_timing_msgq, sizeof(struct dect_phy_mac_ra_rx_timing), 8, 4);
static atomic_t ra_rx_timing_dropped;

static void dect_phy_mac_cluster_beacon_ra_rx_timing_worker(struct k_work *work)
{
	struct dect_phy_mac_ra_rx_timing item;
	atomic_val_t dropped = atomic_set(&ra_rx_timing_dropped, 0);

	if (dropped) {
		dect_mac_warn("RA RX timing: dropped %ld reports", (long)dropped);
	}
	while (k_msgq_get(&beacon_ra_rx_timing_msgq, &item, K_NO_WAIT) == 0) {
		if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			dect_mac_warn("RA RX restart #%u failed with status %d, no retry: "
				      "RA RX stopped until the next RA window",
				      item.sequence, item.status);
			continue;
		}
		if (item.report != DECT_PHY_MAC_RA_RX_FAILURE) {
			const char *stage;

			switch (item.report) {
			case DECT_PHY_MAC_RA_RX_RECOVERY_SUBMITTED:
				stage = "API returned";
				break;
			case DECT_PHY_MAC_RA_RX_RECOVERY_COMPLETED:
				stage = "completed";
				break;
			case DECT_PHY_MAC_RA_RX_RECOVERY_NO_ROOM:
				stage = "skipped: less than one slot";
				break;
			case DECT_PHY_MAC_RA_RX_RECOVERY_ONGOING:
				stage = "skipped: RX ongoing";
				break;
			default:
				stage = "unknown";
				break;
			}
			dect_mac_warn("RA RX recovery of #%u, attempt #%u: %s, status %d, "
				  "now %llu, start %llu, end %llu, completion %llu, "
				  "submit %llu us (%s), valid PCC %llu from %u",
				  item.recovery_sequence, item.sequence, stage, item.status,
				  item.now, item.start, item.end, item.completion_time,
				  item.submit_us,
				  item.submit_complete ? "returned" : "not returned",
				  item.pcc_time, item.pcc_peer);
			continue;
		}
		dect_mac_warn("RA RX timing #%u: status %d, event %llu, now %llu, busy %llu, "
			  "start %llu, end %llu, margin %llu ticks, submit %llu us (%s), "
			  "completion %llu",
			  item.sequence, item.status, item.event_time, item.now, item.busy_until,
			  item.start, item.end, item.margin, item.submit_us,
			  item.submit_complete ? "returned" : "completion before API return",
			  item.completion_time);
		dect_mac_warn("RA RX timing #%u HARQ TX: start %llu, end %llu, completion %llu, "
			  "status %d (%s), recovery %llu ticks, submission guard %u us",
			  item.sequence, item.harq_tx.start, item.harq_tx.end,
			  item.harq_tx.completion_time, item.harq_tx.status,
			  item.harq_tx.completed ? "completed" : "not observed",
			  item.tx_to_rx, DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US);
		dect_mac_warn("RA RX timing #%u HARQ TX handle %u",
			  item.sequence, item.harq_tx.handle);
		if (item.response_tx.handle) {
			dect_mac_warn("RA RX timing #%u response TX: handle %u, start %llu, "
				  "end %llu, completion %llu, status %d (%s), pending %u, "
				  "submitted %u",
				  item.sequence, item.response_tx.handle, item.response_tx.start,
				  item.response_tx.end, item.response_tx.completion_time,
				  item.response_tx.status,
				  item.response_tx.completed ? "completed" : "not observed",
				  item.response_pending, item.response_submitted);
		} else {
			dect_mac_warn("RA RX timing #%u response TX: none in this RA window, "
				  "pending %u, submitted %u",
				  item.sequence, item.response_pending, item.response_submitted);
		}
		dect_mac_warn("RA RX timing #%u retry: allowed %u, used %u, recovery of #%u",
			  item.sequence, item.retry_allowed, item.retry_used,
			  item.recovery_sequence);
		dect_mac_warn("RA RX timing #%u RX stop/restart budget %llu ticks",
			  item.sequence, item.rx_to_rx);
	}
}

static K_WORK_DEFINE(beacon_ra_rx_timing_work, dect_phy_mac_cluster_beacon_ra_rx_timing_worker);
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG */

static void dect_phy_mac_cluster_beacon_ra_rx_timing_report(
	struct dect_phy_mac_ra_rx_timing *timing, int status)
{
	timing->status = status;
	/* Without verbose logs, only a failure that is not recovered is reported */
	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS) &&
	    (timing->report != DECT_PHY_MAC_RA_RX_FAILURE || timing->retry_allowed)) {
		return;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG)
	if (k_msgq_put(&beacon_ra_rx_timing_msgq, timing, K_NO_WAIT)) {
		atomic_inc(&ra_rx_timing_dropped);
	}
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_ra_rx_timing_work);
#else
	if (timing->report == DECT_PHY_MAC_RA_RX_FAILURE && !timing->retry_allowed) {
		dect_mac_warn("RA RX restart #%u failed with status %d, no retry: "
			      "RA RX stopped until the next RA window",
			      timing->sequence, status);
	}
#endif
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static void dect_phy_mac_cluster_beacon_ra_rx_pcc_record(uint32_t handle, uint64_t time,
						      uint16_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&ra_rx_restart.lock);
	struct dect_phy_mac_ra_rx_timing *timing = &ra_rx_restart.timing;

	if (handle == DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE &&
	    timing->recovery_sequence && !timing->pcc_time &&
	    time >= timing->start && time < timing->end) {
		timing->pcc_time = time;
		timing->pcc_peer = peer;
	}
	k_spin_unlock(&ra_rx_restart.lock, key);
}
#endif

/* Records the TX for the RA RX restart, which starts after it */
static void dect_phy_mac_cluster_beacon_ra_rx_busy_set(
	const struct nrf_modem_dect_phy_tx_params *tx_op)
{
	uint64_t tx_end = dect_phy_mac_cluster_beacon_tx_end_get(tx_op);
	k_spinlock_key_t key = k_spin_lock(&ra_rx_restart.lock);

	ra_rx_restart.busy_until = MAX(ra_rx_restart.busy_until, tx_end);
	if (DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(tx_op->handle)) {
		ra_rx_restart.harq_tx = (struct dect_phy_mac_ra_rx_tx_timing){
			.handle = tx_op->handle,
			.start = tx_op->start_time,
			.end = tx_end,
		};
	} else {
		ra_rx_restart.response_tx = (struct dect_phy_mac_ra_rx_tx_timing){
			.handle = tx_op->handle,
			.start = tx_op->start_time,
			.end = tx_end,
		};
	}
	k_spin_unlock(&ra_rx_restart.lock, key);
}

/* Starts the RA RX for the rest of the RA window of ra_time, at start_time or after the TXs of
 * the FT in the window
 */
static void dect_phy_mac_cluster_beacon_ra_rx_restart(uint64_t ra_time, uint64_t start_time)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint64_t frame_time = dect_phy_mac_cluster_beacon_frame_start_get(ra_time);
	uint64_t margin = dect_phy_ctrl_modem_latency_for_next_op_get(false);
	uint64_t tx_to_rx = dect_phy_ctrl_modem_latency_tx_to_rx_idle_get();
	struct nrf_modem_dect_phy_rx_params rx_op;
	k_spinlock_key_t key;
	uint64_t ra_end;
	uint32_t submit_cycles;
	uint32_t sequence;
	struct dect_phy_mac_ra_rx_timing timing;
	int ret;

	if (!beacon_data.running || frame_time == 0) {
		return;
	}

	/* RA RXes are on the frame grid of the beacon */
	const struct cluster_window_pick pick = {
		.at = ra_time,
		.index = -1,
	};

	ra_end = dect_phy_mac_cluster_beacon_ra_end_get(frame_time, &pick);

	key = k_spin_lock(&ra_rx_restart.lock);
	uint64_t now = dect_app_modem_time_now();

	if (ra_rx_restart.recovery_window_end != ra_end) {
		ra_rx_restart.recovery_window_end = ra_end;
		ra_rx_restart.recovery_retried = false;
		ra_rx_restart.recovery_sequence = 0;
	}
	/* Event timestamps and the last TX may already be in the past at submission. */
	/* Restarts cannot rely on a direct transition from a short HARQ response TX. */
	start_time = MAX(start_time, ra_rx_restart.busy_until + tx_to_rx);
	start_time = MAX(start_time, now + margin +
			US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
	if (ra_rx_restart.ongoing ||
	    start_time + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS > ra_end) {
		timing = (struct dect_phy_mac_ra_rx_timing){
			.recovery_sequence = ra_rx_restart.recovery_sequence,
			.sequence = ra_rx_restart.timing.sequence,
			.now = now,
			.start = start_time,
			.end = ra_end,
			.report = ra_rx_restart.ongoing ? DECT_PHY_MAC_RA_RX_RECOVERY_ONGOING :
							 DECT_PHY_MAC_RA_RX_RECOVERY_NO_ROOM,
		};
		k_spin_unlock(&ra_rx_restart.lock, key);
		if (timing.recovery_sequence) {
			dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, 0);
		}
		return;
	}
	ra_rx_restart.ongoing = true;
	sequence = ra_rx_restart.timing.sequence + 1;
	ra_rx_restart.timing = (struct dect_phy_mac_ra_rx_timing){
		.event_time = ra_time,
		.now = now,
		.busy_until = ra_rx_restart.busy_until,
		.start = start_time,
		.end = ra_end,
		.margin = margin,
		.tx_to_rx = tx_to_rx,
		.rx_to_rx = dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
		.sequence = sequence,
		.recovery_sequence = ra_rx_restart.recovery_sequence,
		.retry_used = ra_rx_restart.recovery_retried,
		.harq_tx = ra_rx_restart.harq_tx,
		.response_tx = ra_rx_restart.response_tx,
	};
	/* Older TXs are from earlier windows and do not explain this restart */
	if (ra_rx_restart.timing.harq_tx.end < frame_time) {
		ra_rx_restart.timing.harq_tx = (struct dect_phy_mac_ra_rx_tx_timing){0};
	}
	if (ra_rx_restart.timing.response_tx.end < frame_time) {
		ra_rx_restart.timing.response_tx = (struct dect_phy_mac_ra_rx_tx_timing){0};
	}
	timing = ra_rx_restart.timing;
	k_spin_unlock(&ra_rx_restart.lock, key);

	rx_op = (struct nrf_modem_dect_phy_rx_params){
		.handle = DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE,
		.start_time = start_time,
		.mode = NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS,
		.link_id = NRF_MODEM_DECT_PHY_LINK_UNSPECIFIED,
		.carrier = beacon_data.start_params.beacon_channel,
		.network_id = current_settings->common.network_id,
		.rssi_level = current_settings->rx.expected_rssi_level,
		.rssi_interval = NRF_MODEM_DECT_PHY_RSSI_INTERVAL_OFF,
		.duration = ra_end - start_time,
		.filter = {
			.is_short_network_id_used = true,
			.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
			.receiver_identity = current_settings->common.short_rd_id,
		},
	};
	dect_phy_mac_radio_token_t cookie;

	ret = dect_phy_mac_cluster_beacon_direct_prepare(&rx_op.handle, rx_op.start_time,
							rx_op.duration, rx_op.carrier, &cookie);
	if (ret) {
		key = k_spin_lock(&ra_rx_restart.lock);
		ra_rx_restart.ongoing = false;
		k_spin_unlock(&ra_rx_restart.lock, key);
		dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, ret);
		return;
	}
	key = k_spin_lock(&ra_rx_restart.lock);
	ra_rx_restart.handle = rx_op.handle;
	k_spin_unlock(&ra_rx_restart.lock, key);
	submit_cycles = k_cycle_get_32();
	ret = dect_phy_common_rx_op(&rx_op);
	dect_phy_mac_cluster_beacon_direct_submitted(cookie, ret);
	/* Unsigned subtraction handles a counter wrap during this short API call. */
	uint32_t elapsed_cycles = k_cycle_get_32() - submit_cycles;
	uint64_t submit_us = k_cyc_to_us_ceil64(elapsed_cycles);

	timing.submit_us = submit_us;
	timing.submit_complete = true;
	key = k_spin_lock(&ra_rx_restart.lock);
	if (ra_rx_restart.timing.sequence == sequence) {
		ra_rx_restart.timing.submit_us = submit_us;
		ra_rx_restart.timing.submit_complete = true;
		if (ret) {
			ra_rx_restart.ongoing = false;
		}
	}
	k_spin_unlock(&ra_rx_restart.lock, key);
	if (ret) {
		timing.response_pending = ra_resp_tx.pending;
		timing.response_submitted = ra_resp_tx.submitted;
		dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, ret);
	} else if (timing.recovery_sequence) {
		timing.report = DECT_PHY_MAC_RA_RX_RECOVERY_SUBMITTED;
		dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, ret);
	}
}

/* Resumes the RA RX after an RX or a response TX that completed at time */
static void dect_phy_mac_cluster_beacon_ra_rx_resume(uint64_t time)
{
	/* A completed RX cannot rely on a queued direct transition: allow RF OFF to IDLE
	 * before starting the next RX, just as short response TX recovery does.
	 * On hardware, the modem handled the next RX about 50k ticks after a completion
	 * and rejected it as late with about 12.7k ticks left, so the stop budget alone
	 * is too short. With one RX startup added, about 23 % of the RXes that resumed
	 * after a PDC without an immediate response were still rejected as late: the
	 * late-start completion timestamps were about 1.12 to 1.25 ms after the submission
	 * snapshot, with only 87 to 134 us left. Add a second extra RX startup margin.
	 * The RX-to-RX idle budget already includes the first RX startup.
	 */
	uint64_t recovery = dect_phy_ctrl_modem_latency_rx_to_rx_idle_get() +
			    2 * dect_phy_ctrl_modem_latency_for_next_op_get(false);
	uint64_t now = dect_app_modem_time_now();

	dect_phy_mac_cluster_beacon_ra_rx_restart(time,
		MAX(time, now) + recovery +
			US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

/* Completions of the RA RXes and of the TXs in the RA window. An RA RX that stopped at a PDC
 * without an immediate response, or a response TX, resumes the RA RX if no restart is ongoing.
 * phy_handle is the modem handle of the operation, params->handle may be its logical handle.
 */
static void dect_phy_mac_cluster_beacon_ra_op_complete(
	struct dect_phy_common_op_completed_params *params, uint32_t phy_handle)
{
	k_spinlock_key_t key;
	struct dect_phy_mac_ra_rx_timing timing;
	bool response_completed = ra_resp_tx.pending && ra_resp_tx.submitted &&
				  params->handle == ra_resp_tx.tx_op.handle;

	if (response_completed) {
		key = k_spin_lock(&ra_rx_restart.lock);
		ra_rx_restart.response_tx.completion_time = params->time;
		ra_rx_restart.response_tx.status = params->status;
		ra_rx_restart.response_tx.completed = true;
		k_spin_unlock(&ra_rx_restart.lock, key);
		ra_resp_tx.pending = false;
		ra_resp_tx.submitted = false;
	} else if (DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(params->handle)) {
		key = k_spin_lock(&ra_rx_restart.lock);
		if (ra_rx_restart.harq_tx.handle == params->handle) {
			ra_rx_restart.harq_tx.completion_time = params->time;
			ra_rx_restart.harq_tx.status = params->status;
			ra_rx_restart.harq_tx.completed = true;
		}
		if (ra_rx_restart.timing.harq_tx.handle == params->handle) {
			ra_rx_restart.timing.harq_tx.completion_time = params->time;
			ra_rx_restart.timing.harq_tx.status = params->status;
			ra_rx_restart.timing.harq_tx.completed = true;
		}
		k_spin_unlock(&ra_rx_restart.lock, key);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		dect_phy_mac_harq_resp_complete(params->handle,
			params->status == NRF_MODEM_DECT_PHY_SUCCESS);
#endif
		return;
	}
	if (params->handle == DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE) {
		key = k_spin_lock(&ra_rx_restart.lock);
		if (phy_handle != ra_rx_restart.handle) {
			/* Stopped at a request PDC and already restarted after the response */
			k_spin_unlock(&ra_rx_restart.lock, key);
			return;
		}
		ra_rx_restart.ongoing = false;
		timing = ra_rx_restart.timing;
		timing.completion_time = params->time;
		timing.response_pending = ra_resp_tx.pending;
		timing.response_submitted = ra_resp_tx.submitted;
		timing.retry_used = ra_rx_restart.recovery_retried;
		k_spin_unlock(&ra_rx_restart.lock, key);

		/* Canceled only when the cluster beacon stops */
		if (params->status != NRF_MODEM_DECT_PHY_SUCCESS &&
		    params->status != NRF_MODEM_DECT_PHY_ERR_OP_CANCELED) {
			/* A late restart must not leave the rest of the RA window deaf.
			 * Retry once, after the failed start as well as current estimated time.
			 */
			key = k_spin_lock(&ra_rx_restart.lock);
			bool retry = !ra_resp_tx.pending && !ra_rx_restart.recovery_retried &&
				(params->status == NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE ||
				 params->status == NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);

			if (retry) {
				ra_rx_restart.recovery_retried = true;
				ra_rx_restart.recovery_sequence = timing.sequence;
			}
			ra_rx_restart.failed_handle = ra_rx_restart.handle;
			k_spin_unlock(&ra_rx_restart.lock, key);
			timing.retry_allowed = retry;
			dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, params->status);
			if (retry) {
				uint64_t anchor = MAX(params->time, dect_app_modem_time_now());

				dect_phy_mac_cluster_beacon_ra_rx_restart(timing.event_time,
					MAX(anchor, timing.start) +
					dect_phy_ctrl_modem_latency_rx_to_rx_idle_get() +
					US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
			}
			return;
		}
		if (timing.recovery_sequence) {
			timing.report = DECT_PHY_MAC_RA_RX_RECOVERY_COMPLETED;
			dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, params->status);
		}
	} else if (!response_completed &&
		   (!DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(params->handle) ||
		    params->status != NRF_MODEM_DECT_PHY_SUCCESS)) {
		return;
	}
	if (ra_resp_tx.pending) {
		return;
	}
	dect_phy_mac_cluster_beacon_ra_rx_resume(params->time);
}

bool dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&ra_rx_restart.lock);
	bool reported = handle && ra_rx_restart.failed_handle == handle;

	k_spin_unlock(&ra_rx_restart.lock, key);
	return reported;
}

void dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(
	struct dect_phy_common_op_completed_params *params)
{
	bool association_completed = ra_resp_tx.pending && ra_resp_tx.submitted &&
		ra_resp_tx.association && params->handle == ra_resp_tx.tx_op.handle;
	bool peer_mcs_update_completed = ra_resp_tx.pending && ra_resp_tx.submitted &&
		ra_resp_tx.peer_mcs_update && params->handle == ra_resp_tx.tx_op.handle;

	if (ra_resp_tx.pending && params->handle == ra_resp_tx.rx_handle) {
		ra_response_timing.rx_completed = params->time;
	}
	if (ra_resp_tx.pending && ra_resp_tx.submitted &&
	    params->handle == ra_resp_tx.tx_op.handle &&
	    (params->status || IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS))) {
		ra_response_timing.completion_time = params->time;
		ra_response_timing.completion_now = dect_app_modem_time_now();
		dect_phy_mac_cluster_beacon_ra_response_timing_report(params->status);
	}
	uint32_t logical = dect_phy_mac_cluster_beacon_direct_complete(params->handle);

	cluster_migration_tx_lbt_result(logical, params->status);
	dect_phy_mac_ft_assoc_release_complete(logical,
					     params->status == NRF_MODEM_DECT_PHY_SUCCESS);
	if (peer_mcs_update_completed) {
		if (params->status == NRF_MODEM_DECT_PHY_SUCCESS && beacon_data.running) {
			dect_phy_mac_ft_assoc_peer_mcs_update_complete(
				ra_resp_tx.peer_mcs_long_rd_id, ra_resp_tx.peer_mcs_short_rd_id,
				ra_resp_tx.peer_max_mcs);
		} else if (ra_resp_tx.peer_mcs_update_reserved) {
			dect_phy_mac_ft_assoc_peer_mcs_update_cancel(
				ra_resp_tx.peer_mcs_long_rd_id);
		}
		ra_resp_tx.peer_mcs_update = false;
		ra_resp_tx.peer_mcs_update_reserved = false;
	}
	if (ra_resp_tx.pending && params->handle == ra_resp_tx.tx_op.handle &&
	    ra_resp_tx.tx_occasion_peer) {
		dect_phy_mac_ft_assoc_tx_occasion_complete(ra_resp_tx.tx_occasion_peer);
		ra_resp_tx.tx_occasion_peer = 0;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (ra_resp_tx.pending && ra_resp_tx.submitted &&
	    params->handle == ra_resp_tx.tx_op.handle) {
		dect_phy_mac_harq_resp_complete(ra_resp_tx.harq_handle,
					      params->status == NRF_MODEM_DECT_PHY_SUCCESS);
	}
#endif
	struct dect_phy_common_op_completed_params completion = *params;

	/* A direct handle without a live entry is an old completion. */
	if (DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(params->handle)) {
		if (logical == params->handle) {
			return;
		}
		if (association_completed && beacon_data.running &&
		    params->status == NRF_MODEM_DECT_PHY_SUCCESS) {
			dect_phy_mac_association_req_t *request = &ra_resp_tx.association_request;
			uint32_t long_rd_id = ra_resp_tx.association_long_rd_id;
			uint16_t short_rd_id = ra_resp_tx.association_short_rd_id;
			uint8_t flow_id = request->flow_count ? request->flow_id : 0;
			int ret = dect_phy_mac_ft_assoc_pt_add_negotiated(
				long_rd_id, short_rd_id, flow_id, ra_resp_tx.peer_max_mcs,
				ra_resp_tx.association_peer_mesh, ra_resp_tx.association_harq_tx,
				ra_resp_tx.association_harq_rx);

			if (ret) {
				dect_mac_error("Cannot store associated PT %u: %d",
					       long_rd_id, ret);
			} else {
				dect_phy_mac_ft_assoc_peer_capability_set(
					long_rd_id, &ra_resp_tx.association_peer_capability,
					ra_resp_tx.association_nonce_waived);
				if (request->control_present) {
					dect_phy_mac_ft_assoc_pt_ul_period_set(
						long_rd_id,
						dect_phy_mac_ul_period_ms(
							request->control.ul_period));
				}
				ret = dect_phy_mac_ft_assoc_mode_update(long_rd_id, short_rd_id,
								       request);
				if (ret) {
					dect_mac_warn("Cannot record child %u operating mode: %d",
						      long_rd_id, ret);
				}
			}
		}
		if (logical == DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE ||
		    (DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(logical) &&
		     !(ra_resp_tx.pending && ra_resp_tx.submitted &&
		       params->handle == ra_resp_tx.tx_op.handle))) {
			completion.handle = logical;
		}
	}
	if (beacon_data.reservation &&
	    DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(completion.handle)) {
		dect_phy_mac_radio_rx_shorten(beacon_data.reservation, params->handle,
					      params->time);
	}
	dect_phy_mac_cluster_beacon_ra_op_complete(&completion, params->handle);
}

static void dect_phy_mac_cluster_beacon_direct_state_reset(void)
{
	atomic_set(&cluster_rach_scheduler_inflight, 0);
	if (ra_resp_tx.pending) {
		dect_phy_mac_cluster_beacon_ra_resp_failed();
	}
	ra_resp_tx.pending = false;
	ra_resp_tx.submitted = false;
	ra_resp_tx.peer_mcs_update = false;
	ra_resp_tx.peer_mcs_update_reserved = false;
	ra_resp_tx.tx_occasion_peer = 0;
	ra_resp_tx.release_handle = 0;
	k_spinlock_key_t key = k_spin_lock(&ra_rx_restart.lock);

	ra_rx_restart.ongoing = false;
	ra_rx_restart.handle = 0;
	ra_rx_restart.busy_until = 0;
	ra_rx_restart.recovery_window_end = 0;
	ra_rx_restart.recovery_retried = false;
	ra_rx_restart.recovery_sequence = 0;
	k_spin_unlock(&ra_rx_restart.lock, key);
}

static int dect_phy_mac_cluster_beacon_ra_resp_submit(void)
{
	int ret;

	ra_resp_tx.submitted = true;
	if (!beacon_data.running ||
	    (ra_resp_tx.release_handle &&
	     !dect_phy_mac_ft_assoc_release_is_current(ra_resp_tx.release_handle))) {
		ra_resp_tx.pending = false;
		ra_resp_tx.submitted = false;
		ret = -ESHUTDOWN;
		dect_phy_mac_cluster_beacon_ra_resp_failed();
		goto recover;
	}
	/* Response encoding took time since the request was received */
	ra_response_timing.startup = dect_phy_ctrl_modem_latency_for_next_op_get(true);
	ra_response_timing.rx_stop = dect_phy_ctrl_modem_latency_rx_stop_get();
	ra_response_timing.lbt = ra_resp_tx.tx_op.lbt_period;
	uint64_t earliest =
		dect_phy_mac_cluster_beacon_ra_resp_earliest_get(ra_resp_tx.tx_op.lbt_period);

	ra_resp_tx.tx_op.start_time = MAX(ra_resp_tx.tx_op.start_time, earliest);
	ra_response_timing.start = ra_resp_tx.tx_op.start_time;
	uint64_t end = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op);

	ra_response_timing.end = end;
	if (end > ra_resp_tx.window_end) {
		dect_mac_warn("RA response misses advertised deadline by %llu us; not submitted",
			     ((end - ra_resp_tx.window_end) * 1000) /
				     NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ);
		dect_phy_mac_cluster_beacon_ra_resp_failed();
		dect_phy_mac_cluster_beacon_ra_response_timing_report(-ETIME);
		ra_resp_tx.pending = false;
		ra_resp_tx.submitted = false;
		ret = -ETIME;
		goto recover;
	}
	dect_phy_mac_cluster_beacon_ra_rx_busy_set(&ra_resp_tx.tx_op);
	ret = dect_phy_mac_cluster_beacon_direct_tx(&ra_resp_tx.tx_op, false);
	if (ret) {
		dect_phy_mac_cluster_beacon_ra_resp_failed();
		dect_phy_mac_cluster_beacon_ra_response_timing_report(ret);
	}
	if (ret) {
		ra_resp_tx.pending = false;
		ra_resp_tx.submitted = false;
	}
recover:
	if (ret) {
		dect_phy_mac_cluster_beacon_ra_rx_restart(ra_resp_tx.request_time,
			dect_app_modem_time_now() +
				dect_phy_ctrl_modem_latency_rx_to_rx_idle_get() +
				US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
	}
	return ret;
}

/* Called from the PDC callback of the semi-continuous RA RX, which the modem stops after the
 * request PDC: the response TX and the RA RX restart after it are queued right away, without
 * a cancellation.
 */
static int dect_phy_mac_cluster_beacon_ra_resp_tx_typed(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	struct nrf_modem_dect_phy_tx_params *tx_op,
	enum dect_phy_mac_ra_response_type response_type)
{
	uint32_t rx_handle = rcv_params->rx_status.handle;
	uint64_t request_end;
	k_spinlock_key_t key;
	int ret;

	if (!dect_phy_mac_cluster_beacon_ra_rx_owned(rx_handle)) {
		dect_mac_error("Response received outside an owned cluster RX");
		return -EINVAL;
	}
	if (ra_resp_tx.pending) {
		return -EBUSY;
	}
	request_end = dect_phy_mac_cluster_beacon_ra_req_end_get(rcv_params);
	if (beacon_data.reservation) {
		dect_phy_mac_radio_rx_shorten(beacon_data.reservation, rx_handle, request_end);
	}
	key = k_spin_lock(&ra_rx_restart.lock);
	if (ra_rx_restart.ongoing && ra_rx_restart.handle == rx_handle) {
		/* This restarted RX stopped at the request: its completion is ignored */
		ra_rx_restart.ongoing = false;
	}
	k_spin_unlock(&ra_rx_restart.lock, key);

	memcpy(ra_resp_tx.data, tx_op->data, tx_op->data_size);
	ra_resp_tx.phy_header = *tx_op->phy_header;
	ra_resp_tx.tx_op = *tx_op;
	ra_resp_tx.release_handle = DECT_PHY_MAC_CHILD_RELEASE_HANDLE_IN_RANGE(tx_op->handle) ?
					   tx_op->handle : 0;
	ra_resp_tx.harq_handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(tx_op->handle) ?
					tx_op->handle : 0;
	ra_resp_tx.tx_op.data = ra_resp_tx.data;
	ra_resp_tx.tx_op.phy_header = &ra_resp_tx.phy_header;
	ra_resp_tx.rx_handle = rx_handle;
	ra_resp_tx.request_time = rcv_params->time;
	ra_resp_tx.window_end = dect_phy_mac_cluster_beacon_ra_resp_window_end(rcv_params);
	ra_resp_tx.submitted = false;
	ra_resp_tx.association = false;
	ra_resp_tx.pending = true;
	ra_response_handled_cycles = k_cycle_get_32();
	ra_response_timing = (struct dect_phy_mac_ra_response_timing) {
		.handle = tx_op->handle,
		.association = tx_op->handle == DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
		.type = response_type,
		.rx_handle = rx_handle,
		.request_time = rcv_params->time,
		.handled = dect_app_modem_time_now(),
		.original_start = tx_op->start_time,
		.request_end = request_end,
		.window_end = ra_resp_tx.window_end,
		.pdc_received = ra_pdc_received,
		.pdc_decoded = ra_pdc_decoded,
	};

	ret = dect_phy_mac_cluster_beacon_ra_resp_submit();
	if (ret) {
		return ret;
	}
	/* Continue the RA RX right after the response, as after a HARQ response */
	dect_phy_mac_cluster_beacon_ra_rx_restart(rcv_params->time, 0);
	return 0;
}

static int dect_phy_mac_cluster_beacon_ra_resp_tx(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	struct nrf_modem_dect_phy_tx_params *tx_op)
{
	return dect_phy_mac_cluster_beacon_ra_resp_tx_typed(
		rcv_params, tx_op, DECT_PHY_MAC_RA_RESPONSE_DATA);
}

/**************************************************************************************************/

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* HARQ response without data: 1 slot (packet length 0) at MCS 0, 17 bytes */
#define HARQ_RESP_PACKET_LENGTH 0
#define HARQ_RESP_MCS		0
#define HARQ_RESP_MAX_LEN	17

/* Secured HARQ responses without data, one per PT. The HARQ prepare worker secures them so that
 * the PCC callback only copies one. Allocated on first use and then reused.
 */
struct harq_padding {
	uint32_t pt_long_rd_id;
	struct dect_phy_mac_security_tx_stamp stamp;
	uint8_t length;
	uint8_t pdu[HARQ_RESP_MAX_LEN];
};

static struct harq_padding *harq_paddings[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
static struct k_spinlock harq_padding_lock;

/* MAC PDU of the HARQ response without data, padded to the full length before security */
static int dect_phy_mac_cluster_beacon_harq_resp_padding_encode(uint8_t **target_ptr)
{
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_PDU,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_PDU,
		.reset = 0,
		.seq_nbr = beacon_data.tx_seq_nbr++,
	};
	uint8_t *pdu_ptr = *target_ptr;
	sys_dlist_t sdu_list;
	int total_byte_count =
		dect_common_utils_slots_in_bytes(HARQ_RESP_PACKET_LENGTH, HARQ_RESP_MCS);
	int err;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	if (total_byte_count > HARQ_RESP_MAX_LEN ||
	    total_byte_count < (pdu_ptr - *target_ptr) + dect_phy_mac_security_overhead()) {
		return -EINVAL;
	}
	sys_dlist_init(&sdu_list);
	if (dect_phy_mac_route_upstream_congested()) {
		/* ETSI TS 103 636-4 V2.2.1, clause 6.4.3.13: a Radio Device Status IE from the
		 * FT tells the PT that the FT is not able to process any new MAC PDU for the
		 * given duration. This RD relays the data of the PT to its own parent.
		 */
		dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

		if (sdu) {
			sdu->mux_header.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE;
			sdu->mux_header.ie_type = DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE;
			sdu->mux_header.payload_length = DECT_PHY_MAC_RADIO_DEVICE_STATUS_IE_LEN;
			sdu->message_type = DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE;
			sdu->message.radio_status.status =
				DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL;
			sdu->message.radio_status.duration =
				dect_phy_mac_pdu_radio_device_status_duration_code(
					CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HOLD_MS);
			sys_dlist_append(&sdu_list, &sdu->dnode);
			pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);
			dect_phy_mac_route_flow_control_sent();
		}
	}
	err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list,
		total_byte_count - (pdu_ptr - *target_ptr) - dect_phy_mac_security_overhead());
	if (err) {
		return err;
	}
	*target_ptr = pdu_ptr;
	return 0;
}

/* Copies the prepared response of the PT if it is still the next secured PDU to the PT */
static int dect_phy_mac_cluster_beacon_harq_padding_take(uint32_t pt_long_rd_id,
							 uint8_t **target_ptr)
{
	k_spinlock_key_t key = k_spin_lock(&harq_padding_lock);
	int ret = -ENOENT;

	for (int i = 0; i < ARRAY_SIZE(harq_paddings); i++) {
		struct harq_padding *entry = harq_paddings[i];

		if (!entry || entry->pt_long_rd_id != pt_long_rd_id || !entry->length) {
			continue;
		}
		if (dect_phy_mac_security_tx_is_latest(pt_long_rd_id, &entry->stamp)) {
			memcpy(*target_ptr, entry->pdu, entry->length);
			*target_ptr += entry->length;
			ret = 0;
		} else {
			ret = -ESTALE;
		}
		entry->length = 0;
		break;
	}
	k_spin_unlock(&harq_padding_lock, key);
	return ret;
}

static bool dect_phy_mac_cluster_beacon_harq_padding_pt_listed(uint32_t pt_long_rd_id,
							       const uint32_t *pt_long_rd_ids,
							       int pt_count)
{
	for (int i = 0; i < pt_count; i++) {
		if (pt_long_rd_ids[i] == pt_long_rd_id) {
			return true;
		}
	}
	return false;
}

/* Called from the HARQ prepare worker after the data of the PT, so that the response is the
 * latest secured PDU to the PT. Only the worker changes the entry pointers.
 */
static void dect_phy_mac_cluster_beacon_harq_padding_refresh(uint32_t pt_long_rd_id,
							     const uint32_t *pt_long_rd_ids,
							     int pt_count)
{
	struct dect_phy_mac_security_tx_stamp stamp;
	uint8_t pdu[HARQ_RESP_MAX_LEN];
	uint8_t *pdu_ptr = pdu;
	struct harq_padding *entry = NULL;
	int free_index = -1;
	k_spinlock_key_t key;
	int ret;

	if (!dect_phy_mac_security_enabled()) {
		return;
	}
	for (int i = 0; i < ARRAY_SIZE(harq_paddings); i++) {
		if (harq_paddings[i] && harq_paddings[i]->pt_long_rd_id == pt_long_rd_id) {
			entry = harq_paddings[i];
			break;
		}
		if (free_index < 0 &&
		    (!harq_paddings[i] ||
		     !dect_phy_mac_cluster_beacon_harq_padding_pt_listed(
			     harq_paddings[i]->pt_long_rd_id, pt_long_rd_ids, pt_count))) {
			free_index = i;
		}
	}
	if (entry) {
		key = k_spin_lock(&harq_padding_lock);
		bool latest = entry->length &&
			      dect_phy_mac_security_tx_is_latest(pt_long_rd_id, &entry->stamp);

		k_spin_unlock(&harq_padding_lock, key);
		if (latest) {
			return;
		}
	} else if (free_index < 0) {
		return;
	} else if (harq_paddings[free_index]) {
		entry = harq_paddings[free_index];
	} else {
		entry = dect_phy_mac_mem_calloc(1, sizeof(*entry));
		if (!entry) {
			return;
		}
		key = k_spin_lock(&harq_padding_lock);
		harq_paddings[free_index] = entry;
		k_spin_unlock(&harq_padding_lock, key);
	}

	ret = dect_phy_mac_cluster_beacon_harq_resp_padding_encode(&pdu_ptr);
	if (!ret) {
		ret = dect_phy_mac_security_tx_prepare(pt_long_rd_id, pdu, &pdu_ptr, &stamp);
	}
	key = k_spin_lock(&harq_padding_lock);
	entry->pt_long_rd_id = pt_long_rd_id;
	entry->length = 0;
	if (!ret) {
		entry->stamp = stamp;
		memcpy(entry->pdu, pdu, pdu_ptr - pdu);
		entry->length = pdu_ptr - pdu;
	}
	k_spin_unlock(&harq_padding_lock, key);
}

/* HARQ response without data: the PHY header carries the HARQ feedback */
static int dect_phy_mac_cluster_beacon_harq_resp_pdu_encode(
	const struct dect_phy_header_type2_format0_t *rx_header, uint32_t pt_long_rd_id,
	uint8_t **target_ptr, /* In/Out */
	union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = HARQ_RESP_PACKET_LENGTH,
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001,
		.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = HARQ_RESP_MCS,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			beacon_data.start_params.cluster_max_tx_power_dbm),
		.receiver_identity_hi = rx_header->transmitter_identity_hi,
		.receiver_identity_lo = rx_header->transmitter_identity_lo,
		.feedback.format1.format = 1,
		.feedback.format1.harq_process_number0 = rx_header->df_harq_process_number,
		.feedback.format1.transmission_feedback0 = 0, /* ACK or NACK set by the modem */
		.feedback.format1.buffer_status = 0,
		.feedback.format1.CQI = 1,
	};
	uint8_t *pdu_ptr = *target_ptr;
	int err;

	if (dect_phy_mac_security_enabled()) {
		/* Prepares the response for the next time, used now or not */
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
		if (dect_phy_mac_cluster_beacon_harq_padding_take(pt_long_rd_id, &pdu_ptr)) {
			err = dect_phy_mac_cluster_beacon_harq_resp_padding_encode(&pdu_ptr);
			if (!err) {
				err = dect_phy_mac_security_tx(pt_long_rd_id, *target_ptr,
							       &pdu_ptr, false, false);
			}
			if (err) {
				return err;
			}
		}
	} else {
		err = dect_phy_mac_cluster_beacon_harq_resp_padding_encode(&pdu_ptr);
		if (err) {
			return err;
		}
	}
	*target_ptr = pdu_ptr;
	memcpy(out_phy_header, &header, sizeof(out_phy_header->type_2));

	return 0;
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_HARQ */

/**************************************************************************************************/

static atomic_t association_req_count;
static atomic_t association_fail_count;

void dect_phy_mac_cluster_beacon_association_stats_get(uint32_t *requests, uint32_t *failures)
{
	*requests = atomic_get(&association_req_count);
	*failures = atomic_get(&association_fail_count);
}

void dect_phy_mac_cluster_beacon_association_req_handle(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_req_t *association_req,
	const dect_phy_mac_rd_capability_ie_t *capability)
{
	if (!beacon_data.running) {
		printk("Beacon not running and received Association Req from %u (0x%04x)\n",
		       common_header->transmitter_id, common_header->transmitter_id);
		return;
	}
	if (!dect_phy_mac_cluster_beacon_ra_rx_owned(rcv_params->rx_status.handle)) {
		/* No response window: the child retries in a later RA window */
		return;
	}
	atomic_inc(&association_req_count);

	union nrf_modem_dect_phy_hdr phy_header;
	int ret;
	uint8_t slot_count = 0;
	uint8_t encoded_data_to_send2[DECT_DATA_MAX_LEN];
	uint8_t *pdu_ptr = encoded_data_to_send2;

	memset(encoded_data_to_send2, 0, DECT_DATA_MAX_LEN);
	bool mode_change = association_req->setup_cause ==
		DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE;
	bool stopping = dect_phy_mac_mesh_stopping();
	bool accepted = !stopping;
	bool peer_mcs_update_reserved = false;
	uint8_t peer_max_mcs = capability ? capability->max_mcs : 0;
	uint32_t peer_long_rd_id = common_header->transmitter_id;
	uint16_t peer_short_rd_id = rcv_params->last_received_pcc_transmitter_short_rd_id;
	int conflict = stopping ? 0 :
		dect_phy_mac_rd_id_association_check(peer_long_rd_id, peer_short_rd_id);
	uint8_t reject_cause = DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_OTHER;
	bool nonce_waived = false;
	uint8_t local_harq = dect_phy_mac_capability_local_harq_limit();
	uint8_t harq_tx = MIN(MIN(local_harq, dect_phy_mac_capability_peer_harq_limit(capability)),
			      MAX(1, association_req->harq_rx_process_count));
	uint8_t harq_rx = MIN(local_harq, MAX(1, association_req->harq_tx_process_count));

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) &&
	    dect_phy_mac_ft_assoc_pt_is_associated(peer_long_rd_id)) {
		/* A count change during reassociation would invalidate outstanding traffic. */
		dect_phy_mac_harq_peer_limits_get(peer_long_rd_id, &harq_tx, &harq_rx);
		if (harq_tx > MAX(1, association_req->harq_rx_process_count) ||
		    harq_rx > MAX(1, association_req->harq_tx_process_count) ||
		    harq_tx > dect_phy_mac_capability_peer_harq_limit(capability)) {
			accepted = false;
			dect_mac_warn("Child %u must release before reducing HARQ counts",
				      peer_long_rd_id);
		}
	}

	if (stopping) {
		ret = -ESHUTDOWN;
		dect_mac_warn("Reject association request from child %u during Mesh shutdown",
			      common_header->transmitter_id);
	} else if (conflict) {
		accepted = false;
		if (conflict == -EADDRINUSE) {
			/* TS 103 636-4 V2.2.1, clause 5.8.5 and Table 6.4.2.5-2 */
			reject_cause = DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_CONFLICTED_SHORT_ID;
		}
		dect_mac_warn("Reject association request from child %u: %s %u in use",
			      peer_long_rd_id,
			      conflict == -EADDRINUSE ? "short RD ID" : "local long RD ID",
			      conflict == -EADDRINUSE ? peer_short_rd_id : peer_long_rd_id);
	} else if (!mode_change &&
		   !dect_phy_mac_cluster_beacon_association_nonce_ok(association_req, capability,
								      &nonce_waived)) {
		/* TS 103 636-4 V2.2.1, clause 5.8.5: the Beacon Nonce has to match a beacon
		 * that this FT sent, and the rejection cause should be the security error.
		 */
		accepted = false;
		reject_cause = DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_SECURITY_ERROR;
		dect_mac_warn("Reject association request from child %u: Beacon Nonce %s",
			      peer_long_rd_id,
			      association_req->token_present ? "mismatch" : "missing");
	} else if (!dect_phy_mac_capability_supports_dlc_service_1(capability)) {
		accepted = false;
		dect_mac_warn("Reject association request from child %u: DLC service 1 unsupported",
			      common_header->transmitter_id);
	} else if (!mode_change && !dect_phy_mac_ft_assoc_pt_add_allowed(peer_long_rd_id)) {
		accepted = false;
		/* Local admission limit; reject encoding: TS 103 636-4 V2.2.1, Table 6.4.2.5-2. */
		reject_cause = DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_NO_HW_CAPACITY;
		dect_mac_warn("Reject association request from child %u: child limit reached",
			      peer_long_rd_id);
	} else if (mode_change && association_req->flow_count) {
		ret = -EINVAL;
		accepted = false;
		dect_mac_warn("Reject operating-mode update from child %u: %d",
			      common_header->transmitter_id, ret);
	}
	if (accepted && !mode_change && nonce_waived) {
		dect_mac_warn("Accept association request from child %u without a Beacon Nonce: "
			      "Release %u peer", peer_long_rd_id, capability->release);
	}
	if (accepted) {
		ret = dect_phy_mac_ft_assoc_peer_mcs_update_begin(
			peer_long_rd_id, peer_max_mcs);
		if (ret < 0) {
			accepted = false;
			dect_mac_warn("Reject association update from child %u: MCS limit cannot "
				      "be lowered while HARQ is active",
				      common_header->transmitter_id);
		} else {
			peer_mcs_update_reserved = ret > 0;
		}
	}
	if (accepted && mode_change) {
		ret = dect_phy_mac_ft_assoc_mode_update(common_header->transmitter_id,
			rcv_params->last_received_pcc_transmitter_short_rd_id, association_req);
		accepted = ret == 0;
		if (!accepted) {
			dect_mac_warn("Reject operating-mode update from child %u: %d",
				  common_header->transmitter_id, ret);
			if (peer_mcs_update_reserved) {
				dect_phy_mac_ft_assoc_peer_mcs_update_cancel(peer_long_rd_id);
				peer_mcs_update_reserved = false;
			}
		}
	}

	if (!accepted) {
		atomic_inc(&association_fail_count);
	}
	/* Encode response PDU to be sent */
	ret = dect_phy_mac_cluster_beacon_association_resp_pdu_encode(
		rcv_params, common_header, association_req, peer_long_rd_id, &pdu_ptr,
		&phy_header, accepted,
		capability ? capability->max_mcs : 0, reject_cause, harq_tx, harq_rx,
		capability && capability->operating_mode ==
			DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_AND_FT);
	if (ret < 0) {
		if (accepted) {
			atomic_inc(&association_fail_count);
		}
		if (peer_mcs_update_reserved) {
			dect_phy_mac_ft_assoc_peer_mcs_update_cancel(peer_long_rd_id);
		}
		return;
	}
	slot_count = ret + 1;
	uint16_t encoded_pdu_length = pdu_ptr - encoded_data_to_send2;

	/* Schedule association response*/
	uint64_t resp_start_time =
		dect_phy_mac_cluster_beacon_ra_resp_start_time_get(rcv_params);

	struct nrf_modem_dect_phy_tx_params tx_op; /* We need toi bypass scheduler */
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	tx_op.bs_cqi = NRF_MODEM_DECT_PHY_BS_CQI_NOT_USED;
	tx_op.carrier = beacon_data.start_params.beacon_channel;
	tx_op.data_size = encoded_pdu_length;
	tx_op.data = encoded_data_to_send2;
	tx_op.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	tx_op.lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	tx_op.network_id = current_settings->common.network_id;
	tx_op.phy_header = &phy_header;
	tx_op.phy_type = DECT_PHY_HEADER_TYPE2;
	tx_op.handle = DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE;
	tx_op.start_time = resp_start_time;
	ret = dect_phy_mac_cluster_beacon_ra_resp_tx_typed(
		rcv_params, &tx_op,
		mode_change ? DECT_PHY_MAC_RA_RESPONSE_MODE_UPDATE :
			      DECT_PHY_MAC_RA_RESPONSE_ASSOCIATION);
	if (ret) {
		if (accepted) {
			atomic_inc(&association_fail_count);
		}
		if (peer_mcs_update_reserved) {
			dect_phy_mac_ft_assoc_peer_mcs_update_cancel(peer_long_rd_id);
		}
		printk("(%s): RA response TX failed %d (handle %d)\n", (__func__), ret,
		       tx_op.handle);
		return;
	}

	ra_resp_tx.peer_mcs_update = accepted;
	ra_resp_tx.peer_mcs_update_reserved = peer_mcs_update_reserved;
	ra_resp_tx.peer_max_mcs = peer_max_mcs;
	ra_resp_tx.peer_mcs_long_rd_id = peer_long_rd_id;
	ra_resp_tx.peer_mcs_short_rd_id = peer_short_rd_id;

	if (mode_change || !accepted) {
		return;
	}
	ra_resp_tx.association_long_rd_id = common_header->transmitter_id;
	ra_resp_tx.association_short_rd_id = rcv_params->last_received_pcc_transmitter_short_rd_id;
	ra_resp_tx.association_request = *association_req;
	/* Accepted requests carry the RD Capability IE (DLC service 1 check above). */
	ra_resp_tx.association_peer_mesh = capability->mesh;
	ra_resp_tx.association_peer_capability = *capability;
	ra_resp_tx.association_nonce_waived = nonce_waived;
	ra_resp_tx.association_harq_tx = harq_tx;
	ra_resp_tx.association_harq_rx = harq_rx;
	ra_resp_tx.association = true;
}

/**************************************************************************************************/

static int dect_phy_mac_cluster_beacon_tx_data_pdu_encode(
	uint32_t pt_long_rd_id, struct dect_phy_mac_ft_assoc_tx_info *tx_info,
	sys_dlist_t *sdu_list, uint8_t **target_ptr, /* In/Out */
	union nrf_modem_dect_phy_hdr *out_phy_header, bool release)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 1, /* calculated later based on needs */
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = tx_info->mcs,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			MIN(tx_info->tx_power_dbm,
			    beacon_data.start_params.cluster_max_tx_power_dbm)),
		.receiver_identity_hi = (uint8_t)(tx_info->short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(tx_info->short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_PDU,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_PDU,
		.reset = 0,
		.seq_nbr = beacon_data.tx_seq_nbr++,
	};
	uint8_t *pdu_ptr = *target_ptr;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);
	if (release) {
		dect_phy_mac_mux_header_t mux = {
			.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
			.ie_type = DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL,
			.payload_length = DECT_PHY_MAC_ASSOCIATION_REL_LEN,
		};
		dect_phy_mac_association_rel_t rel = {
			.rel_cause = tx_info->release_cause,
		};

		pdu_ptr = dect_phy_mac_mux_header_header_encode(&mux, pdu_ptr);
		pdu_ptr = dect_phy_mac_pdu_sdu_association_rel_encode(&rel, pdu_ptr);
	} else {
		pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, sdu_list);
	}

	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length, header.packet_length_type, header.df_mcs);
	if (header.packet_length < 0) {
		return -EINVAL;
	}
	int16_t total_byte_count =
		dect_common_utils_slots_in_bytes(header.packet_length, header.df_mcs);

	if (total_byte_count <= 0) {
		return -EINVAL;
	}
	int16_t padding_need = total_byte_count - encoded_pdu_length;
	int err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, sdu_list, padding_need);

	if (err) {
		printk("(%s): Failed to add padding: err %d (continue)\n", __func__, err);
	}

	err = dect_phy_mac_security_tx_epoch(pt_long_rd_id, *target_ptr, &pdu_ptr, false, false,
					    &tx_info->security_epoch);
	if (err) {
		if (err != -EAGAIN) {
			dect_mac_error("Cannot secure FT data PDU: %d", err);
		}
		return err;
	}
	*target_ptr = pdu_ptr;
	memcpy(out_phy_header, &header, sizeof(out_phy_header->type_2));

	return header.packet_length;
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* The downlink data of a PT in the scheduled access burst mode goes without HARQ and without a
 * request of the PT: the FT sends one PDU in the downlink part of each place of the PT, as far as
 * the downlink part is long, and the PT receives in it. The PDUs are scheduled ahead like the
 * PDUs of the uplink burst, and are not repeated.
 */
#define CLUSTER_SA_DL_PERIOD_MS 10
#define CLUSTER_SA_DL_HORIZON_MS 40
/* Extra scheduling lead when Mode 1 is active so software AES-128 CTR/CMAC finishes before the
 * scheduler dispatches the downlink burst PDU to the modem.
 */
#define CLUSTER_SA_DL_SEC_LEAD_MS 8
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL
#define CLUSTER_SA_DL_FC_HOLD_MS CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HOLD_MS
#else
#define CLUSTER_SA_DL_FC_HOLD_MS 0
#endif

static struct {
	/* Start of the last downlink PDU that was scheduled in a place of a PT of the table */
	uint64_t last[DECT_PHY_MAC_SA_MAX_DEVICES][DECT_PHY_MAC_SA_MAX_PLACES];
	/* ETSI TS 103 636-4 V2.2.1, clause 6.4.3.13: per-PT flow control state in burst mode */
	bool fc_held[DECT_PHY_MAC_SA_MAX_DEVICES];
	int64_t fc_sent_ms[DECT_PHY_MAC_SA_MAX_DEVICES];
	uint32_t next_handle;
	uint32_t pdus;
	uint32_t failures;
} cluster_sa_dl;

static void cluster_sa_dl_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(cluster_sa_dl_work, cluster_sa_dl_work_handler);

/* True when the data of the PT goes in its downlink places: the burst mode, the PT has been
 * told its places, and no Resource Allocation IE or HARQ DL PDU is still waiting for HARQ
 * delivery.
 */
static bool cluster_sa_dl_burst_pt(uint32_t pt_long_rd_id)
{
	const struct dect_phy_mac_sa_entry *entry;

	if (!dect_phy_mac_sa_burst_enabled() ||
	    dect_phy_mac_ft_assoc_pt_harq_dl_pending(pt_long_rd_id)) {
		return false;
	}
	entry = dect_phy_mac_sa_table_get(pt_long_rd_id);

	return entry && entry->allocated && entry->announced && entry->place_count;
}

/* The start of the downlink part of the first occurrence of the place that is not before
 * min_start. Occurrences are in the frames of the cycle up to the validity of the RA resource.
 */
static bool cluster_sa_dl_occurrence_get(const struct dect_phy_mac_sa_place *place,
					 uint64_t min_start, uint64_t *start)
{
	uint32_t interval_ms = cluster_beacon_interval_ms(
		beacon_data.start_params.beacon_interval_ms);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t cycle = MS_TO_MODEM_TICKS(interval_ms);
	uint64_t period = (uint64_t)place->service.period_frames * frame;
	uint64_t base = beacon_data.last_tx_frame_time;
	uint16_t last_frame = cluster_sa_last_frame(interval_ms);

	if (!base || !period || !cycle || place->alloc.first_frame > last_frame) {
		return false;
	}
	/* dect_phy_mac_cluster_beacon_to_mdm_cb updates last_tx_frame_time when the next beacon is
	 * submitted to the modem (up to half a beacon period before it transmits), so step back
	 * into the active cycle when base is ahead of min_start.
	 */
	while (base > min_start && base >= cycle) {
		base -= cycle;
	}
	while (base + cycle <= min_start) {
		base += cycle;
	}
	for (int c = 0; c < 2; c++, base += cycle) {
		uint64_t first = base + place->alloc.first_frame * frame +
				 place->alloc.dl_start_slot * slot;
		uint64_t t = first;

		if (t < min_start) {
			t += DIV_ROUND_UP(min_start - t, period) * period;
		}
		if (place->alloc.first_frame + (t - first) / frame <= last_frame) {
			*start = t;
			return true;
		}
	}

	return false;
}

/* Appends a 1-byte Radio Device Status IE (ETSI TS 103 636-4 V2.2.1, clause 6.4.3.13,
 * Figure 6.4.3.13-1 and Table 6.4.3.13-1) to sdu_list.
 */
static bool cluster_sa_dl_fc_ie_append(sys_dlist_t *sdu_list, uint8_t status)
{
	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	if (!sdu) {
		return false;
	}
	sdu->mux_header.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE;
	sdu->mux_header.ie_type = DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE;
	sdu->mux_header.payload_length = DECT_PHY_MAC_RADIO_DEVICE_STATUS_IE_LEN;
	sdu->message_type = DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE;
	sdu->message.radio_status.status = status;
	sdu->message.radio_status.duration =
		(status == DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL) ?
			dect_phy_mac_pdu_radio_device_status_duration_code(
				CLUSTER_SA_DL_FC_HOLD_MS) :
			0;
	sys_dlist_append(sdu_list, &sdu->dnode);
	return true;
}

/* Takes the data of the PT that fits the downlink part and schedules it to start at start.
 * When fc_status is non-zero, carries a Radio Device Status IE (piggybacked on user data or
 * sent as a standalone 1-slot PDU when no data is queued) per ETSI TS 103 636-4 V2.2.1,
 * clause 6.4.3.13.
 */
static int cluster_sa_dl_pdu_send(uint32_t pt_long_rd_id, const struct dect_phy_mac_sa_place *place,
				  uint64_t start, uint8_t fc_status, bool *fc_sent)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item;
	struct dect_phy_mac_ft_assoc_tx_info tx_info = {0};
	union nrf_modem_dect_phy_hdr phy_header;
	uint16_t header_overhead;
	bool has_data = false;
	bool fc_appended = false;
	sys_dlist_t sdu_list;
	uint8_t *buf;
	uint8_t *pdu_ptr;
	int ret;

	*fc_sent = false;
	/* Do not pop SDUs from the PT TX queue while the security TX counter gate holds TX back
	 * for an in-flight HARQ control PDU.
	 */
	if (dect_phy_mac_security_tx_draining(pt_long_rd_id)) {
		return -EAGAIN;
	}
	item = dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);
	if (!item) {
		return -ENOMEM;
	}
	sys_dlist_init(&sdu_list);
	header_overhead = DECT_PHY_MAC_PDU_HEADER_SIZE + dect_phy_mac_security_overhead() +
			  (fc_status ? (1 + DECT_PHY_MAC_RADIO_DEVICE_STATUS_IE_LEN) : 0);
	ret = dect_phy_mac_ft_assoc_tx_occasion(pt_long_rd_id, place->service.dl_slots,
						header_overhead, &tx_info, &sdu_list);
	if (ret < 0) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		return ret;
	}
	if (ret > 0) {
		has_data = true;
		if (fc_status) {
			fc_appended = cluster_sa_dl_fc_ie_append(&sdu_list, fc_status);
		}
	} else if (fc_status) {
		ret = dect_phy_mac_ft_assoc_tx_info_get(pt_long_rd_id, &tx_info);
		if (ret < 0) {
			dect_phy_api_scheduler_list_item_dealloc(item);
			return ret;
		}
		fc_appended = cluster_sa_dl_fc_ie_append(&sdu_list, fc_status);
		if (!fc_appended) {
			dect_phy_api_scheduler_list_item_dealloc(item);
			return -ENOMEM;
		}
	} else {
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -ENODATA;
	}
	buf = item->sched_config.tx.encoded_payload_pdu;
	memset(buf, 0, item->sched_config.tx.payload_buffer_capacity);
	pdu_ptr = buf;
	ret = dect_phy_mac_cluster_beacon_tx_data_pdu_encode(pt_long_rd_id, &tx_info, &sdu_list,
							     &pdu_ptr, &phy_header, false);
	if (has_data) {
		dect_phy_mac_ft_assoc_tx_occasion_complete(pt_long_rd_id);
	}
	if (ret < 0) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		return ret;
	}
	conf->address_info.network_id = current_settings->common.network_id;
	conf->address_info.transmitter_long_rd_id = current_settings->common.transmitter_id;
	conf->address_info.receiver_long_rd_id = pt_long_rd_id;
	conf->security_epoch = tx_info.security_epoch;
	conf->cb_op_completed = NULL;
	conf->channel = beacon_data.start_params.beacon_channel;
	conf->frame_time = start;
	conf->start_slot = 0;
	conf->interval_mdm_ticks = 0;
	conf->length_slots = ret + 1;
	conf->length_subslots = 0;
	conf->tx.phy_lbt_period = 0;
	conf->tx.phy_lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	conf->tx.harq_feedback_requested = false;
	conf->tx.encoded_payload_pdu_size = pdu_ptr - buf;
	conf->tx.header_type = DECT_PHY_HEADER_TYPE2;
	memcpy(&conf->tx.phy_header.type_2, &phy_header.type_2, sizeof(phy_header.type_2));
	item->priority = DECT_PRIORITY0_FORCE_TX;
	item->phy_op_handle = dect_phy_ops_handle_next(&cluster_sa_dl.next_handle,
						       DECT_PHY_MAC_SA_DL_TX_HANDLE_START,
						       DECT_PHY_MAC_SA_DL_TX_HANDLE_END);
	dect_phy_mac_cluster_beacon_radio_bind(conf);
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -EBUSY;
	}
	*fc_sent = fc_appended;
	dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_PDUS, 1);
	dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_SLOTS, conf->length_slots);
	dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_BYTES,
				       conf->tx.encoded_payload_pdu_size);

	return 0;
}

static void cluster_sa_dl_work_handler(struct k_work *work)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	bool congested = dect_phy_mac_route_upstream_congested();
	int64_t now_ms = k_uptime_get();
	int64_t fc_refresh_ms = MAX(CLUSTER_SA_DL_FC_HOLD_MS / 2, 1);
	uint64_t sec_lead = dect_phy_mac_security_enabled() ?
		MS_TO_MODEM_TICKS(CLUSTER_SA_DL_SEC_LEAD_MS) : 0;

	ARG_UNUSED(work);
	if (!beacon_data.running || !dect_phy_mac_sa_burst_enabled() ||
	    !beacon_data.last_tx_frame_time) {
		return;
	}
	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);

		if (!entry) {
			break;
		}
		if (!cluster_sa_dl_burst_pt(entry->long_rd_id)) {
			cluster_sa_dl.fc_held[i] = false;
			continue;
		}
		while (true) {
			uint64_t now = dect_app_modem_time_now();
			uint64_t earliest = now +
				dect_phy_ctrl_modem_latency_for_next_op_get(true) +
				US_TO_MODEM_TICKS(settings->scheduler.scheduling_delay_us) +
				sec_lead;
			uint64_t horizon = now + MS_TO_MODEM_TICKS(CLUSTER_SA_DL_HORIZON_MS);
			int best_p = -1;
			uint64_t best_start = UINT64_MAX;
			uint8_t fc_status = 0;
			bool fc_sent = false;
			int err;

			/* Schedule occurrences in chronological order across places so security
			 * sequence numbers and DLC segments go on air in order.
			 */
			for (uint8_t p = 0; p < entry->place_count; p++) {
				const struct dect_phy_mac_sa_place *place = &entry->places[p];
				uint64_t min_start = MAX(earliest, cluster_sa_dl.last[i][p] + 1);
				uint64_t start;

				if (!place->service.dl_slots ||
				    !cluster_sa_dl_occurrence_get(place, min_start, &start) ||
				    start > horizon) {
					continue;
				}
				if (start < best_start) {
					best_start = start;
					best_p = p;
				}
			}
			if (best_p < 0) {
				break;
			}
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL)) {
				if (congested &&
				    (!cluster_sa_dl.fc_held[i] ||
				     (now_ms - cluster_sa_dl.fc_sent_ms[i]) >= fc_refresh_ms)) {
					fc_status = DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL;
				} else if (!congested && cluster_sa_dl.fc_held[i]) {
					fc_status = DECT_PHY_MAC_RADIO_DEVICE_STATUS_NORMAL;
				}
			}
			dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_OCCURRENCES, 1);
			err = cluster_sa_dl_pdu_send(entry->long_rd_id, &entry->places[best_p],
						     best_start, fc_status, &fc_sent);
			if (!err) {
				cluster_sa_dl.last[i][best_p] = best_start;
				cluster_sa_dl.pdus++;
				if (fc_sent) {
					cluster_sa_dl.fc_sent_ms[i] = now_ms;
					if (fc_status ==
					    DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL) {
						cluster_sa_dl.fc_held[i] = true;
						dect_phy_mac_route_flow_control_sent();
					} else {
						cluster_sa_dl.fc_held[i] = false;
					}
				}
				if (sec_lead) {
					/* Yield cooperative work queue after software AES so the
					 * scheduler and modem RX threads run between PDUs.
					 */
					k_yield();
				}
			} else if (err == -ENODATA) {
				dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_EMPTY, 1);
				break;
			} else if (err == -EBUSY || err == -ENOMEM || err == -EAGAIN) {
				dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_BUSY, 1);
				break;
			} else {
				dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_FT_DL_ERROR, 1);
				cluster_sa_dl.failures++;
				break;
			}
		}
	}
	(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_sa_dl_work,
					  K_MSEC(CLUSTER_SA_DL_PERIOD_MS));
}

void dect_phy_mac_cluster_beacon_sa_dl_wake(void)
{
	if (!beacon_data.running || !dect_phy_mac_sa_burst_enabled() ||
	    !beacon_data.last_tx_frame_time) {
		return;
	}
	(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_sa_dl_work, K_NO_WAIT);
}

static void cluster_sa_dl_start(void)
{
	if (!dect_phy_mac_sa_burst_enabled()) {
		return;
	}
	memset(cluster_sa_dl.last, 0, sizeof(cluster_sa_dl.last));
	memset(cluster_sa_dl.fc_held, 0, sizeof(cluster_sa_dl.fc_held));
	memset(cluster_sa_dl.fc_sent_ms, 0, sizeof(cluster_sa_dl.fc_sent_ms));
	(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &cluster_sa_dl_work, K_NO_WAIT);
}

static void cluster_sa_dl_stop(void)
{
	(void)k_work_cancel_delayable(&cluster_sa_dl_work);
	memset(cluster_sa_dl.fc_held, 0, sizeof(cluster_sa_dl.fc_held));
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS */

/* Limit unsolicited releases across all PTs, including interleaved requests. */
#define DECT_PHY_MAC_CLUSTER_BEACON_NOT_ASSOC_REL_MS 1000

/* Owned by the serialized modem event callbacks */
static int64_t not_assoc_rel_sent_ms;

static int dect_phy_mac_cluster_beacon_not_assoc_rel_pdu_encode(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	const dect_phy_mac_common_header_t *common_header, uint8_t **target_ptr, /* In/Out */
	union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint16_t pt_short_rd_id = rcv_params->last_received_pcc_transmitter_short_rd_id;
	struct dect_phy_header_type2_format1_t header = {
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF),
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = 0, /* The PHY capability of the PT is not known */
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_link_tx_power_get(
				common_header->transmitter_id,
				beacon_data.start_params.cluster_max_tx_power_dbm)),
		.receiver_identity_hi = (uint8_t)(pt_short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(pt_short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
	};
	dect_phy_mac_common_header_t rel_common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
		.reset = 1,
		.seq_nbr = beacon_data.tx_seq_nbr++,
		.nw_id = current_settings->common.network_id,
		.transmitter_id = current_settings->common.transmitter_id,
		.receiver_id = common_header->transmitter_id,
	};
	dect_phy_mac_mux_header_t mux = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL,
		.payload_length = DECT_PHY_MAC_ASSOCIATION_REL_LEN,
	};
	dect_phy_mac_association_rel_t rel = {
		.rel_cause = DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_ASOCIATED_PT,
	};
	uint8_t *pdu_ptr = *target_ptr;
	sys_dlist_t sdu_list;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&rel_common_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_mux_header_header_encode(&mux, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_sdu_association_rel_encode(&rel, pdu_ptr);

	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr;

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length, header.packet_length_type, header.df_mcs);
	if (header.packet_length < 0) {
		return -EINVAL;
	}
	int16_t total_byte_count =
		dect_common_utils_slots_in_bytes(header.packet_length, header.df_mcs);

	if (total_byte_count <= 0) {
		return -EINVAL;
	}
	sys_dlist_init(&sdu_list);

	int err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list,
						       total_byte_count - encoded_pdu_length);

	if (err) {
		dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__, err);
	}
	*target_ptr = pdu_ptr;
	memcpy(out_phy_header, &header, sizeof(out_phy_header->type_2));

	return 0;
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.8.6 and Table 6.4.2.6-1: an RD can send an Association
 * Release at any time; cause value 10 is "not associated". Project behavior: a Keep Alive from
 * a PT that is not associated with this FT, for example after an FT restart, is answered with
 * this release so that the PT does not keep assuming the association. A PT that uses only the
 * DATA MAC PDU header cannot be answered: that header has no long RD ID.
 */
static void dect_phy_mac_cluster_beacon_not_assoc_rel_tx(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	const dect_phy_mac_common_header_t *common_header)
{
	static uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct nrf_modem_dect_phy_tx_params tx_op;
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t *pdu_ptr = encoded_data_to_send;
	int64_t now_ms = k_uptime_get();
	int ret;

	if (not_assoc_rel_sent_ms != 0 &&
	    now_ms - not_assoc_rel_sent_ms < DECT_PHY_MAC_CLUSTER_BEACON_NOT_ASSOC_REL_MS) {
		return;
	}
	memset(encoded_data_to_send, 0, sizeof(encoded_data_to_send));
	ret = dect_phy_mac_cluster_beacon_not_assoc_rel_pdu_encode(rcv_params, common_header,
								   &pdu_ptr, &phy_header);
	if (ret) {
		dect_mac_error("Cannot encode Association Release for PT %u: %d",
			       common_header->transmitter_id, ret);
		return;
	}
	tx_op.handle = DECT_PHY_MAC_BEACON_TX_DATA_HANDLE;
	tx_op.bs_cqi = NRF_MODEM_DECT_PHY_BS_CQI_NOT_USED;
	tx_op.carrier = beacon_data.start_params.beacon_channel;
	tx_op.data_size = pdu_ptr - encoded_data_to_send;
	tx_op.data = encoded_data_to_send;
	tx_op.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	tx_op.lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	tx_op.network_id = current_settings->common.network_id;
	tx_op.phy_header = &phy_header;
	tx_op.phy_type = DECT_PHY_HEADER_TYPE2;
	tx_op.start_time = dect_phy_mac_cluster_beacon_ra_resp_start_time_get(rcv_params);
	ret = dect_phy_mac_cluster_beacon_ra_resp_tx_typed(
		rcv_params, &tx_op, DECT_PHY_MAC_RA_RESPONSE_KEEP_ALIVE_RELEASE);
	if (ret) {
		dect_mac_warn("Cannot send Association Release to PT %u: %d",
			      common_header->transmitter_id, ret);
		return;
	}
	not_assoc_rel_sent_ms = now_ms ? now_ms : 1;
	dect_mac_print("Keep Alive from PT %u that is not associated: Association Release sent",
		       common_header->transmitter_id);
}

void dect_phy_mac_cluster_beacon_keep_alive_handle(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_type_header_t *type_header,
	dect_phy_mac_common_header_t *common_header)
{
	/* Called from the modem event context: one PDU at a time */
	static uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_ft_assoc_tx_info tx_info;
	struct nrf_modem_dect_phy_tx_params tx_op;
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t *pdu_ptr = encoded_data_to_send;
	uint32_t release_handle = 0;
	sys_dlist_t sdu_list;
	bool tx_occasion_started = false;
	int ret;

	if (!beacon_data.running || type_header->type != DECT_PHY_MAC_HEADER_TYPE_UNICAST ||
	    common_header->receiver_id != current_settings->common.transmitter_id) {
		return;
	}
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) &&
	    dect_phy_mac_harq_rx_is_harq(rcv_params->time)) {
		/* Already responded with the HARQ response from the PCC callback */
		return;
	}

	dect_phy_mac_ft_assoc_paging_reset(common_header->transmitter_id);
	if (!dect_phy_mac_cluster_beacon_ra_rx_owned(rcv_params->rx_status.handle)) {
		/* No response window: a pending release and queued data wait for a later request */
		return;
	}
	if (dect_phy_mac_security_enabled()) {
		/* Format 001 finishes feedback; secured data is prepared for a HARQ fetch. */
		return;
	}
	/* A request late in the RA window leaves less room for the response, and the data is fitted
	 * to it. Queued data is kept for a later request when not even one slot fits.
	 */
	uint8_t max_slots = dect_phy_mac_cluster_beacon_ra_resp_slots_fit(
		rcv_params, NRF_MODEM_DECT_LBT_PERIOD_MIN,
		DECT_PHY_MAC_CLUSTER_BEACON_TX_DATA_MAX_SLOTS);

	if (!max_slots) {
		return;
	}
	sys_dlist_init(&sdu_list);
	ret = dect_phy_mac_ft_assoc_release_claim(common_header->transmitter_id,
						&tx_info, &release_handle);
	if (ret == -ENODATA) {
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		uint32_t handle;
		uint16_t length;

		ret = dect_phy_mac_harq_resp_reserve(common_header->transmitter_id, &handle);
		if (ret) {
			dect_mac_error("Cannot reserve Keep Alive response for PT %u: %d",
				       common_header->transmitter_id, ret);
			return;
		}
		ret = dect_phy_mac_harq_resp_data_get(handle, encoded_data_to_send,
			sizeof(encoded_data_to_send), &length, &phy_header);
		if (!ret && dect_phy_mac_cluster_beacon_tx_duration_get(&phy_header) >
				    (uint64_t)max_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS) {
			/* HARQ transmissions must be identical, so the PDU is not re-segmented.
			 * It stays prepared for a later request.
			 */
			dect_phy_mac_harq_resp_complete(handle, false);
			return;
		}
		if (!ret) {
			pdu_ptr += length;
			tx_op.handle = handle;
			tx_info.queue_empty = dect_phy_mac_ft_assoc_tx_queue_bytes_get(
				common_header->transmitter_id) == 0;
			goto submit;
		}
		dect_phy_mac_harq_resp_complete(handle, false);
		if (ret != -ENODATA) {
			dect_mac_error("Cannot fetch Keep Alive data for PT %u: %d",
				       common_header->transmitter_id, ret);
			return;
		}
#endif
		ret = dect_phy_mac_ft_assoc_tx_occasion(
			common_header->transmitter_id, max_slots,
			DECT_PHY_MAC_PDU_HEADER_SIZE + dect_phy_mac_security_overhead(),
			&tx_info, &sdu_list);
		tx_occasion_started = ret > 0;
	} else if (!ret) {
		ret = DECT_PHY_MAC_ASSOCIATION_REL_LEN;
	}
	if (ret == -ENOENT) {
		dect_phy_mac_cluster_beacon_not_assoc_rel_tx(rcv_params, common_header);
		return;
	} else if (ret == -EMSGSIZE) {
		printk("Queued data for PT %u does not fit into %u slots: discarded\n",
		       common_header->transmitter_id, max_slots);
		return;
	} else if (ret <= 0) {
		/* Nothing queued or out of memory */
		return;
	}

	memset(encoded_data_to_send, 0, sizeof(encoded_data_to_send));
	ret = dect_phy_mac_cluster_beacon_tx_data_pdu_encode(
		common_header->transmitter_id, &tx_info, &sdu_list, &pdu_ptr, &phy_header,
		release_handle != 0);
	if (ret < 0) {
		dect_phy_mac_ft_assoc_release_complete(release_handle, false);
		if (tx_occasion_started) {
			dect_phy_mac_ft_assoc_tx_occasion_complete(common_header->transmitter_id);
		}
		if (ret != -EAGAIN) {
			printk("(%s): Failed to encode data PDU for PT %u: %d\n", (__func__),
			       common_header->transmitter_id, ret);
		}
		return;
	}

	tx_op.handle = release_handle ? release_handle : DECT_PHY_MAC_BEACON_TX_DATA_HANDLE;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
submit:
#endif
	tx_op.bs_cqi = NRF_MODEM_DECT_PHY_BS_CQI_NOT_USED;
	tx_op.carrier = beacon_data.start_params.beacon_channel;
	tx_op.data_size = pdu_ptr - encoded_data_to_send;
	tx_op.data = encoded_data_to_send;
	tx_op.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	tx_op.lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	tx_op.network_id = current_settings->common.network_id;
	tx_op.phy_header = &phy_header;
	tx_op.phy_type = DECT_PHY_HEADER_TYPE2;
	tx_op.start_time = dect_phy_mac_cluster_beacon_ra_resp_start_time_get(rcv_params);
	ret = dect_phy_mac_cluster_beacon_ra_resp_tx(rcv_params, &tx_op);
	if (ret) {
		dect_phy_mac_ft_assoc_release_complete(release_handle, false);
		if (tx_occasion_started) {
			dect_phy_mac_ft_assoc_tx_occasion_complete(common_header->transmitter_id);
		}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		dect_phy_mac_harq_resp_complete(tx_op.handle, false);
#endif
		printk("(%s): RA response TX failed %d (handle %d)\n", (__func__), ret,
		       tx_op.handle);
	} else if (tx_occasion_started) {
		ra_resp_tx.tx_occasion_peer = common_header->transmitter_id;
	}
	if (tx_info.queue_empty) {
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_paging_refresh_work);
	}
}

/**************************************************************************************************/

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* The HARQ response must be sent within a few subslots from the PCC callback, so the prints of
 * the callback are deferred to the work queue.
 */
struct dect_phy_mac_cluster_beacon_harq_print {
	uint32_t pt_long_rd_id;
	enum dect_phy_mac_harq_tx_result result;
	bool nack;
	uint8_t retx_nbr; /* Nonzero: retransmission sent */
	int error;
};

static atomic_t beacon_harq_print_dropped;
K_MSGQ_DEFINE(beacon_harq_print_msgq, sizeof(struct dect_phy_mac_cluster_beacon_harq_print), 8,
	      4);

static void dect_phy_mac_cluster_beacon_harq_print_worker(struct k_work *work_item)
{
	struct dect_phy_mac_cluster_beacon_harq_print item;
	atomic_val_t dropped = atomic_set(&beacon_harq_print_dropped, 0);

	if (dropped) {
		dect_mac_warn("HARQ: dropped %ld reports", (long)dropped);
	}
	while (k_msgq_get(&beacon_harq_print_msgq, &item, K_NO_WAIT) == 0) {
		if (item.error) {
			dect_mac_warn("Cannot submit HARQ response to PT %u: %d",
				  item.pt_long_rd_id, item.error);
		} else if (item.retx_nbr) {
			dect_mac_print("HARQ retransmission #%d to PT %u", item.retx_nbr,
				   item.pt_long_rd_id);
		} else {
			dect_phy_mac_harq_tx_result_print(item.pt_long_rd_id, item.result,
							  item.nack);
		}
	}
}

static K_WORK_DEFINE(beacon_harq_print_work, dect_phy_mac_cluster_beacon_harq_print_worker);

static void dect_phy_mac_cluster_beacon_harq_error(uint32_t pt_long_rd_id, int error)
{
	struct dect_phy_mac_cluster_beacon_harq_print item = {
		.pt_long_rd_id = pt_long_rd_id,
		.error = error,
	};

	if (k_msgq_put(&beacon_harq_print_msgq, &item, K_NO_WAIT)) {
		atomic_inc(&beacon_harq_print_dropped);
	}
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_harq_print_work);
}

static void dect_phy_mac_cluster_beacon_harq_print(uint32_t pt_long_rd_id,
						   enum dect_phy_mac_harq_tx_result result,
						   bool nack, uint8_t retx_nbr)
{
	struct dect_phy_mac_cluster_beacon_harq_print item = {
		.pt_long_rd_id = pt_long_rd_id,
		.result = result,
		.nack = nack,
		.retx_nbr = retx_nbr,
	};

	if (result == DECT_PHY_MAC_HARQ_TX_RESULT_NONE && retx_nbr == 0) {
		return;
	}
	if (k_msgq_put(&beacon_harq_print_msgq, &item, K_NO_WAIT) == 0) {
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_harq_print_work);
	}
}

/* Slots of data in a HARQ response. The response starts 4 subslots after the end of the RA TX.
 * Keep its end inside the response window of ETSI TS 103 636-4 V2.2.1, clause 6.4.3.4
 * (3 + response_win + 1 subslots after the TX), which the PT listens to. A window of less than
 * 2 subslots is treated as 2, the smallest that holds a slot.
 */
static uint8_t dect_phy_mac_cluster_beacon_harq_resp_max_slots(void)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint8_t window = MAX(settings->rach.response_window_length,
			     DECT_PHY_MAC_CLUSTER_BEACON_HARQ_RESP_MIN_WINDOW);

	return MIN(window / DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT,
		   DECT_PHY_MAC_CLUSTER_BEACON_TX_DATA_MAX_SLOTS);
}

/* Moves queued data of a PT with a free HARQ TX process into the process, encoded, so that the
 * PCC callback only copies it into the HARQ response
 */
static bool dect_phy_mac_cluster_beacon_harq_data_prepare(uint32_t pt_long_rd_id)
{
	static uint8_t encoded_data[DECT_DATA_MAX_LEN];
	struct dect_phy_mac_ft_assoc_tx_info tx_info;
	union nrf_modem_dect_phy_hdr phy_header;
	sys_dlist_t sdu_list;
	uint8_t *pdu_ptr;
	int ret;

	if (dect_phy_mac_harq_tx_free_process_get(pt_long_rd_id) < 0 ||
	    dect_phy_mac_security_tx_draining(pt_long_rd_id)) {
		return false;
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* The data of a PT in the burst mode goes in its downlink places */
	if (cluster_sa_dl_burst_pt(pt_long_rd_id)) {
		return false;
	}
#endif
	sys_dlist_init(&sdu_list);
	uint8_t max_slots = dect_phy_mac_cluster_beacon_harq_resp_max_slots();

	ret = dect_phy_mac_ft_assoc_tx_occasion(
		pt_long_rd_id, max_slots,
		DECT_PHY_MAC_PDU_HEADER_SIZE + dect_phy_mac_security_overhead(),
		&tx_info, &sdu_list);
	if (ret == -EMSGSIZE) {
		dect_mac_warn("Queued data for PT %u does not fit into %d slots: discarded",
			      pt_long_rd_id, max_slots);
	}
	if (ret <= 0) {
		return false;
	}

	pdu_ptr = encoded_data;
	memset(encoded_data, 0, sizeof(encoded_data));
	ret = dect_phy_mac_cluster_beacon_tx_data_pdu_encode(
		pt_long_rd_id, &tx_info, &sdu_list, &pdu_ptr, &phy_header, false);
	if (ret >= 0) {
		ret = dect_phy_mac_ft_assoc_harq_tx_prepare_epoch(
			pt_long_rd_id, encoded_data, pdu_ptr - encoded_data,
			&phy_header, tx_info.security_epoch);
	}
	if (ret < 0) {
		dect_mac_error("Cannot prepare data for PT %u: %d, data discarded",
			   pt_long_rd_id, ret);
	}
	dect_phy_mac_ft_assoc_tx_occasion_complete(pt_long_rd_id);
	return ret == 0;
}

static void dect_phy_mac_cluster_beacon_harq_prepare_worker(struct k_work *work_item)
{
	uint32_t pt_long_rd_ids[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	int pt_count;

	ARG_UNUSED(work_item);

	pt_count = dect_phy_mac_ft_assoc_long_rd_ids_get(pt_long_rd_ids,
							 DECT_PHY_MAC_FT_ASSOC_MAX_PTS);
	for (int i = 0; i < pt_count; i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (!dect_phy_mac_cluster_beacon_harq_data_prepare(pt_long_rd_ids[i])) {
				break;
			}
			if (dect_phy_mac_security_enabled()) {
				/* Yield cooperative work queue after software AES so the
				 * scheduler and modem RX threads run between prepared PDUs.
				 */
				k_yield();
			}
		}
		dect_phy_mac_cluster_beacon_harq_padding_refresh(pt_long_rd_ids[i], pt_long_rd_ids,
								 pt_count);
		if (dect_phy_mac_security_enabled()) {
			k_yield();
		}
	}
}

static K_WORK_DEFINE(beacon_harq_prepare_work, dect_phy_mac_cluster_beacon_harq_prepare_worker);

void dect_phy_mac_cluster_beacon_harq_tx_prepare(void)
{
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_harq_prepare_work);
}

void dect_phy_mac_cluster_beacon_harq_try_prepare_pt(uint32_t pt_long_rd_id)
{
	for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
		if (!dect_phy_mac_cluster_beacon_harq_data_prepare(pt_long_rd_id)) {
			break;
		}
		if (dect_phy_mac_security_enabled()) {
			k_yield();
		}
	}
	if (dect_phy_mac_security_enabled()) {
		dect_phy_mac_cluster_beacon_harq_padding_refresh(pt_long_rd_id, &pt_long_rd_id, 1);
	}
}

/* Data for the HARQ response: a pending retransmission or the prepared data for the PT */
static int dect_phy_mac_cluster_beacon_harq_resp_data_get(uint32_t handle,
							  uint32_t pt_long_rd_id, uint8_t *buf,
							  uint16_t *data_len_out,
							  union nrf_modem_dect_phy_hdr *phy_header,
							  uint8_t *retx_out)
{
	int ret;

	*retx_out = 0;
	ret = dect_phy_mac_harq_resp_data_get(handle, buf, DECT_DATA_MAX_LEN, data_len_out,
					   phy_header);
	if (ret == 0) {
		const struct dect_phy_header_type2_format0_t *header = (const void *)phy_header;
		uint8_t count = dect_phy_mac_harq_tx_process_count_get(
			pt_long_rd_id, header->df_harq_process_number);

		if (count > 1) {
			*retx_out = count - 1;
			dect_phy_mac_cluster_beacon_harq_print(
				pt_long_rd_id, DECT_PHY_MAC_HARQ_TX_RESULT_NONE, false, count - 1);
		}
	}
	return ret;
}

/* Called from the modem event context for PCCs received in the RA RX. A PT sends its data and
 * Keep Alive with HARQ feedback requested (header format 000): the FT sends the HARQ response
 * from here, and the modem sets ACK or NACK into it based on the PDC reception. As in the modem
 * MAC, the response carries a pending retransmission or prepared data for the PT, and the PT sends
 * the feedback for it in the PHY header of its next TX. The buffer status in the feedback reports
 * the data still queued for the PT, which the PT polls for in its next TXs.
 */
void dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(
	struct dect_phy_common_op_pcc_rcv_params *params)
{
	static uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	const struct dect_phy_header_type2_format0_t *rx_header = (const void *)&params->phy_header;
	const dect_phy_feedback_t *rx_feedback = &rx_header->feedback;
	struct dect_phy_header_type2_format0_t *tx_header;
	enum dect_phy_mac_harq_tx_result result;
	struct nrf_modem_dect_phy_tx_params tx_op;
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t *pdu_ptr = encoded_data_to_send;
	uint16_t receiver_id, pt_short_rd_id, data_len;
	bool data_sent;
	uint8_t retx_count = 0;
	uint32_t pt_long_rd_id = 0;
	uint32_t response_handle;
	uint32_t release_handle;
	struct dect_phy_mac_ft_assoc_tx_info release_info;
	uint32_t rx_handle =
		dect_phy_mac_cluster_beacon_direct_logical_handle(params->pcc_status.handle);
	uint64_t rx_len;
	int ret;

	if (!beacon_data.running ||
	    params->pcc_status.header_status != NRF_MODEM_DECT_PHY_HDR_STATUS_VALID ||
	    params->pcc_status.phy_type != DECT_PHY_HEADER_TYPE2 ||
	    !DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(rx_handle)) {
		return;
	}
	receiver_id = (rx_header->receiver_identity_hi << 8) | rx_header->receiver_identity_lo;
	pt_short_rd_id =
		(rx_header->transmitter_identity_hi << 8) | rx_header->transmitter_identity_lo;
	if (rx_header->short_network_id != (uint8_t)(current_settings->common.network_id & 0xFF) ||
	    receiver_id != current_settings->common.short_rd_id) {
		return;
	}
	rx_len = (rx_header->packet_length + 1) *
		 ((rx_header->packet_length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS)
			  ? DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS
			  : DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	if (beacon_data.reservation && rx_header->format == DECT_PHY_HEADER_FORMAT_000) {
		dect_phy_mac_radio_rx_shorten(beacon_data.reservation, params->pcc_status.handle,
					      params->stf_start_time + rx_len);
	}

	dect_phy_mac_cluster_beacon_ra_rx_pcc_record(rx_handle,
		params->stf_start_time, pt_short_rd_id);
	ret = dect_phy_mac_ft_assoc_harq_pcc_handle(
		pt_short_rd_id, params->stf_start_time, rx_header, &pt_long_rd_id,
		&response_handle, &result);
	if (ret) {
		if (ret != -ENOENT) {
			dect_phy_mac_cluster_beacon_harq_error(pt_long_rd_id, ret);
		}
		return;
	}
	if (rx_header->format != DECT_PHY_HEADER_FORMAT_000) {
		/* No HARQ feedback requested: only take the feedback for our data, if any */
		if (rx_feedback->format1.format == 1) {
			dect_phy_mac_cluster_beacon_harq_print(
				pt_long_rd_id, result,
				dect_phy_mac_harq_tx_feedback_is_valid(rx_feedback), 0);
			if (result == DECT_PHY_MAC_HARQ_TX_RESULT_ACK ||
			    result == DECT_PHY_MAC_HARQ_TX_RESULT_FAILED) {
				dect_phy_mac_cluster_beacon_harq_tx_prepare();
				k_work_submit_to_queue(&dect_phy_ctrl_work_q,
						       &beacon_paging_refresh_work);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
				bool acked = (result == DECT_PHY_MAC_HARQ_TX_RESULT_ACK);

				dect_phy_mac_ft_assoc_sa_announce_harq_done(pt_long_rd_id, acked);
				dect_phy_mac_cluster_beacon_sa_dl_wake();
#endif
			}
		}
		return;
	}

	dect_phy_mac_cluster_beacon_harq_print(pt_long_rd_id, result,
					       dect_phy_mac_harq_tx_feedback_is_valid(rx_feedback),
					       0);

	ret = dect_phy_mac_ft_assoc_release_claim(pt_long_rd_id, &release_info, &release_handle);
	if (!ret) {
		sys_dlist_t sdu_list;

		dect_phy_mac_harq_resp_complete(response_handle, false);
		response_handle = release_handle;
		sys_dlist_init(&sdu_list);
		ret = dect_phy_mac_cluster_beacon_tx_data_pdu_encode(
			pt_long_rd_id, &release_info, &sdu_list, &pdu_ptr, &phy_header, true);
		if (ret >= 0) {
			data_len = pdu_ptr - encoded_data_to_send;
			ret = 0;
		}
	} else {
		ret = dect_phy_mac_cluster_beacon_harq_resp_data_get(
			response_handle, pt_long_rd_id, encoded_data_to_send, &data_len,
			&phy_header, &retx_count);
	}
	if (ret && ret != -ENODATA) {
		dect_phy_mac_ft_assoc_release_complete(release_handle, false);
		dect_phy_mac_harq_resp_complete(response_handle, false);
		dect_phy_mac_cluster_beacon_harq_error(pt_long_rd_id, ret);
		return;
	}
	data_sent = (ret == 0);
	if (!data_sent) {
		ret = dect_phy_mac_cluster_beacon_harq_resp_pdu_encode(rx_header, pt_long_rd_id,
								       &pdu_ptr, &phy_header);
		if (ret) {
			dect_phy_mac_harq_resp_complete(response_handle, false);
			dect_phy_mac_cluster_beacon_harq_error(pt_long_rd_id, ret);
			return;
		}
		data_len = pdu_ptr - encoded_data_to_send;
	}
	tx_header = (void *)&phy_header;
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL)) {
		/* The latest TX power to the PT, also for data encoded earlier */
		tx_header->transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_link_retx_tx_power_get(
				pt_long_rd_id, beacon_data.start_params.cluster_max_tx_power_dbm,
				retx_count));
	}
	memset(&tx_header->feedback, 0, sizeof(tx_header->feedback));
	tx_header->feedback.format1.format = 1;
	tx_header->feedback.format1.harq_process_number0 = rx_header->df_harq_process_number;
	tx_header->feedback.format1.transmission_feedback0 = 0; /* ACK or NACK set by the modem */
	tx_header->feedback.format1.CQI = 1;
	/* ETSI TS 103 636-4 V2.2.1, clause 6.2.2: the remaining available data in the MAC buffer
	 * after this MAC PDU, including data already taken from the queue but not yet sent.
	 */
	tx_header->feedback.format1.buffer_status = dect_phy_mac_harq_buffer_status_get(
		dect_phy_mac_ft_assoc_tx_buffered_bytes_get(pt_long_rd_id));

	tx_op.bs_cqi = NRF_MODEM_DECT_PHY_BS_CQI_NOT_USED;
	tx_op.carrier = beacon_data.start_params.beacon_channel;
	tx_op.data_size = data_len;
	tx_op.data = encoded_data_to_send;
	tx_op.lbt_period = 0;
	tx_op.lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	tx_op.network_id = current_settings->common.network_id;
	tx_op.phy_header = &phy_header;
	tx_op.phy_type = DECT_PHY_HEADER_TYPE2;
	tx_op.handle = response_handle;
	tx_op.start_time = params->stf_start_time + rx_len +
			   (current_settings->harq.harq_feedback_tx_delay_subslot_count *
			    DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	dect_phy_mac_cluster_beacon_ra_rx_busy_set(&tx_op);
	ret = dect_phy_mac_cluster_beacon_direct_tx(&tx_op, true);
	if (ret) {
		dect_phy_mac_ft_assoc_release_complete(release_handle, false);
		dect_phy_mac_harq_resp_complete(response_handle, false);
		dect_phy_mac_cluster_beacon_harq_error(pt_long_rd_id, ret);
	} else if (rx_handle != DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE) {
		/* The RX stops after the PDC: continue right after the HARQ response */
		dect_phy_mac_cluster_beacon_ra_rx_restart(params->stf_start_time, 0);
	}

	if (result == DECT_PHY_MAC_HARQ_TX_RESULT_ACK ||
	    result == DECT_PHY_MAC_HARQ_TX_RESULT_FAILED) {
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_paging_refresh_work);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		bool acked = (result == DECT_PHY_MAC_HARQ_TX_RESULT_ACK);

		dect_phy_mac_ft_assoc_sa_announce_harq_done(pt_long_rd_id, acked);
		dect_phy_mac_cluster_beacon_sa_dl_wake();
#endif
	}
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_HARQ */

void dect_phy_mac_cluster_beacon_status_print(dect_phy_mac_print_fn print, const void *context)
{
	print(context, "Cluster beacon status:");
	print(context, "  Channel selection active: %s",
		       dect_phy_mac_channel_active() ? "yes" : "no");
	print(context, "  Beacon running: %s", beacon_data.running ? "yes" : "no");
	if (beacon_data.running) {
		print(context, "  Beacon channel:                %d",
			   beacon_data.start_params.beacon_channel);
		print(context, "  Beacon tx power:               %d dBm",
			   beacon_data.start_params.tx_power_dbm);
		print(context, "  Cluster max tx power:          %d dBm",
			   beacon_data.start_params.cluster_max_tx_power_dbm);
		print(context, "  Beacon interval:               %d ms",
			   cluster_beacon_interval_ms(beacon_data.start_params.beacon_interval_ms));
		print(context, "  Beacon payload PDU byte count: %d",
			   beacon_data.encoded_cluster_beacon_pdu_len);
		if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_RELAY_CLUSTER_FOLLOW)) {
				print(context,
				      "  Parent drift follow:           %u steps, %lld ticks, "
				      "%u blocked, %lld ticks pending",
				      cluster_follow.steps, cluster_follow.total,
				      cluster_follow.blocked, cluster_follow.pending);
			} else {
				print(context, "  Parent drift follow:           disabled");
			}
		}
		if (beacon_data.nw_scheduled_slots) {
			int nw_code = nw_beacon_period_code(cluster_beacon_interval_ms(
				beacon_data.start_params.beacon_interval_ms));

			print(context, "  Network Beacon channel:        %u%s",
			      beacon_data.nw_channel ? beacon_data.nw_channel :
						       beacon_data.start_params.beacon_channel,
			      beacon_data.nw_channel ? " (fixed)" : " (cluster channel)");
			if (nw_code >= 0) {
				print(context, "  Network Beacon period:         %u ms",
				      nw_beacon_periods_ms[nw_code]);
			}
		} else {
			print(context, "  Network Beacon:                not sent");
		}

		k_spinlock_key_t key = k_spin_lock(&migration_lock);
		uint32_t skipped = migration.skipped;
		uint32_t switches = migration.switches;
		uint32_t unannounced = migration.unannounced;
		uint8_t no_usable = migration.no_usable;
		uint16_t next = migration.next_channel;
		bool announced = migration.announced;

		k_spin_unlock(&migration_lock, key);
		print(context, "  Busy LMS skipped beacons:      %u", skipped);
		print(context, "  Channel changes:               %u (unannounced %u)", switches,
		      unannounced);
		print(context, "  Surveys, no usable channel:    %u", no_usable);
		if (next) {
			print(context, "  Moving to channel:             %u (%s)", next,
			      announced ? "announced" : "announcing");
		}
	}
}

int64_t dect_phy_mac_cluster_beacon_rcv_time_shift_calculate(
	dect_phy_mac_cluster_beacon_period_t interval,
	uint64_t last_rcv_time,
	uint64_t now_rcv_time)
{
	__ASSERT_NO_MSG(last_rcv_time < now_rcv_time);

	uint64_t next_beacon_frame_start, beacon_interval_mdm_ticks, prev_frame_start;
	uint64_t now_diff_to_prev_frame;
	uint64_t now_diff_to_next_frame;
	int64_t diff_out = 0;
	int32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(interval);

	beacon_interval_mdm_ticks = MS_TO_MODEM_TICKS(beacon_interval_ms);

	next_beacon_frame_start = last_rcv_time;
	while (next_beacon_frame_start < now_rcv_time) {
		next_beacon_frame_start += beacon_interval_mdm_ticks;
	}
	prev_frame_start = next_beacon_frame_start - beacon_interval_mdm_ticks;

	now_diff_to_prev_frame = now_rcv_time - prev_frame_start;

	now_diff_to_next_frame = next_beacon_frame_start - now_rcv_time;

	if (now_diff_to_prev_frame < now_diff_to_next_frame) {
		/* we have received later than expected */
		diff_out = now_diff_to_prev_frame;
	} else {
		/* we have received earlier than expected */
		diff_out = -now_diff_to_next_frame;
	}
	return diff_out;
}
