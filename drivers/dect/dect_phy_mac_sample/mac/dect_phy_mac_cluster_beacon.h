/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_CLUSTER_BEACON_H
#define DECT_PHY_MAC_CLUSTER_BEACON_H

#include <zephyr/kernel.h>
#include "dect_common_settings.h"
#include "dect_phy_mac_common.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sample_log.h"

struct dect_phy_common_op_pcc_rcv_params;
struct dect_phy_common_op_completed_params;
struct dect_phy_commmon_op_pdc_rcv_params;

#define DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS (2000)
#define DECT_PHY_MAC_CLUSTER_BEACON_MAX_INTERVAL_MS (4000)

/* Defines for Random Access Resource IE */

/* The modem MAC PT ends its response RX one subslot after the RA resource. A secured association
 * needs the request, about 14 subslots of RX stop and processing, and the response inside it.
 */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT (12) /* Only even numbers */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS  (14)

/* Validity in frames from fill percentage of the cluster period (modem FILL semantics). */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_VALIDITY \
	dect_phy_mac_cluster_beacon_ra_validity( \
		DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS, \
		DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE, \
		DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT, \
		DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS, \
		DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN, false)

/* 'SFN': the random access resource starts this many frames after the beacon frame, as the
 * modem MAC FT uses the field. The beacon frame is then free for the beacon RX of the PTs.
 * The cluster of a relay in a build with scheduled access has the random access resource in the
 * beacon frame (SFN 0, after the beacon), so that its own block is one frame and the places of
 * its parent fit in the frames around it.
 */
uint8_t dect_phy_mac_cluster_beacon_ra_sfn(void);
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN ((uint32_t)dect_phy_mac_cluster_beacon_ra_sfn())

/* 'repetition' in every 2nd frame */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_REPETITION (2)

/* Include secured control processing and asynchronous RX cancellation in the budget.
 * The field is zero-based: 15 advertises a 16-subslot response window.
 */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN (15)

/* MAC spec 6.4.3.4: with 'DECT delay' 0 the response window starts 3 subslots after the last
 * subslot of the random access TX. Start the response one subslot later to allow drift between
 * the devices, as the modem MAC does.
 */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS (3)
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAY_SUBSLOTS     (4)

/* ETSI TS 103 636-4 V2.2.1, clause 6.4.3.4: with 'DECT delay' 1 the response window starts
 * 0.5 frames after the start of the random access TX. The response also starts one subslot into
 * the window.
 */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAYED_WIN_START \
	(DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS / 2)

/* Largest slot count supported by the MAC TBS table (slot length type). */
#define DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS 8U

/* Smallest response window in subslots that the HARQ response is fitted to: the response starts
 * one subslot after the nominal window start and a slot is two subslots.
 */
#define DECT_PHY_MAC_CLUSTER_BEACON_HARQ_RESP_MIN_WINDOW (2)

/* Slot budget for one FT RA response carrying child downlink (including CDD). */
#define DECT_PHY_MAC_CLUSTER_BEACON_TX_DATA_MAX_SLOTS (4)

/* Largest slot budget for an FT data PDU in the RA response window: the configured
 * response window in slots, capped by the TBS table.
 */
uint8_t dect_phy_mac_cluster_beacon_ra_resp_policy_max_slots(void);

uint8_t dect_phy_mac_cluster_beacon_rach_advertised_max_tx_slots(
	const struct dect_phy_settings *settings);

/* Policy cap intersected with time remaining in the response window for one request. */
uint8_t dect_phy_mac_cluster_beacon_ra_resp_max_data_slots(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params, uint32_t lbt_period);

static inline uint8_t dect_phy_mac_cluster_beacon_ra_resp_window_max_slots(
	uint8_t response_window_length)
{
	uint16_t subslots = (uint16_t)response_window_length + 1U;
	uint16_t slots = subslots / DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;

	return (uint8_t)MIN(MAX(slots, 1U), DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS);
}

/* Subslots left at frame end when using the default RA start and length. */
#define DECT_PHY_MAC_CLUSTER_BEACON_RA_FRAME_END_RESERVE_SUBSLOTS \
	(DECT_RADIO_FRAME_SUBSLOT_COUNT - \
	 DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT - \
	 (DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS * \
	  DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT))

static inline uint8_t dect_phy_mac_rach_max_length_slots(uint8_t start_subslot)
{
	uint16_t subslots_left;
	uint16_t usable_subslots;

	if (start_subslot >= DECT_RADIO_FRAME_SUBSLOT_COUNT) {
		return 1;
	}
	subslots_left = DECT_RADIO_FRAME_SUBSLOT_COUNT - start_subslot;
	if (subslots_left <= DECT_PHY_MAC_CLUSTER_BEACON_RA_FRAME_END_RESERVE_SUBSLOTS) {
		return 1;
	}
	usable_subslots = subslots_left - DECT_PHY_MAC_CLUSTER_BEACON_RA_FRAME_END_RESERVE_SUBSLOTS;
	return MAX(1U, (uint8_t)(usable_subslots / DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT));
}

static inline uint64_t dect_phy_mac_cluster_beacon_rach_tail_duration(uint8_t ra_start_subslot,
								      uint8_t ra_length_slots,
								      uint8_t response_window,
								      bool dect_delay)
{
	uint64_t response_start = dect_delay ?
		DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAYED_WIN_START :
		DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	return ((uint64_t)(ra_start_subslot + response_window + 1) *
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS) + response_start +
	       ((uint64_t)ra_length_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
}

static inline uint8_t dect_phy_mac_cluster_beacon_ra_validity(uint32_t interval_ms,
							      uint8_t fill_percentage,
							      uint8_t ra_start_subslot,
							      uint8_t ra_length_slots,
							      uint8_t response_window,
							      bool dect_delay)
{
	uint32_t interval = interval_ms ? interval_ms : DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS;
	uint32_t frames = interval / DECT_RADIO_FRAME_DURATION_MS;
	uint32_t validity;
	uint32_t max_validity;
	uint64_t period_ticks = MS_TO_MODEM_TICKS(interval);
	uint64_t tail_ticks = dect_phy_mac_cluster_beacon_rach_tail_duration(
		ra_start_subslot, ra_length_slots, response_window, dect_delay);
	uint64_t frame_budget_ticks =
		period_ticks > tail_ticks ? period_ticks - tail_ticks : 0U;
	uint32_t frame_budget_frames =
		(uint32_t)(frame_budget_ticks / DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);

	if (!fill_percentage || fill_percentage > 100U) {
		fill_percentage = DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE;
	}
	max_validity = 2U;
	if (frame_budget_frames > 2U + DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN) {
		max_validity = frame_budget_frames - 2U - DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN;
	}
	validity = frames * fill_percentage / 100U;
	validity = MIN(validity, max_validity);
	return (uint8_t)MAX(2U, validity);
}

static inline uint64_t dect_phy_mac_cluster_beacon_radio_duration(uint32_t interval_ms,
								  uint8_t ra_start_subslot,
								  uint8_t ra_length_slots,
								  uint8_t response_window,
								  bool dect_delay,
								  uint8_t fill_percentage)
{
	uint8_t validity = dect_phy_mac_cluster_beacon_ra_validity(
		interval_ms, fill_percentage, ra_start_subslot, ra_length_slots,
		response_window, dect_delay);

	return ((uint64_t)(2 + DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN + validity) *
		DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS) +
	       dect_phy_mac_cluster_beacon_rach_tail_duration(
		       ra_start_subslot, ra_length_slots, response_window, dect_delay);
}

/******************************************************************************/

int dect_phy_mac_cluster_beacon_tx_start(struct dect_phy_mac_beacon_start_params *params);
/* Zero selects the default; nonzero periods must match the supported on-air codes. */
static inline bool dect_phy_mac_cluster_beacon_interval_valid(uint32_t interval_ms)
{
	return interval_ms == 0 || interval_ms == 500 || interval_ms == 1000 ||
	       interval_ms == 1500 || interval_ms == 2000 || interval_ms == 4000;
}
void dect_phy_mac_cluster_beacon_tx_stop(void);

/* PT-FT recovery only: remove recurring work but retain children and saved parameters.
 * Accepted operations retain radio ownership until their terminal callbacks.
 */
int dect_phy_mac_cluster_beacon_pause(struct dect_phy_mac_beacon_start_params *saved_params);
/* Returns -EAGAIN while accepted cluster work is draining; keeps the pause on failure. */
int dect_phy_mac_cluster_beacon_resume(void);

void dect_phy_mac_cluster_beacon_update(void);
/* Re-encodes the paging of the next scheduled beacon, for example for a PT with new data. */
void dect_phy_mac_cluster_beacon_paging_refresh(void);

void dect_phy_mac_cluster_beacon_status_print(dect_phy_mac_print_fn print, const void *context);
/* Received association requests and failures (rejections and response TX failures). */
void dect_phy_mac_cluster_beacon_association_stats_get(uint32_t *requests, uint32_t *failures);

void dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(
	const struct nrf_modem_dect_phy_rssi_event *meas_results);

/* HARQ with associated PTs: sends the HARQ response from the PCC callback */
void dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(
	struct dect_phy_common_op_pcc_rcv_params *params);

/* HARQ: prepares queued data for the HARQ responses in the work queue */
void dect_phy_mac_cluster_beacon_harq_tx_prepare(void);

/* HARQ: try to move queued child data into TX processes now (for example before a PCC response). */
void dect_phy_mac_cluster_beacon_harq_try_prepare_pt(uint32_t pt_long_rd_id);

/* Completes the RA responses and restarts the semi-continuous RA RX for the rest of the RA
 * window
 */
void dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(
	struct dect_phy_common_op_completed_params *params);

/* True if the failure of this RA RX restart handle is reported by the cluster beacon */
bool dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(uint32_t handle);

/* Modem times of a direct PDC: delivered to the MAC, and after security and SDU decoding */
void dect_phy_mac_cluster_beacon_ra_pdc_timing_set(uint64_t received, uint64_t decoded);

bool dect_phy_mac_cluster_beacon_is_running(void);
uint16_t dect_phy_mac_cluster_beacon_channel_get(void);

/* Network Beacon of the running cluster. A cluster start enables the Network Beacon when
 * CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON is set. The start request returns -EINVAL when no
 * cluster runs, -EBUSY when it is paused and -EALREADY when the Network Beacon is sent. The
 * stop request returns -EALREADY when it is not sent. The channel is the Network Beacon channel
 * of the request, and 0 takes the channel of the configuration, see dect_phy_mac_nwb.h.
 */
int dect_phy_mac_cluster_beacon_nw_start(uint16_t channel);
int dect_phy_mac_cluster_beacon_nw_stop(void);
bool dect_phy_mac_cluster_beacon_nw_running(void);
/* Requested Network Beacon period, used at the next start of the Network Beacon */
void dect_phy_mac_cluster_beacon_nw_period_set(uint16_t period_ms);
bool dect_phy_mac_cluster_beacon_direct_active(void);

uint64_t dect_phy_mac_cluster_beacon_last_tx_frame_time_get(void);

/* Snapshot the admitted cluster and calculate TimeToNext from the request's TX start.
 * Takes only cluster_direct_lock, never a mutex; safe while holding the client mutex.
 * Inactive clusters set ft_mode_bit false; active timing is copied atomically.
 */
void dect_phy_mac_cluster_beacon_association_fields_get(
	uint64_t tx_time, dect_phy_mac_association_req_t *request);

/******************************************************************************/

void dect_phy_mac_cluster_beacon_association_req_handle(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_req_t *association_req,
	const dect_phy_mac_rd_capability_ie_t *capability);

void dect_phy_mac_cluster_beacon_keep_alive_handle(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_type_header_t *type_header,
	dect_phy_mac_common_header_t *common_header);

/******************************************************************************/

/* A PT-FT follows the clock drift of its parent: the shift of the parent beacon time is
 * accumulated and the own cluster moves by it in bounded steps.
 */
void dect_phy_mac_cluster_beacon_relay_follow(int64_t parent_shift);

int64_t dect_phy_mac_cluster_beacon_rcv_time_shift_calculate(
	dect_phy_mac_cluster_beacon_period_t interval,
	uint64_t last_rcv_time,
	uint64_t now_rcv_time);

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* Allocates the places of the scheduled access PTs that have none, in the map of the cycle of the
 * running cluster. The association response only reads the places, because the allocation takes
 * longer than its deadline allows.
 */
void dect_phy_mac_cluster_beacon_sa_allocate(void);
/* The same in the ctrl work queue, for the callers that cannot wait or that run in the modem
 * callback
 */
void dect_phy_mac_cluster_beacon_sa_allocate_request(void);
/* Queues unannounced Resource Allocation IEs in the ctrl work queue without rebuilding SA RX */
void dect_phy_mac_cluster_beacon_sa_announce_request(void);
/* Whether the own cluster of a relay has nothing from start to end (modem time, ticks), so that
 * its PT may send in a place of its parent: no beacon, random access resource or place of an
 * own PT, with a slot of margin on both sides.
 */
bool dect_phy_mac_cluster_beacon_sa_time_clear(uint64_t start, uint64_t end);
/* Wakes the scheduled access burst downlink scheduler immediately when data or flow control is
 * ready for a child.
 */
void dect_phy_mac_cluster_beacon_sa_dl_wake(void);
#endif

#endif /* DECT_PHY_MAC_CLUSTER_BEACON_H */
