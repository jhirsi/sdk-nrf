/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <nrf_modem_dect_phy.h>
#include <nrf_modem_at.h>

#include "dect_phy_mac_sample_log.h"
#if CONFIG_DECT_PHY_MAC_SAMPLE_STATUS_CAPTURE_SIZE > 0
#include "dect_phy_mac_print_capture.h"
#endif
#include "dect_phy_mac_stats.h"
#include "dect_phy_mac_mem.h"
#include "dect_common.h"
#include "dect_common_utils.h"
#include "dect_common_pdu.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_mesh.h"

#include "dect_phy_api_scheduler.h"

#include "dect_phy_ops.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nbr_bg_scan.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac.h"
#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_link.h"
#include "dect_phy_mac_liveness.h"
#include "dect_phy_mac_rach.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_sample_events.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_radio.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_capability.h"
#include "dect_phy_mac_rd_id.h"
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#include "dect_phy_mac_sa.h"
#endif

/**************************************************************************************************/

extern struct k_work_q dect_phy_ctrl_work_q;

/* Shell commands, control callbacks and delayed work run in different threads. */
K_MUTEX_DEFINE(client_lock);
static struct k_spinlock dlc_completion_lock;

#define CLIENT_DLC_TX_QUEUE_WAIT_COUNT 40U
#define CLIENT_DLC_TX_QUEUE_WAIT_MS 5U

/* Flow of the data to the FT, requested in the association request. The modem MAC uses flow 1
 * (IE type 1) for data and does not accept data on flows that were not requested.
 */
#define DECT_PHY_MAC_CLIENT_DATA_FLOW_IE_TYPE DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1

/* As the modem MAC PT does, leave room in the RA resource for the response delay and a minimum
 * response of two MCS 0 subslots after a RACH TX. A response is not sent past the RA resource.
 */
#define DECT_PHY_MAC_CLIENT_RA_RESP_DELAY_SUBSLOTS 4
#define DECT_PHY_MAC_CLIENT_RA_RESP_MIN_SUBSLOTS   2

/* Downlink collection after a CDD request when throughput trials clear reply polls. */
#define DECT_PHY_MAC_CLIENT_CDD_REPLY_POLL_COUNT 3

enum dect_phy_mac_client_association_states {
	DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED,
	DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP,
	DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED,
};
enum dect_phy_mac_client_mode_result {
	DECT_PHY_MAC_CLIENT_MODE_ACCEPTED,
	DECT_PHY_MAC_CLIENT_MODE_UNCHANGED,
	DECT_PHY_MAC_CLIENT_MODE_UNCONFIRMED,
};
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
struct client_harq_process {
	struct dect_phy_mac_client_association_data *association;
	uint8_t process;
	uint32_t harq_tx_phy_handle;
	uint32_t harq_rx_phy_handle;
	/* The exchange is over for the MAC: the feedback was handled and the RX was cancelled. The
	 * handle stays only to match the completion of the cancelled RX.
	 */
	bool harq_rx_released;
	uint8_t harq_not_sent_count;
	uint8_t harq_retx_sched_fail_count;
	/* The feedback for the last TX is missing: the retransmission waits for the retry delay */
	bool harq_feedback_missed;
	/* The RX for the response of the last TX is limited to the minimum, see
	 * client_rach_fb_short_wanted()
	 */
	bool harq_fb_short;
	struct k_work_delayable harq_watchdog_work;
	int64_t harq_watchdog_deadline_ms;
	struct {
		uint64_t tx_start;
		uint64_t tx_end;
		uint64_t rx_start;
		uint64_t rx_end;
		uint64_t tx_completed;
		uint64_t rx_completed;
		int tx_status;
		int rx_status;
		bool tx_observed;
		bool rx_observed;
		bool rx_queued;
	} harq_timing;
};
#endif
struct dect_phy_mac_client_association_data {
	enum dect_phy_mac_client_association_states state;
	uint32_t target_long_rd_id;
	uint32_t security_epoch;

	/* Used also for Keep Alive TX when paged */
	uint8_t tx_mcs;
	int8_t tx_power_dbm;
	uint32_t paged_count;

	uint32_t bg_scan_phy_handle;
	bool bg_scan_ongoing;
	uint8_t max_beacon_rx_failures;
	/* CW_CURRENT and the timer dectRachResourceFailure */
	struct dect_phy_mac_rach_state rach;
	struct k_work_delayable rach_failure_work;
	/* End of the random access response window of the Association Request in flight */
	int64_t request_window_end_ms;
	uint8_t request_attempts;

	struct dect_phy_mac_nbr_info_list_item *target_nbr;
	/* Parent Short RD ID linked to its Long RD ID in this association. */
	uint16_t parent_short_rd_id;
	struct k_work_delayable association_resp_wait_work;
	int64_t association_resp_deadline_ms;
	uint32_t association_tx_phy_handle;
	uint32_t association_rx_phy_handle;
	bool association_request_pending;
	uint64_t association_request_beacon_time;
	bool ft_mode;
	/* Mesh bit of the RD Capability IE in the parent's latest accepted Association Response */
	bool parent_mesh;
	/* RD Capability IE of the parent's latest accepted Association Response, for the status */
	dect_phy_mac_rd_capability_ie_t parent_capability;
	bool parent_capability_valid;
	bool mode_change_pending;
	bool requested_ft_mode;
	bool waiting_parent_beacon;
	uint64_t waiting_parent_beacon_time;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* The scheduled access places of the parent, from its Resource Allocation IEs. Each is a
	 * window of slots in a frame, the uplink part first and the downlink part after it, that
	 * repeats every period_frames frames from first_frame (counted from the beacon frame).
	 * While there are places, the data goes in them and not in the random access resource.
	 */
	uint8_t sa_count;
	/* Modem time after the last PDU of the burst and its gap */
	uint64_t sa_burst_next;
	struct client_sa_place {
		uint8_t first_frame;
		uint8_t period_frames;
		uint8_t start_slot;
		uint8_t slots;
		uint8_t ul_slots;
		uint8_t dl_start_slot;
		uint8_t dl_slots;
	} sa_place[DECT_PHY_MAC_SA_MAX_PLACES];
	/* Start of the last downlink part of a place that the PT scheduled an RX for */
	uint64_t sa_dl_rx_last[DECT_PHY_MAC_SA_MAX_PLACES];
#endif
	struct dect_phy_mac_dlc_tx_queue dlc_queue;
	struct dect_phy_mac_rach_tx_params *dlc_pending;
	uint32_t dlc_packed; /* PDUs that carry two SDUs or segments */
	/* Flow control by the FT (Radio Device Status IE): no new PDUs before this uptime */
	int64_t fc_hold_until_ms;
	uint32_t fc_holds;
	/* Relay: downlink polls wait while the queues to the children are full */
	bool dl_hold_active;
	int64_t dl_hold_since_ms;
	uint32_t dl_holds;
	struct {
		uint32_t queue_full;
		uint32_t queue_mem;
		uint32_t fragment_mem;
		uint32_t sched_tx_mem;
		uint32_t sched_rx_mem;
		uint32_t sched_busy;
		uint32_t radio_reserve;
		uint32_t rach_slot;
	} dlc_admit;
	struct k_work_delayable dlc_work;
	uint32_t dlc_generation;
	uint8_t dlc_retries;
	uint32_t dlc_tx_handle;
	int64_t dlc_tx_deadline;
	bool dlc_tx_completed;
	int dlc_tx_status;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	struct client_harq_process harq[DECT_PHY_MAC_HARQ_PROCESS_COUNT];
	uint8_t harq_tx_limit;
	uint8_t harq_rx_limit;
	uint8_t harq_requested;
	struct {
		uint32_t scheduled;
		uint32_t skipped;
		uint32_t busy;
		uint32_t unavailable;
		uint32_t enqueue_failed;
		uint32_t late;
		uint32_t plan_used;
		uint32_t plan_stale;
		uint32_t packed;
	} rach_refill;
	uint64_t rach_chain_tx_start;
	uint8_t rach_chain_slot_count;
	/* The exchange at rach_chain_tx_start has the minimum response RX */
	bool rach_chain_fb_short;
	struct client_rach_exchange_plan_slot {
		uint64_t tx_start;
		uint8_t slot_count;
		bool fb_short;
		uint64_t parent_beacon_time;
	} rach_plan_slots[2];
	uint8_t rach_plan_count;

	/* rach_tx data waiting for this association's HARQ TX process */
	sys_slist_t tx_queue;
	uint16_t tx_queue_count;
	struct k_spinlock tx_queue_lock;
	uint8_t tx_queue_retry_count;

	/* Work scheduled after this association's HARQ TX process gets free */
	struct k_work_delayable harq_occasion_work;
	bool harq_occasion_pending;

	/* Buffer status in the last HARQ response of the FT, and the Keep Alives sent for it
	 * since the last data from the FT
	 */
	uint8_t ft_buffer_status;
	uint8_t ft_buffer_poll_count;

	/* Keep Alives left for polling the FT's reply to the last uplink data, and the
	 * k_uptime_get_32() time when the next one is due (0: not set)
	 */
	uint8_t reply_poll_count;
	uint32_t reply_poll_at_ms;

	/* Parent beacon paging while we have downlink to collect (for example CDD). */
	bool paging_keep_alive_pending;

	/* Association maintenance: the responses of the parent, the KeepAlivePeriod timer and the
	 * Keep Alive that it asks for. ul_period is the ULPeriod value of UL_PERIOD.
	 */
	struct dect_phy_mac_liveness liveness;
	struct k_work_delayable liveness_work;
	uint8_t ul_period;
	uint8_t liveness_phase_offset;
	bool maintenance_keep_alive_pending;
#endif
};
static struct dect_phy_mac_client_data {
	uint16_t client_seq_nbr;
	struct dect_phy_mac_client_association_data associations[DECT_PHY_MAC_MAX_PARENTS];

	uint64_t last_tx_time_mdm_ticks;
	/* End of the Association Release TX that is scheduled for the parent that was left */
	uint64_t release_tx_end_mdm_ticks;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	uint32_t next_harq_phy_op_handle;
#endif
} client_data = {
	.client_seq_nbr = 0,
	.last_tx_time_mdm_ticks = 0,
};

static uint32_t next_association_handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START;
static uint32_t next_dlc_handle = DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START;

static void client_association_handles_set(
	struct dect_phy_mac_client_association_data *association)
{
	association->association_tx_phy_handle = dect_phy_ops_handle_next(
		&next_association_handle, DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START,
		DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_END);
	association->association_rx_phy_handle = dect_phy_ops_handle_next(
		&next_association_handle, DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START,
		DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_END);
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static void client_liveness_start(struct dect_phy_mac_client_association_data *association);
static void client_liveness_stop(struct dect_phy_mac_client_association_data *association);
#else
static inline void client_liveness_start(struct dect_phy_mac_client_association_data *association)
{
}

static inline void client_liveness_stop(struct dect_phy_mac_client_association_data *association)
{
}
#endif

static void association_state_set(struct dect_phy_mac_client_association_data *association,
				 enum dect_phy_mac_client_association_states state,
				 dect_phy_mac_association_rel_cause_t cause,
				 bool neighbor_initiated)
{
	bool was_associated =
		association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	bool associated = state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;

	association->state = state;
	if (state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED) {
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		bool had_places = association->sa_count > 0;

		association->sa_count = 0;
		if ((was_associated || had_places) &&
		    dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
			dect_phy_mac_cluster_beacon_sa_allocate_request();
		}
#endif
		dect_phy_mac_rach_state_reset(&association->rach);
		association->request_window_end_ms = 0;
		association->request_attempts = 0;
		k_work_cancel_delayable(&association->rach_failure_work);
		dect_phy_mac_link_peer_reset(association->target_long_rd_id);
		dect_phy_mac_security_peer_retire(association->target_long_rd_id);
	}
	if (associated && !was_associated) {
		client_liveness_start(association);
	} else if (!associated) {
		client_liveness_stop(association);
	}
	if (was_associated != associated) {
		dect_phy_mac_sample_association_changed(association->target_long_rd_id, true,
						      associated, cause, neighbor_initiated);
		if (associated) {
			dect_phy_mac_mesh_parent_associated(association->target_long_rd_id);
		}
	}
}

static void client_dlc_flush(struct dect_phy_mac_client_association_data *association);

static bool client_dlc_has_data(struct dect_phy_mac_client_association_data *association)
{
	return association->dlc_pending ||
	       dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue);
}

static void client_dlc_wake(struct dect_phy_mac_client_association_data *association)
{
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->dlc_work, K_NO_WAIT);
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* Step of the downlink hold, in ms */
#define CLIENT_DL_HOLD_STEP_MS 20

/* The standard has no Memory Full status from a PT to an FT, so a relay that has its queues to
 * the children full delays the Keep Alives that make its parent send downlink data, for a
 * bounded time. The HARQ process of the parent waits for the feedback in the meantime. After
 * the time one Keep Alive is allowed, and the hold starts again if the queues are still full.
 */
static bool client_dl_hold(struct dect_phy_mac_client_association_data *association)
{
	int64_t now;

	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL) ||
	    !CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_DL_HOLD_MS) {
		return false;
	}
	if (dect_phy_mac_ft_assoc_tx_queue_fill_percent() <
	    CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HIGH_PERCENT) {
		association->dl_hold_active = false;
		return false;
	}
	now = k_uptime_get();
	if (!association->dl_hold_active) {
		association->dl_hold_active = true;
		association->dl_hold_since_ms = now;
		association->dl_holds++;
		return true;
	}
	if (now - association->dl_hold_since_ms >=
	    CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_DL_HOLD_MS) {
		association->dl_hold_active = false;
		return false;
	}
	return true;
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_HARQ */

/* Remaining time of a memory full status from the FT, 0 when sending is allowed */
static int64_t client_fc_hold_remaining(
	const struct dect_phy_mac_client_association_data *association)
{
	int64_t remaining;

	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL) ||
	    !association->fc_hold_until_ms) {
		return 0;
	}
	remaining = association->fc_hold_until_ms - k_uptime_get();
	return remaining > 0 ? remaining : 0;
}

static int dect_phy_mac_client_dissociate_locked(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_associate_params *params, dect_phy_mac_association_rel_cause_t cause);

static int dect_phy_mac_client_mode_change_start(
	struct dect_phy_mac_client_association_data *association, bool ft_mode);
static void dect_phy_mac_client_mode_change_complete(
	struct dect_phy_mac_client_association_data *association,
	enum dect_phy_mac_client_mode_result result);

/* ETSI TS 103 636-4 V2.2.1, clause 6.4.3.4: the response window starts 3 subslots after the
 * RA TX and lasts response_win + 1 subslots. The RX of the HARQ response starts
 * DECT_PHY_MAC_CLIENT_HARQ_RESP_DELAY_SUBSLOTS after the TX, so it covers the window with
 * response_win + 2 subslots. One more subslot is left for the drift between the devices.
 */
#define DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MARGIN_SUBSLOTS 3

/* The FT answers 4 subslots after the TX with one slot. The RX starts 2 subslots after the TX
 * and this minimum covers the response with a margin. A second exchange in the same RA window
 * starts after the reservation margins of the first one, which is later than the moment (8.3
 * subslots after the TX end, measured on nRF9151) when the FT RA RX is open again.
 */
#define DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS 6

/* Length in subslots of the RX for the HARQ response of a parent: the response window that
 * the parent advertises, at most the configured harq_feedback_rx_subslot_count. The default
 * of 18 subslots equals the window of the default response_win 15, so a smaller advertised
 * window shortens the exchange and the RX time of the PT.
 */
static uint8_t client_harq_feedback_subslots(const struct dect_phy_mac_nbr_info_list_item *target)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint8_t count = settings->harq.harq_feedback_rx_subslot_count;

	if (target && target->ra_ie.max_rach_length) {
		/* The FT answers a HARQ exchange with a fixed delay after the TX, also when the
		 * resource announces the delayed response window for other responses.
		 */
		count = MIN(count, (uint8_t)MAX(target->ra_ie.response_win +
						DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MARGIN_SUBSLOTS,
						DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS));
	}
	return count;
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* Length in subslots of the RX for the HARQ response of one exchange. A short RX is limited to
 * DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS: it holds the response without data, but not
 * data of the FT in the response, which the FT sends up to the advertised response window.
 */
static uint8_t client_harq_exchange_feedback_subslots(
	const struct dect_phy_mac_nbr_info_list_item *target, bool fb_short)
{
	uint8_t count = client_harq_feedback_subslots(target);

	if (fb_short) {
		count = MIN(count, (uint8_t)DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS);
	}
	return count;
}
#endif

static struct dect_phy_mac_client_association_data *dect_phy_mac_client_association_data_get(
	uint32_t target_long_rd_id);

/* How the windows of the PT of a relay were checked: in a place of the parent, in a place but
 * with the own cluster busy, not in a place, and the refusals of the radio admission
 */
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static uint32_t sa_window_in_place;
static uint32_t sa_window_cluster_busy;
static uint32_t sa_window_outside;
#endif
static uint32_t sa_window_refused;
static uint32_t sa_window_refused_in_place;
/* What started the exchanges without uplink data: paging, feedback, buffer status poll, reply
 * poll, and the buffer status polls that ended at the limit
 */
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS)
static uint32_t poll_paged;
static uint32_t poll_feedback;
static uint32_t poll_buffer;
static uint32_t poll_reply;
static uint32_t poll_limit;
#endif
/* Frames between the starts of two exchanges: below 1, 1, 2, 3, 4, 5 to 8, 9 to 19, 20 or more */
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS)
static uint32_t exchange_gap[8];
#endif
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static uint64_t exchange_last_tx;
#endif

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* The last frame of the cycle of the parent that its places occur in, see
 * dect_phy_mac_sa_last_frame().
 */
static uint16_t client_sa_last_frame(const struct dect_phy_mac_nbr_info_list_item *target)
{
	int32_t interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target->beacon_msg.cluster_beacon_period);

	return dect_phy_mac_sa_last_frame(interval_ms > 0 ? interval_ms /
						    DECT_RADIO_FRAME_DURATION_MS : 0,
					  target->ra_ie.validity);
}
#endif

/* Whether the time from start to end is in a scheduled access place of the parent, and the own
 * cluster of this relay (PT-FT) has nothing in it. The PT of the relay sends there, in the time
 * of its own cluster reservation, which yields to such windows. The frames of a place are
 * counted from the beacon frame of the parent up to the validity of its random access resource,
 * and the window may end one slot after the place (the margin of the response).
 */
static bool client_sa_window_in_place(const struct dect_phy_mac_nbr_info_list_item *target,
				      uint64_t start, uint64_t end)
{
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	const struct dect_phy_mac_client_association_data *association;
	int32_t interval_ms;
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t cycle;
	uint64_t offset;
	uint64_t beacon;

	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	    !target || !target->time_rcvd_mdm_ticks || end <= start) {
		return false;
	}
	association = dect_phy_mac_client_association_data_get(target->long_rd_id);
	interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target->beacon_msg.cluster_beacon_period);
	if (!association || !association->sa_count || interval_ms <= 0 ||
	    target->ra_ie.repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES) {
		return false;
	}
	cycle = MS_TO_MODEM_TICKS((uint64_t)interval_ms);
	beacon = target->time_rcvd_mdm_ticks;
	offset = start >= beacon ? (start - beacon) % cycle :
				   cycle - (beacon - start) % cycle;
	for (uint8_t i = 0; i < association->sa_count; i++) {
		const struct client_sa_place *place = &association->sa_place[i];
		uint64_t frame_index = offset / frame;
		uint64_t place_start;

		if (frame_index < place->first_frame ||
		    frame_index > client_sa_last_frame(target) ||
		    (frame_index - place->first_frame) % place->period_frames) {
			continue;
		}
		place_start = frame_index * frame + (uint64_t)place->start_slot * slot;
		if (offset >= place_start &&
		    offset + (end - start) <= place_start + (uint64_t)(place->slots + 1U) * slot) {
			if (dect_phy_mac_cluster_beacon_sa_time_clear(start, end)) {
				sa_window_in_place++;
				return true;
			}
			sa_window_cluster_busy++;
			return false;
		}
	}
	/* The control PDUs of the PT use the random access resource of the parent when the data
	 * goes in bursts. A window that starts in that resource is also in the time of the parent.
	 */
	{
		const dect_phy_mac_random_access_resource_ie_t *ra = &target->ra_ie;
		uint64_t frame_index = offset / frame;
		uint64_t in_frame = offset % frame;
		uint64_t subslot = DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
		uint64_t ra_first = (uint64_t)ra->start_subslot * subslot;
		uint64_t ra_length = ra->length * (ra->length_type ==
			DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ? slot : subslot);
		uint64_t sfn = ra->sfn_included ? ra->system_frame_number : 0;

		if (ra->repetition && frame_index >= sfn && frame_index <= ra->validity &&
		    (frame_index - sfn) % ra->repetition == 0 &&
		    in_frame >= ra_first && in_frame < ra_first + ra_length) {
			if (dect_phy_mac_cluster_beacon_sa_time_clear(start, end)) {
				sa_window_in_place++;
				return true;
			}
			sa_window_cluster_busy++;
			return false;
		}
	}
	sa_window_outside++;
#else
	ARG_UNUSED(target);
	ARG_UNUSED(start);
	ARG_UNUSED(end);
#endif
	return false;
}

static int dect_phy_mac_client_parent_occasion_check(
	const struct dect_phy_mac_nbr_info_list_item *target, uint64_t start, uint64_t duration,
	bool harq_exchange)
{
	uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
			      dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
	uint64_t feedback = (uint64_t)client_harq_feedback_subslots(target) *
			    DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t response = harq_exchange ? feedback :
		MAX(2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, feedback);

	if (margin > UINT32_MAX - NRF_MODEM_DECT_LBT_PERIOD_MIN) {
		dect_mac_error("Parent transaction transition margin overflow");
		return -ERANGE;
	}
	struct dect_phy_mac_radio_window transaction = {
		.owner = {
			.role = DECT_PHY_MAC_RADIO_PARENT,
			.link_id = target->long_rd_id,
			.generation = 1,
		},
		.start = start,
		.duration = duration + response + 3 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS,
		.before = margin + NRF_MODEM_DECT_LBT_PERIOD_MIN,
		.after = margin,
		.channel = target->channel,
	};

	transaction.in_place = client_sa_window_in_place(target, start,
							 transaction.start + transaction.duration);
	if (!dect_phy_mac_radio_available(&transaction)) {
		sa_window_refused++;
		if (transaction.in_place) {
			sa_window_refused_in_place++;
		}
		return -EBUSY;
	}
	return 0;
}

static inline uint64_t dect_phy_mac_client_next_rach_tx_time_get(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count);
/* The rounds of the search of the RA window of a TX: more than the RA windows of a day */
#define CLIENT_RACH_TX_SEARCH_ROUNDS_MAX 100000U

static uint64_t client_rach_tx_time_select(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count,
	uint64_t not_before, bool service_probe, uint32_t *refill_skipped, int *error,
	uint64_t *chain_last_tx, uint8_t chain_slot_count, bool chain_short);

static uint64_t dect_phy_mac_client_next_rach_tx_time_from(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count,
	uint64_t not_before, bool service_probe, int *error);
static struct dect_phy_mac_client_association_data *dect_phy_mac_client_association_data_get(
	uint32_t target_long_rd_id);

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static bool client_rach_refill_enabled(
	const struct dect_phy_mac_client_association_data *association);
static void client_rach_exchange_plan_clear(
	struct dect_phy_mac_client_association_data *association);
static void client_rach_exchange_plan_rebuild(
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint8_t slot_count, uint64_t not_before);
static void client_rach_exchange_plan_topup(
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint8_t slot_count, uint64_t not_before);
static bool client_rach_exchange_plan_take(
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint8_t slot_count,
	uint64_t not_before, uint64_t *tx_start_out, bool *fb_short_out);
#endif

static bool dect_phy_mac_client_waiting_parent_beacon(
	struct dect_phy_mac_client_association_data *association)
{
	if (!association->waiting_parent_beacon) {
		return false;
	}
	if (association->target_nbr && association->target_nbr->time_rcvd_mdm_ticks !=
	    association->waiting_parent_beacon_time) {
		association->waiting_parent_beacon = false;
		return false;
	}
	return true;
}

static void dect_phy_mac_client_parent_beacon_wait(
	struct dect_phy_mac_nbr_info_list_item *target)
{
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(target->long_rd_id);

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS) &&
	    (!association || !association->waiting_parent_beacon)) {
		dect_mac_warn("Parent %u RACH resources unavailable; waiting for a fresh beacon",
			  target->long_rd_id);
	}
	if (association) {
		association->waiting_parent_beacon = true;
		association->waiting_parent_beacon_time = target->time_rcvd_mdm_ticks;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		client_rach_exchange_plan_clear(association);
#endif
	}
}

static bool client_sa_burst_active(
	const struct dect_phy_mac_client_association_data *association);

static bool client_parent_tx_reserves_airtime(uint32_t rx_handle)
{
	enum dect_phy_mac_device_type device_type = dect_common_settings_mac_device_type_get();

	if (device_type == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return true;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	return device_type == DECT_PHY_MAC_DEVICE_TYPE_PT && rx_handle != 0;
#else
	ARG_UNUSED(rx_handle);
	return false;
#endif
}

static int dect_phy_mac_client_parent_tx_enqueue(
	struct dect_phy_api_scheduler_list_item *item,
	const struct dect_phy_mac_nbr_info_list_item *target, uint32_t rx_handle,
	enum nrf_modem_dect_phy_rx_mode rx_mode, uint32_t rx_duration, uint8_t delay_subslots)
{
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();

	if (client_parent_tx_reserves_airtime(rx_handle)) {
		bool sa_burst = !rx_handle && !conf->tx.harq_feedback_requested &&
				client_sa_burst_active(dect_phy_mac_client_association_data_get(
					target->long_rd_id));
		uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
				     dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
		uint64_t delay = delay_subslots * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
		struct dect_phy_mac_radio_window window = {
			.owner = {
				.role = DECT_PHY_MAC_RADIO_PARENT,
				.link_id = target->long_rd_id,
				.generation = item->phy_op_handle,
			},
			.start = conf->frame_time,
			.duration = conf->length_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
			.channel = conf->channel,
		};

		if (margin > UINT32_MAX ||
		    window.start < conf->tx.phy_lbt_period ||
		    (rx_handle && (!rx_duration || rx_handle == item->phy_op_handle))) {
			dect_mac_error("Invalid parent transaction timing or handles");
			return -EINVAL;
		}
		window.start -= conf->tx.phy_lbt_period;
		window.duration += conf->tx.phy_lbt_period;
		if (rx_handle) {
			conf->tx.combined_tx_rx_use = true;
			conf->tx.combined_rx_op = (struct nrf_modem_dect_phy_rx_params) {
				.start_time = delay,
				.handle = rx_handle,
				.network_id = target->nw_id_32bit,
				.mode = rx_mode,
				.carrier = conf->channel,
				.duration = rx_duration,
				.rssi_level = settings->rx.expected_rssi_level,
				.rssi_interval = NRF_MODEM_DECT_PHY_RSSI_INTERVAL_OFF,
				.link_id = NRF_MODEM_DECT_PHY_LINK_UNSPECIFIED,
				.filter = {
					.is_short_network_id_used = true,
					.short_network_id = target->nw_id_8lsb,
					.receiver_identity = settings->common.short_rd_id,
				},
			};
			window.duration += delay + rx_duration;
		}
		window.in_place = client_sa_window_in_place(target, window.start,
							    window.start + window.duration);
		if (sa_burst && window.in_place) {
			/* Burst PDUs inside a parent SA place are paced by
			 * CLIENT_SA_BURST_GAP_SUBSLOTS (3 subslots) and followed by a burst DL RX
			 * window after the same gap, matching the scheduler transition allowance.
			 */
			uint64_t transition =
				dect_phy_ctrl_modem_latency_min_margin_between_ops_get();

			if (transition > UINT32_MAX) {
				dect_mac_error("Invalid parent burst transition allowance");
				return -ERANGE;
			}
			window.before = 0;
			window.after = transition;
		} else {
			window.before = margin;
			window.after = margin;
		}
		if (!dect_phy_mac_radio_available(&window)) {
			return -EBUSY;
		}
		int ret = dect_phy_mac_radio_reserve(&window, &conf->radio_reservation);

		if (ret) {
			if (ret != -EBUSY) {
				dect_mac_warn("Cannot admit parent %u transaction: %d",
					      target->long_rd_id, ret);
			}
			return ret;
		}
		conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
		conf->cb_radio_retire = dect_phy_mac_radio_retire;
		conf->cb_radio_release = dect_phy_mac_radio_release;
	}
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		dect_mac_error("Cannot queue parent %u transaction", target->long_rd_id);
		return -EBUSY;
	}
	return 0;
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.3.4: a missing response doubles CW_CURRENT and starts the
 * timer dectRachResourceFailure, and an ACK, a NACK or a MAC PDU response sets CW_CURRENT to
 * CW_MIN and stops the timer. The signalled CW multipliers are defined in clause 6.4.3.4
 * (Random Access Resource IE).
 */
static void dect_phy_mac_client_rach_cw_update(
	struct dect_phy_mac_client_association_data *association, bool collision)
{
	uint16_t minimum = association->target_nbr->ra_ie.cw_min_sig * 8U;
	uint16_t maximum = association->target_nbr->ra_ie.cw_max_sig * 256U;

	if (!collision) {
		dect_phy_mac_rach_response(&association->rach, minimum);
		return;
	}
	if (dect_phy_mac_rach_collision(&association->rach, minimum, maximum, k_uptime_get_32())) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->rach_failure_work,
					    K_MSEC(DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS));
	}
}
static int dect_phy_mac_client_rach_tx(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				struct dect_phy_mac_rach_tx_params *params);
static int dect_phy_mac_client_rach_tx_send(struct dect_phy_mac_nbr_info_list_item *target_nbr,
					    struct dect_phy_mac_rach_tx_params *params);
static int dect_phy_mac_client_keep_alive_tx(
	struct dect_phy_mac_client_association_data *association_data, const char *cause);
static void dect_phy_mac_client_associate_resp_timeout_worker(struct k_work *work_item);
static void client_rach_failure_worker(struct k_work *work_item);
static void dect_phy_mac_client_rach_tx_worker(struct k_work *work_item);
static int dect_phy_mac_client_dissociate_locked(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_associate_params *params, dect_phy_mac_association_rel_cause_t cause);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static void dect_phy_mac_client_harq_tx_retry(uint32_t ft_long_rd_id, uint8_t process);
static void dect_phy_mac_client_harq_occasion_worker(struct k_work *work_item);
static void dect_phy_mac_client_harq_watchdog_worker(struct k_work *work_item);
#endif

/**************************************************************************************************/

/* Smallest room that is worth a second SDU in a PDU: mux header, a DLC header with offset and a
 * few data bytes
 */
#define CLIENT_DLC_PACK_MIN_BYTES 16

static size_t client_tx_params_data_bound(const struct dect_phy_mac_rach_tx_params *params)
{
	if (!params->dlc_data_length) {
		return DECT_DATA_MAX_LEN;
	}
	return MIN(params->dlc_data_length + params->dlc2_data_length,
		   (uint16_t)DECT_DATA_MAX_LEN);
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* Size of params up to the used part of tx_data_str: DLC data, or a string with its terminator */
static size_t dect_phy_mac_client_tx_params_size(const struct dect_phy_mac_rach_tx_params *params)
{
	size_t bound = client_tx_params_data_bound(params);
	size_t data_size = params->dlc_data_length ?
		(size_t)params->dlc_data_length + params->dlc2_data_length : 0;

	if (!data_size) {
		const char *end = memchr(params->tx_data_str, '\0', bound);

		data_size = end ? (size_t)(end - params->tx_data_str + 1) : bound;
	}
	return offsetof(struct dect_phy_mac_rach_tx_params, tx_data_str) + data_size;
}

/* If the RX for the HARQ response has not completed this long after the TX of data in HARQ, e.g.
 * when the RX could not be scheduled, the FT is taken to have missed the TX.
 */
#define DECT_PHY_MAC_CLIENT_HARQ_WATCHDOG_MS 1000

/* Delay before a new attempt when the TX of HARQ or queued data cannot be scheduled */
#define DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS 100

/* The modem MAC FT sends the HARQ response 2 subslots after the end of the TX */
#define DECT_PHY_MAC_CLIENT_HARQ_RESP_DELAY_SUBSLOTS 2

/* Keep Alives sent for a non-zero buffer status of the FT without receiving data, before
 * waiting for paging. A response without data is normal while the FT prepares the next data.
 */
#define DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX 4

/* Keep dynamically assigned HARQ operation handles outside the fixed MAC handle ranges. */

/* The RX of a HARQ process still decides the use of the process and the radio. A released RX
 * only waits for the completion event of its cancel.
 */
static bool client_harq_rx_pending(const struct client_harq_process *slot)
{
	return slot->harq_rx_phy_handle && !slot->harq_rx_released;
}

static int client_harq_free_process(struct dect_phy_mac_client_association_data *association)
{
	for (int i = 0; i < MAX(association->harq_tx_limit, 1); i++) {
		if (!association->harq[i].harq_tx_phy_handle &&
		    !client_harq_rx_pending(&association->harq[i]) &&
		    dect_phy_mac_harq_tx_process_state_get(association->target_long_rd_id, i) ==
			    DECT_PHY_MAC_HARQ_TX_STATE_FREE) {
			return i;
		}
	}
	return -EBUSY;
}

static uint64_t client_harq_radio_available(void)
{
	uint64_t available = 0;

	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			struct client_harq_process *slot = &client_data.associations[i].harq[p];

			if (client_harq_rx_pending(slot)) {
				available = MAX(available, slot->harq_timing.rx_end);
			}
		}
	}
	return available;
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* Return the end of any pending HARQ TX+RX interval overlapping [start, end], or 0 if clear. */
static uint64_t client_harq_busy_end(uint64_t start, uint64_t end)
{
	uint64_t margin = dect_phy_ctrl_modem_latency_min_margin_between_ops_get() +
			  NRF_MODEM_DECT_LBT_PERIOD_MIN;
	uint64_t busy_end = 0;

	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			const struct client_harq_process *slot =
				&client_data.associations[i].harq[p];
			uint64_t busy_start;
			uint64_t rx_end;

			if (!client_harq_rx_pending(slot)) {
				continue;
			}
			busy_start = slot->harq_timing.tx_start > margin ?
				slot->harq_timing.tx_start - margin : 0;
			rx_end = slot->harq_timing.rx_end + margin;
			if (start < rx_end && end > busy_start) {
				busy_end = MAX(busy_end, rx_end);
			}
		}
	}
	return busy_end;
}
#endif

static bool dect_phy_mac_client_harq_tx_busy(uint32_t ft_long_rd_id)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(ft_long_rd_id);

	return association_data ? client_harq_free_process(association_data) < 0
				: dect_phy_mac_harq_tx_state_get(ft_long_rd_id) !=
					  DECT_PHY_MAC_HARQ_TX_STATE_FREE;
}

static void dect_phy_mac_client_harq_attempt_retire(
	struct dect_phy_mac_client_association_data *association_data, bool cancel_ops,
	uint8_t process)
{
	uint32_t handles[] = {
		association_data->harq[process].harq_tx_phy_handle,
		association_data->harq[process].harq_rx_phy_handle,
	};

	/* Invalidate before canceling: cancellation also produces completion events. */
	association_data->harq[process].harq_tx_phy_handle = 0;
	association_data->harq[process].harq_rx_phy_handle = 0;
	association_data->harq[process].harq_rx_released = false;
	association_data->harq[process].harq_watchdog_deadline_ms = 0;
	k_work_cancel_delayable(&association_data->harq[process].harq_watchdog_work);
	if (!cancel_ops) {
		return;
	}
	for (int i = 0; i < ARRAY_SIZE(handles); i++) {
		int ret;

		if (handles[i] == 0) {
			continue;
		}
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(handles[i]);
		ret = nrf_modem_dect_phy_cancel(handles[i]);
		if (ret) {
			dect_mac_warn("Cannot cancel retired HARQ operation %u: %d", handles[i],
				      ret);
		}
	}
}

static uint32_t dect_phy_mac_client_harq_phy_op_handle_alloc(void)
{
	uint32_t handle;

	do {
		handle = client_data.next_harq_phy_op_handle;
		if (handle < DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START ||
		    handle > DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_END) {
			handle = DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START;
		}
		client_data.next_harq_phy_op_handle =
			(handle == DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_END)
				? DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START
				: handle + 1;
	} while (dect_phy_mac_client_harq_phy_op_is_tx(handle) ||
		 dect_phy_mac_client_harq_phy_op_is_rx(handle));

	return handle;
}

static bool dect_phy_mac_client_harq_phy_op_is_tx_locked(uint32_t phy_op_handle)
{
	if (phy_op_handle == 0) {
		return false;
	}
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (client_data.associations[i].harq[p].harq_tx_phy_handle ==
			    phy_op_handle) {
				return true;
			}
		}
	}
	return false;
}

static bool dect_phy_mac_client_harq_phy_op_is_rx_locked(uint32_t phy_op_handle)
{
	if (phy_op_handle == 0) {
		return false;
	}
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (client_data.associations[i].harq[p].harq_rx_phy_handle ==
			    phy_op_handle) {
				return true;
			}
		}
	}
	return false;
}

static void dect_phy_mac_client_harq_watchdog_start(
	struct dect_phy_mac_client_association_data *association_data, uint64_t tx_time,
	uint32_t delay_ms, uint8_t process)
{
	uint64_t now = dect_app_modem_time_now();

	if (tx_time > now) {
		delay_ms += (uint32_t)MODEM_TICKS_TO_MS(tx_time - now);
	}
	association_data->harq[process].harq_watchdog_deadline_ms = k_uptime_get() + delay_ms;
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
				    &association_data->harq[process].harq_watchdog_work,
				    K_MSEC(delay_ms));
}

/* The TX of the data in HARQ cannot be scheduled: the data stays in HARQ and the TX is retried */
static void client_harq_tx_enqueue_failed(uint32_t ft_long_rd_id, uint8_t process, int ret,
					 const char *traffic)
{
	dect_phy_mac_client_harq_tx_retry(ft_long_rd_id, process);
	if (ret != -EBUSY) {
		dect_mac_warn("%s to FT %u is in HARQ: TX retried (%d)", traffic,
			      ft_long_rd_id, ret);
	}
}

static void dect_phy_mac_client_harq_tx_retry(uint32_t ft_long_rd_id, uint8_t process)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(ft_long_rd_id);

	dect_phy_mac_harq_tx_process_not_sent(ft_long_rd_id, process);
	if (association_data != NULL) {
		association_data->harq[process].harq_tx_phy_handle = 0;
		dect_phy_mac_client_harq_watchdog_start(association_data, 0,
							DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS, process);
	}
}

/* HARQ is used for data and Keep Alive to an FT that we are associated with. Converts the PHY
 * header to request HARQ feedback and adds pending HARQ feedback for the data of the FT.
 */
static bool dect_phy_mac_client_harq_tx_prepare(uint32_t ft_long_rd_id, const uint8_t *pdu,
						uint16_t pdu_len,
						union nrf_modem_dect_phy_hdr *phy_header,
						uint32_t epoch)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(ft_long_rd_id);
	struct dect_phy_header_type2_format0_t *header = (void *)phy_header;
	int ret;

	if (association_data == NULL ||
	    association_data->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		return false;
	}
	int process = client_harq_free_process(association_data);

	if (process < 0) {
		return false;
	}
	ret = dect_phy_mac_harq_tx_new_process(ft_long_rd_id, process, pdu, pdu_len, phy_header,
					       epoch);
	if (ret) {
		if (dect_phy_mac_security_enabled()) {
			dect_mac_warn("Cannot prepare secured HARQ TX for FT %u: %d",
				      ft_long_rd_id, ret);
		} else {
			dect_mac_warn("No HARQ TX process for FT %u (err %d): data sent without "
				      "retransmissions", ft_long_rd_id, ret);
		}
		return false;
	}
	dect_phy_mac_harq_rx_feedback_get(ft_long_rd_id, &header->feedback);
	association_data->harq[process].harq_tx_phy_handle =
		dect_phy_mac_client_harq_phy_op_handle_alloc();
	association_data->harq[process].harq_not_sent_count = 0;
	association_data->harq[process].harq_retx_sched_fail_count = 0;
	association_data->harq[process].harq_feedback_missed = false;
	return true;
}

/* RX for the HARQ response of the FT in the random access response window, after the scheduled
 * TX of the data in HARQ.
 */
static void
dect_phy_mac_client_harq_rx_prepare(struct dect_phy_mac_client_association_data *association_data,
				    uint64_t tx_time, uint8_t tx_slot_count, uint8_t process)
{
	memset(&association_data->harq[process].harq_timing, 0,
	       sizeof(association_data->harq[process].harq_timing));
	association_data->harq[process].harq_timing.tx_start = tx_time;
	association_data->harq[process].harq_timing.tx_end =
		tx_time + tx_slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	association_data->harq[process].harq_timing.rx_start =
		association_data->harq[process].harq_timing.tx_end +
		DECT_PHY_MAC_CLIENT_HARQ_RESP_DELAY_SUBSLOTS *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	association_data->harq[process].harq_timing.rx_end =
		association_data->harq[process].harq_timing.rx_start +
		client_harq_exchange_feedback_subslots(
			association_data->target_nbr,
			association_data->harq[process].harq_fb_short) *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	association_data->harq[process].harq_rx_released = false;
	association_data->harq[process].harq_rx_phy_handle =
		dect_phy_mac_client_harq_phy_op_handle_alloc();
}

static int
dect_phy_mac_client_harq_rx_schedule(struct dect_phy_mac_client_association_data *association_data,
				     struct dect_phy_mac_nbr_info_list_item *target_nbr,
				     uint64_t tx_time, uint8_t tx_slot_count, uint8_t process)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_api_scheduler_list_item_config *rx_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item;

	dect_phy_mac_client_harq_rx_prepare(association_data, tx_time, tx_slot_count, process);
	dect_phy_mac_client_harq_watchdog_start(association_data, tx_time,
						DECT_PHY_MAC_CLIENT_HARQ_WATCHDOG_MS, process);

	sched_list_item = dect_phy_api_scheduler_list_item_alloc_rx_element(&rx_conf);
	if (!sched_list_item) {
		dect_mac_error("(%s): No memory to RX HARQ feedback", __func__);
		association_data->harq[process].harq_rx_phy_handle = 0;
		association_data->dlc_admit.sched_rx_mem++;
		return -ENOMEM;
	}
	rx_conf->cb_op_completed = NULL;
	rx_conf->channel = target_nbr->channel;
	rx_conf->frame_time = association_data->harq[process].harq_timing.rx_start;
	rx_conf->start_slot = 0;
	/* A response with data has header format 000, which continuous RX doesn't receive */
	rx_conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT;
	rx_conf->rx.expected_rssi_level = current_settings->rx.expected_rssi_level;
	rx_conf->duration = client_harq_exchange_feedback_subslots(
				    target_nbr, association_data->harq[process].harq_fb_short) *
			       DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	rx_conf->rx.network_id = target_nbr->nw_id_32bit;
	rx_conf->rx.filter.is_short_network_id_used = true;
	rx_conf->rx.filter.short_network_id = target_nbr->nw_id_8lsb;
	rx_conf->rx.filter.receiver_identity = current_settings->common.short_rd_id;

	sched_list_item->priority = DECT_PRIORITY0_FORCE_RX;
	sched_list_item->phy_op_handle = association_data->harq[process].harq_rx_phy_handle;

	if (!dect_phy_api_scheduler_list_item_add(sched_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add failed", (__func__));
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		association_data->harq[process].harq_rx_phy_handle = 0;
		association_data->dlc_admit.sched_busy++;
		return -EBUSY;
	}
	association_data->harq[process].harq_timing.rx_queued = true;
	return 0;
}

static int dect_phy_mac_client_harq_parent_exchange_enqueue(
	struct dect_phy_api_scheduler_list_item *item,
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint64_t tx_time, uint8_t slot_count,
	uint8_t process)
{
	int ret;

	dect_phy_mac_client_harq_rx_prepare(association, tx_time, slot_count, process);
	ret = dect_phy_mac_client_parent_tx_enqueue(
		item, target, association->harq[process].harq_rx_phy_handle,
		NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT,
		client_harq_exchange_feedback_subslots(
			target, association->harq[process].harq_fb_short) *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS,
		DECT_PHY_MAC_CLIENT_HARQ_RESP_DELAY_SUBSLOTS);
	if (ret) {
		association->harq[process].harq_rx_phy_handle = 0;
		return ret;
	}
	association->harq[process].harq_timing.rx_queued = true;
	dect_phy_mac_client_harq_watchdog_start(association, tx_time,
						DECT_PHY_MAC_CLIENT_HARQ_WATCHDOG_MS, process);
	return 0;
}

static int dect_phy_mac_client_harq_tx_enqueue(
	struct dect_phy_api_scheduler_list_item *item,
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target)
{
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;
	uint64_t tx_time = conf->frame_time;
	uint8_t slot_count = conf->length_slots;
	const struct dect_phy_header_type2_format0_t *header = (const void *)&conf->tx.phy_header;
	uint8_t process = header->df_harq_process_number;
	int ret;

	if (exchange_last_tx && tx_time > exchange_last_tx) {
		uint64_t gap = (tx_time - exchange_last_tx) /
			       DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
		int bucket = gap < 5 ? gap : (gap < 9 ? 5 : (gap < 20 ? 6 : 7));

		exchange_gap[bucket]++;
	}
	exchange_last_tx = tx_time;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	    client_rach_refill_enabled(association)) {
		return dect_phy_mac_client_harq_parent_exchange_enqueue(
			item, association, target, tx_time, slot_count, process);
	}
	ret = dect_phy_mac_client_parent_tx_enqueue(item, target, 0, 0, 0, 0);
	if (ret) {
		return ret;
	}
	ret = dect_phy_mac_client_harq_rx_schedule(association, target, tx_time, slot_count,
						   process);
	if (ret) {
		dect_mac_warn("No RX for HARQ feedback from FT %u: err %d", target->long_rd_id,
			      ret);
	}
	return 0;
}

/* Retransmission in the next random access occasion of the FT */
static int dect_phy_mac_client_harq_retx_schedule(uint32_t ft_long_rd_id, uint8_t process)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(ft_long_rd_id);
	struct dect_phy_mac_nbr_info_list_item *target_nbr =
		dect_phy_mac_nbr_info_get_by_long_rd_id(ft_long_rd_id);
	struct dect_phy_api_scheduler_list_item_config *tx_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item;
	struct dect_phy_header_type2_format0_t *header;
	union nrf_modem_dect_phy_hdr phy_header;
	uint64_t ra_start_mdm_ticks;
	uint64_t not_before;
	int8_t tx_power_dbm;
	uint8_t retx_count;
	uint8_t slot_count;
	int ret;

	if (target_nbr == NULL || association_data == NULL) {
		return -ENOENT;
	}
	sched_list_item = dect_phy_api_scheduler_list_item_alloc_tx_element(&tx_conf);
	if (!sched_list_item) {
		return -ENOMEM;
	}
	ret = dect_phy_mac_harq_tx_process_retx_get(
		ft_long_rd_id, process, sched_list_item->sched_config.tx.encoded_payload_pdu,
		DECT_DATA_MAX_LEN, &sched_list_item->sched_config.tx.encoded_payload_pdu_size,
		&phy_header);
	if (ret) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	header = (void *)&phy_header;
	dect_phy_mac_harq_rx_feedback_get(ft_long_rd_id, &header->feedback);
	slot_count = header->packet_length + 1;
	retx_count = dect_phy_mac_harq_tx_process_count_get(ft_long_rd_id, process) - 1;
	tx_power_dbm = dect_phy_mac_link_retx_tx_power_get(
		ft_long_rd_id,
		dect_phy_mac_nbr_cluster_max_tx_power_get(ft_long_rd_id,
							  association_data->tx_power_dbm),
		retx_count);
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL)) {
		header->transmit_power = dect_common_utils_dbm_to_phy_tx_power(tx_power_dbm);
	}
	not_before = client_harq_radio_available();
	if (association_data->harq[process].harq_timing.tx_observed &&
	    association_data->harq[process].harq_timing.tx_status ==
		    NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY) {
		int32_t beacon_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			target_nbr->beacon_msg.cluster_beacon_period);
		const dect_phy_mac_random_access_resource_ie_t *ra = &target_nbr->ra_ie;
		bool sparse_ra = beacon_ms > 0 &&
			ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES &&
			(uint64_t)ra->repetition * DECT_RADIO_FRAME_DURATION_MS >=
				(uint64_t)beacon_ms;

		if (sparse_ra) {
			/* Spread concurrent LBT-busy retries across sparse RA periods */
			uint32_t skip = sys_rand32_get() & 1U;

			if (skip) {
				uint64_t defer_ms = (uint64_t)beacon_ms +
						    (uint64_t)beacon_ms / 2U;
				uint64_t retry_after =
					association_data->harq[process].harq_timing.tx_start +
					MS_TO_MODEM_TICKS(defer_ms);

				not_before = MAX(not_before, retry_after);
			}
		}
	}
	if (association_data->harq[process].harq_feedback_missed &&
	    CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_INTERVAL_MS) {
		/* No feedback: give the parent time to recover before the next attempt */
		not_before = MAX(not_before,
				 association_data->harq[process].harq_timing.tx_start +
					 MS_TO_MODEM_TICKS(
						 CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_INTERVAL_MS));
	}

	tx_conf->address_info.network_id = target_nbr->nw_id_32bit;
	tx_conf->address_info.transmitter_long_rd_id = current_settings->common.transmitter_id;
	tx_conf->address_info.receiver_long_rd_id = ft_long_rd_id;
	tx_conf->cb_op_completed = NULL;
	tx_conf->channel = target_nbr->channel;
	tx_conf->start_slot = 0;
	tx_conf->interval_mdm_ticks = 0;
	tx_conf->length_slots = slot_count;
	tx_conf->length_subslots = 0;
	tx_conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	tx_conf->tx.phy_lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	tx_conf->tx.harq_feedback_requested = false;
	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE2;
	memcpy(&sched_list_item->sched_config.tx.phy_header.type_2, &phy_header.type_2,
	       sizeof(phy_header.type_2));
	sched_list_item->priority = DECT_PRIORITY0_FORCE_TX;
	association_data->harq[process].harq_tx_phy_handle =
		dect_phy_mac_client_harq_phy_op_handle_alloc();
	sched_list_item->phy_op_handle = association_data->harq[process].harq_tx_phy_handle;

	bool fb_short = false;

	if (client_rach_refill_enabled(association_data) &&
	    client_rach_exchange_plan_take(association_data, target_nbr, slot_count,
					   not_before, &ra_start_mdm_ticks, &fb_short)) {
		ret = 0;
	} else {
		ra_start_mdm_ticks = dect_phy_mac_client_next_rach_tx_time_from(
			target_nbr, slot_count, not_before, false, &ret);
	}
	if (ra_start_mdm_ticks == 0) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		association_data->harq[process].harq_tx_phy_handle = 0;
		dect_phy_mac_harq_tx_process_not_sent(ft_long_rd_id, process);
		return ret;
	}
	tx_conf->frame_time = ra_start_mdm_ticks;
	association_data->harq[process].harq_fb_short = fb_short;
	ret = dect_phy_mac_client_harq_tx_enqueue(sched_list_item, association_data, target_nbr);
	if (ret) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		association_data->harq[process].harq_tx_phy_handle = 0;
		dect_phy_mac_harq_tx_process_not_sent(ft_long_rd_id, process);
		return ret;
	}
	client_data.last_tx_time_mdm_ticks = ra_start_mdm_ticks;
	association_data->harq[process].harq_feedback_missed = false;
	if (client_rach_refill_enabled(association_data)) {
		client_rach_exchange_plan_topup(association_data, target_nbr, slot_count,
						client_harq_radio_available());
	}
	if (dect_phy_mac_harq_tx_process_count_get(ft_long_rd_id, process) == 1) {
		dect_mac_print("HARQ TX to FT %u scheduled again at frame time %llu",
			   ft_long_rd_id, ra_start_mdm_ticks);
		return 0;
	}
	dect_mac_print("HARQ retransmission #%d (redundancy version %d, %d dBm) to FT %u scheduled "
		       "at frame time %llu",
		       retx_count, header->df_redundancy_version,
		       dect_common_utils_phy_tx_power_to_dbm(header->transmit_power),
		       ft_long_rd_id, ra_start_mdm_ticks);
	return 0;
}

struct dect_phy_mac_client_tx_queue_item {
	sys_snode_t node;
	/* Holds only the used part of params.tx_data_str */
	struct dect_phy_mac_rach_tx_params params;
};

/* Returns the number of data in the queue, or a negative error. head: the data was got from the
 * queue and is put back first, regardless of the queue limit.
 */
static int dect_phy_mac_client_tx_queue_add(
	struct dect_phy_mac_client_association_data *association_data,
	struct dect_phy_mac_rach_tx_params *params, bool head)
{
	size_t params_size = dect_phy_mac_client_tx_params_size(params);
	struct dect_phy_mac_client_tx_queue_item *item = dect_phy_mac_mem_alloc(
		offsetof(struct dect_phy_mac_client_tx_queue_item, params) + params_size);
	k_spinlock_key_t key;
	uint16_t count;

	if (item == NULL) {
		dect_mac_error("(%s): No memory to queue data to FT %u", __func__,
			   params->target_long_rd_id);
		return -ENOMEM;
	}
	memcpy(&item->params, params, params_size);

	key = k_spin_lock(&association_data->tx_queue_lock);
	if (!head &&
	    association_data->tx_queue_count >=
		    CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS) {
		k_spin_unlock(&association_data->tx_queue_lock, key);
		dect_phy_mac_mem_free(item);
		dect_mac_error("TX queue is full: data to FT %u not sent",
			       params->target_long_rd_id);
		return -ENOBUFS;
	}
	if (head) {
		sys_slist_prepend(&association_data->tx_queue, &item->node);
	} else {
		sys_slist_append(&association_data->tx_queue, &item->node);
	}
	count = ++association_data->tx_queue_count;
	k_spin_unlock(&association_data->tx_queue_lock, key);

	return count;
}

static bool dect_phy_mac_client_tx_queue_get(
	struct dect_phy_mac_client_association_data *association_data,
	struct dect_phy_mac_rach_tx_params *params_out)
{
	k_spinlock_key_t key = k_spin_lock(&association_data->tx_queue_lock);
	sys_snode_t *node = sys_slist_get(&association_data->tx_queue);
	struct dect_phy_mac_client_tx_queue_item *item;

	if (node != NULL) {
		association_data->tx_queue_count--;
	}
	k_spin_unlock(&association_data->tx_queue_lock, key);

	if (node == NULL) {
		return false;
	}
	item = CONTAINER_OF(node, struct dect_phy_mac_client_tx_queue_item, node);
	memcpy(params_out, &item->params, dect_phy_mac_client_tx_params_size(&item->params));
	dect_phy_mac_mem_free(item);
	return true;
}

static bool dect_phy_mac_client_tx_queue_is_empty(
	struct dect_phy_mac_client_association_data *association_data)
{
	k_spinlock_key_t key = k_spin_lock(&association_data->tx_queue_lock);
	bool empty = sys_slist_is_empty(&association_data->tx_queue);

	k_spin_unlock(&association_data->tx_queue_lock, key);
	return empty;
}

static void dect_phy_mac_client_tx_queue_flush(
	struct dect_phy_mac_client_association_data *association_data)
{
	k_spinlock_key_t key = k_spin_lock(&association_data->tx_queue_lock);
	sys_slist_t flushed = association_data->tx_queue;
	sys_snode_t *node;

	sys_slist_init(&association_data->tx_queue);
	association_data->tx_queue_count = 0;
	association_data->tx_queue_retry_count = 0;
	k_spin_unlock(&association_data->tx_queue_lock, key);

	while ((node = sys_slist_get(&flushed)) != NULL) {
		dect_phy_mac_mem_free(
			CONTAINER_OF(node, struct dect_phy_mac_client_tx_queue_item, node));
	}
}

static void dect_phy_mac_client_harq_association_reset(
	struct dect_phy_mac_client_association_data *association_data)
{
	for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
		dect_phy_mac_client_harq_attempt_retire(association_data, true, p);
		association_data->harq[p].harq_not_sent_count = 0;
		association_data->harq[p].harq_retx_sched_fail_count = 0;
	}
	association_data->harq_occasion_pending = false;
	k_work_cancel_delayable(&association_data->harq_occasion_work);
	dect_phy_mac_client_tx_queue_flush(association_data);
	client_rach_exchange_plan_clear(association_data);
	dect_phy_mac_harq_peer_reset(association_data->target_long_rd_id);
	association_data->harq_tx_limit = 1;
	association_data->harq_rx_limit = 1;
	association_data->ft_buffer_status = 0;
	association_data->ft_buffer_poll_count = 0;
	association_data->reply_poll_count = 0;
	association_data->reply_poll_at_ms = 0;
	association_data->paging_keep_alive_pending = false;
	association_data->maintenance_keep_alive_pending = false;
}

/* Errors after which the data can be sent later */
static bool dect_phy_mac_client_tx_error_is_transient(int err)
{
	return err == -EAGAIN || err == -EBUSY || err == -ENOMEM || err == -ENOENT;
}

static void dect_phy_mac_client_harq_occasion_retry(
	struct dect_phy_mac_client_association_data *association_data)
{
	association_data->harq_occasion_pending = true;
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
				    &association_data->harq_occasion_work,
				    K_MSEC(DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS));
}

/* The FT reported queued data in its last HARQ response: poll for it without waiting for paging */
static bool dect_phy_mac_client_ft_buffer_poll_needed(
	const struct dect_phy_mac_client_association_data *association_data)
{
	return association_data->ft_buffer_status != 0 &&
	       association_data->ft_buffer_poll_count < DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX;
}

/* The FT usually queues its reply to uplink data, e.g. to a ping, after it has sent the HARQ
 * response to that data. Poll for the reply after a delay instead of waiting for paging.
 */
static void dect_phy_mac_client_reply_poll_schedule(
	struct dect_phy_mac_client_association_data *association_data)
{
	uint32_t due_ms = k_uptime_get_32() + CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_DELAY_MS;

	association_data->reply_poll_at_ms = (due_ms != 0) ? due_ms : 1;
	association_data->harq_occasion_pending = true;
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association_data->harq_occasion_work,
				    K_MSEC(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_DELAY_MS));
}

/* The HARQ TX process got free: queued data is sent next, or else a Keep Alive with HARQ that
 * carries the feedback for the FT's data, polls for the data queued in the FT, or polls for the
 * FT's reply to the last uplink data, without waiting for paging. The FT can send more data in
 * the HARQ response.
 */
static void dect_phy_mac_client_harq_occasion_worker_locked(struct k_work *work_item)
{
	struct k_work_delayable *delayable_work = k_work_delayable_from_work(work_item);
	struct dect_phy_mac_client_association_data *association_data =
		CONTAINER_OF(delayable_work, struct dect_phy_mac_client_association_data,
			     harq_occasion_work);
	uint32_t ft_long_rd_id = association_data->target_long_rd_id;
	struct dect_phy_mac_nbr_info_list_item *target_nbr;
	struct dect_phy_mac_rach_tx_params params;
	int ret = 0;

	if (association_data->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		association_data->harq_occasion_pending = false;
		return;
	}
	if (!association_data->harq_occasion_pending) {
		return;
	}
	if (dect_phy_mac_client_waiting_parent_beacon(association_data)) {
		dect_phy_mac_client_harq_occasion_retry(association_data);
		return;
	}

	if (dect_phy_mac_client_harq_tx_busy(ft_long_rd_id)) {
		/* Data in HARQ: the next occasion is when the HARQ TX process gets free */
		if (association_data->paging_keep_alive_pending ||
		    association_data->maintenance_keep_alive_pending) {
			dect_phy_mac_client_harq_occasion_retry(association_data);
			return;
		}
	} else if (dect_phy_mac_client_tx_queue_get(association_data, &params)) {
		target_nbr = dect_phy_mac_nbr_info_get_by_long_rd_id(params.target_long_rd_id);
		ret = (target_nbr == NULL) ? -ENOENT
					   : dect_phy_mac_client_rach_tx_send(target_nbr, &params);
		if (dect_phy_mac_client_tx_error_is_transient(ret) &&
		    (ret == -EAGAIN || association_data->tx_queue_retry_count <
			    CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX) &&
		    dect_phy_mac_client_tx_queue_add(association_data, &params, true) > 0) {
			if (ret != -EAGAIN) {
				association_data->tx_queue_retry_count++;
				dect_mac_warn("Cannot send queued data to FT %u (err %d): retrying",
					  params.target_long_rd_id, ret);
			}
			dect_phy_mac_client_harq_occasion_retry(association_data);
			return;
		}
		association_data->tx_queue_retry_count = 0;
		if (ret) {
			dect_mac_error("Cannot send queued data to FT %u (err %d): data discarded",
				   params.target_long_rd_id, ret);
		}
		if (!dect_phy_mac_client_harq_tx_busy(ft_long_rd_id) &&
		    !dect_phy_mac_client_tx_queue_is_empty(association_data)) {
			/* Not sent in HARQ: no HARQ occasion for the rest of the queue */
			k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
						    &association_data->harq_occasion_work,
						    K_NO_WAIT);
			return;
		}
	} else if (client_dlc_has_data(association_data)) {
		association_data->harq_occasion_pending = false;
		client_dlc_wake(association_data);
		return;
	} else if (!association_data->maintenance_keep_alive_pending &&
		   (association_data->paging_keep_alive_pending ||
		    dect_phy_mac_harq_rx_feedback_pending(ft_long_rd_id) ||
		    dect_phy_mac_client_ft_buffer_poll_needed(association_data) ||
		    association_data->reply_poll_count != 0) &&
		   client_dl_hold(association_data)) {
		/* Only downlink is waiting: the queues to the children are full */
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->harq_occasion_work,
					    K_MSEC(CLIENT_DL_HOLD_STEP_MS));
		return;
	} else if (association_data->paging_keep_alive_pending) {
		poll_paged++;
		ret = dect_phy_mac_client_keep_alive_tx(association_data, "Paged by");
		if (!ret) {
			association_data->paging_keep_alive_pending = false;
		} else {
			dect_mac_warn("Cannot respond to paging from FT %u: %d",
				      ft_long_rd_id, ret);
		}
	} else if (association_data->maintenance_keep_alive_pending) {
		ret = dect_phy_mac_client_keep_alive_tx(association_data,
							"Association maintenance to");
		if (!ret) {
			association_data->maintenance_keep_alive_pending = false;
		} else {
			dect_mac_warn("Cannot send Keep Alive to FT %u: %d", ft_long_rd_id, ret);
		}
	} else if (dect_phy_mac_harq_rx_feedback_pending(ft_long_rd_id)) {
		poll_feedback++;
		ret = dect_phy_mac_client_keep_alive_tx(association_data, "HARQ feedback to");
		if (ret) {
			dect_mac_warn("Cannot send HARQ feedback to FT %u: %d", ft_long_rd_id, ret);
		}
	} else if (dect_phy_mac_client_ft_buffer_poll_needed(association_data)) {
		association_data->ft_buffer_poll_count++;
		poll_buffer++;
		if (association_data->ft_buffer_poll_count >= DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX) {
			poll_limit++;
		}
		ret = dect_phy_mac_client_keep_alive_tx(association_data, "Buffer status poll to");
		if (ret) {
			dect_mac_warn("Cannot poll FT %u for queued data: %d", ft_long_rd_id, ret);
		}
	} else if (association_data->reply_poll_count != 0) {
		int32_t wait_ms;

		if (association_data->reply_poll_at_ms == 0) {
			dect_phy_mac_client_reply_poll_schedule(association_data);
			return;
		}
		wait_ms = (int32_t)(association_data->reply_poll_at_ms - k_uptime_get_32());
		if (wait_ms > 0) {
			k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
						    &association_data->harq_occasion_work,
						    K_MSEC(wait_ms));
			return;
		}
		association_data->reply_poll_count--;
		association_data->reply_poll_at_ms = 0;
		poll_reply++;
		ret = dect_phy_mac_client_keep_alive_tx(association_data, "Reply poll to");
		if (ret) {
			dect_mac_warn("Cannot poll FT %u for a reply: %d", ft_long_rd_id, ret);
		}
	}
	association_data->harq_occasion_pending = false;
	if (!dect_phy_mac_client_harq_tx_busy(ft_long_rd_id) &&
	    client_dlc_has_data(association_data)) {
		client_dlc_wake(association_data);
	}
	if (!dect_phy_mac_mesh_active() &&
	    !dect_phy_mac_cluster_beacon_is_running() && !dect_phy_mac_client_harq_tx_ongoing() &&
	    !dect_phy_mac_cluster_beacon_direct_active() &&
	    (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	     !dect_phy_mac_client_is_active()) &&
	    !dect_phy_mac_client_association_ongoing() &&
	    !dect_phy_mac_client_rach_tx_ongoing()) {
		dect_phy_ctrl_ext_command_stop();
	}
}

static void dect_phy_mac_client_harq_occasion_check(
	struct dect_phy_mac_client_association_data *association_data)
{
	uint32_t ft_long_rd_id = association_data->target_long_rd_id;

	if (dect_phy_mac_client_tx_queue_is_empty(association_data) &&
	    client_dlc_has_data(association_data)) {
		client_dlc_wake(association_data);
		return;
	}
	if (!dect_phy_mac_client_tx_queue_is_empty(association_data) ||
	    association_data->paging_keep_alive_pending ||
	    association_data->maintenance_keep_alive_pending ||
	    dect_phy_mac_harq_rx_feedback_pending(ft_long_rd_id) ||
	    dect_phy_mac_client_ft_buffer_poll_needed(association_data)) {
		association_data->harq_occasion_pending = true;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->harq_occasion_work, K_NO_WAIT);
		return;
	}
	if (association_data->reply_poll_count != 0) {
		dect_phy_mac_client_reply_poll_schedule(association_data);
	}
}

/**************************************************************************************************/

/* Association maintenance of the PT, ETSI TS 103 636-4 V2.2.1, clause 5.8.7: an uplink
 * transmission that gets a downlink response restarts the KeepAlivePeriod timer with UL_PERIOD,
 * and a Keep Alive is sent when it expires. The Keep Alive is repeated until the parent
 * responds, which the clause leaves to the implementation. A parent that does not respond for
 * the release window of the DLC settings is released.
 */

static void client_liveness_schedule(struct dect_phy_mac_client_association_data *association,
				     uint32_t delay_ms)
{
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->liveness_work,
				    K_MSEC(delay_ms));
}

static void client_liveness_release(struct dect_phy_mac_client_association_data *association,
				    uint32_t now_ms)
{
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = association->target_long_rd_id,
		.tx_power_dbm = dect_common_settings_ref_get()->tx.power_dbm,
	};

	dect_mac_warn("Parent long RD ID %u: no response for %u ms; "
		      "releasing association for reacquisition", params.target_long_rd_id,
		      now_ms - association->liveness.failure_start_ms);
	/* Fresh beacons do not prove that the parent still has our association. */
	(void)dect_phy_mac_client_dissociate_locked(association->target_nbr, &params,
		DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_BAD_RADIO_QUALITY);
}

/* Stagger maintenance Keep Alives across sparse parent RA periods in SA burst mode using the
 * parent's shared SFN sequence and this PT's own SA place, so sibling leaves do not collide on
 * the same sparse RA window.
 */
static uint32_t client_liveness_next_wait_ms(
	const struct dect_phy_mac_client_association_data *association, uint32_t now_ms)
{
	uint32_t ul_period_ms = dect_phy_mac_ul_period_ms(association->ul_period);
	uint32_t base_wait = dect_phy_mac_liveness_keep_alive_wait_ms(
		&association->liveness, now_ms, ul_period_ms);

	if (base_wait == UINT32_MAX || base_wait == 0 || association->liveness.failing) {
		return base_wait;
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	const struct dect_phy_mac_nbr_info_list_item *target = association->target_nbr;

	if (!client_sa_burst_active(association) || !target || !target->time_rcvd_mdm_ticks) {
		return base_wait;
	}
	int32_t beacon_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target->beacon_msg.cluster_beacon_period);
	const dect_phy_mac_random_access_resource_ie_t *ra = &target->ra_ie;

	if (beacon_ms <= 0 || ul_period_ms < 3U * (uint32_t)beacon_ms) {
		return base_wait;
	}
	bool sparse_ra = ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE ||
		(ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES &&
		 (uint64_t)ra->repetition * DECT_RADIO_FRAME_DURATION_MS >= (uint64_t)beacon_ms);

	if (!sparse_ra) {
		return base_wait;
	}
	uint32_t slots = MIN(7U, (ul_period_ms / (uint32_t)beacon_ms) - 1U);
	uint32_t lead_ms = slots * (uint32_t)beacon_ms;
	uint32_t elapsed = now_ms - association->liveness.last_response_ms;

	if (elapsed < ul_period_ms - lead_ms) {
		return (ul_period_ms - lead_ms) - elapsed;
	}

	uint32_t step = ((uint32_t)beacon_ms / DECT_RADIO_FRAME_DURATION_MS) & 0xFFU;
	uint32_t g = step ? step : 256U;
	uint32_t b = 256U;

	while (b) {
		uint32_t tmp = g % b;

		g = b;
		b = tmp;
	}
	uint32_t mod = 256U / g;
	uint32_t step_r = (step / g) % mod;
	uint32_t inv = 1U;

	for (uint32_t k = 1U; k < mod; k++) {
		if ((step_r * k) % mod == 1U) {
			inv = k;
			break;
		}
	}
	uint32_t sfn_seq = (((uint32_t)target->beacon_msg.system_frame_number / g) * inv) % mod;
	uint64_t now_ticks = dect_app_modem_time_now();
	uint64_t period_ticks = MS_TO_MODEM_TICKS((uint64_t)beacon_ms);
	uint64_t since_ticks = now_ticks >= target->time_rcvd_mdm_ticks ?
			       now_ticks - target->time_rcvd_mdm_ticks : 0;
	uint32_t extra_beacons = (uint32_t)(since_ticks / period_ticks);
	uint32_t in_period_ms =
		(uint32_t)((since_ticks % period_ticks) / MS_TO_MODEM_TICKS(1U));
	uint32_t cur_slot = (sfn_seq + extra_beacons) % mod % slots;
	uint32_t min_pos = UINT32_MAX;

	for (uint8_t p = 0; p < association->sa_count; p++) {
		uint32_t pos = (uint32_t)association->sa_place[p].first_frame *
			       DECT_PHY_MAC_SA_FRAME_SLOTS +
			       association->sa_place[p].start_slot;

		if (pos < min_pos) {
			min_pos = pos;
		}
	}
	uint32_t phase = ((min_pos == UINT32_MAX ? 0U : min_pos) +
			  association->liveness_phase_offset) % slots;
	uint32_t anchor_ms = MIN(300U, (uint32_t)beacon_ms / 3U);

	if (cur_slot == phase) {
		if (in_period_ms < anchor_ms) {
			return MIN(anchor_ms - in_period_ms, base_wait);
		}
		if (in_period_ms <= anchor_ms + (uint32_t)beacon_ms / 2U) {
			return 0;
		}
		uint32_t next_cycle = ((uint32_t)beacon_ms - in_period_ms) +
				      (slots - 1U) * (uint32_t)beacon_ms + anchor_ms;

		return MIN(next_cycle, base_wait);
	}
	uint32_t delta = (phase + slots - cur_slot) % slots;
	uint32_t delay_ms = ((uint32_t)beacon_ms - in_period_ms) +
			    (delta - 1U) * (uint32_t)beacon_ms + anchor_ms;

	return MIN(delay_ms, base_wait);
#else
	return base_wait;
#endif
}

static void client_liveness_start(struct dect_phy_mac_client_association_data *association)
{
	uint32_t now_ms = k_uptime_get_32();

	dect_phy_mac_liveness_start(&association->liveness, now_ms);
	association->liveness_phase_offset = 0;
	association->maintenance_keep_alive_pending = false;
	client_liveness_schedule(association, client_liveness_next_wait_ms(association, now_ms));
}

static void client_liveness_stop(struct dect_phy_mac_client_association_data *association)
{
	k_work_cancel_delayable(&association->liveness_work);
	association->maintenance_keep_alive_pending = false;
}

/* The parent responded to an uplink transmission, with an ACK or a NACK */
static void client_liveness_response(struct dect_phy_mac_client_association_data *association)
{
	bool was_failing = association->liveness.failing;

	dect_phy_mac_liveness_response(&association->liveness, k_uptime_get_32());
	association->maintenance_keep_alive_pending = false;
	if (was_failing) {
		client_liveness_schedule(association,
					 dect_phy_mac_ul_period_ms(association->ul_period));
	}
}

/* An uplink transmission got no response, also after the retransmissions. Returns true if the
 * association was released.
 */
static bool client_liveness_failure(struct dect_phy_mac_client_association_data *association)
{
	uint32_t now_ms = k_uptime_get_32();
	bool was_failing = association->liveness.failing;

	if (dect_phy_mac_liveness_failure(&association->liveness, now_ms,
					  dect_common_settings_dlc_release_window_ms_get())) {
		client_liveness_release(association, now_ms);
		return true;
	}
	if (!was_failing) {
		/* Probe the parent at the retry interval from now on */
		client_liveness_schedule(association,
					 CONFIG_DECT_PHY_MAC_SAMPLE_PT_KEEP_ALIVE_RETRY_MS);
	}
	return false;
}

static void client_liveness_worker_locked(struct k_work *work_item)
{
	struct k_work_delayable *delayable_work = k_work_delayable_from_work(work_item);
	struct dect_phy_mac_client_association_data *association =
		CONTAINER_OF(delayable_work, struct dect_phy_mac_client_association_data,
			     liveness_work);
	uint32_t now_ms = k_uptime_get_32();
	uint32_t wait_ms;

	if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		return;
	}
	if (dect_phy_mac_liveness_release_due(&association->liveness, now_ms,
					      dect_common_settings_dlc_release_window_ms_get())) {
		client_liveness_release(association, now_ms);
		return;
	}
	wait_ms = client_liveness_next_wait_ms(association, now_ms);
	if (wait_ms == UINT32_MAX) {
		return;
	}
	if (wait_ms == 0) {
		association->maintenance_keep_alive_pending = true;
		dect_phy_mac_client_harq_occasion_check(association);
		wait_ms = CONFIG_DECT_PHY_MAC_SAMPLE_PT_KEEP_ALIVE_RETRY_MS;
	}
	client_liveness_schedule(association, wait_ms);
}

static void client_liveness_worker(struct k_work *work_item)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	client_liveness_worker_locked(work_item);
	k_mutex_unlock(&client_lock);
}

/**************************************************************************************************/

static void
dect_phy_mac_client_harq_tx_continue(struct dect_phy_mac_client_association_data *association_data,
				     uint8_t process);

static void dect_phy_mac_client_harq_pcc_handle_locked(
	struct dect_phy_common_op_pcc_rcv_params *params)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	const struct dect_phy_header_type2_format0_t *header = (const void *)&params->phy_header;
	struct dect_phy_mac_client_association_data *association_data = NULL;
	enum dect_phy_mac_harq_tx_result result;
	uint32_t ft_long_rd_id;

	if (params->pcc_status.header_status != NRF_MODEM_DECT_PHY_HDR_STATUS_VALID ||
	    params->pcc_status.phy_type != DECT_PHY_HEADER_TYPE2 ||
	    params->receiver_short_rd_id != current_settings->common.short_rd_id) {
		return;
	}
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state ==
			    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
		    client_data.associations[i].target_nbr->short_rd_id ==
			    params->transmitter_short_rd_id &&
		    client_data.associations[i].target_nbr->nw_id_8lsb == params->short_nw_id) {
			association_data = &client_data.associations[i];
			break;
		}
	}
	if (association_data == NULL) {
		return;
	}
	ft_long_rd_id = association_data->target_long_rd_id;

	int process = -1;

	for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
		if (params->pcc_status.handle != 0 &&
		    params->pcc_status.handle == association_data->harq[p].harq_rx_phy_handle &&
		    !association_data->harq[p].harq_rx_released) {
			process = p;
		}
	}
	if (process < 0) {
		return;
	}
	client_liveness_response(association_data);
	association_data->ft_buffer_status =
		(header->feedback.format1.format == 1) ? header->feedback.format1.buffer_status : 0;
	if (header->format == DECT_PHY_HEADER_FORMAT_000) {
		dect_phy_mac_harq_rx_pcc_handle(params->stf_start_time, ft_long_rd_id, header);
		association_data->ft_buffer_poll_count = 0;
		/* Stop reply polls once the FT signals queued data (buffer status) in the
		 * feedback; an empty HARQ response can still be followed by a reply queued
		 * from the PDC path (for example CDD).
		 */
		if (association_data->ft_buffer_status != 0) {
			association_data->reply_poll_count = 0;
		}
	}
	if (header->feedback.format1.format == 1) {
		result = dect_phy_mac_harq_tx_feedback_handle(ft_long_rd_id, &header->feedback);
		if (result != DECT_PHY_MAC_HARQ_TX_RESULT_NONE) {
			dect_phy_mac_client_rach_cw_update(association_data, false);
		}
		dect_phy_mac_harq_tx_result_print(
			ft_long_rd_id, result,
			dect_phy_mac_harq_tx_feedback_is_valid(&header->feedback));
		if (result != DECT_PHY_MAC_HARQ_TX_RESULT_NONE &&
		    header->format != DECT_PHY_HEADER_FORMAT_000) {
			/* A response without data has no PDC to follow: end the RX of the
			 * exchange here and release the HARQ process without waiting for the
			 * completion of the RX, so that the next exchange is planned at once.
			 * The completion of the cancelled RX only matches the released handle.
			 */
			association_data->harq[process].harq_rx_released = true;
			(void)nrf_modem_dect_phy_cancel(params->pcc_status.handle);
			dect_phy_mac_client_harq_tx_continue(association_data, process);
		}
	}
}

/* The feedback for the TX was handled or missed: a pending retransmission is scheduled, or the
 * next TX to the FT follows when the HARQ TX process got free.
 */
static void
dect_phy_mac_client_harq_tx_continue(struct dect_phy_mac_client_association_data *association_data,
				     uint8_t process)
{
	uint32_t ft_long_rd_id = association_data->target_long_rd_id;
	int ret;

	if (dect_phy_mac_harq_tx_process_state_get(ft_long_rd_id, process) ==
	    DECT_PHY_MAC_HARQ_TX_STATE_RETX) {
		if (dect_phy_mac_client_waiting_parent_beacon(association_data)) {
			dect_phy_mac_client_harq_watchdog_start(
				association_data, 0, DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS, process);
			return;
		}
		ret = dect_phy_mac_client_harq_retx_schedule(ft_long_rd_id, process);
		if (!ret) {
			association_data->harq[process].harq_retx_sched_fail_count = 0;
		} else if (ret == -EAGAIN) {
			dect_phy_mac_client_harq_watchdog_start(
				association_data, 0, DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS, process);
			return;
		} else if (++association_data->harq[process].harq_retx_sched_fail_count >
			   CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX) {
			dect_mac_warn("Cannot schedule HARQ retransmission to FT %u (err %d): "
				  "data discarded", ft_long_rd_id, ret);
			dect_phy_mac_harq_tx_process_flush(ft_long_rd_id, process);
			association_data->harq[process].harq_tx_phy_handle = 0;
		} else {
			dect_mac_warn("Cannot schedule HARQ retransmission to FT %u (err %d): "
				  "retrying", ft_long_rd_id, ret);
			dect_phy_mac_client_harq_watchdog_start(
				association_data, 0, DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS, process);
		}
	}
	if (dect_phy_mac_harq_tx_process_state_get(ft_long_rd_id, process) ==
		    DECT_PHY_MAC_HARQ_TX_STATE_FREE &&
	    !client_harq_rx_pending(&association_data->harq[process])) {
		k_work_cancel_delayable(&association_data->harq[process].harq_watchdog_work);
		association_data->harq[process].harq_tx_phy_handle = 0;
		dect_phy_mac_client_harq_occasion_check(association_data);
	}
}

static void
dect_phy_mac_client_harq_timing_report(struct dect_phy_mac_client_association_data *association,
				       uint8_t process)
{
	struct dect_phy_mac_nbr_info_list_item *nbr = association->target_nbr;
	struct dect_phy_mac_nbr_bg_scan_timing scan;

	/* Default logs keep only the HARQ result line */
	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		return;
	}
	dect_mac_warn("HARQ timing FT %u: TX handle %u, start %llu, end %llu, "
		      "completion %llu, status %d (%s)",
		      association->target_long_rd_id, association->harq[process].harq_tx_phy_handle,
		      association->harq[process].harq_timing.tx_start,
		      association->harq[process].harq_timing.tx_end,
		      association->harq[process].harq_timing.tx_completed,
		      association->harq[process].harq_timing.tx_status,
		      association->harq[process].harq_timing.tx_observed ? "observed"
									 : "not observed");
	dect_mac_warn("HARQ timing FT %u: RX handle %u, start %llu, end %llu, "
		      "completion %llu, status %d (%s), queued %s, last beacon %llu, "
		      "bg handle %u (%s)",
		      association->target_long_rd_id, association->harq[process].harq_rx_phy_handle,
		      association->harq[process].harq_timing.rx_start,
		      association->harq[process].harq_timing.rx_end,
		      association->harq[process].harq_timing.rx_completed,
		      association->harq[process].harq_timing.rx_status,
		      association->harq[process].harq_timing.rx_observed ? "observed"
									 : "not observed",
		      association->harq[process].harq_timing.rx_queued ? "yes" : "no",
		      nbr != NULL ? nbr->time_rcvd_mdm_ticks : 0, association->bg_scan_phy_handle,
		      association->bg_scan_ongoing ? "running" : "stopped");
	if (dect_phy_mac_nbr_bg_scan_timing_get(association->bg_scan_phy_handle,
						association->harq[process].harq_timing.tx_start,
						&scan)) {
		dect_mac_warn("HARQ timing FT %u: bg handle %u, start %llu, end %llu, "
			  "submission status %d, completion %llu, status %d (%s)",
			  association->target_long_rd_id, scan.handle, scan.start, scan.end,
			  scan.submission_status, scan.completion_time, scan.completion_status,
			  scan.completed ? "observed" : "not observed");
	} else {
		dect_mac_warn("HARQ timing FT %u: no recent background scan window",
			  association->target_long_rd_id);
	}
}

static bool
dect_phy_mac_client_harq_parent_failed(struct dect_phy_mac_client_association_data *association,
				       enum dect_phy_mac_harq_tx_result result, uint8_t process)
{
	if (result != DECT_PHY_MAC_HARQ_TX_RESULT_FAILED ||
	    !association->harq[process].harq_timing.tx_observed ||
	    association->harq[process].harq_timing.tx_status != NRF_MODEM_DECT_PHY_SUCCESS ||
	    association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		return false;
	}
	/* The data was discarded. The parent is released only when it stays silent for the release
	 * window, in the same way as for a Keep Alive.
	 */
	return client_liveness_failure(association);
}

static bool dect_phy_mac_client_harq_rx_completed_locked(uint32_t phy_op_handle)
{
	struct dect_phy_mac_client_association_data *association_data = NULL;
	enum dect_phy_mac_harq_tx_result result;
	uint32_t ft_long_rd_id;
	uint8_t process = 0;

	if (phy_op_handle == 0) {
		return false;
	}
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (client_data.associations[i].harq[p].harq_rx_phy_handle ==
			    phy_op_handle) {
				association_data = &client_data.associations[i];
				process = p;
				break;
			}
		}
	}
	if (association_data == NULL) {
		return false;
	}
	ft_long_rd_id = association_data->target_long_rd_id;
	if (dect_phy_mac_harq_tx_process_state_get(ft_long_rd_id, process) ==
	    DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		dect_phy_mac_client_harq_timing_report(association_data, process);
		if (association_data->harq[process].harq_timing.tx_observed &&
		    association_data->harq[process].harq_timing.tx_status ==
			    NRF_MODEM_DECT_PHY_SUCCESS) {
			dect_phy_mac_client_rach_cw_update(association_data, true);
		}
	}
	dect_phy_mac_client_harq_attempt_retire(association_data, false, process);
	if (dect_phy_mac_harq_tx_process_state_get(ft_long_rd_id, process) ==
	    DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		association_data->harq[process].harq_feedback_missed = true;
		result = dect_phy_mac_harq_tx_process_feedback_handle(ft_long_rd_id, process, NULL);
		dect_phy_mac_harq_tx_result_print(ft_long_rd_id, result, false);
		if (dect_phy_mac_client_harq_parent_failed(association_data, result, process)) {
			return true;
		}
	}
	dect_phy_mac_client_harq_tx_continue(association_data, process);
	return true;
}

static void dect_phy_mac_client_harq_tx_op_failed_locked(uint32_t phy_op_handle)
{
	struct dect_phy_mac_client_association_data *association_data = NULL;
	uint8_t process = 0;

	if (phy_op_handle == 0) {
		return;
	}
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (client_data.associations[i].harq[p].harq_tx_phy_handle ==
			    phy_op_handle) {
				association_data = &client_data.associations[i];
				process = p;
				break;
			}
		}
	}
	if (association_data == NULL ||
	    dect_phy_mac_harq_tx_process_state_get(association_data->target_long_rd_id, process) !=
		    DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		return;
	}
	/* After that many TXs that did not start, they count toward the retransmission limit */
	association_data->harq[process].harq_tx_phy_handle = 0;
	if (association_data->harq[process].harq_not_sent_count >=
	    CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX) {
		return;
	}
	association_data->harq[process].harq_not_sent_count++;
	dect_phy_mac_harq_tx_process_not_sent(association_data->target_long_rd_id, process);
}

static void dect_phy_mac_client_harq_watchdog_worker_locked(struct k_work *work_item)
{
	struct k_work_delayable *delayable_work = k_work_delayable_from_work(work_item);
	struct client_harq_process *slot =
		CONTAINER_OF(delayable_work, struct client_harq_process, harq_watchdog_work);
	struct dect_phy_mac_client_association_data *association_data = slot->association;
	uint8_t process = slot->process;
	uint32_t ft_long_rd_id = association_data->target_long_rd_id;
	enum dect_phy_mac_harq_tx_result result;
	int64_t remaining_ms;

	if (association_data->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
	    association_data->harq[process].harq_watchdog_deadline_ms == 0) {
		return;
	}
	remaining_ms = association_data->harq[process].harq_watchdog_deadline_ms - k_uptime_get();
	if (remaining_ms > 0) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->harq[process].harq_watchdog_work,
					    K_MSEC(remaining_ms));
		return;
	}
	if (dect_phy_mac_harq_tx_process_state_get(ft_long_rd_id, process) ==
	    DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		dect_phy_mac_client_harq_timing_report(association_data, process);
		if (association_data->harq[process].harq_timing.tx_observed &&
		    association_data->harq[process].harq_timing.tx_status ==
			    NRF_MODEM_DECT_PHY_SUCCESS) {
			dect_phy_mac_client_rach_cw_update(association_data, true);
		}
	}
	dect_phy_mac_client_harq_attempt_retire(association_data, true, process);
	if (dect_phy_mac_harq_tx_process_state_get(ft_long_rd_id, process) ==
	    DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		dect_mac_warn("No HARQ response RX completed for the TX to FT %u", ft_long_rd_id);
		association_data->harq[process].harq_feedback_missed = true;
		result = dect_phy_mac_harq_tx_process_feedback_handle(ft_long_rd_id, process, NULL);
		dect_phy_mac_harq_tx_result_print(ft_long_rd_id, result, false);
		if (dect_phy_mac_client_harq_parent_failed(association_data, result, process)) {
			return;
		}
	}
	dect_phy_mac_client_harq_tx_continue(association_data, process);
	if (!dect_phy_mac_mesh_active() &&
	    !dect_phy_mac_cluster_beacon_is_running() && !dect_phy_mac_client_harq_tx_ongoing() &&
	    !dect_phy_mac_cluster_beacon_direct_active() &&
	    (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	     !dect_phy_mac_client_is_active()) &&
	    !dect_phy_mac_client_association_ongoing() &&
	    !dect_phy_mac_client_rach_tx_ongoing()) {
		dect_phy_ctrl_ext_command_stop();
	}
}

static bool dect_phy_mac_client_harq_tx_ongoing_locked(void)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association_data =
			&client_data.associations[i];

		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (association_data->harq[p].harq_tx_phy_handle ||
			    association_data->harq[p].harq_rx_phy_handle ||
			    dect_phy_mac_harq_tx_process_state_get(
				    association_data->target_long_rd_id, p) !=
				    DECT_PHY_MAC_HARQ_TX_STATE_FREE) {
				return true;
			}
		}
		if (client_dlc_has_data(association_data) ||
		    association_data->harq_occasion_pending ||
		    association_data->harq[0].harq_tx_phy_handle != 0 ||
		    association_data->harq[0].harq_rx_phy_handle != 0 ||
		    (association_data->target_long_rd_id != 0 &&
		     dect_phy_mac_client_harq_tx_busy(association_data->target_long_rd_id))) {
			return true;
		}
	}
	return false;
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_HARQ */

/**************************************************************************************************/

static int client_packet_length_get(uint32_t encoded_length, uint8_t mcs)
{
	if (encoded_length > DECT_DATA_MAX_LEN) {
		return -EMSGSIZE;
	}
	for (int length = 0; length < 16; length++) {
		int capacity = dect_common_utils_slots_in_bytes(length, mcs);

		if (capacity < 0 || capacity > DECT_DATA_MAX_LEN) {
			break;
		}
		if (capacity >= encoded_length) {
			return length;
		}
	}
	return -EMSGSIZE;
}

static int dect_phy_mac_client_data_packet_length_get(uint16_t data_len, uint8_t mcs)
{
	return client_packet_length_get(DECT_PHY_MAC_PDU_HEADER_SIZE + 3 + 1 + data_len +
					dect_phy_mac_security_overhead(), mcs);
}

/* DLC service type 1 header of a segment: a complete SDU or the first segment has no offset */
static uint8_t client_dlc_header_size(uint8_t seg_info)
{
	return (seg_info == DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT ||
		seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT) ? 4 : 2;
}

static int client_data_pdu_packet_length_get(const struct dect_phy_mac_rach_tx_params *params,
					     uint16_t *out_dlc_payload_len,
					     uint8_t *out_dlc_header_size)
{
	uint16_t dlc_payload_len = params->dlc_data_length;

	if (!dlc_payload_len) {
		size_t bound = client_tx_params_data_bound(params);
		const char *end = memchr(params->tx_data_str, '\0', bound);

		if (!end) {
			dect_mac_error("Unterminated client data");
			return -EMSGSIZE;
		}
		dlc_payload_len = end - params->tx_data_str + 1;
	}
	uint8_t dlc_header_size = params->dlc_serv_1 ?
		(params->dlc_seg_info == DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT ||
		 params->dlc_seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT ? 4 : 2) : 1;
	/* The second SDU of a packed PDU has a mux header (3 bytes) and a DLC header too */
	uint16_t packed_len = 0;

	if (params->dlc2_data_length) {
		if (!params->dlc_serv_1 || !params->dlc_data_length) {
			return -EINVAL;
		}
		packed_len = 3 + client_dlc_header_size(params->dlc2_seg_info) +
			     params->dlc2_data_length;
	}
	int packet_length = params->dlc_serv_1 ? client_packet_length_get(
		DECT_PHY_MAC_PDU_HEADER_SIZE + 3 + dlc_header_size + dlc_payload_len + packed_len +
			dect_phy_mac_security_overhead(), params->mcs) :
		dect_phy_mac_client_data_packet_length_get(dlc_payload_len, params->mcs);

	if (packet_length < 0) {
		dect_mac_error("Data fragment does not fit a PHY packet with MCS %u",
			   params->mcs);
		return packet_length;
	}
	if (out_dlc_payload_len) {
		*out_dlc_payload_len = dlc_payload_len;
	}
	if (out_dlc_header_size) {
		*out_dlc_header_size = dlc_header_size;
	}
	return packet_length;
}

static int dect_phy_mac_client_data_pdu_encode(struct dect_phy_mac_rach_tx_params *params,
					       uint32_t nw_id_24msb, uint8_t nw_id_8lsb,
					       uint16_t target_short_rd_id,
					       uint8_t **target_ptr, /* In/Out */
					       union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint16_t dlc_payload_len = 0;
	uint8_t dlc_header_size = 0;
	int packet_length = client_data_pdu_packet_length_get(params, &dlc_payload_len,
							      &dlc_header_size);

	if (packet_length < 0) {
		return packet_length;
	}
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 1, /* calculated later based on needs */
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = nw_id_8lsb,
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = params->mcs,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_link_tx_power_get(
				params->target_long_rd_id,
				dect_phy_mac_nbr_cluster_max_tx_power_get(
					params->target_long_rd_id, params->tx_power_dbm))),
		.receiver_identity_hi = (uint8_t)(target_short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(target_short_rd_id & 0xFF),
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
		.seq_nbr = client_data.client_seq_nbr++,
		.nw_id = nw_id_24msb, /* 24bit */
		.transmitter_id = current_settings->common.transmitter_id,
	};
	uint8_t *pdu_ptr = *target_ptr;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	uint16_t payload_data_len = dlc_header_size + dlc_payload_len;
	dect_phy_mac_mux_header_t mux_header1 = {
		.mac_ext = DECT_PHY_MAC_EXT_16BIT_LEN,
		.ie_type = DECT_PHY_MAC_CLIENT_DATA_FLOW_IE_TYPE,
		.payload_length = payload_data_len,
	};
	uint8_t dlc_ie_type = params->dlc_serv_1 ?
		(params->dlc_routed ? DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING :
				     DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING) :
		(params->dlc_routed ? DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITH_ROUTING :
				     DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING);

	if (params->dlc_extension) {
		dlc_ie_type = params->dlc_serv_1 ?
			DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION :
			DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_EXTENSION;
	}
	pdu_ptr = dect_phy_mac_mux_header_header_encode(&mux_header1, pdu_ptr);
	/* The DLC header fields are encoded without dect_phy_mac_data_sdu_t, whose data buffer is
	 * too big for the stack of the network socket service thread, which can send from here.
	 */
	pdu_ptr = dect_phy_mac_pdu_data_sdu_fields_encode(
		pdu_ptr, dlc_ie_type, params->dlc_seg_info, params->dlc_sequence,
		params->dlc_offset, (const uint8_t *)params->tx_data_str, dlc_payload_len);

	if (params->dlc2_data_length) {
		dect_phy_mac_mux_header_t mux_header2 = {
			.mac_ext = DECT_PHY_MAC_EXT_16BIT_LEN,
			.ie_type = DECT_PHY_MAC_CLIENT_DATA_FLOW_IE_TYPE,
			.payload_length = client_dlc_header_size(params->dlc2_seg_info) +
					  params->dlc2_data_length,
		};
		uint8_t dlc2_ie_type = params->dlc2_extension ?
			DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION :
			(params->dlc2_routed ?
				 DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING :
				 DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);

		pdu_ptr = dect_phy_mac_mux_header_header_encode(&mux_header2, pdu_ptr);
		pdu_ptr = dect_phy_mac_pdu_data_sdu_fields_encode(
			pdu_ptr, dlc2_ie_type, params->dlc2_seg_info, params->dlc2_sequence,
			params->dlc2_offset, (const uint8_t *)params->tx_data_str + dlc_payload_len,
			params->dlc2_data_length);
	}

	/* Length so far  */
	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = packet_length;
	int16_t total_byte_count =
		dect_common_utils_slots_in_bytes(header.packet_length, header.df_mcs);

	if (total_byte_count <= 0) {
		dect_mac_error("Unsupported slot/mcs combination");
		return -EINVAL;
	}
	/* Fill padding if needed */
	int16_t padding_need = total_byte_count - encoded_pdu_length;

	if (padding_need > 0) {
		pdu_ptr = dect_phy_mac_pdu_padding_encode(pdu_ptr, padding_need);
	}

	int err = dect_phy_mac_security_tx_epoch(params->target_long_rd_id, *target_ptr, &pdu_ptr,
					    false, false, &params->security_epoch);
	if (err) {
		/* -EAGAIN holds the PDU back until the security TX counters allow it. The caller
		 * retries, and dect_phy_mac_stats counts each hold with its reason.
		 */
		if (err != -EAGAIN) {
			dect_mac_error("Cannot secure data PDU: %d", err);
		}
		return err;
	}
	*target_ptr = pdu_ptr;

	union nrf_modem_dect_phy_hdr phy_header;

	memcpy(out_phy_header, &header, sizeof(phy_header.type_2));

	return header.packet_length;
}

static int dect_phy_mac_client_raw_pdu_prepare(struct dect_phy_mac_tx_raw_params *params,
					       uint8_t nw_id_8lsb, uint16_t target_short_rd_id,
					       uint8_t *encoded_buf, uint8_t **encoded_end_out,
					       union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 1,
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001,
		.short_network_id = nw_id_8lsb,
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = params->mcs,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(params->tx_power_dbm),
		.receiver_identity_hi = (uint8_t)(target_short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(target_short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	uint8_t *pdu_ptr = encoded_buf + params->pdu_len;
	int err;

	if (params->pdu_len == 0) {
		return -EINVAL;
	}
	if (dect_phy_mac_security_enabled()) {
		dect_mac_error("Raw PDU injection is unavailable in Mode 1");
		return -ENOTSUP;
	}

	memcpy(encoded_buf, params->pdu_data, params->pdu_len);

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		params->pdu_len, header.packet_length_type, header.df_mcs);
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

	int16_t padding_need = total_byte_count - params->pdu_len;

	if (padding_need > 0) {
		sys_dlist_t sdu_list;

		sys_dlist_init(&sdu_list);
		err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list, padding_need);
		if (err) {
			dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__,
				      err);
		}
	}

	*encoded_end_out = pdu_ptr;
	memcpy(out_phy_header, &header, sizeof(out_phy_header->type_2));

	return header.packet_length;
}

int dect_phy_mac_client_tx_raw(struct dect_phy_mac_nbr_info_list_item *target_nbr,
			       struct dect_phy_mac_tx_raw_params *params)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	uint64_t beacon_received = target_nbr->time_rcvd_mdm_ticks;
	uint64_t ra_start_mdm_ticks;

	uint32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);

	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	uint8_t *encoded_end = encoded_data_to_send;
	int ret;
	uint8_t slot_count = 0;
	uint16_t encoded_pdu_length;

	memset(encoded_data_to_send, 0, DECT_DATA_MAX_LEN);

	ret = dect_phy_mac_client_raw_pdu_prepare(params, target_nbr->nw_id_8lsb,
						  target_nbr->short_rd_id, encoded_data_to_send,
						  &encoded_end, &phy_header);
	if (ret < 0) {
		dect_mac_error("(%s): Failed to prepare raw MAC PDU", __func__);
		return ret;
	}
	slot_count = ret + 1;
	encoded_pdu_length = encoded_end - encoded_data_to_send;

	struct dect_phy_api_scheduler_list_item_config *sched_list_item_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item =
		dect_phy_api_scheduler_list_item_alloc_tx_element(&sched_list_item_conf);

	if (!sched_list_item) {
		dect_mac_error("(%s): No memory to TX raw MAC PDU", __func__);
		return -ENOMEM;
	}

	sched_list_item_conf->address_info.network_id = target_nbr->nw_id_32bit;
	sched_list_item_conf->address_info.transmitter_long_rd_id =
		current_settings->common.transmitter_id;
	sched_list_item_conf->address_info.receiver_long_rd_id = params->target_long_rd_id;

	sched_list_item_conf->cb_op_completed = NULL;

	sched_list_item_conf->channel = target_nbr->channel;
	sched_list_item_conf->start_slot = 0;

	sched_list_item_conf->interval_mdm_ticks = 0;
	sched_list_item_conf->length_slots = slot_count;
	sched_list_item_conf->length_subslots = 0;

	sched_list_item_conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	sched_list_item_conf->tx.phy_lbt_rssi_threshold_max =
		current_settings->rssi_scan.busy_threshold;

	sched_list_item_conf->tx.harq_feedback_requested = false;

	sched_list_item->sched_config.tx.encoded_payload_pdu_size = encoded_pdu_length;
	memcpy(sched_list_item->sched_config.tx.encoded_payload_pdu, encoded_data_to_send,
	       sched_list_item->sched_config.tx.encoded_payload_pdu_size);

	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE2;
	memcpy(&sched_list_item->sched_config.tx.phy_header.type_2, &phy_header.type_2,
	       sizeof(phy_header.type_2));

	sched_list_item->priority = DECT_PRIORITY0_FORCE_TX;
	sched_list_item->phy_op_handle = DECT_PHY_MAC_CLIENT_RA_TX_HANDLE;

	ra_start_mdm_ticks = dect_phy_mac_client_next_rach_tx_time_from(
		target_nbr, slot_count, 0, false, &ret);
	if (ra_start_mdm_ticks == 0) {
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to get next RACH TX time: %d", __func__, ret);
		}
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	sched_list_item_conf->frame_time = ra_start_mdm_ticks;

	ret = dect_phy_mac_client_parent_tx_enqueue(sched_list_item, target_nbr, 0, 0, 0, 0);
	if (ret) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	client_data.last_tx_time_mdm_ticks = ra_start_mdm_ticks;

	dect_mac_print("Scheduled raw MAC PDU TX:\n"
		   "  target long rd id %u (0x%08x), short rd id %u (0x%04x),\n"
		   "  target 32bit nw id %u (0x%08x), tx pwr %d dbm,\n"
		   "  channel %d, MAC PDU byte count: %d (raw %d),\n"
		   "  beacon interval %d, frame time %lld, beacon received %lld",
		   params->target_long_rd_id, params->target_long_rd_id, target_nbr->short_rd_id,
		   target_nbr->short_rd_id, target_nbr->nw_id_32bit, target_nbr->nw_id_32bit,
		   params->tx_power_dbm, target_nbr->channel, encoded_pdu_length, params->pdu_len,
		   beacon_interval_ms, ra_start_mdm_ticks, beacon_received);

	return 0;
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static uint64_t client_harq_exchange_rx_end(const struct dect_phy_mac_nbr_info_list_item *target,
					    uint64_t tx_start, uint8_t slot_count, bool fb_short);

static bool client_rach_window_pack_enabled(
	struct dect_phy_mac_client_association_data *association, uint32_t *refill_skipped,
	uint8_t last_slot_count)
{
	return IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE) && refill_skipped &&
	       last_slot_count && association && client_rach_refill_enabled(association);
}

static uint64_t client_rach_packed_tx_start(
	const struct dect_phy_mac_nbr_info_list_item *target, uint64_t prev_tx_start,
	uint8_t prev_slot_count, bool prev_short, uint8_t slot_count, uint64_t response_room,
	uint64_t window_end, uint64_t first_possible_tx)
{
	uint64_t unit = 2 * NRF_MODEM_DECT_SYMBOL_DURATION;
	uint64_t duration = slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	/* The radio reservations of two exchanges keep the transition margin apart: the one
	 * after the first exchange, and the one before the second.
	 */
	uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
			      dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
	uint64_t candidate = client_harq_exchange_rx_end(target, prev_tx_start, prev_slot_count,
							 prev_short) +
			     2 * margin + NRF_MODEM_DECT_LBT_PERIOD_MIN;

	if (candidate < first_possible_tx) {
		candidate += DIV_ROUND_UP(first_possible_tx - candidate, unit) * unit;
	}
	if (candidate + duration + response_room <= window_end) {
		return candidate;
	}
	return 0;
}

static uint64_t client_rach_packed_tx_commit(
	struct dect_phy_mac_client_association_data *association, uint64_t *chain_last_tx,
	uint64_t packed)
{
	association->rach_refill.packed++;
	if (chain_last_tx) {
		*chain_last_tx = packed;
	}
	return packed;
}
#endif

/* Scheduling delay for the refill of the RA windows, when it is shorter than the configured one:
 * the refill is planned from the end of an exchange and has to reach the next RA window.
 * With Mode 1 software AES-128 CTR/CMAC taking ~2 to 4 ms on the 64 MHz Cortex-M33, keep extra
 * lead so a concurrent RX decryption or FT prepare cannot push a refill past frame_time.
 */
#define DECT_PHY_MAC_CLIENT_REFILL_SCHEDULING_DELAY_US     3500
#define DECT_PHY_MAC_CLIENT_REFILL_SEC_SCHEDULING_DELAY_US 8000

static uint64_t client_rach_tx_earliest_start(uint64_t not_before, bool refill)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint64_t delay_us = current_settings->scheduler.scheduling_delay_us;

	if (refill) {
		delay_us = dect_phy_mac_security_enabled()
			? MAX(delay_us, DECT_PHY_MAC_CLIENT_REFILL_SEC_SCHEDULING_DELAY_US)
			: MIN(delay_us, DECT_PHY_MAC_CLIENT_REFILL_SCHEDULING_DELAY_US);
	}
	uint64_t first_possible_tx = dect_app_modem_time_now() +
		dect_phy_ctrl_modem_latency_for_next_op_get(true) +
		US_TO_MODEM_TICKS(delay_us);

	if (refill) {
		first_possible_tx += NRF_MODEM_DECT_LBT_PERIOD_MIN;
		if (not_before) {
			not_before += dect_phy_ctrl_modem_latency_min_margin_between_ops_get() +
				      NRF_MODEM_DECT_LBT_PERIOD_MIN;
		}
	}
	return MAX(first_possible_tx, not_before);
}

/* The time of the TX in the window that ra describes, which is the random access resource of the
 * parent, or a window of the scheduled access places of the association (sa true).
 */
static uint64_t client_rach_tx_time_select_in(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count,
	uint64_t not_before, bool service_probe, uint32_t *refill_skipped, int *error,
	uint64_t *chain_last_tx, uint8_t chain_slot_count, bool chain_short,
	const dect_phy_mac_random_access_resource_ie_t *ra, bool sa)
{
	uint64_t time_now = dect_app_modem_time_now();
	uint64_t beacon_received = target_nbr->time_rcvd_mdm_ticks;
	uint64_t first_possible_tx = client_rach_tx_earliest_start(
		not_before, refill_skipped != NULL);
	uint64_t next_beacon_frame_start, beacon_interval_mdm_ticks, ra_start_mdm_ticks;
	uint64_t ra_frame_start, ra_interval_mdm_ticks, last_valid_rach_rx_frame_time;
	uint64_t resources_valid_until = UINT64_MAX;

	if (error) {
		*error = -EINVAL;
	}

	if (ra->cw_min_sig * 8U > ra->cw_max_sig * 256U ||
	    (ra->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE &&
	     !ra->repetition)) {
		dect_mac_error("Invalid RACH contention/repetition parameters for FT %u",
			   target_nbr->long_rd_id);
		return 0;
	}
	int32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);

	if (beacon_interval_ms < 0) {
		return 0;
	}
	bool our_beacon_is_running = dect_phy_mac_cluster_beacon_is_running();

	if (our_beacon_is_running &&
	    dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		/* If our beacon is running, send beyond the window to get the priority over others.
		 * This adds more delay to TX but is more reliable to avoid scheduling collisions.
		 */
		first_possible_tx += MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS);
	}

	beacon_interval_mdm_ticks = MS_TO_MODEM_TICKS((uint64_t)beacon_interval_ms);
	{
		uint64_t validity = MAX(2 * beacon_interval_mdm_ticks,
			(uint64_t)ra->validity *
				DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);

		/* The validity counts from the beacon frame. When the RA resource occurs once in a
		 * beacon period, the one of the second period lies in its own frame, and the end of
		 * it is added. Otherwise a TX that misses the resource of the first period by a
		 * few milliseconds (the PT retries about one scheduling delay after the beacon)
		 * would be out of the time, and the PT could not send at all.
		 */
		if (ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES &&
		    (uint64_t)ra->repetition * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS >=
			    beacon_interval_mdm_ticks) {
			validity += (ra->sfn_included ? (uint64_t)ra->system_frame_number *
				DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS : 0) +
				(uint64_t)ra->start_subslot *
					DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS +
				(uint64_t)ra->length * (ra->length_type ==
					DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
					DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
					DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
		}

		if (time_now >= beacon_received && time_now - beacon_received >= validity) {
			if (!service_probe) {
				dect_phy_mac_client_parent_beacon_wait(target_nbr);
			}
			if (error) {
				*error = -EAGAIN;
			}
			return 0;
		}
		if (validity > UINT64_MAX - beacon_received) {
			dect_mac_error("Parent RACH validity overflows modem time");
			return 0;
		}
		resources_valid_until = beacon_received + validity;
		if (service_probe) {
			/* Forecast one future service period, not permission to transmit there. */
			if (not_before > UINT64_MAX - beacon_interval_mdm_ticks) {
				dect_mac_error("Parent service period overflows modem time");
				return 0;
			}
			resources_valid_until = not_before + beacon_interval_mdm_ticks;
		}
	}

	/* ... and after the last client TX or exchange on a chained refill. */
	{
		uint64_t last_tx = chain_last_tx ?
				   *chain_last_tx : client_data.last_tx_time_mdm_ticks;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		if (chain_last_tx && chain_slot_count && refill_skipped) {
			uint64_t chain_ready =
				client_harq_exchange_rx_end(target_nbr, last_tx, chain_slot_count,
							    chain_short) +
				NRF_MODEM_DECT_LBT_PERIOD_MIN;

			if (chain_ready > first_possible_tx) {
				first_possible_tx = chain_ready;
			}
		} else if (last_tx > first_possible_tx) {
			first_possible_tx = last_tx + 1;
		}
#else
		if (last_tx > first_possible_tx) {
			first_possible_tx = last_tx + 1;
		}
#endif
	}

	/* We are sending in the RA resource of the latest beacon before the first possible TX,
	 * e.g. right after paging in the beacon, or of the next beacon if that has ended, and ...
	 */
	next_beacon_frame_start = beacon_received;
	while (next_beacon_frame_start + beacon_interval_mdm_ticks <= first_possible_tx) {
		next_beacon_frame_start += beacon_interval_mdm_ticks;
	}

	/* With the SFN field, the RA resource starts that many frames after the beacon frame,
	 * as the modem MAC FT uses it.
	 */
	ra_frame_start = next_beacon_frame_start;
	if (ra->sfn_included) {
		ra_frame_start += (uint64_t)ra->system_frame_number *
				  DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	}

	if (ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE) {
		ra_interval_mdm_ticks = beacon_interval_mdm_ticks;
		last_valid_rach_rx_frame_time = ra_frame_start;
	} else if (ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES) {
		ra_interval_mdm_ticks =
			ra->repetition * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
		last_valid_rach_rx_frame_time =
			ra_frame_start +
			(ra->validity * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);
	} else {
		__ASSERT_NO_MSG(ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_SUBSLOTS);
		ra_interval_mdm_ticks =
			ra->repetition * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
		last_valid_rach_rx_frame_time =
			ra_frame_start +
			(ra->validity * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);
	}

	/* ... and try to avoid collisions with our own beacon TX:  */
	uint64_t next_our_beacon_frame_time = 0;

	if (dect_phy_mac_cluster_beacon_is_running()) {
		dect_phy_mac_association_req_t own = {0};

		dect_phy_mac_cluster_beacon_association_fields_get(first_possible_tx, &own);
		if (own.ft_mode_bit) {
			uint64_t delta = US_TO_MODEM_TICKS((uint64_t)own.time_to_next);
			int period = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
				own.cluster_beacon_period);

			if (period <= 0 || delta > UINT64_MAX - first_possible_tx) {
				dect_mac_error("Invalid own-cluster timing for parent RACH");
				if (error) {
					*error = -ERANGE;
				}
				return 0;
			}
			next_our_beacon_frame_time = first_possible_tx + delta;
		}
	}

	/* ...and in 1st RA (if not associated). Additionally, to get RX really on target:
	 * delay TX by 2 subslots.
	 */
	ra_start_mdm_ticks = ra_frame_start + ((ra->start_subslot + 2) *
					       DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);

	if (!sa && dect_phy_mac_client_associated_by_target_short_rd_id(target_nbr->short_rd_id) &&
	    ra->repetition != 1U && ra_interval_mdm_ticks < beacon_interval_mdm_ticks) {
		/* To avoid collision with a background scan that is done with associated client.
		 * With one RA resource in a beacon period (the parent of a relay) the shift would
		 * put the TX a whole period later, over the time that the resources are valid for.
		 */
		ra_start_mdm_ticks += ra_interval_mdm_ticks;
	}

	/* Keep an open window in play even if the guarded start has passed. */
	uint64_t length = ra->length *
		(ra->length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
		 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
		 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	uint64_t guard = 2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t open_tail = refill_skipped && length > guard ? length - guard : 0;

	while (ra_start_mdm_ticks + open_tail < first_possible_tx &&
	       ra_start_mdm_ticks < last_valid_rach_rx_frame_time) {
		ra_start_mdm_ticks += ra_interval_mdm_ticks;
		if (next_our_beacon_frame_time && dect_common_utils_mdm_ticks_is_in_range(
							ra_start_mdm_ticks,
							next_our_beacon_frame_time,
							next_our_beacon_frame_time +
							(DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS /
								2))) {
			ra_start_mdm_ticks += ra_interval_mdm_ticks;
		}
	}
	if (ra_start_mdm_ticks + open_tail < first_possible_tx) {
		/* The RA resource of the beacon has ended: the first one after the next beacon */
		ra_start_mdm_ticks = ra_frame_start + beacon_interval_mdm_ticks +
				     ((ra->start_subslot + 2) *
				      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	}

	/* ETSI TS 103 636-4 V1.5.1, 5.3.1 and 5.3.3: uniform backoff in STF + GI units,
	 * counted only inside RA resources; defer a PDU that does not fit.
	 * The two-subslot guard above is a local modem scheduling allowance, not a MAC rule.
	 */
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(target_nbr->long_rd_id);
	uint16_t cw_min = ra->cw_min_sig * 8U;
	uint16_t cw_max = ra->cw_max_sig * 256U;
	uint16_t cw = association ? dect_phy_mac_rach_cw_get(&association->rach, cw_min, cw_max) :
				  cw_min;
	uint64_t unit = 2 * NRF_MODEM_DECT_SYMBOL_DURATION;
	uint64_t duration = slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t response_room = (DECT_PHY_MAC_CLIENT_RA_RESP_DELAY_SUBSLOTS +
		MIN(DECT_PHY_MAC_CLIENT_RA_RESP_MIN_SUBSLOTS, ra->response_win + 1)) *
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t max_duration = ra->max_rach_length *
		(ra->max_rach_length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
		 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
		 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	uint64_t backoff;
	uint32_t draw;
	uint32_t range = cw + 1U;
	uint32_t threshold = -range % range;

	if (!slot_count || duration > max_duration ||
	    length < guard + duration + response_room || !ra_interval_mdm_ticks) {
		dect_mac_error("Invalid RACH resource for %u-slot TX to FT %u",
			   slot_count, target_nbr->long_rd_id);
		return 0;
	}
	if (association) {
		association->rach.cw = cw;
	}
	/* Rejection sampling avoids modulo bias, including for non-power-of-two windows. */
	do {
		draw = sys_rand32_get();
	} while (draw < threshold);
	backoff = draw % range;

	/* Recover the RA window containing the deterministic candidate selected above. */
	uint64_t window_start = ra_start_mdm_ticks - guard;
	uint64_t allocation_start = ra_frame_start +
		ra->start_subslot * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t allocation_last = last_valid_rach_rx_frame_time +
		ra->start_subslot * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	for (uint32_t rounds = 0;; rounds++) {
		/* The windows are looked for up to the end of the validity of the resource, and a
		 * search that does not end there is a bug, not a reason to hold the thread.
		 */
		if (rounds > CLIENT_RACH_TX_SEARCH_ROUNDS_MAX) {
			dect_mac_error("RACH TX search did not end: window %llu first %llu "
				       "interval %llu length %llu backoff %llu beacon %llu now %llu",
				       window_start, first_possible_tx, ra_interval_mdm_ticks,
				       length, backoff, beacon_received, time_now);
			if (error) {
				*error = -EAGAIN;
			}
			return 0;
		}
		if (window_start > allocation_last) {
			allocation_start += beacon_interval_mdm_ticks;
			allocation_last += beacon_interval_mdm_ticks;
			window_start = allocation_start;
		}
		uint64_t candidate = window_start + guard;
		uint64_t end = window_start + length;

		if (candidate > resources_valid_until ||
		    duration > resources_valid_until - candidate) {
			if (!service_probe) {
				dect_phy_mac_client_parent_beacon_wait(target_nbr);
			}
			if (error) {
				*error = service_probe ? -EBUSY : -EAGAIN;
			}
			return 0;
		}

		/* Refill may chain a second exchange in the same RA window when it still fits. */
		{
			uint64_t last_tx = chain_last_tx ? *chain_last_tx
						      : client_data.last_tx_time_mdm_ticks;

			/* The newest exchange of the association may be newer than the chain. */
			last_tx = MAX(last_tx, client_data.last_tx_time_mdm_ticks);

			if (refill_skipped && last_tx >= window_start && last_tx < end) {
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
				/* A chained exchange is planned from the end of the previous one. A
				 * single refill after the previous exchange has completed continues
				 * from the last exchange of the association.
				 */
				uint8_t last_slots = chain_last_tx ? chain_slot_count :
					(association ? association->rach_chain_slot_count : 0);
				/* The short response RX of an exchange is known only for the
				 * exchange of the chain. A later poll or retransmission has the
				 * full RX.
				 */
				uint64_t chain_base = chain_last_tx ? *chain_last_tx :
					(association ? association->rach_chain_tx_start : 0);
				bool last_short = last_tx == chain_base &&
					(chain_last_tx ? chain_short : (association &&
						association->rach_chain_fb_short));

				if (client_rach_window_pack_enabled(association, refill_skipped,
								    last_slots)) {
					uint64_t packed = client_rach_packed_tx_start(
						target_nbr, last_tx, last_slots, last_short,
						slot_count, response_room, end, first_possible_tx);

					if (packed) {
						return client_rach_packed_tx_commit(association,
										    chain_last_tx,
										    packed);
					}
				}
#endif
				/* Skip the RA window that holds the exchange, to the next one. With
				 * a repetition shorter than the window (subslots) that is the
				 * window end.
				 */
				window_start += MAX(ra_interval_mdm_ticks, length);
				continue;
			}
		}
		if (candidate < first_possible_tx) {
			candidate = window_start +
				DIV_ROUND_UP(first_possible_tx - window_start, unit) * unit;
		}
		if (next_our_beacon_frame_time &&
		    candidate < next_our_beacon_frame_time +
			DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS / 2 &&
		    end > next_our_beacon_frame_time) {
			window_start += ra_interval_mdm_ticks;
			continue;
		}
		if (candidate >= end) {
			window_start += ra_interval_mdm_ticks;
			continue;
		}
		uint64_t positions = DIV_ROUND_UP(end - candidate, unit);

		if (backoff >= positions) {
			backoff -= positions;
		} else {
			if (candidate + backoff * unit + duration + response_room <= end) {
				uint64_t selected = candidate + backoff * unit;

				if (selected > resources_valid_until ||
				    duration > resources_valid_until - selected) {
					if (!service_probe) {
						dect_phy_mac_client_parent_beacon_wait(target_nbr);
					}
					if (error) {
						*error = service_probe ? -EBUSY : -EAGAIN;
					}
					return 0;
				}
				if (dect_common_settings_mac_device_type_get() ==
				    DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
					int ret = dect_phy_mac_client_parent_occasion_check(
						target_nbr, selected, duration,
						refill_skipped != NULL);

					if (ret == -EBUSY) {
						window_start += ra_interval_mdm_ticks;
						continue;
					}
					if (ret) {
						return 0;
					}
				}
				if (chain_last_tx) {
					*chain_last_tx = selected;
				}
				return selected;
			}
			/* ETSI TS 103 636-4 V1.5.1, clauses 5.3.1 and 5.3.3: backoff reached zero
			 * inside this RA resource, but the remaining room cannot fit the PDU and
			 * response window, so transmit at the start of the next RA resource.
			 */
			backoff = 0;
		}
		if (refill_skipped) {
			(*refill_skipped)++;
		}
		window_start += ra_interval_mdm_ticks;
	}
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* How many times the TX time was selected in a place and in the RA resource */
static uint32_t sa_place_selections;
static uint32_t ra_resource_selections;

/* The window for a TX of slot_count slots in the scheduled access places of the association: the
 * place with the earliest window after the first possible TX that has an uplink part long enough
 * for the TX. The response of the FT is in the downlink part. The window is given
 * as a Random Access Resource IE, with the response window, the maximum TX length and the delay
 * of the parent, and with no contention, because the PT is the only one that uses it. The frames
 * of a place are counted from the beacon frame, up to the validity of the random access resource
 * of the parent, which is the time that the FT receives in (the same frames as in the FT).
 * Returns false when the association has no place that fits, and the TX goes to the random
 * access resource.
 */
static bool client_sa_ra_get(const struct dect_phy_mac_client_association_data *association,
			     const struct dect_phy_mac_nbr_info_list_item *target_nbr,
			     uint8_t slot_count, uint64_t not_before, bool refill,
			     dect_phy_mac_random_access_resource_ie_t *ra_out)
{
	const dect_phy_mac_random_access_resource_ie_t *parent = &target_nbr->ra_ie;
	const uint16_t last_frame = client_sa_last_frame(target_nbr);
	int32_t interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t beacon = target_nbr->time_rcvd_mdm_ticks;
	uint64_t best = UINT64_MAX;
	uint64_t first_possible;
	uint64_t cycle;
	uint16_t need;
	int best_index = -1;

	if (!association ||
	    association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
	    !association->sa_count || interval_ms <= 0 || !slot_count || !beacon ||
	    parent->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES || parent->validity < 2) {
		return false;
	}
	cycle = MS_TO_MODEM_TICKS((uint64_t)interval_ms);
	first_possible = client_rach_tx_earliest_start(not_before, refill);
	if (client_data.last_tx_time_mdm_ticks > first_possible) {
		first_possible = client_data.last_tx_time_mdm_ticks + 1;
	}
	while (beacon + cycle <= first_possible) {
		beacon += cycle;
	}
	/* The guard before the TX and the TX are in the uplink part */
	need = 2U + slot_count * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	for (int i = 0; i < association->sa_count; i++) {
		const struct client_sa_place *place = &association->sa_place[i];
		uint64_t period = (uint64_t)place->period_frames * frame;
		uint64_t offset = (uint64_t)place->start_slot *
				  DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
		uint64_t window =
			(uint64_t)place->ul_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
		uint64_t guard = 2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
		uint64_t start = beacon + place->first_frame * frame + offset;
		uint32_t occurrence = 0;

		if (place->first_frame >= last_frame ||
		    place->ul_slots * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT < need) {
			continue;
		}
		/* A refill may chain another exchange in a window that has started, when the rest
		 * of the window is long enough for it
		 */
		uint64_t open_tail = refill && window > guard ? window - guard : 0;

		if (start + open_tail < first_possible) {
			occurrence = DIV_ROUND_UP(first_possible - start - open_tail, period);
			start += occurrence * period;
		}
		if (place->first_frame + occurrence * place->period_frames > last_frame) {
			/* Past the frames of the FT: the first window of the next cycle */
			start = beacon + cycle + place->first_frame * frame + offset;
		}
		if (start < best) {
			best = start;
			best_index = i;
		}
	}
	if (best_index < 0) {
		return false;
	}
	*ra_out = *parent;
	ra_out->repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	ra_out->repetition = association->sa_place[best_index].period_frames;
	ra_out->sfn_included = true;
	ra_out->system_frame_number = association->sa_place[best_index].first_frame;
	ra_out->start_subslot = association->sa_place[best_index].start_slot *
				DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	/* The window ends so that the TX is in the uplink part (the FT receives only there) and
	 * the response, with its delay and minimum length, is in the downlink part after it.
	 */
	ra_out->length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SUBSLOTS;
	ra_out->length = association->sa_place[best_index].ul_slots *
				 DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT +
			 DECT_PHY_MAC_CLIENT_RA_RESP_DELAY_SUBSLOTS +
			 MIN(DECT_PHY_MAC_CLIENT_RA_RESP_MIN_SUBSLOTS, parent->response_win + 1);
	ra_out->validity = last_frame - association->sa_place[best_index].first_frame;
	ra_out->cw_min_sig = 0;
	ra_out->cw_max_sig = 0;

	return true;
}

/* The PDUs of a burst follow each other with this gap, and the PDUs are scheduled at most this
 * far ahead, so that the burst of the next place does not wait in the modem for long.
 */
#define CLIENT_SA_BURST_GAP_SUBSLOTS 3
#define CLIENT_SA_BURST_HORIZON_MS 40
/* Extra scheduling lead when Mode 1 is active so software AES-128 CTR/CMAC on a full-size
 * burst PDU finishes before the scheduler dispatches the TX to the modem.
 */
#define CLIENT_SA_BURST_SEC_LEAD_MS 15
/* FT RX of a window starts 3 subslots after the window start (opening 2 symbols early); slot 0
 * adds 3 subslots for modem startup after a downlink RX at the end of the preceding frame; the
 * uplink ends 3 subslots before the downlink part so TX-to-RX switching meets the 375 us margin.
 */
#define CLIENT_SA_BURST_BASE_GUARD_SUBSLOTS        4U
#define CLIENT_SA_BURST_SLOT0_EXTRA_GUARD_SUBSLOTS 3U
#define CLIENT_SA_BURST_DL_GAP_SUBSLOTS            3U

static uint64_t client_sa_burst_place_guard_ticks(const struct client_sa_place *place)
{
	uint32_t subslots = CLIENT_SA_BURST_BASE_GUARD_SUBSLOTS +
		(place->start_slot == 0U ? CLIENT_SA_BURST_SLOT0_EXTRA_GUARD_SUBSLOTS : 0U);

	return subslots * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
}

static uint64_t client_sa_burst_place_window_ticks(const struct client_sa_place *place)
{
	uint64_t window = place->ul_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

	if (place->dl_slots) {
		uint64_t gap = CLIENT_SA_BURST_DL_GAP_SUBSLOTS *
			       DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

		window = window > gap ? window - gap : 0;
	}
	return window;
}

/* The TX time of a PDU of duration ticks in the places of the association: the first window of a
 * place where the PDU fits after the previous PDU of the burst. A window starts with the guard
 * of the TX, and the FT receives in it with one continuous RX. Returns 0 and -EAGAIN in error
 * when the time is beyond the horizon, or -EMSGSIZE if no place can fit the PDU duration.
 */
static uint64_t client_sa_burst_time_get(struct dect_phy_mac_client_association_data *association,
					 const struct dect_phy_mac_nbr_info_list_item *target_nbr,
					 uint64_t duration, uint64_t not_before, int *error)
{
	const dect_phy_mac_random_access_resource_ie_t *parent = &target_nbr->ra_ie;
	const uint16_t last_frame = client_sa_last_frame(target_nbr);
	int32_t interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t beacon = target_nbr->time_rcvd_mdm_ticks;
	uint64_t best = UINT64_MAX;
	bool any_place_fits = false;
	uint64_t earliest;
	uint64_t cycle;

	if (interval_ms <= 0 || !association->sa_count || !beacon ||
	    parent->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES || parent->validity < 2) {
		*error = -ENOENT;
		return 0;
	}
	cycle = MS_TO_MODEM_TICKS((uint64_t)interval_ms);
	earliest = client_rach_tx_earliest_start(not_before, false);
	if (dect_phy_mac_security_enabled()) {
		earliest += MS_TO_MODEM_TICKS(CLIENT_SA_BURST_SEC_LEAD_MS);
	}
	earliest = MAX(earliest, association->sa_burst_next);
	while (beacon + cycle <= earliest) {
		beacon += cycle;
	}
	for (int i = 0; i < association->sa_count; i++) {
		const struct client_sa_place *place = &association->sa_place[i];
		uint64_t period = (uint64_t)place->period_frames * frame;
		uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
		uint64_t base = beacon + place->first_frame * frame + place->start_slot * slot;
		uint64_t window = client_sa_burst_place_window_ticks(place);
		uint64_t guard = client_sa_burst_place_guard_ticks(place);
		uint64_t start = base;
		uint64_t tx;
		uint32_t occurrence = 0;

		if (place->first_frame >= last_frame || guard + duration > window) {
			continue;
		}
		any_place_fits = true;
		if (start + window < earliest + duration) {
			occurrence = DIV_ROUND_UP(earliest + duration - start - window, period);
			start += occurrence * period;
		}
		if (place->first_frame + occurrence * place->period_frames > last_frame) {
			/* Past the frames of the FT: the first window of the next cycle */
			start = base + cycle;
		}
		tx = MAX(start + guard, earliest);
		if (tx + duration > start + window) {
			continue;
		}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		/* Avoid only the actual [tx_start, rx_end] span of any pending RA HARQ control
		 * exchange so earlier SA burst UL places are not stalled behind a future RA op.
		 */
		uint64_t harq_end = client_harq_busy_end(tx, tx + duration);

		if (harq_end) {
			tx = MAX(tx, harq_end);
			if (tx + duration > start + window) {
				start += period;
				if (place->first_frame + (start - base) / frame > last_frame) {
					start = base + cycle;
				}
				tx = MAX(start + guard, harq_end);
			}
			if (tx + duration > start + window ||
			    client_harq_busy_end(tx, tx + duration)) {
				continue;
			}
		}
#endif
		if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
			bool clear = dect_phy_mac_cluster_beacon_sa_time_clear(tx, tx + duration);

			if (!clear) {
				start += period;
				if (place->first_frame +
				    (start - base) / frame > last_frame) {
					start = base + cycle;
				}
				tx = MAX(start + guard, earliest);
				if (tx + duration > start + window ||
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
				    client_harq_busy_end(tx, tx + duration) ||
#endif
				    !dect_phy_mac_cluster_beacon_sa_time_clear(tx, tx + duration)) {
					continue;
				}
			}
		}
		best = MIN(best, tx);
	}
	if (!any_place_fits) {
		*error = -EMSGSIZE;
		return 0;
	}
	if (best == UINT64_MAX || best > dect_app_modem_time_now() +
				     MS_TO_MODEM_TICKS(CLIENT_SA_BURST_HORIZON_MS)) {
		*error = -EAGAIN;
		return 0;
	}
	sa_place_selections++;
	association->sa_burst_next = best + duration +
		CLIENT_SA_BURST_GAP_SUBSLOTS * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	return best;
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS */

/* The data of the DLC goes in bursts in the scheduled access places, without HARQ, when the
 * burst mode is on and the association has places.
 */
static bool client_sa_burst_active(const struct dect_phy_mac_client_association_data *association)
{
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	return association && association->sa_count && dect_phy_mac_sa_burst_enabled();
#else
	ARG_UNUSED(association);
	return false;
#endif
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* In the burst mode the FT sends its downlink data in the downlink part of the places without a
 * request, so the PT receives in the downlink part of each place. The RX is scheduled for the
 * next occurrences at most CLIENT_SA_BURST_HORIZON_MS ahead, from the latest beacon time, and a
 * continuous RX receives the PDUs without HARQ.
 */
#define CLIENT_SA_DL_RX_PERIOD_MS 10

static uint32_t client_sa_dl_rx_next_handle;

static void client_sa_dl_rx_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(client_sa_dl_rx_work, client_sa_dl_rx_work_handler);

static void client_sa_dl_rx_start(void)
{
	(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &client_sa_dl_rx_work,
					  K_NO_WAIT);
}

static void client_sa_dl_rx_schedule(struct dect_phy_mac_client_association_data *association,
				     uint8_t index, uint64_t earliest, uint64_t horizon)
{
	const struct client_sa_place *place = &association->sa_place[index];
	const struct dect_phy_mac_nbr_info_list_item *target_nbr = association->target_nbr;
	const dect_phy_mac_random_access_resource_ie_t *parent = &target_nbr->ra_ie;
	const uint16_t last_frame = client_sa_last_frame(target_nbr);
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_api_scheduler_list_item_config *rx_conf;
	struct dect_phy_api_scheduler_list_item *item;
	int32_t interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	/* The same lead-in as the RA RX of the FT, so the RX is on before the start of the PDU */
	uint64_t lead = 2 * NRF_MODEM_DECT_SYMBOL_DURATION;
	uint64_t beacon = target_nbr->time_rcvd_mdm_ticks;
	uint64_t cycle;
	uint64_t period;
	uint64_t min_start;
	uint64_t start = 0;

	if (interval_ms <= 0 || !beacon || !place->dl_slots || !place->period_frames ||
	    parent->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES || parent->validity < 2) {
		return;
	}
	cycle = MS_TO_MODEM_TICKS((uint64_t)interval_ms);
	period = (uint64_t)place->period_frames * frame;
	/* The beacon time moves by a few ticks with the drift follow, so the next occurrence of the
	 * place is looked for from half a frame after the latest one: a window is never made twice.
	 */
	min_start = MAX(earliest + lead, association->sa_dl_rx_last[index] ?
			association->sa_dl_rx_last[index] + frame / 2 : 0);
	while (beacon + cycle <= min_start) {
		beacon += cycle;
	}
	for (int c = 0; c < 2 && !start; c++, beacon += cycle) {
		uint64_t first = beacon + place->first_frame * frame + place->dl_start_slot * slot;
		uint64_t t = first;

		if (t < min_start) {
			t += DIV_ROUND_UP(min_start - t, period) * period;
		}
		if (place->first_frame + (t - first) / frame <= last_frame) {
			start = t;
		}
	}
	if (!start || start > horizon) {
		return;
	}
	item = dect_phy_api_scheduler_list_item_alloc_rx_element(&rx_conf);
	if (!item) {
		return;
	}
	rx_conf->cb_op_completed = NULL;
	rx_conf->channel = target_nbr->channel;
	rx_conf->frame_time = start - lead;
	rx_conf->start_slot = 0;
	rx_conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS;
	rx_conf->rx.expected_rssi_level = current_settings->rx.expected_rssi_level;
	rx_conf->duration = lead + place->dl_slots * slot;
	rx_conf->radio_in_place = client_sa_window_in_place(
		target_nbr, rx_conf->frame_time, rx_conf->frame_time + rx_conf->duration);
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT &&
	    !rx_conf->radio_in_place) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		association->sa_dl_rx_last[index] = start;
		return;
	}
	rx_conf->rx.network_id = target_nbr->nw_id_32bit;
	rx_conf->rx.filter.is_short_network_id_used = true;
	rx_conf->rx.filter.short_network_id = target_nbr->nw_id_8lsb;
	rx_conf->rx.filter.receiver_identity = current_settings->common.short_rd_id;
	item->priority = DECT_PRIORITY0_FORCE_RX;
	item->phy_op_handle = dect_phy_ops_handle_next(&client_sa_dl_rx_next_handle,
						       DECT_PHY_MAC_SA_DL_RX_HANDLE_START,
						       DECT_PHY_MAC_SA_DL_RX_HANDLE_END);
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		dect_phy_api_scheduler_list_item_dealloc(item);
		return;
	}
	association->sa_dl_rx_last[index] = start;
	dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_PT_DL_RX_SCHEDULED, 1);
}

static void client_sa_dl_rx_work_handler(struct k_work *work)
{
	bool again = false;
	uint64_t earliest;
	uint64_t horizon;

	ARG_UNUSED(work);
	if (!dect_phy_mac_sa_burst_enabled()) {
		return;
	}
	earliest = client_rach_tx_earliest_start(0, false);
	horizon = dect_app_modem_time_now() + MS_TO_MODEM_TICKS(CLIENT_SA_BURST_HORIZON_MS);
	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED ||
		    !association->target_nbr || !association->sa_count) {
			continue;
		}
		again = true;
		/* The parent tracking has the radio while it looks for a parent that is gone, and
		 * the RX of the downlink parts would only fail the admission.
		 */
		if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
		    dect_phy_mac_nbr_bg_scan_parent_missed(association->target_long_rd_id)) {
			continue;
		}
		/* A relay that is starting its cluster (the channel survey holds the radio for
		 * about a second) gets no RX of the places, which would stop the survey and the
		 * start of the cluster.
		 */
		if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT &&
		    !dect_phy_mac_cluster_beacon_is_running()) {
			continue;
		}
		for (uint8_t p = 0; p < association->sa_count; p++) {
			client_sa_dl_rx_schedule(association, p, earliest, horizon);
		}
	}
	k_mutex_unlock(&client_lock);
	if (again) {
		(void)k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &client_sa_dl_rx_work,
						  K_MSEC(CLIENT_SA_DL_RX_PERIOD_MS));
	}
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS */

static uint64_t client_rach_tx_time_select(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count,
	uint64_t not_before, bool service_probe, uint32_t *refill_skipped, int *error,
	uint64_t *chain_last_tx, uint8_t chain_slot_count, bool chain_short)
{
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_random_access_resource_ie_t sa_ra;

	/* With bursts the data of the DLC goes in the places, and the other PDUs, which use HARQ
	 * (that the continuous RX of the places does not receive), in the random access resource.
	 */
	if (!client_sa_burst_active(
		    dect_phy_mac_client_association_data_get(target_nbr->long_rd_id)) &&
	    client_sa_ra_get(dect_phy_mac_client_association_data_get(target_nbr->long_rd_id),
			     target_nbr, slot_count, not_before, refill_skipped != NULL,
			     &sa_ra)) {
		sa_place_selections++;
		return client_rach_tx_time_select_in(target_nbr, slot_count, not_before,
						     service_probe, refill_skipped, error,
						     chain_last_tx, chain_slot_count, chain_short,
						     &sa_ra, true);
	}
	ra_resource_selections++;
#endif
	return client_rach_tx_time_select_in(target_nbr, slot_count, not_before, service_probe,
					     refill_skipped, error, chain_last_tx, chain_slot_count,
					     chain_short, &target_nbr->ra_ie, false);
}

static uint64_t dect_phy_mac_client_next_rach_tx_time_from(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count,
	uint64_t not_before, bool service_probe, int *error)
{
	return client_rach_tx_time_select(target_nbr, slot_count, not_before, service_probe,
					  NULL, error, NULL, 0, false);
}

static inline uint64_t dect_phy_mac_client_next_rach_tx_time_get(
	struct dect_phy_mac_nbr_info_list_item *target_nbr, uint8_t slot_count)
{
	return dect_phy_mac_client_next_rach_tx_time_from(target_nbr, slot_count, 0, false, NULL);
}

int dect_phy_mac_client_parent_service_check(uint64_t not_before)
{
	int ret = 0;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		const struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED) {
			continue;
		}
		struct dect_phy_mac_nbr_info_list_item *target = association->target_nbr;
		int32_t interval_ms = target ? dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			target->beacon_msg.cluster_beacon_period) : -1;

		if (interval_ms <= 0) {
			dect_mac_error("Parent %u has no valid service period",
				   association->target_long_rd_id);
			ret = -EINVAL;
			break;
		}
		uint64_t interval = MS_TO_MODEM_TICKS((uint64_t)interval_ms);
		uint64_t probe = target->time_rcvd_mdm_ticks;

		if (not_before > probe) {
			uint64_t delta = not_before - probe;
			uint64_t periods = delta / interval + (delta % interval != 0);

			if (periods > (UINT64_MAX - probe) / interval) {
				dect_mac_error("Parent service probe overflows modem time");
				ret = -ERANGE;
				break;
			}
			probe += periods * interval;
		}
		int error;

		error = 0;
		if (!dect_phy_mac_client_next_rach_tx_time_from(target, 1, probe, true, &error)) {
			ret = error == -EAGAIN ? -EAGAIN : -EBUSY;
			break;
		}
	}
	k_mutex_unlock(&client_lock);
	return ret;
}

struct dect_phy_mac_client_rach_tx_data {
	struct k_work_delayable work;
	bool active;
	struct dect_phy_mac_rach_tx_params cmd_params;
	struct dect_phy_mac_nbr_info_list_item target_nbr;
};
static struct dect_phy_mac_client_rach_tx_data client_rach_tx_work_data;

static void dect_phy_mac_client_rach_tx_worker_locked(struct k_work *work_item)
{
	struct k_work_delayable *delayable_work = k_work_delayable_from_work(work_item);
	struct dect_phy_mac_client_rach_tx_data *data =
		CONTAINER_OF(delayable_work, struct dect_phy_mac_client_rach_tx_data, work);
	struct dect_phy_mac_rach_tx_params cmd_params;
	int err;

	if (!data->active) {
		return;
	}
	cmd_params = data->cmd_params;

	if (data->cmd_params.get_mdm_temp) {
		char tmp_str[DECT_DATA_MAX_LEN * 2] = {0};
		int mdm_temperature = dect_phy_ctrl_modem_temperature_get();

		/* Modem temperature to be included in a data JSON */
		if (mdm_temperature == NRF_MODEM_DECT_PHY_TEMP_NOT_MEASURED) {
			sprintf(tmp_str, "{\"data\":\"%s\",\"m_tmp\":\"N/A\"}",
				cmd_params.tx_data_str);
		} else {
			sprintf(tmp_str, "{\"data\":\"%s\",\"m_tmp\":\"%d\"}",
				cmd_params.tx_data_str, mdm_temperature);
		}
		if (strlen(tmp_str) >= sizeof(cmd_params.tx_data_str)) {
			dect_mac_error("Data too long to be encoded into JSON with modem "
				       "temperature");
			data->active = false;
			return;
		}
		memset(cmd_params.tx_data_str, 0, sizeof(cmd_params.tx_data_str));
		memcpy(cmd_params.tx_data_str, tmp_str, strlen(tmp_str) + 1);
	}

	/* Get fresh nbr info */
	struct dect_phy_mac_nbr_info_list_item *scan_info =
		dect_phy_mac_nbr_info_get_by_long_rd_id(cmd_params.target_long_rd_id);

	if (!scan_info) {
		dect_mac_warn("(%s): Beacon with long RD ID %u has not been seen in scan results",
			(__func__), cmd_params.target_long_rd_id);
		return;
	}

	data->target_nbr = *scan_info;
	err = dect_phy_mac_client_rach_tx(&data->target_nbr, &cmd_params);
	if (err) {
		dect_mac_error("(%s): client_rach_tx failed: %d", (__func__), err);
	}

	if (cmd_params.interval_secs) {
		k_work_schedule_for_queue(&dect_phy_ctrl_work_q,
					  &client_rach_tx_work_data.work,
					  K_SECONDS(cmd_params.interval_secs));
	}
}

static int dect_phy_mac_client_rach_tx_start_locked(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_rach_tx_params *params)
{
	client_rach_tx_work_data.cmd_params = *params;
	client_rach_tx_work_data.target_nbr = *target_nbr;
	client_rach_tx_work_data.active = true;
	k_work_schedule_for_queue(
		&dect_phy_ctrl_work_q, &client_rach_tx_work_data.work, K_SECONDS(0));

	return 0;
}

static void dect_mac_client_rach_tx_stop_locked(void)
{
	client_rach_tx_work_data.active = false;
	k_work_cancel_delayable(&client_rach_tx_work_data.work);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		client_dlc_flush(&client_data.associations[i]);
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		dect_phy_mac_client_tx_queue_flush(&client_data.associations[i]);
	}
#endif
}

static void dect_phy_mac_client_rach_tx_peer_stop(uint32_t long_rd_id)
{
	if (client_rach_tx_work_data.active &&
	    client_rach_tx_work_data.cmd_params.target_long_rd_id == long_rd_id) {
		client_rach_tx_work_data.active = false;
		k_work_cancel_delayable(&client_rach_tx_work_data.work);
	}
}

bool dect_phy_mac_client_rach_tx_ongoing(void)
{
	return k_work_delayable_is_pending(&client_rach_tx_work_data.work);
}

/* Data to an associated FT is queued while earlier data is in HARQ or queued, and when it cannot
 * be sent now.
 */
static void client_dlc_admit_record_queue(
	struct dect_phy_mac_client_association_data *association, int err)
{
	if (!association) {
		return;
	}
	if (err == -ENOBUFS) {
		association->dlc_admit.queue_full++;
	} else if (err == -ENOMEM) {
		association->dlc_admit.queue_mem++;
	}
}

static void client_dlc_admit_record_sched(
	struct dect_phy_mac_client_association_data *association, int err)
{
	if (!association) {
		return;
	}
	if (err == -EBUSY) {
		association->dlc_admit.sched_busy++;
	} else if (err == -ENOMEM) {
		association->dlc_admit.sched_tx_mem++;
	} else if (err) {
		association->dlc_admit.radio_reserve++;
	}
}

static bool client_dlc_admit_track(const struct dect_phy_mac_client_association_data *association,
				   const struct dect_phy_mac_rach_tx_params *params)
{
	return association && params == association->dlc_pending;
}

static int client_dlc_enqueue(struct dect_phy_mac_client_association_data *association,
			       const uint8_t *data, uint16_t length, bool routed, bool extension)
{
	int ret = extension ? dect_phy_mac_dlc_tx_queue_add_extension(
				   &association->dlc_queue, data, length) :
		  routed ? dect_phy_mac_dlc_tx_queue_add_routed(
				   &association->dlc_queue, data, length) :
			   dect_phy_mac_dlc_tx_queue_add(&association->dlc_queue, data, length);

	if (ret) {
		client_dlc_admit_record_queue(association, ret);
	} else {
		client_dlc_wake(association);
	}
	return ret;
}

static int client_dlc_enqueue_wait(struct dect_phy_mac_client_association_data *association,
				   uint32_t generation, const uint8_t *data, uint16_t length,
				   bool routed, bool extension)
{
	int ret;

	for (uint32_t attempt = 0U; attempt < CLIENT_DLC_TX_QUEUE_WAIT_COUNT; attempt++) {
		k_mutex_lock(&client_lock, K_FOREVER);
		if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
		    association->dlc_generation != generation) {
			ret = -ECONNRESET;
		} else {
			ret = client_dlc_enqueue(association, data, length, routed, extension);
		}
		k_mutex_unlock(&client_lock);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		if ((!ret || ret == -ENOBUFS) && dect_phy_mac_route_upstream_congested()) {
			dect_phy_mac_cluster_beacon_sa_dl_wake();
		}
#endif
		if (ret != -ENOBUFS) {
			return ret;
		}
		if (k_current_get() == k_work_queue_thread_get(&dect_phy_ctrl_work_q) ||
		    dect_phy_ctrl_is_msgq_thread()) {
			break;
		}
		k_sleep(K_MSEC(CLIENT_DLC_TX_QUEUE_WAIT_MS));
	}
	return -ENOBUFS;
}

static int client_dlc_capacity(const struct dect_phy_mac_nbr_info_list_item *nbr, uint8_t mcs)
{
	const dect_phy_mac_random_access_resource_ie_t *ra = &nbr->ra_ie;
	uint64_t length = ra->length *
		(ra->length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
		 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
		 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	uint64_t maximum = ra->max_rach_length *
		(ra->max_rach_length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
		 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
		 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	uint64_t tail = 2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	int capacity = -EMSGSIZE;

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(nbr->long_rd_id);

	if (client_sa_burst_active(association)) {
		/* The PDU is sent in a place, and not in the random access resource: bound the
		 * PDU duration to the widest usable uplink place so fragmentation never builds
		 * a PDU that cannot fit in client_sa_burst_time_get().
		 */
		const uint16_t last_frame = client_sa_last_frame(nbr);
		uint64_t max_pdu = 0;

		for (int i = 0; i < association->sa_count; i++) {
			const struct client_sa_place *place = &association->sa_place[i];
			uint64_t window;
			uint64_t guard;

			if (place->first_frame >= last_frame) {
				continue;
			}
			window = client_sa_burst_place_window_ticks(place);
			guard = client_sa_burst_place_guard_ticks(place);
			if (window > guard) {
				max_pdu = MAX(max_pdu, window - guard);
			}
		}
		length = max_pdu;
		maximum = max_pdu;
		tail = 0;
	}
#endif

	for (int slots = 1; slots <= 8; slots++) {
		int bytes = dect_common_utils_slots_in_bytes(slots - 1, mcs);
		uint64_t duration = slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

		if (duration > maximum || duration + tail > length ||
		    bytes <= DECT_PHY_MAC_PDU_HEADER_SIZE + dect_phy_mac_security_overhead() ||
		    bytes > DECT_DATA_MAX_LEN) {
			break;
		}
		capacity = bytes - DECT_PHY_MAC_PDU_HEADER_SIZE - dect_phy_mac_security_overhead();
	}
	return capacity;
}

static void client_dlc_tx_completed(struct dect_phy_common_op_completed_params *params,
				    uint64_t frame_time)
{
	struct k_work_delayable *work = NULL;
	k_spinlock_key_t key = k_spin_lock(&dlc_completion_lock);

	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];
		if (association->dlc_tx_handle && association->dlc_tx_handle == params->handle &&
		    !association->dlc_tx_completed) {
			association->dlc_tx_completed = true;
			association->dlc_tx_status = params->status;
			work = &association->dlc_work;
			break;
		}
	}
	k_spin_unlock(&dlc_completion_lock, key);
	if (work) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, work, K_NO_WAIT);
	}
}

static void client_dlc_flush(struct dect_phy_mac_client_association_data *association)
{
	association->dlc_generation++;
	k_spinlock_key_t key = k_spin_lock(&dlc_completion_lock);
	uint32_t handle = association->dlc_tx_handle;

	association->dlc_tx_handle = 0;
	association->dlc_tx_completed = false;
	k_spin_unlock(&dlc_completion_lock, key);
	k_work_cancel_delayable(&association->dlc_work);
	if (handle) {
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(handle);
		int ret = nrf_modem_dect_phy_cancel(handle);

		if (ret) {
			dect_mac_warn("Cannot cancel retired DLC TX %u: %d", handle, ret);
		}
	}
	dect_phy_mac_dlc_tx_queue_flush(&association->dlc_queue);
	dect_phy_mac_mem_free(association->dlc_pending);
	association->dlc_pending = NULL;
	association->dlc_retries = 0;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	client_rach_exchange_plan_clear(association);
#endif
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static bool client_rach_refill_enabled(
	const struct dect_phy_mac_client_association_data *association)
{
	bool frequent = association->target_nbr &&
		association->target_nbr->ra_ie.repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES &&
		association->target_nbr->ra_ie.repetition == 1;

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* The places of the FT are the windows that the exchanges are chained in */
	frequent = frequent || (association->target_nbr && association->sa_count);
#endif
	return association->harq_tx_limit > 1 && frequent;
}

/* A data exchange of the refill listens to the minimum response RX, when more data of the
 * association is queued behind it and the FT has no data for the PT (buffer status in its last
 * response). The RA window then holds two exchanges also with a long response window, which the
 * FT advertises for its data. Without the pipeline, or with data at the FT, the RX covers the
 * response window.
 */
static bool client_rach_fb_short_wanted(struct dect_phy_mac_client_association_data *association)
{
	return IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE) &&
	       client_rach_refill_enabled(association) && association->ft_buffer_status == 0 &&
	       dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue) > 0;
}

static uint64_t client_harq_exchange_rx_end(
	const struct dect_phy_mac_nbr_info_list_item *target, uint64_t tx_start, uint8_t slot_count,
	bool fb_short)
{
	uint64_t tx_end = tx_start + slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t rx_start = tx_end + DECT_PHY_MAC_CLIENT_HARQ_RESP_DELAY_SUBSLOTS *
					    DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	return rx_start + client_harq_exchange_feedback_subslots(target, fb_short) *
				     DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
}

static void client_rach_exchange_plan_clear(
	struct dect_phy_mac_client_association_data *association)
{
	association->rach_plan_count = 0;
	association->rach_chain_tx_start = 0;
	association->rach_chain_slot_count = 0;
	association->rach_chain_fb_short = false;
}

static int client_rach_exchange_free_process_count(
	const struct dect_phy_mac_client_association_data *association)
{
	int count = 0;

	for (int i = 0; i < MAX(association->harq_tx_limit, 1); i++) {
		if (!association->harq[i].harq_tx_phy_handle &&
		    !client_harq_rx_pending(&association->harq[i]) &&
		    dect_phy_mac_harq_tx_process_state_get(association->target_long_rd_id, i) ==
			    DECT_PHY_MAC_HARQ_TX_STATE_FREE) {
			count++;
		}
	}
	return count;
}

static void client_rach_exchange_plan_rebuild(
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint8_t slot_count, uint64_t not_before)
{
	int plan_slots;
	uint64_t cursor_not_before = not_before;
	uint64_t chain = 0;
	bool chain_short = false;
	bool fb_short = client_rach_fb_short_wanted(association);

	client_rach_exchange_plan_clear(association);
	if (!client_rach_refill_enabled(association) || !client_dlc_has_data(association) ||
	    client_dlc_capacity(target, association->tx_mcs) <= 0) {
		return;
	}
	plan_slots = client_rach_exchange_free_process_count(association);
	plan_slots = MIN(plan_slots, association->harq_tx_limit);
	plan_slots = MIN(plan_slots, (int)ARRAY_SIZE(association->rach_plan_slots));
	if (plan_slots <= 0) {
		return;
	}
	for (int i = 0; i < plan_slots; i++) {
		uint32_t skipped = 0;
		int err = 0;
		uint64_t *chain_ptr = i > 0 ? &chain : NULL;
		uint64_t selected;

		selected = client_rach_tx_time_select(target, slot_count, cursor_not_before, false,
						      &skipped, &err, chain_ptr,
						      chain_ptr ? slot_count : 0, chain_short);
		if (!selected) {
			break;
		}
		association->rach_plan_slots[i].tx_start = selected;
		association->rach_plan_slots[i].slot_count = slot_count;
		association->rach_plan_slots[i].fb_short = fb_short;
		association->rach_plan_slots[i].parent_beacon_time = target->time_rcvd_mdm_ticks;
		association->rach_plan_count++;
		if (i + 1 < plan_slots) {
			chain = selected;
			chain_short = fb_short;
			cursor_not_before =
				client_harq_exchange_rx_end(target, selected, slot_count,
							    fb_short) +
				NRF_MODEM_DECT_LBT_PERIOD_MIN;
		}
	}
}

static void client_rach_exchange_plan_topup(
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint8_t slot_count, uint64_t not_before)
{
	int plan_slots;
	uint64_t cursor_not_before = not_before;
	uint64_t chain = 0;
	bool chain_short = false;
	bool fb_short;
	int start;

	if (!client_rach_refill_enabled(association) || !client_dlc_has_data(association) ||
	    client_dlc_capacity(target, association->tx_mcs) <= 0) {
		return;
	}
	plan_slots = client_rach_exchange_free_process_count(association);
	plan_slots = MIN(plan_slots, association->harq_tx_limit);
	plan_slots = MIN(plan_slots, (int)ARRAY_SIZE(association->rach_plan_slots));
	if (plan_slots <= association->rach_plan_count) {
		return;
	}
	start = association->rach_plan_count;
	if (start > 0) {
		struct client_rach_exchange_plan_slot *last =
			&association->rach_plan_slots[start - 1];

		if (last->parent_beacon_time != target->time_rcvd_mdm_ticks ||
		    slot_count > last->slot_count) {
			client_rach_exchange_plan_rebuild(association, target, slot_count,
							  not_before);
			return;
		}
		chain = last->tx_start;
		chain_short = last->fb_short;
		cursor_not_before =
			client_harq_exchange_rx_end(target, last->tx_start, last->slot_count,
						    last->fb_short) +
			NRF_MODEM_DECT_LBT_PERIOD_MIN;
	} else {
		client_rach_exchange_plan_rebuild(association, target, slot_count, not_before);
		return;
	}
	fb_short = client_rach_fb_short_wanted(association);
	for (int i = start; i < plan_slots; i++) {
		uint32_t skipped = 0;
		int err = 0;
		uint64_t *chain_ptr = &chain;
		uint64_t selected;

		selected = client_rach_tx_time_select(target, slot_count, cursor_not_before, false,
						      &skipped, &err, chain_ptr,
						      chain_ptr ? slot_count : 0, chain_short);
		if (!selected) {
			break;
		}
		association->rach_plan_slots[i].tx_start = selected;
		association->rach_plan_slots[i].slot_count = slot_count;
		association->rach_plan_slots[i].fb_short = fb_short;
		association->rach_plan_slots[i].parent_beacon_time = target->time_rcvd_mdm_ticks;
		association->rach_plan_count++;
		chain = selected;
		chain_short = fb_short;
		cursor_not_before = client_harq_exchange_rx_end(target, selected, slot_count,
								fb_short) +
				    NRF_MODEM_DECT_LBT_PERIOD_MIN;
	}
}

static bool client_rach_exchange_plan_take(
	struct dect_phy_mac_client_association_data *association,
	struct dect_phy_mac_nbr_info_list_item *target, uint8_t slot_count,
	uint64_t not_before, uint64_t *tx_start_out, bool *fb_short_out)
{
	uint64_t earliest_start;

	if (!client_rach_refill_enabled(association) || association->rach_plan_count == 0) {
		return false;
	}

	earliest_start = client_rach_tx_earliest_start(not_before, true);

	while (association->rach_plan_count > 0) {
		struct client_rach_exchange_plan_slot head = association->rach_plan_slots[0];

		if (head.parent_beacon_time != target->time_rcvd_mdm_ticks) {
			client_rach_exchange_plan_clear(association);
			association->rach_refill.plan_stale++;
			return false;
		}

		if (slot_count > head.slot_count) {
			client_rach_exchange_plan_clear(association);
			association->rach_refill.plan_stale++;
			client_rach_exchange_plan_topup(association, target, slot_count,
							not_before);
			if (association->rach_plan_count == 0) {
				return false;
			}
			earliest_start = client_rach_tx_earliest_start(not_before, true);
			continue;
		}

		if (head.tx_start < earliest_start) {
			memmove(&association->rach_plan_slots[0], &association->rach_plan_slots[1],
				sizeof(association->rach_plan_slots[0]) *
					(association->rach_plan_count - 1));
			association->rach_plan_count--;
			association->rach_refill.plan_stale++;
			continue;
		}

		memmove(&association->rach_plan_slots[0], &association->rach_plan_slots[1],
			sizeof(association->rach_plan_slots[0]) *
				(association->rach_plan_count - 1));
		association->rach_plan_count--;
		*tx_start_out = head.tx_start;
		*fb_short_out = head.fb_short;
		association->rach_refill.plan_used++;
		return true;
	}

	return false;
}

void dect_phy_mac_client_parent_beacon_timing_updated(uint32_t long_rd_id)
{
	struct dect_phy_mac_client_association_data *association;

	k_mutex_lock(&client_lock, K_FOREVER);
	association = dect_phy_mac_client_association_data_get(long_rd_id);
	if (association &&
	    association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
	    association->rach_plan_count > 0) {
		client_rach_exchange_plan_clear(association);
	}
	k_mutex_unlock(&client_lock);
}
#endif

static void client_dlc_worker(struct k_work *work)
{
	struct dect_phy_mac_client_association_data *association =
		CONTAINER_OF(k_work_delayable_from_work(work),
			     struct dect_phy_mac_client_association_data, dlc_work);
	int ret = 0;

	k_mutex_lock(&client_lock, K_FOREVER);
	if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		goto exit;
	}
	k_spinlock_key_t key = k_spin_lock(&dlc_completion_lock);
	uint32_t handle = association->dlc_tx_handle;
	bool completed = association->dlc_tx_completed;
	int status = association->dlc_tx_status;

	if (handle && completed) {
		association->dlc_tx_handle = 0;
		association->dlc_tx_completed = false;
	}
	k_spin_unlock(&dlc_completion_lock, key);
	if (handle) {
		if (!completed) {
			int64_t remaining = association->dlc_tx_deadline - k_uptime_get();

			if (remaining <= 0) {
				dect_mac_error("DLC TX %u to parent %u completion timeout",
					   handle, association->target_long_rd_id);
				client_dlc_flush(association);
				goto exit;
			}
			/* Do not postpone an immediate wakeup from a racing completion. */
			k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &association->dlc_work,
						  K_MSEC(remaining));
			goto exit;
		}
		if (status != NRF_MODEM_DECT_PHY_SUCCESS) {
			dect_mac_warn("DLC TX %u to parent %u failed: %d", handle,
				  association->target_long_rd_id, status);
			if (++association->dlc_retries < 4) {
				goto retry;
			}
			ret = -EIO;
			goto failed;
		}
		dect_phy_mac_mem_free(association->dlc_pending);
		association->dlc_pending = NULL;
		association->dlc_retries = 0;
	}
prepare:
	if (!association->dlc_pending &&
	    dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue)) {
		uint8_t mcs = dect_phy_mac_link_mcs_get(association->target_long_rd_id,
							association->tx_mcs);
		int capacity = client_dlc_capacity(association->target_nbr, mcs);
		sys_dlist_t list = SYS_DLIST_STATIC_INIT(&list);
		ret = capacity > 0 ? dect_phy_mac_dlc_tx_fragment(&association->dlc_queue,
			DECT_PHY_MAC_CLIENT_DATA_FLOW_IE_TYPE, capacity, &list) : capacity;
		if (ret <= 0) {
			if (!ret) {
				ret = -EMSGSIZE;
			}
			goto failed;
		}
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_get(&list), dect_phy_mac_sdu_t, dnode);
		dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;
		dect_phy_mac_sdu_t *sdu2 = NULL;
		dect_phy_mac_data_sdu_t *data2 = NULL;

		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_PT_DLC_PACKING) &&
		    capacity - ret >= CLIENT_DLC_PACK_MIN_BYTES) {
			sys_dlist_t list2 = SYS_DLIST_STATIC_INIT(&list2);

			/* The remainder of this SDU and the start of the next one share the PDU */
			if (dect_phy_mac_dlc_tx_fragment(&association->dlc_queue,
							 DECT_PHY_MAC_CLIENT_DATA_FLOW_IE_TYPE,
							 capacity - ret, &list2) > 0) {
				sdu2 = CONTAINER_OF(sys_dlist_get(&list2), dect_phy_mac_sdu_t,
						    dnode);
				data2 = &sdu2->message.data_sdu;
			}
		}
		size_t params_size = offsetof(struct dect_phy_mac_rach_tx_params, tx_data_str) +
				     data->data_length + (data2 ? data2->data_length : 0);
		struct dect_phy_mac_rach_tx_params *params =
			dect_phy_mac_mem_calloc(1, params_size);

		if (!params) {
			dect_phy_mac_mem_free(sdu);
			if (sdu2) {
				dect_phy_mac_mem_free(sdu2);
			}
			association->dlc_admit.fragment_mem++;
			ret = -ENOMEM;
			goto failed;
		}

		params->target_long_rd_id = association->target_long_rd_id;
		params->mcs = mcs;
		params->tx_power_dbm = association->tx_power_dbm;
		params->dlc_data_length = data->data_length;
		params->dlc_routed = data->dlc_ie_type ==
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING;
		params->dlc_extension = data->dlc_ie_type ==
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION;
		params->dlc_serv_1 = true;
		params->dlc_seg_info = data->seg_info;
		params->dlc_sequence = data->seq_nbr;
		params->dlc_offset = data->seg_offset;
		memcpy(params->tx_data_str, data->data, data->data_length);
		if (data2) {
			params->dlc2_data_length = data2->data_length;
			params->dlc2_routed = data2->dlc_ie_type ==
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING;
			params->dlc2_extension = data2->dlc_ie_type ==
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION;
			params->dlc2_seg_info = data2->seg_info;
			params->dlc2_sequence = data2->seq_nbr;
			params->dlc2_offset = data2->seg_offset;
			memcpy(params->tx_data_str + data->data_length, data2->data,
			       data2->data_length);
			association->dlc_packed++;
			dect_phy_mac_mem_free(sdu2);
		}
		dect_phy_mac_mem_free(sdu);
		association->dlc_pending = params;
	}
	if (!association->dlc_pending) {
		goto exit;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (!client_sa_burst_active(association)) {
		if (dect_phy_mac_client_harq_tx_busy(association->target_long_rd_id)) {
			if (client_rach_refill_enabled(association)) {
				association->rach_refill.busy++;
			}
			goto exit;
		}
		if (!dect_phy_mac_client_tx_queue_is_empty(association)) {
			goto exit;
		}
	}
#endif
	int64_t fc_remaining = client_fc_hold_remaining(association);

	if (fc_remaining) {
		/* The FT reported memory full: the data waits in the queue. The queue fills up
		 * and the sender is stopped there, instead of the data being lost in the FT.
		 */
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->dlc_work,
					    K_MSEC(fc_remaining));
		goto exit;
	}
	ret = dect_phy_mac_client_rach_tx_send(association->target_nbr, association->dlc_pending);
	if (ret) {
		goto failed;
	}
	key = k_spin_lock(&dlc_completion_lock);
	handle = association->dlc_tx_handle;
	k_spin_unlock(&dlc_completion_lock, key);
	if (handle) {
		k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &association->dlc_work,
					  K_TIMEOUT_ABS_MS(association->dlc_tx_deadline));
		goto exit;
	}
	dect_phy_mac_mem_free(association->dlc_pending);
	association->dlc_pending = NULL;
	association->dlc_retries = 0;
	if (!client_dlc_has_data(association)) {
		goto exit;
	}
	/* Yield cooperative work queue after each secured PDU before building another
	 * encrypted PDU so the higher-priority cooperative scheduler and modem RX threads
	 * can dispatch and drain without waiting behind back-to-back software AES operations.
	 */
	if (dect_phy_mac_security_enabled()) {
		bool next_can_send = client_sa_burst_active(association);

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		next_can_send = next_can_send ||
			(!dect_phy_mac_client_harq_tx_busy(association->target_long_rd_id) &&
			 dect_phy_mac_client_tx_queue_is_empty(association));
#else
		next_can_send = true;
#endif
		if (next_can_send) {
			k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->dlc_work,
						    K_NO_WAIT);
			goto exit;
		}
	}
	goto prepare;
failed:
	if (ret == -EAGAIN || ret == -EBUSY ||
	    ((ret == -ENOMEM || ret == -ENOENT) && ++association->dlc_retries < 4)) {
		goto retry;
	}
	dect_mac_error("DLC TX to parent %u failed: %d; queued SDUs discarded",
		   association->target_long_rd_id, ret);
	client_dlc_flush(association);
	goto exit;
retry:
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->dlc_work, K_MSEC(5));
exit:
	k_mutex_unlock(&client_lock);
}

static int dect_phy_mac_client_rach_tx(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				struct dect_phy_mac_rach_tx_params *params)
{
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(params->target_long_rd_id);
	uint16_t length = params->dlc_data_length;
	uint8_t mcs_cap = params->mcs;
	int capacity;

	if (!params->dlc_serv_1) {
		/* DLC fragments were sized for the MCS chosen by the DLC worker */
		params->mcs = dect_phy_mac_link_mcs_get(params->target_long_rd_id, mcs_cap);
	}
	capacity = client_dlc_capacity(target_nbr, params->mcs);

	if (length > client_tx_params_data_bound(params)) {
		dect_mac_error("Client fragment length %u exceeds its data buffer", length);
		return -EMSGSIZE;
	}
	if (!length) {
		size_t bound = client_tx_params_data_bound(params);
		const char *end = memchr(params->tx_data_str, '\0', bound);

		if (!end) {
			return -EMSGSIZE;
		}
		length = end - params->tx_data_str + 1;
	}
	if (association && association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
	    !params->dlc_serv_1 &&
	    capacity > DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD &&
	    (length + DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD > capacity ||
	     association->dlc_pending ||
	     dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue))) {
		association->tx_mcs = mcs_cap;
		association->tx_power_dbm = params->tx_power_dbm;
		return client_dlc_enqueue(association, (const uint8_t *)params->tx_data_str,
					  length, params->dlc_routed, params->dlc_extension);
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	uint32_t ft_long_rd_id = params->target_long_rd_id;
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(ft_long_rd_id);
	int ret;

	if (association_data != NULL &&
	    (association_data->state ==
		     DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP ||
	     dect_phy_mac_client_harq_tx_busy(ft_long_rd_id) ||
	     !dect_phy_mac_client_tx_queue_is_empty(association_data))) {
		ret = dect_phy_mac_client_tx_queue_add(association_data, params, false);
		if (ret < 0) {
			return ret;
		}
		dect_mac_print("Association or previous data to FT %u pending: data queued "
			   "(%d in queue)", ft_long_rd_id, ret);
		return 0;
	}
	ret = dect_phy_mac_client_rach_tx_send(target_nbr, params);
	if (dect_phy_mac_client_tx_error_is_transient(ret) && association_data != NULL &&
	    association_data->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		ret = dect_phy_mac_client_tx_queue_add(association_data, params, false);
		if (ret < 0) {
			return ret;
		}
		dect_mac_warn("Cannot send data to FT %u now: data queued, retrying",
			      ft_long_rd_id);
		dect_phy_mac_client_harq_occasion_retry(association_data);
		return 0;
	}
	return ret;
#else
	return dect_phy_mac_client_rach_tx_send(target_nbr, params);
#endif
}

int dect_phy_mac_client_parent_ids_get(uint32_t *ids)
{
	int count = 0;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
			ids[count++] = association->target_long_rd_id;
		}
	}
	k_mutex_unlock(&client_lock);
	return count;
}

bool dect_phy_mac_client_parent_matches(uint32_t id, uint16_t short_id)
{
	bool matches;

	k_mutex_lock(&client_lock, K_FOREVER);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(id);

	matches = association &&
		  association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
		  association->target_nbr &&
		  association->target_nbr->short_rd_id == short_id;
	k_mutex_unlock(&client_lock);
	return matches;
}

bool dect_phy_mac_client_parent_mesh(uint32_t id)
{
	bool mesh;

	k_mutex_lock(&client_lock, K_FOREVER);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(id);

	mesh = association &&
	       association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
	       association->parent_mesh;
	k_mutex_unlock(&client_lock);
	return mesh;
}

void dect_phy_mac_client_parent_short_rd_id_check(uint32_t long_rd_id, uint16_t short_rd_id)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(long_rd_id);

	if (association && association->target_nbr &&
	    association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
	    association->parent_short_rd_id != short_rd_id) {
		struct dect_phy_mac_associate_params params = {
			.target_long_rd_id = long_rd_id,
			.mcs = association->tx_mcs,
			.tx_power_dbm = association->tx_power_dbm,
		};

		/* TS 103 636-4 V2.2.1, clause 4.2.3.3: the association links the Short RD ID to
		 * the Long RD ID. A new parent Short RD ID means that the parent restarted
		 * without this association, so the association is set up again.
		 */
		dect_mac_warn("Parent %u: short RD ID changed from %u to %u; releasing association",
			      long_rd_id, association->parent_short_rd_id, short_rd_id);
		/* A parent that still transmits with the earlier Short RD ID shares the Long RD
		 * ID with this parent.
		 */
		dect_phy_mac_rd_id_retire(long_rd_id, association->parent_short_rd_id);
		int err = dect_phy_mac_client_dissociate_locked(association->target_nbr, &params,
			DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_OTHER_ERROR);

		if (err) {
			dect_mac_error("Cannot release parent %u: %d", long_rd_id, err);
		}
	}
	k_mutex_unlock(&client_lock);
}

static int client_parent_data_tx(uint32_t id, const uint8_t *data, uint16_t length,
				 bool routed, bool extension)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	struct dect_phy_mac_rach_tx_params params = {
		.target_long_rd_id = id,
		.mcs = settings->tx.mcs,
		.tx_power_dbm = settings->tx.power_dbm,
		.dlc_data_length = length,
		.dlc_routed = routed,
		.dlc_extension = extension,
	};
	int ret;

	if (!data || !length || length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN) {
		return -EMSGSIZE;
	}
	k_mutex_lock(&client_lock, K_FOREVER);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(id);

	if (!association ||
	    association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		ret = -ENOENT;
	} else {
		int capacity = client_dlc_capacity(association->target_nbr, params.mcs);
		bool refill = false;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		refill = client_rach_refill_enabled(association);
#endif
		if (capacity <= 0) {
			ret = capacity;
		} else if (refill || client_sa_burst_active(association) ||
			   length + DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD > capacity ||
			   length > sizeof(params.tx_data_str) ||
			   association->dlc_pending || client_fc_hold_remaining(association) ||
			   dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue)) {
			association->tx_mcs = params.mcs;
			association->tx_power_dbm = params.tx_power_dbm;
			uint32_t generation = association->dlc_generation;

			k_mutex_unlock(&client_lock);
			return client_dlc_enqueue_wait(association, generation, data, length,
						       routed, extension);
		} else {
			memcpy(params.tx_data_str, data, length);
			ret = dect_phy_mac_client_rach_tx(association->target_nbr, &params);
		}
	}
	k_mutex_unlock(&client_lock);
	return ret;
}

int dect_phy_mac_client_routed_tx(uint32_t id, const uint8_t *data, uint16_t length)
{
	return client_parent_data_tx(id, data, length, true, false);
}

int dect_phy_mac_client_direct_tx(uint32_t id, const uint8_t *data, uint16_t length)
{
	return client_parent_data_tx(id, data, length, false, false);
}

int dect_phy_mac_client_extension_tx(uint32_t id, const uint8_t *data, uint16_t length)
{
	return client_parent_data_tx(id, data, length, false, true);
}

static int dect_phy_mac_client_rach_tx_send(struct dect_phy_mac_nbr_info_list_item *target_nbr,
					    struct dect_phy_mac_rach_tx_params *params)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(params->target_long_rd_id);
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	uint64_t beacon_received = target_nbr->time_rcvd_mdm_ticks;
	uint64_t ra_start_mdm_ticks = 0;

	uint32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);

	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t *encode_buf;
	uint8_t *pdu_ptr;
	bool harq_used = false;
	uint32_t phy_op_handle;
	int ret;
	uint8_t slot_count = 0;
	uint16_t encoded_pdu_length;
	struct dect_phy_api_scheduler_list_item_config *sched_list_item_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item;

	if (association_data && association_data->state ==
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP) {
		dect_mac_warn("Association response pending from FT %u: data TX deferred",
			  params->target_long_rd_id);
		return -EBUSY;
	}
	/* The data of the DLC goes in bursts in the places, without HARQ. Parent RA
	 * unavailability (waiting_parent_beacon) applies only to the RA resource, not to
	 * scheduled access burst places.
	 */
	bool burst = client_sa_burst_active(association_data) &&
		     params == association_data->dlc_pending;

	if (!burst && association_data &&
	    dect_phy_mac_client_waiting_parent_beacon(association_data)) {
		return -EAGAIN;
	}
	if (association_data &&
	    association_data->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
	    !params->dlc_serv_1) {
		/* The sequence number stays in params when the data is queued again */
		params->dlc_serv_1 = true;
		params->dlc_seg_info = DECT_PHY_MAC_DLC_SI_COMPLETE;
		params->dlc_sequence =
			dect_phy_mac_dlc_tx_sequence_next(&association_data->dlc_queue);
		params->dlc_offset = 0;
	}

	bool time_planned = false;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	uint64_t prev_burst_next = 0;

	/* Select the burst TX time before encoding so an -EAGAIN horizon deferral does not
	 * advance the security TX sequence counter or drop a pending resynchronization PDU.
	 */
	if (burst) {
		int packet_length;

		if (dect_phy_mac_security_tx_draining(params->target_long_rd_id)) {
			return -EAGAIN;
		}
		packet_length = client_data_pdu_packet_length_get(params, NULL, NULL);
		if (packet_length < 0) {
			return packet_length;
		}
		prev_burst_next = association_data->sa_burst_next;
		ret = 0;
		ra_start_mdm_ticks = client_sa_burst_time_get(
			association_data, target_nbr,
			(packet_length + 1) * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
			0, &ret);
		if (ra_start_mdm_ticks == 0) {
			if (ret != -EAGAIN) {
				dect_mac_error("(%s): Failed to get next RACH TX time: %d",
					       __func__, ret);
				if (client_dlc_admit_track(association_data, params)) {
					association_data->dlc_admit.rach_slot++;
				}
			}
			return ret;
		}
		time_planned = true;
	}
#endif

	/* Scheduler payload lives on the MAC heap so this path does not place a
	 * full-size transport block on the dect_phy_ctrl_worker_th stack.
	 */
	sched_list_item = dect_phy_api_scheduler_list_item_alloc_tx_element(&sched_list_item_conf);
	if (!sched_list_item) {
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		if (burst) {
			association_data->sa_burst_next = prev_burst_next;
		}
#endif
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_tx_element failed: No "
			       "memory to TX a data to FT",
			       __func__);
		if (client_dlc_admit_track(association_data, params)) {
			association_data->dlc_admit.sched_tx_mem++;
		}
		return -ENOMEM;
	}
	encode_buf = sched_list_item->sched_config.tx.encoded_payload_pdu;
	memset(encode_buf, 0, sched_list_item->sched_config.tx.payload_buffer_capacity);
	pdu_ptr = encode_buf;

	/* Encode data PDU to be sent */
	ret = dect_phy_mac_client_data_pdu_encode(params, target_nbr->nw_id_24msb,
						  target_nbr->nw_id_8lsb, target_nbr->short_rd_id,
						  &pdu_ptr, &phy_header);
	if (ret < 0) {
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		if (burst) {
			association_data->sa_burst_next = prev_burst_next;
		}
#endif
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to encode client data pdu: %d", __func__,
				       ret);
		}
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	slot_count = ret + 1;
	encoded_pdu_length = pdu_ptr - encode_buf;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	uint8_t harq_process = 0;

	harq_used = !burst && dect_phy_mac_client_harq_tx_prepare(
		params->target_long_rd_id, encode_buf, encoded_pdu_length, &phy_header,
		params->security_epoch);
	if (harq_used) {
		const struct dect_phy_header_type2_format0_t *header = (const void *)&phy_header;

		harq_process = header->df_harq_process_number;
	}
#endif
	if (dect_phy_mac_security_enabled() && !harq_used && !burst) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return -EBUSY;
	}
	sched_list_item_conf->address_info.network_id = target_nbr->nw_id_32bit;
	sched_list_item_conf->address_info.transmitter_long_rd_id =
		current_settings->common.transmitter_id;
	sched_list_item_conf->address_info.receiver_long_rd_id = params->target_long_rd_id;
	sched_list_item_conf->security_epoch = params->security_epoch;

	sched_list_item_conf->cb_op_completed = NULL;

	sched_list_item_conf->channel = target_nbr->channel;
	sched_list_item_conf->start_slot = 0;

	sched_list_item_conf->interval_mdm_ticks = 0;
	sched_list_item_conf->length_slots = slot_count;
	sched_list_item_conf->length_subslots = 0;

	sched_list_item_conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	sched_list_item_conf->tx.phy_lbt_rssi_threshold_max =
		current_settings->rssi_scan.busy_threshold;

	sched_list_item_conf->tx.harq_feedback_requested = false;

	sched_list_item->sched_config.tx.encoded_payload_pdu_size = encoded_pdu_length;

	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE2;
	memcpy(&sched_list_item->sched_config.tx.phy_header.type_2, &phy_header.type_2,
	       sizeof(phy_header.type_2));

	sched_list_item->priority = DECT_PRIORITY0_FORCE_TX;
	phy_op_handle = DECT_PHY_MAC_CLIENT_RA_TX_HANDLE;

	if (params->interval_secs) {
		phy_op_handle = DECT_PHY_MAC_CLIENT_RA_TX_CONTINUOUS_HANDLE;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (harq_used) {
		__ASSERT_NO_MSG(association_data != NULL);
		phy_op_handle = association_data->harq[harq_process].harq_tx_phy_handle;
	}
#endif
	sched_list_item->phy_op_handle = phy_op_handle;

	uint64_t earliest = 0;
	uint32_t *refill_skipped = NULL;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	bool fb_short = false;
#endif

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	earliest = client_harq_radio_available();

	if (harq_used && params == association_data->dlc_pending &&
	    client_rach_refill_enabled(association_data)) {
		refill_skipped = &association_data->rach_refill.skipped;
	}
#endif
	/* Choose the occasion after allocation and HARQ preparation, just before enqueueing.
	 * Burst mode already planned its occasion above before encoding.
	 */
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (!time_planned && harq_used && association_data != NULL &&
	    params == association_data->dlc_pending &&
	    client_rach_exchange_plan_take(association_data, target_nbr, slot_count, earliest,
					   &ra_start_mdm_ticks, &fb_short)) {
		ret = 0;
		time_planned = true;
	}
#endif
	if (!time_planned) {
		uint64_t *chain_ptr = NULL;
		uint8_t chain_slots = 0;
		bool chain_short = false;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		if (harq_used && association_data != NULL &&
		    client_rach_refill_enabled(association_data) &&
		    association_data->rach_chain_slot_count) {
			chain_ptr = &association_data->rach_chain_tx_start;
			chain_slots = association_data->rach_chain_slot_count;
			chain_short = association_data->rach_chain_fb_short;
		}
		if (harq_used && association_data != NULL &&
		    params == association_data->dlc_pending) {
			fb_short = client_rach_fb_short_wanted(association_data);
		}
#endif
		ra_start_mdm_ticks = client_rach_tx_time_select(target_nbr, slot_count, earliest,
							      false, refill_skipped, &ret,
							      chain_ptr, chain_slots, chain_short);
	}
	if (ra_start_mdm_ticks == 0) {
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to get next RACH TX time: %d", __func__, ret);
		}
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		if (client_dlc_admit_track(association_data, params) && ret != -EAGAIN) {
			association_data->dlc_admit.rach_slot++;
		}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		if (refill_skipped) {
			association_data->rach_refill.unavailable++;
		}
		if (harq_used) {
			if (ret == -EAGAIN) {
				dect_phy_mac_client_harq_tx_retry(params->target_long_rd_id,
								  harq_process);
				return 0;
			}
			dect_phy_mac_harq_tx_process_flush(params->target_long_rd_id, harq_process);
			association_data->harq[harq_process].harq_tx_phy_handle = 0;
		}
#endif
		return ret;
	}
	sched_list_item_conf->frame_time = ra_start_mdm_ticks;

	if (burst) {
		/* Each PDU of a burst has its own handle, and no completion is waited for */
		sched_list_item->phy_op_handle = dect_phy_ops_handle_next(
			&next_dlc_handle, DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START,
			DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_END);
	} else if (!harq_used && association_data && params == association_data->dlc_pending) {
		phy_op_handle = dect_phy_ops_handle_next(&next_dlc_handle,
							 DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START,
							 DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_END);
		sched_list_item->phy_op_handle = phy_op_handle;
		sched_list_item_conf->cb_op_completed = client_dlc_tx_completed;
		uint64_t now = dect_app_modem_time_now();

		association_data->dlc_tx_deadline = k_uptime_get() + 2000 +
			(ra_start_mdm_ticks > now ?
			 MODEM_TICKS_TO_MS(ra_start_mdm_ticks - now) : 0);
		k_spinlock_key_t key = k_spin_lock(&dlc_completion_lock);

		association_data->dlc_tx_handle = phy_op_handle;
		association_data->dlc_tx_completed = false;
		k_spin_unlock(&dlc_completion_lock, key);
	}
	ret = 0;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (harq_used) {
		association_data->harq[harq_process].harq_fb_short = fb_short;
		ret = dect_phy_mac_client_harq_tx_enqueue(sched_list_item,
			dect_phy_mac_client_association_data_get(params->target_long_rd_id),
			target_nbr);
		/* The data is in HARQ even if this TX is retried */
		if (association_data != NULL) {
			association_data->reply_poll_count =
				CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT;
			association_data->reply_poll_at_ms = 0;
		}
	} else {
#else
	{
#endif
		ret = dect_phy_mac_client_parent_tx_enqueue(sched_list_item, target_nbr,
							  0, 0, 0, 0);
	}
	if (ret) {
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		if (burst) {
			association_data->sa_burst_next = prev_burst_next;
		}
#endif
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		if (!harq_used && !burst && association_data &&
		    params == association_data->dlc_pending) {
			k_spinlock_key_t key = k_spin_lock(&dlc_completion_lock);

			association_data->dlc_tx_handle = 0;
			k_spin_unlock(&dlc_completion_lock, key);
		}
		if (client_dlc_admit_track(association_data, params)) {
			client_dlc_admit_record_sched(association_data, ret);
		}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		if (refill_skipped) {
			association_data->rach_refill.enqueue_failed++;
		}
		if (harq_used) {
			client_harq_tx_enqueue_failed(params->target_long_rd_id, harq_process, ret,
						      "Data");
			return 0;
		}
#endif
		return ret;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (refill_skipped) {
		if (association_data->harq[harq_process].harq_timing.rx_queued) {
			association_data->rach_refill.scheduled++;
		} else {
			association_data->rach_refill.enqueue_failed++;
		}
	}
#endif
	client_data.last_tx_time_mdm_ticks = ra_start_mdm_ticks;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (harq_used && association_data != NULL && client_rach_refill_enabled(association_data)) {
		association_data->rach_chain_tx_start = ra_start_mdm_ticks;
		association_data->rach_chain_slot_count = slot_count;
		association_data->rach_chain_fb_short = fb_short;
	}
	if (harq_used && association_data != NULL && params == association_data->dlc_pending &&
	    client_rach_refill_enabled(association_data)) {
		client_rach_exchange_plan_topup(association_data, target_nbr, slot_count,
						client_harq_radio_available());
	}
#endif
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		dect_mac_print("Scheduled random access data TX%s: target %u (short %u), "
			       "network %u, power %d dBm, channel %d, PDU %d bytes, "
			       "beacon interval %d, frame time %llu, beacon received %llu",
			       harq_used ? " with HARQ" : "", params->target_long_rd_id,
			       target_nbr->short_rd_id, target_nbr->nw_id_32bit,
			       params->tx_power_dbm, target_nbr->channel, encoded_pdu_length,
			       beacon_interval_ms, ra_start_mdm_ticks, beacon_received);
	}

	return 0;
}

/**************************************************************************************************/

static int dect_phy_mac_client_association_req_pdu_encode(
	struct dect_phy_mac_associate_params *params, uint32_t nw_id_24msb,
	uint8_t nw_id_8lsb, uint16_t target_short_rd_id, uint8_t **target_ptr, /* In/Out */
	union nrf_modem_dect_phy_hdr *out_phy_header,
	const dect_phy_mac_association_req_t *request, uint16_t sequence)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 1, /* calculated later based on needs */
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = nw_id_8lsb,
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = params->mcs,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_link_tx_power_get(
				params->target_long_rd_id,
				dect_phy_mac_nbr_cluster_max_tx_power_get(
					params->target_long_rd_id, params->tx_power_dbm))),
		.receiver_identity_hi = (uint8_t)(target_short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(target_short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
		.reset = request->setup_cause == DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.seq_nbr = sequence,
		.nw_id = nw_id_24msb, /* 24bit */
		.transmitter_id = current_settings->common.transmitter_id,
		.receiver_id = params->target_long_rd_id,
	};
	uint8_t *pdu_ptr = *target_ptr;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	sys_dlist_t sdu_list;
	dect_phy_mac_sdu_t *data_sdu_list_item = dect_phy_mac_sdu_alloc(0);

	if (data_sdu_list_item == NULL) {
		return -ENOMEM;
	}
	uint16_t payload_data_len = dect_phy_mac_pdu_sdu_association_req_length_get(request);
	dect_phy_mac_mux_header_t mux_header1 = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REQ,
		.payload_length = payload_data_len,
	};
	data_sdu_list_item->mux_header = mux_header1;
	data_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ;
	data_sdu_list_item->message.association_req = *request;

	sys_dlist_init(&sdu_list);
	sys_dlist_append(&sdu_list, &data_sdu_list_item->dnode);
	int err = dect_phy_mac_capability_sdu_append(&sdu_list);

	if (err) {
		dect_phy_mac_mem_free(data_sdu_list_item);
		return err;
	}
	if (request->control_present) {
		err = dect_phy_mac_association_control_sdu_append(&sdu_list, &request->control);
		if (err) {
			dect_mac_warn("Association Control IE omitted from request: %d", err);
		}
	}
	if (request->setup_cause != DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE) {
		/* TS 103 636-4 V2.2.1, clause 5.8.4: the Beacon Nonce is the HPC of a ciphered
		 * beacon, or the nonce of the Access Token IE of a plain-text beacon.
		 */
		struct dect_phy_mac_nbr_info_list_item nbr;
		uint32_t nonce = 0;
		bool nonce_known;

		if (dect_phy_mac_security_enabled()) {
			nonce_known = dect_phy_mac_security_beacon_nonce_get(
				params->target_long_rd_id, &nonce);
			if (!nonce_known) {
				dect_mac_error("No beacon of FT %u for the Beacon Nonce",
					       params->target_long_rd_id);
				dect_phy_mac_pdu_sdu_list_free(&sdu_list);
				return -ENOENT;
			}
		} else {
			/* An FT that sends no token (the option is off) has nothing to check */
			nonce_known = dect_phy_mac_nbr_info_snapshot(params->target_long_rd_id,
								     &nbr) &&
				      nbr.beacon_msg.token_present;
			if (nonce_known) {
				nonce = nbr.beacon_msg.token_nonce;
			}
		}
		if (nonce_known) {
			err = dect_phy_mac_access_token_sdu_append(&sdu_list, nonce);
			if (err) {
				dect_phy_mac_pdu_sdu_list_free(&sdu_list);
				return err;
			}
		}
	}
	pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);

	/* Length so far  */
	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length, header.packet_length_type, header.df_mcs);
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

	err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list, padding_need);

	if (err) {
		dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__, err);
	}

	err = dect_phy_mac_security_tx(
		params->target_long_rd_id, *target_ptr, &pdu_ptr,
		request->setup_cause != DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE, false);
	if (err) {
		dect_mac_error("Cannot secure association request: %d", err);
		return err;
	}
	*target_ptr = pdu_ptr;

	union nrf_modem_dect_phy_hdr phy_header;

	memcpy(out_phy_header, &header, sizeof(phy_header.type_2));

	return header.packet_length;
}

static int dect_phy_mac_client_associate_msg_send(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_associate_params *params,
	struct dect_phy_mac_client_association_data *association)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	uint64_t beacon_received = target_nbr->time_rcvd_mdm_ticks;
	uint64_t ra_start_mdm_ticks;

	uint32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);

	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	uint8_t *pdu_ptr = encoded_data_to_send;
	int ret;
	uint8_t slot_count = 0;
	uint16_t sequence = client_data.client_seq_nbr++;
	dect_phy_mac_association_req_t request = {
		.setup_cause = association->mode_change_pending ?
			DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE :
			DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = association->mode_change_pending ? 0 : 1,
		.harq_tx_process_count = 1,
		.max_harq_tx_retransmission_delay = 4,
		.harq_rx_process_count = 1,
		.max_harq_rx_retransmission_delay = 4,
		.flow_id = DECT_PHY_MAC_CLIENT_DATA_FLOW_IE_TYPE,
	};

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (association->mode_change_pending) {
		request.harq_tx_process_count = association->harq_tx_limit;
		request.harq_rx_process_count = association->harq_rx_limit;
	} else {
		association->harq_requested = dect_phy_mac_capability_local_harq_limit();
		request.harq_tx_process_count = association->harq_requested;
		request.harq_rx_process_count = association->harq_requested;
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_CONTROL_IE)) {
			/* TS 103 636-4 V2.2.1, clause 6.4.3.18: the PT keeps the cluster beacon
			 * reception (CB_M 0) and proposes its association maintenance period.
			 */
			request.control_present = true;
			request.control.ul_period = dect_common_settings_mac_pt_ul_period_get();
		}
	}
#endif
	dect_phy_mac_cluster_beacon_association_fields_get(dect_app_modem_time_now(), &request);
	if (association->mode_change_pending &&
	    request.ft_mode_bit != association->requested_ft_mode) {
		return -ESTALE;
	}

	memset(encoded_data_to_send, 0, DECT_DATA_MAX_LEN);

	/* Encode data PDU to be sent */
	ret = dect_phy_mac_client_association_req_pdu_encode(
		params, target_nbr->nw_id_24msb, target_nbr->nw_id_8lsb, target_nbr->short_rd_id,
		&pdu_ptr, &phy_header, &request, sequence);
	if (ret < 0) {
		dect_mac_error("(%s): Failed to encode a association req", __func__);
		return ret;
	}
	slot_count = ret + 1;

	struct dect_phy_api_scheduler_list_item_config *sched_list_item_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item =
		dect_phy_api_scheduler_list_item_alloc_tx_element(&sched_list_item_conf);

	if (!sched_list_item) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_tx_element failed: No "
			       "memory to TX a association req",
			       __func__);
		return -ENOMEM;
	}
	uint16_t encoded_pdu_length = pdu_ptr - encoded_data_to_send;

	sched_list_item_conf->address_info.network_id = target_nbr->nw_id_32bit;
	sched_list_item_conf->address_info.transmitter_long_rd_id =
		current_settings->common.transmitter_id;
	sched_list_item_conf->address_info.receiver_long_rd_id = params->target_long_rd_id;

	sched_list_item_conf->cb_op_completed = NULL;

	sched_list_item_conf->channel = target_nbr->channel;
	sched_list_item_conf->start_slot = 0;

	sched_list_item_conf->interval_mdm_ticks = 0;
	sched_list_item_conf->length_slots = slot_count;
	sched_list_item_conf->length_subslots = 0;

	sched_list_item_conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	sched_list_item_conf->tx.phy_lbt_rssi_threshold_max =
		current_settings->rssi_scan.busy_threshold;

	sched_list_item_conf->tx.harq_feedback_requested = false;

	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE2;

	sched_list_item->priority = DECT_PRIORITY0_FORCE_TX;
	sched_list_item->phy_op_handle = association->association_tx_phy_handle;

	ra_start_mdm_ticks = dect_phy_mac_client_next_rach_tx_time_from(target_nbr, slot_count,
								    0, false, &ret);
	if (ra_start_mdm_ticks == 0) {
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to get next RACH TX time", __func__);
		}
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	sched_list_item_conf->frame_time = ra_start_mdm_ticks;

	/* Finalize TimeToNext only after choosing the actual parent RACH occasion. */
	dect_phy_mac_association_req_t final_request = request;

	dect_phy_mac_cluster_beacon_association_fields_get(ra_start_mdm_ticks, &final_request);
	if (final_request.ft_mode_bit != request.ft_mode_bit ||
	    final_request.next_cluster_channel != request.next_cluster_channel) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return -ESTALE;
	}
	pdu_ptr = encoded_data_to_send;
	ret = dect_phy_mac_client_association_req_pdu_encode(
		params, target_nbr->nw_id_24msb, target_nbr->nw_id_8lsb, target_nbr->short_rd_id,
		&pdu_ptr, &phy_header, &final_request, sequence);
	if (ret < 0) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	encoded_pdu_length = pdu_ptr - encoded_data_to_send;
	sched_list_item_conf->tx.encoded_payload_pdu_size = encoded_pdu_length;
	memcpy(sched_list_item_conf->tx.encoded_payload_pdu, encoded_data_to_send,
	       encoded_pdu_length);
	memcpy(&sched_list_item_conf->tx.phy_header.type_2, &phy_header.type_2,
	       sizeof(phy_header.type_2));
	association->requested_ft_mode = request.ft_mode_bit;

	ret = dect_phy_mac_client_parent_tx_enqueue(sched_list_item, target_nbr,
		association->association_rx_phy_handle, NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS,
		2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 3);
	if (ret) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	client_data.last_tx_time_mdm_ticks = ra_start_mdm_ticks;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	    client_parent_tx_reserves_airtime(association->association_rx_phy_handle)) {
		goto scheduled;
	}

	/* Schedule also RX for catching a response */
	struct dect_phy_api_scheduler_list_item_config *rach_list_item_conf;

	sched_list_item = dect_phy_api_scheduler_list_item_alloc_rx_element(&rach_list_item_conf);
	if (!sched_list_item) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_rx_element failed",
			   (__func__));
		ret = -ENOMEM;
		goto err_exit;
	}
	/* For the response: To be compliant with both type DECT_Delays: we are starting RX asap and
	 * keep it open longer
	 */
	uint64_t rx_time = ra_start_mdm_ticks +
			   (slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS) +
			   (3 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);

	rach_list_item_conf->cb_op_completed = NULL;
	rach_list_item_conf->channel = target_nbr->channel;
	rach_list_item_conf->frame_time = rx_time;
	rach_list_item_conf->start_slot = 0;

	/* Continuous RX doesn't receive header format 000 packets */
	rach_list_item_conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS;
	rach_list_item_conf->rx.expected_rssi_level = current_settings->rx.expected_rssi_level;
	rach_list_item_conf->duration = 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	rach_list_item_conf->rx.network_id = target_nbr->nw_id_32bit;

	rach_list_item_conf->address_info.network_id = target_nbr->nw_id_32bit;
	rach_list_item_conf->address_info.transmitter_long_rd_id =
		current_settings->common.transmitter_id;
	rach_list_item_conf->address_info.receiver_long_rd_id = target_nbr->long_rd_id;

	/* Only receive the ones destinated to this device: */
	rach_list_item_conf->rx.filter.is_short_network_id_used = true;
	rach_list_item_conf->rx.filter.short_network_id = target_nbr->nw_id_8lsb;
	rach_list_item_conf->rx.filter.receiver_identity = current_settings->common.short_rd_id;

	sched_list_item->priority = DECT_PRIORITY0_FORCE_RX;
	sched_list_item->phy_op_handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE;

	if (!dect_phy_api_scheduler_list_item_add(sched_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add for RACH failed",
			   (__func__));
		ret = -EBUSY;
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		goto err_exit;
	}

scheduled:
	/* ETSI TS 103 636-4 V2.2.1, clause 5.3.4: the response window of a request that expects a
	 * MAC PDU is one frame (clause 6.4.3.4), starting at most half a frame after the start of
	 * the transmission. The window ends with the response RX that is kept open above.
	 */
	uint64_t window_end = ra_start_mdm_ticks +
			      slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS +
			      2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t modem_now = dect_app_modem_time_now();

	association->request_window_end_ms =
		k_uptime_get() + DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS +
		(window_end > modem_now ? MODEM_TICKS_TO_MS(window_end - modem_now) : 0);
	association->request_attempts++;
	dect_mac_print("Scheduled random access data TX/RX:\n"
		   "  target long rd id %u (0x%08x), short rd id %u (0x%04x),\n"
		   "  target 32bit nw id %u (0x%08x), tx pwr %d dbm,\n"
		   "  channel %d, payload PDU byte count: %d,\n"
		   "  beacon interval %d, frame time %lld, beacon received %lld",
		   params->target_long_rd_id, params->target_long_rd_id, target_nbr->short_rd_id,
		   target_nbr->short_rd_id, target_nbr->nw_id_32bit, target_nbr->nw_id_32bit,
		   params->tx_power_dbm, target_nbr->channel, encoded_pdu_length,
		   beacon_interval_ms, ra_start_mdm_ticks, beacon_received);

	return 0;
err_exit:
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
		DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE);
	return ret;
}

static struct dect_phy_mac_client_association_data *dect_phy_mac_client_free_association_get(void)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state ==
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED) {
			return &client_data.associations[i];
		}
	}
	return NULL;
}

static void dect_phy_mac_client_association_data_init(void)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association_data =
			&client_data.associations[i];

		association_data->state =
			DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED;
		association_data->target_long_rd_id = 0;
		association_data->bg_scan_phy_handle = DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN + i;
		association_data->target_nbr = NULL;
		association_data->bg_scan_ongoing = false;
		dect_phy_mac_rach_state_reset(&association_data->rach);
		association_data->request_window_end_ms = 0;
		association_data->request_attempts = 0;
		k_work_init_delayable(&association_data->rach_failure_work,
				     client_rach_failure_worker);
		association_data->association_resp_deadline_ms = 0;
		association_data->association_tx_phy_handle = 0;
		association_data->association_rx_phy_handle = 0;
		association_data->association_request_pending = false;
		association_data->association_request_beacon_time = 0;
		association_data->ft_mode = false;
		association_data->parent_mesh = false;
		association_data->parent_capability_valid = false;
		association_data->mode_change_pending = false;
		association_data->requested_ft_mode = false;
		association_data->waiting_parent_beacon = false;
		association_data->waiting_parent_beacon_time = 0;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		association_data->sa_count = 0;
#endif
		k_work_init_delayable(&association_data->association_resp_wait_work,
				     dect_phy_mac_client_associate_resp_timeout_worker);
		dect_phy_mac_dlc_tx_queue_init(&association_data->dlc_queue);
		memset(&association_data->dlc_admit, 0, sizeof(association_data->dlc_admit));
		association_data->dlc_packed = 0;
		association_data->fc_hold_until_ms = 0;
		association_data->fc_holds = 0;
		association_data->dl_hold_active = false;
		association_data->dl_holds = 0;
		association_data->dlc_pending = NULL;
		association_data->dlc_generation++;
		association_data->dlc_retries = 0;
		association_data->dlc_tx_handle = 0;
		association_data->dlc_tx_completed = false;
		k_work_init_delayable(&association_data->dlc_work, client_dlc_worker);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		memset(association_data->harq, 0, sizeof(association_data->harq));
		memset(&association_data->rach_refill, 0, sizeof(association_data->rach_refill));
		client_rach_exchange_plan_clear(association_data);
		association_data->harq_tx_limit = 1;
		association_data->harq_rx_limit = 1;
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			association_data->harq[p].association = association_data;
			association_data->harq[p].process = p;
			k_work_init_delayable(&association_data->harq[p].harq_watchdog_work,
					      dect_phy_mac_client_harq_watchdog_worker);
		}
		association_data->harq_occasion_pending = false;
		association_data->tx_queue_count = 0;
		association_data->tx_queue_retry_count = 0;
		sys_slist_init(&association_data->tx_queue);
		k_work_init_delayable(&association_data->harq_occasion_work,
				      dect_phy_mac_client_harq_occasion_worker);
		k_work_init_delayable(&association_data->liveness_work, client_liveness_worker);
		dect_phy_mac_liveness_start(&association_data->liveness, 0);
		association_data->ul_period = dect_common_settings_mac_pt_ul_period_get();
		association_data->liveness_phase_offset = 0;
		association_data->maintenance_keep_alive_pending = false;
#endif
	}
}

static struct dect_phy_mac_client_association_data *dect_phy_mac_client_association_data_get(
	uint32_t target_long_rd_id)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].target_long_rd_id == target_long_rd_id) {
			return &client_data.associations[i];
		}
	}
	return NULL;
}

static void dect_phy_mac_client_association_ops_cancel(
	struct dect_phy_mac_client_association_data *association)
{
	uint32_t handles[] = {
		association->association_tx_phy_handle,
		association->association_rx_phy_handle,
	};

	association->association_tx_phy_handle = 0;
	association->association_rx_phy_handle = 0;
	association->association_request_pending = false;
	for (int i = 0; i < ARRAY_SIZE(handles); i++) {
		if (!handles[i]) {
			continue;
		}
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(handles[i]);
		int ret = nrf_modem_dect_phy_cancel(handles[i]);

		if (ret) {
			dect_mac_warn("Cannot cancel retired association operation %u: %d",
				  handles[i], ret);
		}
	}
}

static void dect_phy_mac_client_association_abort(
	struct dect_phy_mac_client_association_data *association_data)
{
	association_data->association_resp_deadline_ms = 0;
	association_data->association_request_pending = false;
	association_data->mode_change_pending = false;
	k_work_cancel_delayable(&association_data->association_resp_wait_work);
	dect_phy_mac_client_association_ops_cancel(association_data);
	client_dlc_flush(association_data);
	dect_phy_mac_client_rach_tx_peer_stop(association_data->target_long_rd_id);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	dect_phy_mac_client_harq_association_reset(association_data);
#endif
	association_data->target_nbr = NULL;
	association_state_set(association_data,
			      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED,
			      DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_INCOMPATIBLE_CONFIG, false);
	if (association_data->bg_scan_ongoing) {
		int err = dect_phy_mac_nbr_bg_scan_stop(association_data->bg_scan_phy_handle);

		if (err) {
			dect_mac_warn("Cannot stop background scan after association failure: %d",
				      err);
		}
		association_data->bg_scan_ongoing = false;
	}
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		dect_phy_mac_radio_parent_retire(association_data->target_long_rd_id);
	}
}

/* Response wait of an Association Request, from the TX to the end of the attempt */
static int64_t client_association_resp_wait_ms(
	const struct dect_phy_mac_client_association_data *association)
{
	int32_t period_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		association->target_nbr->beacon_msg.cluster_beacon_period);

	return MAX(DECT_PHY_MAC_CLIENT_ASSOCIATION_RESP_WAIT_TIME_SEC * MSEC_PER_SEC,
		   (int64_t)period_ms * 2 + 2 * DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS);
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.3.4: an Association Request without a response in the
 * random access response window is a collision. CW_CURRENT doubles, the timer
 * dectRachResourceFailure starts and a new random access procedure follows (clause 5.3.3).
 * The number of transmissions is limited by
 * CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_REQUEST_ATTEMPTS. After the last transmission, the
 * response deadline of the caller ends the attempt.
 */
static void client_request_response_window_check(
	struct dect_phy_mac_client_association_data *association)
{
	int64_t now_ms = k_uptime_get();
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = association->target_long_rd_id,
		.mcs = association->tx_mcs,
		.tx_power_dbm = association->tx_power_dbm,
	};
	int ret;

	if (association->association_request_pending || !association->request_window_end_ms ||
	    now_ms < association->request_window_end_ms || !association->target_nbr) {
		return;
	}
	association->request_window_end_ms = 0;
	dect_phy_mac_client_rach_cw_update(association, true);
	if (association->request_attempts >=
		    DECT_PHY_MAC_RACH_REQUEST_ATTEMPTS ||
	    dect_phy_mac_rach_failure_expired(&association->rach, (uint32_t)now_ms)) {
		/* A late response is still accepted until the response deadline */
		dect_mac_warn("No response to the Association Request to FT %u after %u "
			      "transmissions", association->target_long_rd_id,
			      association->request_attempts);
		return;
	}
	dect_mac_warn("No response to the Association Request to FT %u: collision, CW %u, "
		      "transmission %u of %u", association->target_long_rd_id,
		      association->rach.cw, association->request_attempts + 1U,
		      DECT_PHY_MAC_RACH_REQUEST_ATTEMPTS);
	association->association_request_beacon_time =
		association->target_nbr->time_rcvd_mdm_ticks;
	ret = dect_phy_mac_client_associate_msg_send(association->target_nbr, &params,
						     association);
	if (!ret) {
		association->association_resp_deadline_ms =
			k_uptime_get() + client_association_resp_wait_ms(association);
	} else if (ret == -EAGAIN) {
		/* The RACH resources are not valid until the next beacon */
		association->association_request_pending = true;
		association->association_resp_deadline_ms =
			k_uptime_get() + client_association_resp_wait_ms(association);
	} else {
		dect_mac_error("Association Request to FT %u cannot be repeated: %d",
			       association->target_long_rd_id, ret);
		association->association_resp_deadline_ms = now_ms;
	}
}

static void dect_phy_mac_client_associate_resp_timeout_worker_locked(struct k_work *work_item)
{
	struct k_work_delayable *delayable_work = k_work_delayable_from_work(work_item);
	struct dect_phy_mac_client_association_data *association_data =
		CONTAINER_OF(delayable_work, struct dect_phy_mac_client_association_data,
			     association_resp_wait_work);
	int64_t remaining_ms;

	if (association_data->mode_change_pending) {
		client_request_response_window_check(association_data);
		remaining_ms = association_data->association_resp_deadline_ms - k_uptime_get();
		if (remaining_ms <= 0) {
			dect_mac_warn("Parent %u operating-mode update timed out",
				  association_data->target_long_rd_id);
			dect_phy_mac_client_mode_change_complete(association_data,
				association_data->association_request_pending ?
					DECT_PHY_MAC_CLIENT_MODE_UNCHANGED :
					DECT_PHY_MAC_CLIENT_MODE_UNCONFIRMED);
			return;
		}
		if (association_data->association_request_pending &&
		    association_data->target_nbr->time_rcvd_mdm_ticks !=
			    association_data->association_request_beacon_time) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = association_data->target_long_rd_id,
				.mcs = association_data->tx_mcs,
				.tx_power_dbm = association_data->tx_power_dbm,
			};

			association_data->association_request_beacon_time =
				association_data->target_nbr->time_rcvd_mdm_ticks;
			int ret = dect_phy_mac_client_associate_msg_send(
				association_data->target_nbr, &params, association_data);

			if (!ret) {
				association_data->association_request_pending = false;
				remaining_ms =
					DECT_PHY_MAC_CLIENT_ASSOCIATION_RESP_WAIT_TIME_SEC *
					MSEC_PER_SEC;
				association_data->association_resp_deadline_ms =
					k_uptime_get() + remaining_ms;
			} else if (ret != -EAGAIN) {
				dect_mac_error(
					"Parent %u operating-mode update could not be sent: %d",
					association_data->target_long_rd_id, ret);
				dect_phy_mac_client_mode_change_complete(association_data,
					DECT_PHY_MAC_CLIENT_MODE_UNCHANGED);
				return;
			}
		}
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
			&association_data->association_resp_wait_work,
			K_MSEC(MIN(remaining_ms, 100)));
		return;
	}
	if (association_data->state !=
		DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP ||
	    association_data->association_resp_deadline_ms == 0) {
		return;
	}
	client_request_response_window_check(association_data);
	remaining_ms = association_data->association_resp_deadline_ms - k_uptime_get();

	if (remaining_ms > 0 && association_data->association_request_pending) {
		struct dect_phy_mac_nbr_info_list_item *target = association_data->target_nbr;

		if (target->time_rcvd_mdm_ticks !=
		    association_data->association_request_beacon_time) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = association_data->target_long_rd_id,
				.mcs = association_data->tx_mcs,
				.tx_power_dbm = association_data->tx_power_dbm,
			};

			association_data->association_request_beacon_time =
				target->time_rcvd_mdm_ticks;
			int ret = dect_phy_mac_client_associate_msg_send(target, &params,
								       association_data);

			if (!ret) {
				association_data->association_request_pending = false;
				remaining_ms =
					DECT_PHY_MAC_CLIENT_ASSOCIATION_RESP_WAIT_TIME_SEC *
					MSEC_PER_SEC;
				association_data->association_resp_deadline_ms =
					k_uptime_get() + remaining_ms;
			} else if (ret != -EAGAIN) {
				dect_mac_error("Deferred association request to FT %u failed: %d",
					   association_data->target_long_rd_id, ret);
				dect_phy_mac_sample_association_failed(
					association_data->target_long_rd_id, ret);
				dect_phy_mac_client_association_abort(association_data);
				if (!dect_phy_mac_mesh_active() &&
				    !dect_phy_mac_cluster_beacon_is_running() &&
				    !dect_phy_mac_cluster_beacon_direct_active() &&
				    !dect_phy_mac_client_is_active()) {
					dect_phy_ctrl_ext_command_stop();
				}
				return;
			}
		}
		if (association_data->association_request_pending) {
			k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
				&association_data->association_resp_wait_work,
				K_MSEC(MIN(remaining_ms, 100)));
			return;
		}
	}
	if (remaining_ms > 0) {
		if (association_data->request_window_end_ms) {
			/* Wake up at the end of the response window */
			remaining_ms = CLAMP(association_data->request_window_end_ms -
						     k_uptime_get(), 1, remaining_ms);
		}
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->association_resp_wait_work,
					    K_MSEC(remaining_ms));
		return;
	}

	bool acquiring = association_data->association_request_pending;

	dect_phy_mac_sample_association_failed(association_data->target_long_rd_id, -ETIMEDOUT);
	dect_phy_mac_client_association_abort(association_data);
	if (acquiring && !dect_phy_mac_mesh_active() &&
	    !dect_phy_mac_cluster_beacon_is_running() &&
	    !dect_phy_mac_cluster_beacon_direct_active() &&
	    !dect_phy_mac_client_is_active()) {
		dect_phy_ctrl_ext_command_stop();
	}

	dect_mac_warn("Association %s timeout: not associated with device long RD ID %d; "
		  "periodic traffic stopped and queued data discarded",
		  acquiring ? "parent acquisition" : "response",
		  association_data->target_long_rd_id);
}

static void dect_phy_mac_client_nbr_scan_completed_cb(
	struct dect_phy_mac_nbr_bg_scan_op_completed_info *info);

static int dect_phy_mac_client_parent_tracking_start(
	struct dect_phy_mac_client_association_data *association)
{
	struct dect_phy_mac_nbr_bg_scan_params params = {
		.cb_op_completed = dect_phy_mac_client_nbr_scan_completed_cb,
		.target_nbr = association->target_nbr,
		.target_long_rd_id = association->target_long_rd_id,
		.phy_op_handle = association->bg_scan_phy_handle,
		.max_beacon_rx_failures = association->max_beacon_rx_failures,
		.max_search_channels = CONFIG_DECT_PHY_MAC_SAMPLE_PT_PARENT_SEARCH_MAX_CHANNELS,
	};
	int ret = dect_phy_mac_nbr_bg_scan_start(&params);

	if (ret) {
		dect_mac_error("Cannot start parent %u tracking: %d",
			   association->target_long_rd_id, ret);
	} else {
		association->bg_scan_ongoing = true;
	}
	return ret;
}

static int dect_phy_mac_client_associate_locked(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
				  struct dect_phy_mac_associate_params *params)
{
	struct dect_phy_mac_client_association_data *association_data = NULL;
	int err;

	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state ==
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP ||
		    client_data.associations[i].mode_change_pending) {
			dect_mac_warn("Association response already pending from FT %u",
				  client_data.associations[i].target_long_rd_id);
			return -EBUSY;
		}
	}
	/* TS 103 636-4 V2.2.1, clause 5.8.3: a Short RD ID found in use by another RD is
	 * replaced before the association.
	 */
	dect_phy_mac_rd_id_short_refresh();
	association_data = dect_phy_mac_client_association_data_get(params->target_long_rd_id);
	if (association_data == NULL) {
		association_data = dect_phy_mac_client_free_association_get();
		if (association_data == NULL) {
			dect_mac_error("(%s): Max amount of associated clients", (__func__));
			return -EINVAL;
		}
	} else {
		dect_mac_warn("(%s): Association exists for target long rd id %u - continue",
			(__func__), params->target_long_rd_id);
		association_data->target_nbr = target_nbr;
	}
	association_data->target_long_rd_id = params->target_long_rd_id;
	dect_phy_mac_route_peer_reset(params->target_long_rd_id);
	client_dlc_flush(association_data);
	association_data->max_beacon_rx_failures =
		dect_common_settings_mac_beacon_rx_failures_get();
	dect_phy_mac_client_association_ops_cancel(association_data);
	association_data->association_tx_phy_handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE;
	association_data->association_rx_phy_handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		client_association_handles_set(association_data);
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	dect_phy_mac_client_harq_association_reset(association_data);
#endif
	if (association_data->bg_scan_ongoing) {
		err = dect_phy_mac_nbr_bg_scan_stop(association_data->bg_scan_phy_handle);
		if (err) {
			dect_mac_warn("Cannot stop background scan before association: %d", err);
		}
		association_data->bg_scan_ongoing = false;
	}
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		dect_phy_mac_radio_parent_retire(association_data->target_long_rd_id);
	}
	association_state_set(association_data,
			      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED,
			      DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION, false);
	association_data->association_request_pending = false;
	association_data->target_nbr = target_nbr;
	association_data->waiting_parent_beacon = false;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		err = dect_phy_mac_client_parent_tracking_start(association_data);
		if (err) {
			association_data->target_nbr = NULL;
			return err;
		}
	}
	err = dect_phy_mac_client_associate_msg_send(target_nbr, params, association_data);
	bool acquiring = err == -EAGAIN &&
		dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT;

	if (err && !acquiring) {
		if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
			dect_phy_mac_client_association_abort(association_data);
		} else {
			dect_phy_mac_client_rach_tx_peer_stop(params->target_long_rd_id);
		}
		dect_mac_error("(%s): dect_phy_mac_client_associate_msg_send failed: %d",
			(__func__), err);
		return err;
	}
	association_data->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association_data->target_long_rd_id = params->target_long_rd_id;
	association_data->target_nbr = target_nbr;
	association_data->tx_mcs = params->mcs;
	association_data->tx_power_dbm = params->tx_power_dbm;
	association_data->paged_count = 0;
	association_data->association_request_pending = acquiring;
	association_data->association_request_beacon_time = target_nbr->time_rcvd_mdm_ticks;

	int64_t wait_ms = DECT_PHY_MAC_CLIENT_ASSOCIATION_RESP_WAIT_TIME_SEC * MSEC_PER_SEC;

	if (acquiring) {
		int32_t period_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			target_nbr->beacon_msg.cluster_beacon_period);

		wait_ms = MAX(wait_ms, (int64_t)period_ms * 2 +
			2 * DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS);
		dect_mac_print("Association to FT %u waiting for a fresh parent beacon",
			   params->target_long_rd_id);
	}
	association_data->association_resp_deadline_ms = k_uptime_get() + wait_ms;

	int64_t first_wake_ms = acquiring ? MIN(wait_ms, 100) : wait_ms;

	if (association_data->request_window_end_ms) {
		/* The worker checks the response window when it ends */
		first_wake_ms = CLAMP(association_data->request_window_end_ms - k_uptime_get(), 1,
				      first_wake_ms);
	}
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
				  &association_data->association_resp_wait_work,
				  K_MSEC(first_wake_ms));
	return 0;
}

static void dect_phy_mac_client_nbr_scan_completed_cb(
	struct dect_phy_mac_nbr_bg_scan_op_completed_info *info)
{
	if (info->cause == DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_UNREACHABLE) {
		k_mutex_lock(&client_lock, K_FOREVER);
		struct dect_phy_mac_client_association_data *association =
			dect_phy_mac_client_association_data_get(info->target_long_rd_id);

		if (association && association->target_nbr && association->state ==
			    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
		    association->bg_scan_phy_handle == info->phy_op_handle &&
		    dect_phy_mac_nbr_bg_scan_loss_is_current(info->phy_op_handle,
								 info->generation)) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = info->target_long_rd_id,
				.tx_power_dbm = dect_common_settings_ref_get()->tx.power_dbm,
				.mcs = dect_common_settings_ref_get()->tx.mcs,
			};

			dect_mac_warn("Parent %u: %u consecutive missed beacons; releasing association",
				  info->target_long_rd_id, info->missed_beacons);
			int err = dect_phy_mac_client_dissociate_locked(
				association->target_nbr, &params,
				DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY);

			if (err) {
				dect_mac_error("Cannot release unreachable parent %u: %d",
					   info->target_long_rd_id, err);
			}
		}
		k_mutex_unlock(&client_lock);
		return;
	}
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(info->target_long_rd_id);

	if (!association_data) {
		dect_mac_warn("(%s): No association data found for target long rd id %u",
			(__func__), info->target_long_rd_id);
		return;
	}
	if (info->cause == DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_USER_INITIATED) {
		dect_mac_print("(%s): Background scan completed for target long rd id %u. "
			   "Cause: user initiated",
			(__func__), info->target_long_rd_id);
	}
	association_data->bg_scan_ongoing = false;
}

static void client_incompatible_parent_release(
	struct dect_phy_mac_client_association_data *association)
{
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = association->target_long_rd_id,
		.mcs = 0,
		.tx_power_dbm = association->tx_power_dbm,
	};

	dect_mac_warn("Parent %u does not support DLC service 1; releasing association",
		      params.target_long_rd_id);
	dect_phy_mac_sample_association_rejected(params.target_long_rd_id,
		DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_OTHER, DECT_PHY_MAC_ASSOCIATION_REJ_TIME_0s);
	/* TS 103 636-4 V2.2.1, clause 5.8.5: release an accepted, unusable configuration. */
	int ret = dect_phy_mac_client_dissociate_locked(association->target_nbr, &params,
		DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_INCOMPATIBLE_CONFIG);

	if (ret) {
		dect_mac_error("Cannot release incompatible parent %u: %d",
			       params.target_long_rd_id, ret);
	}
}

static void dect_phy_mac_client_associate_resp_handle_locked(
	dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_resp_t *association_resp, uint32_t rx_handle,
	const dect_phy_mac_rd_capability_ie_t *capability)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(common_header->transmitter_id);

	if (association_data && association_data->mode_change_pending &&
	    !association_data->association_request_pending &&
	    association_data->association_rx_phy_handle == rx_handle) {
		if (association_resp->ack_bit &&
		    !dect_phy_mac_capability_supports_dlc_service_1(capability)) {
			client_incompatible_parent_release(association_data);
			return;
		}
		if (association_resp->ack_bit) {
			association_data->parent_mesh = capability->mesh;
			association_data->parent_capability = *capability;
			association_data->parent_capability_valid = true;
		}
		dect_phy_mac_client_rach_cw_update(association_data, false);
		dect_phy_mac_client_mode_change_complete(association_data,
			association_resp->ack_bit ? DECT_PHY_MAC_CLIENT_MODE_ACCEPTED :
						   DECT_PHY_MAC_CLIENT_MODE_UNCHANGED);
		return;
	}
	if (!association_data ||
	    association_data->association_request_pending ||
	    (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT &&
	     association_data->association_rx_phy_handle != rx_handle) ||
	    association_data->state !=
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP) {
		dect_mac_warn("(%s): Unexpected association response from transmitter id %u",
			(__func__), common_header->transmitter_id);
		return;
	}
	/* TS 103 636-4 V2.2.1, clause 5.8.4: an accepting response is valid only with the
	 * Association Nonce, which is the HPC that the request used. Otherwise it is discarded
	 * and the request times out.
	 */
	if (dect_phy_mac_security_enabled() && association_resp->ack_bit &&
	    (!association_resp->token_present ||
	     !dect_phy_mac_security_association_nonce_valid(common_header->transmitter_id,
							    association_resp->token_nonce))) {
		dect_mac_warn("Discard association response of %u: Association Nonce %s",
			      common_header->transmitter_id,
			      association_resp->token_present ? "mismatch" : "missing");
		return;
	}
	k_work_cancel_delayable(&association_data->association_resp_wait_work);
	association_data->association_resp_deadline_ms = 0;
	association_data->request_window_end_ms = 0;
	if (!association_resp->ack_bit) {
		dect_mac_warn("Parent %u rejected association (cause %u)",
			  common_header->transmitter_id, association_resp->reject_cause);
		dect_phy_mac_mesh_parent_rejected(common_header->transmitter_id,
						 association_resp->reject_time);
		dect_phy_mac_sample_association_rejected(common_header->transmitter_id,
							association_resp->reject_cause,
							association_resp->reject_time);
		dect_phy_mac_client_association_abort(association_data);
		if (association_resp->reject_cause ==
		    DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_CONFLICTED_SHORT_ID) {
			/* As in the reference MAC: the parent knows another RD with the local
			 * Short RD ID (TS 103 636-4 V2.2.1, Table 6.4.2.5-2), so it is generated
			 * again as defined in clause 4.2.3.3.
			 */
			dect_phy_mac_rd_id_short_invalidate();
		}
		return;
	}
	if (!dect_phy_mac_capability_supports_dlc_service_1(capability)) {
		client_incompatible_parent_release(association_data);
		return;
	}
	association_data->ft_mode = association_data->requested_ft_mode;
	association_data->parent_mesh = capability->mesh;
	association_data->parent_capability = *capability;
	association_data->parent_capability_valid = true;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	/* TS 103 636-4 V2.2.1, Table 6.4.2.5-1: unchanged accepts the request;
	 * modified counts refer to the responding RD's directions.
	 */
	uint8_t requested = MAX(association_data->harq_requested, 1);
	uint8_t tx = association_resp->harq_conf_bit ? association_resp->harq_rx_process_count :
						     requested;
	uint8_t rx = association_resp->harq_conf_bit ? association_resp->harq_tx_process_count :
						     requested;

	dect_phy_mac_harq_peer_reset(common_header->transmitter_id);
	if (!tx || !rx || tx > requested || rx > requested ||
	    tx > dect_phy_mac_capability_peer_harq_limit(capability) ||
	    ((tx > 1 || rx > 1) &&
	     dect_phy_mac_harq_peer_limits_set(common_header->transmitter_id, tx, rx))) {
		dect_mac_warn("Parent %u returned unusable HARQ counts (TX %u, RX %u)",
			      common_header->transmitter_id, tx, rx);
		client_incompatible_parent_release(association_data);
		return;
	}
	association_data->harq_tx_limit = tx;
	association_data->harq_rx_limit = rx;
	/* TS 103 636-4 V2.2.1, clause 6.4.3.18: the FT may modify the association maintenance
	 * period in the Association Response.
	 */
	association_data->ul_period = association_resp->control_present ?
					      association_resp->control.ul_period :
					      dect_common_settings_mac_pt_ul_period_get();
#endif
	association_data->parent_short_rd_id = association_data->target_nbr->short_rd_id;
	dect_phy_mac_rd_id_in_use(association_data->parent_short_rd_id);
	association_state_set(association_data, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED,
			      DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION, false);
	dect_phy_mac_client_rach_cw_update(association_data, false);
	bool protected_parent =
		dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT;

	if (!protected_parent && association_data->bg_scan_ongoing) {
		int ret = dect_phy_mac_nbr_bg_scan_stop(association_data->bg_scan_phy_handle);

		if (ret) {
			dect_mac_warn("Cannot restart parent tracking: %d", ret);
		}
		association_data->bg_scan_ongoing = false;
	}
	if (!association_data->bg_scan_ongoing &&
	    dect_phy_mac_client_parent_tracking_start(association_data) && protected_parent) {
		dect_mac_error("Parent association cannot be retained without protected tracking");
		dect_phy_mac_client_association_abort(association_data);
		return;
	}
	dect_mac_print("(%s): associated with device %d", (__func__),
		       common_header->transmitter_id);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (!dect_phy_mac_client_tx_queue_is_empty(association_data)) {
		dect_phy_mac_client_harq_occasion_retry(association_data);
	}
#endif
	dect_phy_mac_client_cluster_state_changed();
}

/**************************************************************************************************/

static int dect_phy_mac_client_association_rel_pdu_encode(
	struct dect_phy_mac_associate_params *params, uint32_t nw_id_24msb,
	uint8_t nw_id_8lsb, uint16_t target_short_rd_id, uint8_t **target_ptr, /* In/Out */
	union nrf_modem_dect_phy_hdr *out_phy_header, dect_phy_mac_association_rel_cause_t cause)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 1, /* calculated later based on needs */
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = nw_id_8lsb,
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = params->mcs,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_nbr_cluster_max_tx_power_get(params->target_long_rd_id,
								  params->tx_power_dbm)),
		.receiver_identity_hi = (uint8_t)(target_short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(target_short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
		.reset = 0,
		.seq_nbr = client_data.client_seq_nbr++,
		.nw_id = nw_id_24msb, /* 24bit */
		.transmitter_id = current_settings->common.transmitter_id,
		.receiver_id = params->target_long_rd_id,
	};
	uint8_t *pdu_ptr = *target_ptr;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	sys_dlist_t sdu_list;
	dect_phy_mac_sdu_t *data_sdu_list_item = dect_phy_mac_sdu_alloc(0);

	if (data_sdu_list_item == NULL) {
		return -ENOMEM;
	}
	uint16_t payload_data_len = DECT_PHY_MAC_ASSOCIATION_REL_LEN;
	dect_phy_mac_mux_header_t mux_header1 = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL,
		.payload_length = payload_data_len,
	};
	dect_phy_mac_association_rel_t association_rel = {
		.rel_cause = cause,
	};

	data_sdu_list_item->mux_header = mux_header1;
	data_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL;
	data_sdu_list_item->message.association_rel = association_rel;

	sys_dlist_init(&sdu_list);
	sys_dlist_append(&sdu_list, &data_sdu_list_item->dnode);
	pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);

	/* Length so far  */
	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length, header.packet_length_type, header.df_mcs);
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
	err = dect_phy_mac_security_tx(params->target_long_rd_id, *target_ptr, &pdu_ptr,
				      false, false);
	if (err) {
		dect_mac_error("Cannot secure association release: %d", err);
		return err;
	}
	*target_ptr = pdu_ptr;

	union nrf_modem_dect_phy_hdr phy_header;

	memcpy(out_phy_header, &header, sizeof(phy_header.type_2));

	return header.packet_length;
}

static int dect_phy_mac_client_dissociate_msg_send(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_associate_params *params, dect_phy_mac_association_rel_cause_t cause)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	uint64_t beacon_received = target_nbr->time_rcvd_mdm_ticks;
	uint64_t ra_start_mdm_ticks;

	uint32_t beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		target_nbr->beacon_msg.cluster_beacon_period);

	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	uint8_t *pdu_ptr = encoded_data_to_send;
	int ret;
	uint8_t slot_count = 0;

	memset(encoded_data_to_send, 0, DECT_DATA_MAX_LEN);

	/* Encode data PDU to be sent */
	ret = dect_phy_mac_client_association_rel_pdu_encode(
		params, target_nbr->nw_id_24msb, target_nbr->nw_id_8lsb, target_nbr->short_rd_id,
		&pdu_ptr, &phy_header, cause);
	if (ret < 0) {
		dect_mac_error("(%s): Failed to encode association release req", __func__);
		return ret;
	}
	slot_count = ret + 1;

	struct dect_phy_api_scheduler_list_item_config *sched_list_item_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item =
		dect_phy_api_scheduler_list_item_alloc_tx_element(&sched_list_item_conf);

	if (!sched_list_item) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_alloc_tx_element failed: No "
			       "memory to TX a association release req",
			       __func__);
		return -ENOMEM;
	}
	uint16_t encoded_pdu_length = pdu_ptr - encoded_data_to_send;

	sched_list_item_conf->address_info.network_id = target_nbr->nw_id_32bit;
	sched_list_item_conf->address_info.transmitter_long_rd_id =
		current_settings->common.transmitter_id;
	sched_list_item_conf->address_info.receiver_long_rd_id = params->target_long_rd_id;

	sched_list_item_conf->cb_op_completed = NULL;

	sched_list_item_conf->channel = target_nbr->channel;
	sched_list_item_conf->start_slot = 0;

	sched_list_item_conf->interval_mdm_ticks = 0;
	sched_list_item_conf->length_slots = slot_count;
	sched_list_item_conf->length_subslots = 0;

	sched_list_item_conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	sched_list_item_conf->tx.phy_lbt_rssi_threshold_max =
		current_settings->rssi_scan.busy_threshold;

	sched_list_item_conf->tx.harq_feedback_requested = false;

	sched_list_item->sched_config.tx.encoded_payload_pdu_size = encoded_pdu_length;
	memcpy(sched_list_item->sched_config.tx.encoded_payload_pdu, encoded_data_to_send,
	       sched_list_item->sched_config.tx.encoded_payload_pdu_size);

	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE2;
	memcpy(&sched_list_item->sched_config.tx.phy_header.type_2, &phy_header.type_2,
	       sizeof(phy_header.type_2));

	sched_list_item->priority = DECT_PRIORITY1_TX;
	sched_list_item->phy_op_handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE;

	ra_start_mdm_ticks = dect_phy_mac_client_next_rach_tx_time_from(
		target_nbr, slot_count, 0, false, &ret);
	if (ra_start_mdm_ticks == 0) {
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to get next RACH TX time: %d", __func__, ret);
		}
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	sched_list_item_conf->frame_time = ra_start_mdm_ticks;

	ret = dect_phy_mac_client_parent_tx_enqueue(sched_list_item, target_nbr, 0, 0, 0, 0);
	if (ret) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return ret;
	}
	client_data.last_tx_time_mdm_ticks = ra_start_mdm_ticks;
	client_data.release_tx_end_mdm_ticks =
		ra_start_mdm_ticks + slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

	dect_mac_print("Scheduled random access data TX/RX:\n"
		   "  target long rd id %u (0x%08x), short rd id %u (0x%04x),\n"
		   "  target 32bit nw id %u (0x%08x), tx pwr %d dbm,\n"
		   "  channel %d, payload PDU byte count: %d,\n"
		   "  beacon interval %d, frame time %lld, beacon received %lld",
		   params->target_long_rd_id, params->target_long_rd_id, target_nbr->short_rd_id,
		   target_nbr->short_rd_id, target_nbr->nw_id_32bit, target_nbr->nw_id_32bit,
		   params->tx_power_dbm, target_nbr->channel, encoded_pdu_length,
		   beacon_interval_ms, ra_start_mdm_ticks, beacon_received);

	return 0;
}

uint32_t dect_phy_mac_client_release_tx_wait_ms(void)
{
	uint64_t now = dect_app_modem_time_now();
	uint64_t end;

	k_mutex_lock(&client_lock, K_FOREVER);
	end = client_data.release_tx_end_mdm_ticks;
	k_mutex_unlock(&client_lock);
	if (end <= now) {
		return 0;
	}
	/* The margin covers the completion event of the operation */
	return (uint32_t)MODEM_TICKS_TO_MS(end - now) + DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS;
}

static int dect_phy_mac_client_dissociate_locked(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_associate_params *params, dect_phy_mac_association_rel_cause_t cause)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(target_nbr->long_rd_id);
	int err;

	if (!association_data) {
		dect_mac_warn("(%s): Not associated with device %d",
			(__func__), target_nbr->long_rd_id);
		return -EINVAL;
	}
	bool acquiring = association_data->association_request_pending &&
		association_data->state ==
			DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;

	association_data->mode_change_pending = false;
	k_work_cancel_delayable(&association_data->association_resp_wait_work);
	association_data->association_resp_deadline_ms = 0;
	dect_phy_mac_client_association_ops_cancel(association_data);

	dect_phy_mac_client_rach_tx_peer_stop(target_nbr->long_rd_id);
	dect_phy_mac_nbr_bg_scan_stop(association_data->bg_scan_phy_handle);
	association_data->bg_scan_ongoing = false;

	association_state_set(association_data,
			      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED, cause, false);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	dect_phy_mac_client_harq_association_reset(association_data);
#endif
	association_data->target_nbr = NULL;
	client_dlc_flush(association_data);
	dect_phy_mac_mesh_parent_lost(association_data->target_long_rd_id);
	dect_phy_mac_route_peer_reset(association_data->target_long_rd_id);
	association_data->waiting_parent_beacon = false;
	association_data->target_long_rd_id = 0;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		dect_phy_mac_radio_parent_retire(target_nbr->long_rd_id);
	}

	if (acquiring) {
		dect_mac_print("Pending parent association to FT %u cancelled",
			       target_nbr->long_rd_id);
		if (!dect_phy_mac_mesh_active() && !dect_phy_mac_cluster_beacon_is_running() &&
		    !dect_phy_mac_cluster_beacon_direct_active() &&
		    !dect_phy_mac_client_is_active()) {
			dect_phy_ctrl_ext_command_stop();
		}
		return 0;
	}
	err = dect_phy_mac_client_dissociate_msg_send(target_nbr, params, cause);
	if (err) {
		dect_mac_warn("Parent %u released locally; peer not notified: "
			  "cannot submit Association Release (%d)",
			  target_nbr->long_rd_id, err);
		if (!dect_phy_mac_mesh_active() && !dect_phy_mac_cluster_beacon_is_running() &&
		    !dect_phy_mac_cluster_beacon_direct_active() &&
		    !dect_phy_mac_client_is_active()) {
			dect_phy_ctrl_ext_command_stop();
		}
	}

	return 0;
}

static int dect_phy_mac_client_mode_change_start(
	struct dect_phy_mac_client_association_data *association, bool ft_mode)
{
	dect_phy_mac_client_association_ops_cancel(association);
	association->mode_change_pending = true;
	association->requested_ft_mode = ft_mode;
	client_association_handles_set(association);
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = association->target_long_rd_id,
		.mcs = association->tx_mcs,
		.tx_power_dbm = association->tx_power_dbm,
	};
	int ret = dect_phy_mac_client_associate_msg_send(association->target_nbr, &params,
						       association);

	if (ret && ret != -EAGAIN) {
		return ret;
	}
	association->association_request_pending = ret == -EAGAIN;
	association->association_request_beacon_time = association->target_nbr->time_rcvd_mdm_ticks;
	int32_t period_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
		association->target_nbr->beacon_msg.cluster_beacon_period);
	int64_t wait_ms = MAX(DECT_PHY_MAC_CLIENT_ASSOCIATION_RESP_WAIT_TIME_SEC * MSEC_PER_SEC,
		(int64_t)period_ms * 2 + 2 * DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS);

	association->association_resp_deadline_ms = k_uptime_get() + wait_ms;
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->association_resp_wait_work,
				    K_MSEC(100));
	dect_mac_print("Parent %u operating-mode update: %s", association->target_long_rd_id,
		   ft_mode ? "FT active" : "PT only");
	return 0;
}

static void dect_phy_mac_client_mode_change_complete(
	struct dect_phy_mac_client_association_data *association,
	enum dect_phy_mac_client_mode_result result)
{
	bool requested_ft = association->requested_ft_mode;
	bool running = dect_phy_mac_cluster_beacon_is_running();

	k_work_cancel_delayable(&association->association_resp_wait_work);
	association->association_resp_deadline_ms = 0;
	association->request_window_end_ms = 0;
	dect_phy_mac_client_association_ops_cancel(association);
	association->mode_change_pending = false;
	if (result != DECT_PHY_MAC_CLIENT_MODE_UNCHANGED) {
		/* A missing response does not prove that the parent missed the request. */
		association->ft_mode = requested_ft;
	}
	if (result != DECT_PHY_MAC_CLIENT_MODE_ACCEPTED) {
		dect_mac_warn("Parent %u operating-mode update to %s failed",
			  association->target_long_rd_id, requested_ft ? "FT active" : "PT only");
		if (!requested_ft) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = association->target_long_rd_id,
				.mcs = association->tx_mcs,
				.tx_power_dbm = association->tx_power_dbm,
			};

			dect_phy_mac_client_dissociate_locked(association->target_nbr, &params,
				DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_INCOMPATIBLE_CONFIG);
			return;
		}
		if (running) {
			dect_phy_mac_ctrl_cluster_beacon_stop(
				DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_PARENT_MODE_CHANGE);
			return;
		}
	}
	if (running != association->ft_mode) {
		int ret = dect_phy_mac_client_mode_change_start(association, running);

		if (ret) {
			dect_mac_error("Cannot reconcile parent %u operating mode: %d",
				   association->target_long_rd_id, ret);
			dect_phy_mac_client_mode_change_complete(association,
				DECT_PHY_MAC_CLIENT_MODE_UNCHANGED);
		}
	}
}

void dect_phy_mac_client_cluster_state_changed(void)
{
	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		return;
	}
	k_mutex_lock(&client_lock, K_FOREVER);
	bool running = dect_phy_mac_cluster_beacon_is_running();

	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
		    association->mode_change_pending || association->ft_mode == running) {
			continue;
		}
		int ret = dect_phy_mac_client_mode_change_start(association, running);

		if (ret) {
			dect_mac_error("Cannot notify parent %u of operating-mode change: %d",
				   association->target_long_rd_id, ret);
			dect_phy_mac_client_mode_change_complete(association,
				DECT_PHY_MAC_CLIENT_MODE_UNCHANGED);
			if (running) {
				break;
			}
		}
	}
	k_mutex_unlock(&client_lock);
}

static void dect_phy_mac_client_association_rel_handle_locked(uint16_t ft_short_rd_id,
						dect_phy_mac_association_rel_t *association_rel)
{
	struct dect_phy_mac_client_association_data *association_data = NULL;
	uint32_t ft_long_rd_id;

	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state !=
			    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED &&
		    client_data.associations[i].target_nbr != NULL &&
		    client_data.associations[i].target_nbr->short_rd_id == ft_short_rd_id) {
			association_data = &client_data.associations[i];
			break;
		}
	}
	if (!association_data) {
		dect_mac_warn("Association Release from short RD ID %u ignored: not an associated FT",
			  ft_short_rd_id);
		return;
	}
	ft_long_rd_id = association_data->target_long_rd_id;
	association_data->mode_change_pending = false;
	dect_phy_mac_client_association_ops_cancel(association_data);
	dect_phy_mac_client_rach_tx_peer_stop(ft_long_rd_id);

	k_work_cancel_delayable(&association_data->association_resp_wait_work);
	association_data->association_resp_deadline_ms = 0;

	dect_phy_mac_nbr_bg_scan_stop(association_data->bg_scan_phy_handle);
	association_data->bg_scan_ongoing = false;

	association_state_set(association_data,
			      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED,
			      association_rel->rel_cause, true);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	dect_phy_mac_client_harq_association_reset(association_data);
#endif
	association_data->target_nbr = NULL;
	dect_phy_mac_route_peer_reset(association_data->target_long_rd_id);
	client_dlc_flush(association_data);
	dect_phy_mac_mesh_parent_lost(association_data->target_long_rd_id);
	association_data->waiting_parent_beacon = false;
	association_data->target_long_rd_id = 0;
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		dect_phy_mac_radio_parent_retire(ft_long_rd_id);
	}
	dect_mac_print("Association released by FT %u: cause %s", ft_long_rd_id,
		   dect_phy_mac_pdu_association_rel_cause_string_get(
			   association_rel->rel_cause));
}

/**************************************************************************************************/

static int dect_phy_mac_client_keep_alive_pdu_encode(
	struct dect_phy_mac_client_association_data *association_data, uint8_t **target_ptr,
	union nrf_modem_dect_phy_hdr *out_phy_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_mac_nbr_info_list_item *target_nbr = association_data->target_nbr;
	struct dect_phy_header_type2_format1_t header = {
		.packet_length = 0, /* calculated later based on needs */
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001, /* No HARQ feedback requested */
		.short_network_id = target_nbr->nw_id_8lsb,
		.transmitter_identity_hi = (uint8_t)(current_settings->common.short_rd_id >> 8),
		.transmitter_identity_lo = (uint8_t)(current_settings->common.short_rd_id & 0xFF),
		.df_mcs = dect_phy_mac_link_mcs_get(association_data->target_long_rd_id,
						    association_data->tx_mcs),
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(
			dect_phy_mac_link_tx_power_get(
				association_data->target_long_rd_id,
				dect_phy_mac_nbr_cluster_max_tx_power_get(
					association_data->target_long_rd_id,
					association_data->tx_power_dbm))),
		.receiver_identity_hi = (uint8_t)(target_nbr->short_rd_id >> 8),
		.receiver_identity_lo = (uint8_t)(target_nbr->short_rd_id & 0xFF),
		.feedback.format1.format = 0,
	};
	dect_phy_mac_type_header_t type_header = {
		.version = 0,
		.security = 0, /* 0b00: Not used */
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
	};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST,
		.reset = 0,
		.seq_nbr = client_data.client_seq_nbr++,
		.nw_id = target_nbr->nw_id_24msb,
		.transmitter_id = current_settings->common.transmitter_id,
		.receiver_id = association_data->target_long_rd_id,
	};
	uint8_t *pdu_ptr = *target_ptr;
	sys_dlist_t sdu_list;
	dect_phy_mac_sdu_t *keep_alive_sdu = dect_phy_mac_sdu_alloc(0);

	if (keep_alive_sdu == NULL) {
		return -ENOMEM;
	}
	keep_alive_sdu->mux_header.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE;
	keep_alive_sdu->mux_header.ie_type = DECT_PHY_MAC_IE_TYPE_0BYTE_KEEP_ALIVE_IE;
	keep_alive_sdu->mux_header.payload_length = 0;
	keep_alive_sdu->message_type = DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE;

	pdu_ptr = dect_phy_mac_pdu_type_header_encode(&type_header, pdu_ptr);
	pdu_ptr = dect_phy_mac_pdu_common_header_encode(&common_header, pdu_ptr);

	sys_dlist_init(&sdu_list);
	sys_dlist_append(&sdu_list, &keep_alive_sdu->dnode);
	pdu_ptr = dect_phy_mac_pdu_sdus_encode(pdu_ptr, &sdu_list);

	uint16_t encoded_pdu_length = pdu_ptr - *target_ptr + dect_phy_mac_security_overhead();

	header.packet_length = dect_common_utils_phy_packet_length_calculate(
		encoded_pdu_length, header.packet_length_type, header.df_mcs);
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
	int16_t padding_need = total_byte_count - encoded_pdu_length;
	int err = dect_phy_mac_pdu_sdu_list_add_padding(&pdu_ptr, &sdu_list, padding_need);

	if (err) {
		dect_mac_warn("(%s): Failed to add padding: err %d (continue)", __func__, err);
	}

	err = dect_phy_mac_security_tx_epoch(
		association_data->target_long_rd_id, *target_ptr, &pdu_ptr, false, false,
		&association_data->security_epoch);
	if (err) {
		if (err != -EAGAIN) {
			dect_mac_error("Cannot secure Keep Alive: %d", err);
		}
		return err;
	}
	*target_ptr = pdu_ptr;
	memcpy(out_phy_header, &header, sizeof(out_phy_header->type_2));

	return header.packet_length;
}

static int dect_phy_mac_client_paging_handle_locked(uint32_t ft_long_rd_id)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(ft_long_rd_id);
	int ret;

	if (association_data && association_data->state ==
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP) {
		dect_mac_print("Paging from FT %u ignored while association response is pending",
			   ft_long_rd_id);
		return 0;
	}
	if (association_data == NULL ||
	    association_data->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		return -ENOENT;
	}
	association_data->paged_count++;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	/* The FT pages only when it has data for this PT (including CDD responses). */
	association_data->paging_keep_alive_pending = true;
	/* The FT has data: buffer status polls are allowed again */
	association_data->ft_buffer_poll_count = 0;
	if (dect_phy_mac_client_harq_tx_busy(ft_long_rd_id)) {
		/* The FT responds to the pending TX or retransmission as to a Keep Alive */
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			dect_mac_print("Paged by FT %u: HARQ TX in progress, no new Keep Alive",
				   ft_long_rd_id);
		}
		association_data->harq_occasion_pending = true;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->harq_occasion_work,
					    K_MSEC(DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS));
		return 0;
	}
	if (!dect_phy_mac_client_tx_queue_is_empty(association_data)) {
		/* Queued data responds to the paging as a Keep Alive would */
		association_data->harq_occasion_pending = true;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->harq_occasion_work, K_NO_WAIT);
		return 0;
	}
	if (client_dl_hold(association_data)) {
		/* The queues to the children are full: the occasion worker answers later */
		association_data->harq_occasion_pending = true;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association_data->harq_occasion_work,
					    K_MSEC(CLIENT_DL_HOLD_STEP_MS));
		return 0;
	}
#endif
	ret = dect_phy_mac_client_keep_alive_tx(association_data, "Paged by");
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (!ret) {
		association_data->paging_keep_alive_pending = false;
	}
#endif
	return ret;
}

/* Keep Alive to the FT's random access resource, and RX for the data in the response window.
 * cause: start of the print, followed by "FT <long RD ID>".
 */
static int dect_phy_mac_client_keep_alive_tx(
	struct dect_phy_mac_client_association_data *association_data, const char *cause)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint32_t ft_long_rd_id = association_data->target_long_rd_id;
	struct dect_phy_mac_nbr_info_list_item *target_nbr = association_data->target_nbr;
	struct dect_phy_api_scheduler_list_item_config *tx_conf;
	struct dect_phy_api_scheduler_list_item_config *rx_conf;
	struct dect_phy_api_scheduler_list_item *sched_list_item;
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t encoded_data_to_send[DECT_DATA_MAX_LEN];
	uint8_t *pdu_ptr = encoded_data_to_send;
	uint64_t ra_start_mdm_ticks;
	uint16_t encoded_pdu_length;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	bool harq_used;
	uint8_t harq_process = 0;
#endif
	uint8_t slot_count;
	int ret;

	memset(encoded_data_to_send, 0, DECT_DATA_MAX_LEN);
	ret = dect_phy_mac_client_keep_alive_pdu_encode(association_data, &pdu_ptr, &phy_header);
	if (ret < 0) {
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to encode Keep Alive: %d", __func__, ret);
		}
		return ret;
	}
	slot_count = ret + 1;
	encoded_pdu_length = pdu_ptr - encoded_data_to_send;

	sched_list_item = dect_phy_api_scheduler_list_item_alloc_tx_element(&tx_conf);
	if (!sched_list_item) {
		dect_mac_error("(%s): No memory to TX a Keep Alive", __func__);
		return -ENOMEM;
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	harq_used = dect_phy_mac_client_harq_tx_prepare(ft_long_rd_id, encoded_data_to_send,
		encoded_pdu_length, &phy_header, association_data->security_epoch);
	if (harq_used) {
		const struct dect_phy_header_type2_format0_t *header = (const void *)&phy_header;

		harq_process = header->df_harq_process_number;
	}
	if (dect_phy_mac_security_enabled() && !harq_used) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return -EBUSY;
	}
#endif
	tx_conf->address_info.network_id = target_nbr->nw_id_32bit;
	tx_conf->address_info.transmitter_long_rd_id = current_settings->common.transmitter_id;
	tx_conf->address_info.receiver_long_rd_id = association_data->target_long_rd_id;
	tx_conf->cb_op_completed = NULL;
	tx_conf->channel = target_nbr->channel;
	tx_conf->start_slot = 0;
	tx_conf->interval_mdm_ticks = 0;
	tx_conf->length_slots = slot_count;
	tx_conf->length_subslots = 0;
	tx_conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	tx_conf->tx.phy_lbt_rssi_threshold_max = current_settings->rssi_scan.busy_threshold;
	tx_conf->tx.harq_feedback_requested = false;

	sched_list_item->sched_config.tx.encoded_payload_pdu_size = encoded_pdu_length;
	memcpy(sched_list_item->sched_config.tx.encoded_payload_pdu, encoded_data_to_send,
	       encoded_pdu_length);
	sched_list_item->sched_config.tx.header_type = DECT_PHY_HEADER_TYPE2;
	memcpy(&sched_list_item->sched_config.tx.phy_header.type_2, &phy_header.type_2,
	       sizeof(phy_header.type_2));
	sched_list_item->priority = DECT_PRIORITY0_FORCE_TX;
	sched_list_item->phy_op_handle = DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (harq_used) {
		sched_list_item->phy_op_handle =
			association_data->harq[harq_process].harq_tx_phy_handle;
	}
#endif

	uint64_t earliest = 0;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	earliest = client_harq_radio_available();
#endif
	ra_start_mdm_ticks = dect_phy_mac_client_next_rach_tx_time_from(target_nbr, slot_count,
									earliest, false, &ret);
	if (ra_start_mdm_ticks == 0) {
		if (ret != -EAGAIN) {
			dect_mac_error("(%s): Failed to get next RACH TX time: %d", __func__, ret);
		}
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		if (harq_used) {
			if (ret == -EAGAIN) {
				dect_phy_mac_client_harq_tx_retry(ft_long_rd_id, harq_process);
				return 0;
			}
			dect_phy_mac_harq_tx_process_flush(ft_long_rd_id, harq_process);
			association_data->harq[harq_process].harq_tx_phy_handle = 0;
		}
#endif
		return ret;
	}
	tx_conf->frame_time = ra_start_mdm_ticks;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (harq_used) {
		association_data->harq[harq_process].harq_fb_short = false;
		ret = dect_phy_mac_client_harq_tx_enqueue(sched_list_item, association_data,
							target_nbr);
	} else {
#else
	{
#endif
		ret = dect_phy_mac_client_parent_tx_enqueue(sched_list_item, target_nbr,
			DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE,
			NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS,
			2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 3);
	}
	if (ret) {
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		if (harq_used) {
			client_harq_tx_enqueue_failed(ft_long_rd_id, harq_process, ret,
						    "Keep Alive");
			return 0;
		}
#endif
		return ret;
	}
	client_data.last_tx_time_mdm_ticks = ra_start_mdm_ticks;

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (harq_used) {
		/* The FT sends its data in the HARQ response */
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			dect_mac_print(
				"%s FT %u: Keep Alive TX with HARQ scheduled at frame time %llu",
				cause, ft_long_rd_id, ra_start_mdm_ticks);
		}
		return 0;
	}
#endif
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		goto scheduled;
	}
	/* RX for the data in the FT's random access response window */
	sched_list_item = dect_phy_api_scheduler_list_item_alloc_rx_element(&rx_conf);
	if (!sched_list_item) {
		dect_mac_error("(%s): No memory to RX a Keep Alive response", __func__);
		return -ENOMEM;
	}
	rx_conf->cb_op_completed = NULL;
	rx_conf->channel = target_nbr->channel;
	rx_conf->frame_time = ra_start_mdm_ticks +
			      (slot_count * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS) +
			      (3 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	rx_conf->start_slot = 0;
	rx_conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS;
	rx_conf->rx.expected_rssi_level = current_settings->rx.expected_rssi_level;
	rx_conf->duration = 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	rx_conf->rx.network_id = target_nbr->nw_id_32bit;
	rx_conf->rx.filter.is_short_network_id_used = true;
	rx_conf->rx.filter.short_network_id = target_nbr->nw_id_8lsb;
	rx_conf->rx.filter.receiver_identity = current_settings->common.short_rd_id;

	sched_list_item->priority = DECT_PRIORITY0_FORCE_RX;
	sched_list_item->phy_op_handle = DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE;

	if (!dect_phy_api_scheduler_list_item_add(sched_list_item)) {
		dect_mac_error("(%s): dect_phy_api_scheduler_list_item_add for RX failed",
			       (__func__));
		dect_phy_api_scheduler_list_item_dealloc(sched_list_item);
		return -EBUSY;
	}

scheduled:
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		dect_mac_print("%s FT %u: Keep Alive TX scheduled at frame time %llu",
			   cause, ft_long_rd_id, ra_start_mdm_ticks);
	}

	return 0;
}

static bool dect_phy_mac_client_associated_by_target_short_rd_id_locked(uint16_t target_short_rd_id)
{
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state ==
			    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
		    client_data.associations[i].state ==
			    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP) {
			if (client_data.associations[i].target_nbr->short_rd_id ==
			    target_short_rd_id) {
				return true;
			}
		}
	}
	return false;
}

/* The random access resource the parent advertises. The local RACH settings of a PT are not used
 * on the air, so this is the one to read when checking the random access timing.
 */
static void client_ra_status_print(const dect_phy_mac_random_access_resource_ie_t *ra,
				   dect_phy_mac_print_fn print, const void *context)
{
	const char *unit = ra->length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
			   "slots" : "subslots";

	print(context,
	      "    Random access of the parent: start subslot %u, length %u %s, max packet %u %s",
	      ra->start_subslot, ra->length, unit, ra->max_rach_length,
	      ra->max_rach_length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
	      "slots" : "subslots");
	if (ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES) {
		print(context,
		      "      Every %u frames, valid for %u frames, SFN %u, response window %u, "
		      "DECT delay %u, CW %u/%u",
		      ra->repetition, ra->validity, ra->system_frame_number, ra->response_win,
		      ra->dect_delay, ra->cw_min_sig, ra->cw_max_sig);
	} else {
		print(context,
		      "      Repeat type %d, repetition %u, valid for %u frames, SFN %u, "
		      "response window %u, DECT delay %u, CW %u/%u",
		      ra->repeat, ra->repetition, ra->validity, ra->system_frame_number,
		      ra->response_win, ra->dect_delay, ra->cw_min_sig, ra->cw_max_sig);
	}
}

static void dect_phy_mac_client_status_print_locked(dect_phy_mac_print_fn print,
						   const void *context)
{
	bool any = false;

	print(context, "Parent associations:");
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state !=
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED) {
			struct dect_phy_mac_client_association_data *association =
				&client_data.associations[i];

			bool associated = association->state ==
				DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;

			any = true;
			print(context, "  Parent long RD ID %u (0x%08x): %s, paged %u times",
				association->target_long_rd_id, association->target_long_rd_id,
				associated ? "associated" : "acquiring",
				association->paged_count);
			if (association->target_nbr) {
				print(context, "    Short RD ID %u, channel %u, network %u",
					association->target_nbr->short_rd_id,
					association->target_nbr->channel,
					association->target_nbr->nw_id_32bit);
				client_ra_status_print(&association->target_nbr->ra_ie, print,
						       context);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
				for (int p = 0; p < association->sa_count; p++) {
					const struct client_sa_place *place =
						&association->sa_place[p];

					print(context,
					      "    Scheduled access place %d: every %u frames from "
					      "frame %u, slots %u..%u (uplink %u slots)", p + 1,
					      place->period_frames, place->first_frame,
					      place->start_slot,
					      place->start_slot + place->slots - 1U,
					      place->ul_slots);
				}
				if (association->sa_count) {
					print(context,
					      "    Scheduled access TX time selections: %u in "
					      "the places, %u in the RA resource",
					      sa_place_selections, ra_resource_selections);
					print(context,
					      "    Windows of the PT of a relay: %u in a place, %u in a "
					      "place with the cluster busy, %u not in a place, %u "
					      "refused (%u of them in a place)", sa_window_in_place,
					      sa_window_cluster_busy, sa_window_outside,
					      sa_window_refused, sa_window_refused_in_place);
					print(context,
					      "    Exchanges without uplink data: %u paged, %u "
					      "feedback, %u buffer status polls (%u at the limit), "
					      "%u reply polls", poll_paged, poll_feedback,
					      poll_buffer, poll_limit, poll_reply);
					print(context,
					      "    Frames between exchanges: <1: %u, 1: %u, 2: %u, "
					      "3: %u, 4: %u, 5-8: %u, 9-19: %u, 20+: %u",
					      exchange_gap[0], exchange_gap[1], exchange_gap[2],
					      exchange_gap[3], exchange_gap[4], exchange_gap[5],
					      exchange_gap[6], exchange_gap[7]);
				}
#endif
			}
			if (association->parent_capability_valid) {
				dect_phy_mac_capability_print(print, context, "    ",
							      &association->parent_capability);
			}
			struct dect_phy_mac_dlc_tx_queue_stats queue_stats;

			dect_phy_mac_dlc_tx_queue_stats_get(&association->dlc_queue, &queue_stats);
			print(context, "    TX queue: %u/%u SDUs, %u/%u bytes",
				queue_stats.sdu_count,
				CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS,
				queue_stats.byte_count,
				CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES);
			print(context, "      Peak: %u SDUs, %u bytes",
				queue_stats.high_water_sdu_count,
				queue_stats.high_water_byte_count);
			if (associated) {
				print(context,
				      "    TX admit rejects: queue full %u, queue alloc %u, "
				      "fragment alloc %u",
				      association->dlc_admit.queue_full,
				      association->dlc_admit.queue_mem,
				      association->dlc_admit.fragment_mem);
				print(context,
				      "      Scheduler: TX item %u, RX item %u, queue full %u, "
				      "radio %u, RACH %u",
				      association->dlc_admit.sched_tx_mem,
				      association->dlc_admit.sched_rx_mem,
				      association->dlc_admit.sched_busy,
				      association->dlc_admit.radio_reserve,
				      association->dlc_admit.rach_slot);
				print(context, "    DLC packing: %u PDUs with two SDUs",
				      association->dlc_packed);
				print(context, "    Flow control: %u holds (FT memory full), "
				      "%u downlink holds (child queues full)",
				      association->fc_holds, association->dl_holds);
			}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
			if (associated) {
				print(context, "    HARQ processes: TX %u, RX %u",
				      association->harq_tx_limit, association->harq_rx_limit);
				if (client_rach_refill_enabled(association)) {
					print(context,
					      "    RACH refill: %u scheduled, %u skipped, %u busy",
					      association->rach_refill.scheduled,
					      association->rach_refill.skipped,
					      association->rach_refill.busy);
					print(context,
					      "      Unavailable: %u, enqueue failures: %u, late: %u",
					      association->rach_refill.unavailable,
					      association->rach_refill.enqueue_failed,
					      association->rach_refill.late);
					print(context,
					      "      Exchange plan: %u queued, %u used, %u stale, "
					      "%u packed",
					      association->rach_plan_count,
					      association->rach_refill.plan_used,
					      association->rach_refill.plan_stale,
					      association->rach_refill.packed);
				}
			}
#endif
			if (client_data.associations[i].association_request_pending) {
				print(context, "    Waiting for a fresh parent beacon");
			}
			if (client_data.associations[i].waiting_parent_beacon) {
				print(context, "    Parent traffic deferred until a fresh beacon");
			}
			print(context, "    Local FT mode reported to parent: %s%s",
				client_data.associations[i].ft_mode ? "active" : "inactive",
				client_data.associations[i].mode_change_pending ?
					" (update pending)" : "");
			dect_phy_mac_nbr_bg_scan_status_print_for_target_long_rd_id(
				association->target_long_rd_id, print, context);
		}
	}
	if (!any) {
		print(context, "  none");
	}
}

static void dect_phy_mac_client_rach_tx_worker(struct k_work *work_item)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_rach_tx_worker_locked(work_item);
	k_mutex_unlock(&client_lock);
}

bool dect_phy_mac_client_associated_by_target_short_rd_id(uint16_t target_short_rd_id)
{
	bool result;

	k_mutex_lock(&client_lock, K_FOREVER);
	result = dect_phy_mac_client_associated_by_target_short_rd_id_locked(target_short_rd_id);
	k_mutex_unlock(&client_lock);
	return result;
}

/* Called from the HARQ response encoding of the radio callbacks, so it must not wait for the
 * client lock. The state and the queue counters are read without it: the DLC queue functions
 * are safe in any context and a stale value only moves the decision by one response.
 */
uint8_t dect_phy_mac_client_parent_queue_fill_percent(void)
{
	uint32_t fill = 0;

	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];
		uint32_t sdus, bytes;

		if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
			continue;
		}
		sdus = dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue) * 100U /
		       CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS;
		bytes = dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue) * 100U /
			CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES;
		fill = MAX(fill, MAX(sdus, bytes));
	}
	return MIN(fill, 100U);
}

void dect_phy_mac_client_radio_status_rx(uint16_t short_rd_id,
					 const dect_phy_mac_radio_device_status_ie_t *status)
{
	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL)) {
		return;
	}
	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED ||
		    association->target_nbr->short_rd_id != short_rd_id) {
			continue;
		}
		if (status->status == DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL) {
			uint32_t ms = dect_phy_mac_pdu_radio_device_status_duration_ms(
				status->duration);

			/* Clause 6.4.3.13: with an unknown duration the PT waits for the
			 * normal status. Hold for a bounded time in that case.
			 */
			ms = ms ? ms : 1000;
			if (!client_fc_hold_remaining(association)) {
				association->fc_holds++;
			}
			association->fc_hold_until_ms = k_uptime_get() + ms;
		} else {
			association->fc_hold_until_ms = 0;
			if (client_dlc_has_data(association)) {
				client_dlc_wake(association);
			}
		}
		break;
	}
	k_mutex_unlock(&client_lock);
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
void dect_phy_mac_client_sa_resource_alloc_rx(uint32_t parent_long_rd_id,
					      uint16_t parent_short_rd_id,
					      const dect_phy_mac_resource_alloc_ie_t *ie)
{
	struct dect_phy_mac_client_association_data *association;
	struct client_sa_place place;
	uint16_t first;
	uint16_t last;

	k_mutex_lock(&client_lock, K_FOREVER);
	association = parent_long_rd_id ?
			      dect_phy_mac_client_association_data_get(parent_long_rd_id) : NULL;
	for (int i = 0; !association && i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *candidate =
			&client_data.associations[i];

		if (candidate->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED &&
		    candidate->target_nbr &&
		    candidate->target_nbr->short_rd_id == parent_short_rd_id) {
			association = candidate;
		}
	}
	if (!association ||
	    association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED) {
		goto out;
	}
	parent_long_rd_id = association->target_long_rd_id;
	/* Clause 6.4.3.3, Table 6.4.3.3-1: type 00 releases all the scheduled resources, and Add 0
	 * replaces the allocation that there is. The IEs of the allocation that this PT does not
	 * use are dropped, so the data goes in the random access resource.
	 */
	if (ie->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE || !ie->add) {
		association->sa_count = 0;
	}
	if (ie->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE) {
		if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
			dect_phy_mac_cluster_beacon_sa_allocate_request();
		}
		dect_mac_print("Scheduled access places of the parent %u released",
			       parent_long_rd_id);
		goto out;
	}
	/* One window with the uplink and the downlink, that the PT uses as it uses the random
	 * access resource (the request in it and the response of the FT in the rest of it). It has
	 * to be a repeat in frames that does not end, in slots, without the channel.
	 */
	if (ie->alloc_type != DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL ||
	    ie->repeat != DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES || !ie->repetition ||
	    ie->validity != DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT || !ie->sfn_present ||
	    ie->channel_present || !ie->dl.length_in_slots || !ie->ul.length_in_slots ||
	    !ie->dl.length || !ie->ul.length || (ie->dl.start_subslot & 1U) ||
	    (ie->ul.start_subslot & 1U)) {
		dect_mac_print("Scheduled access place of the parent %u is not supported, the data "
			       "goes in the random access resource", parent_long_rd_id);
		goto out;
	}
	if (ie->dl.start_subslot < ie->ul.start_subslot + ie->ul.length * 2U) {
		/* The FT receives in the uplink part, and responds in the downlink part after it */
		dect_mac_print("Scheduled access place of the parent %u has the downlink first, "
			       "not used", parent_long_rd_id);
		goto out;
	}
	first = ie->ul.start_subslot / 2U;
	last = ie->dl.start_subslot / 2U + ie->dl.length;
	if (last > DECT_PHY_MAC_SA_FRAME_SLOTS) {
		goto out;
	}
	place.first_frame = ie->sfn_value;
	place.period_frames = ie->repetition;
	place.start_slot = first;
	place.slots = last - first;
	place.ul_slots = ie->ul.length;
	place.dl_start_slot = ie->dl.start_subslot / 2U;
	place.dl_slots = ie->dl.length;
	for (int i = 0; i < association->sa_count; i++) {
		if (memcmp(&association->sa_place[i], &place, sizeof(place)) == 0) {
			goto out;
		}
	}
	if (association->sa_count >= DECT_PHY_MAC_SA_MAX_PLACES) {
		dect_mac_warn("Too many scheduled access places from the parent %u",
			      parent_long_rd_id);
		goto out;
	}
	association->sa_place[association->sa_count++] = place;
	client_sa_dl_rx_start();
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		/* The places of the own PTs of a relay stay out of these */
		dect_phy_mac_cluster_beacon_sa_allocate_request();
	}
	dect_mac_print("Scheduled access place %u of the parent %u: every %u frames from frame "
		       "%u, slots %u..%u", association->sa_count, parent_long_rd_id,
		       place.period_frames, place.first_frame, place.start_slot,
		       place.start_slot + place.slots - 1U);
out:
	k_mutex_unlock(&client_lock);
}

/* Slots of the map before and after a place of the parent that the relay keeps free: the switch
 * between two operations of the modem takes less than a slot.
 */
#define CLIENT_SA_PARENT_GUARD_SLOTS 2

/* Marks the parent's sparse random access resource and response tail in the relay's SA map.
 * In SA burst mode the relay PT uses the parent's RA resource for control and HARQ exchanges
 * (keep-alive, paging replies, Resource Allocation IEs), so own SA places must stay clear of it.
 */
static int client_sa_map_busy_parent_ra(struct dect_phy_mac_sa_map *map,
					const struct dect_phy_mac_nbr_info_list_item *parent,
					uint64_t own_beacon_time, uint16_t parent_frames)
{
	const dect_phy_mac_random_access_resource_ie_t *ra = &parent->ra_ie;
	uint16_t sfn = ra->sfn_included ? ra->system_frame_number : 0;
	uint16_t period_frames;
	uint16_t validity_frames;
	uint16_t ra_start = ra->start_subslot;
	uint16_t ra_len;
	uint16_t ra_end;
	uint16_t resp_offset;
	uint16_t resp_end;
	uint16_t harq_end;
	uint16_t first_slot;
	uint16_t end_slot;
	uint8_t first_count;
	int ret;

	if (!ra->length) {
		return 0;
	}
	if (ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE) {
		period_frames = parent_frames;
		validity_frames = sfn;
	} else if (ra->repeat == DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES && ra->repetition > 1) {
		period_frames = ra->repetition;
		validity_frames = ra->validity ? sfn + ra->validity - 1 : sfn;
	} else {
		return 0;
	}

	ra_len = ra->length * (ra->length_type == DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS ?
			       DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT : 1);
	ra_end = ra_start + ra_len;
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		/* An associated relay PT uses HARQ control exchanges in the parent's RA resource;
		 * the FT answers those after the fixed HARQ delay even when DECT delay is set.
		 */
		harq_end = ra_end + DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS +
			   client_harq_feedback_subslots(parent);
		end_slot = DIV_ROUND_UP(harq_end, DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT);
	} else {
		resp_offset = ra->dect_delay ?
			DECT_PHY_MAC_SA_FRAME_SUBSLOTS / 2 :
			DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS;
		resp_end = ra_end + resp_offset + ra->response_win + 1;
		end_slot = DIV_ROUND_UP(resp_end, DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT);
	}
	first_slot = ra_start / DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	if (first_slot >= DECT_PHY_MAC_SA_FRAME_SLOTS || end_slot <= first_slot) {
		return 0;
	}

	first_count = MIN(end_slot, (uint16_t)DECT_PHY_MAC_SA_FRAME_SLOTS) - first_slot;
	{
		int64_t offset = (int64_t)(parent->time_rcvd_mdm_ticks - own_beacon_time);
		const struct dect_phy_mac_sa_foreign_place foreign = {
			.first_frame = sfn,
			.period_frames = period_frames,
			.validity_frames = validity_frames,
			.start_slot = first_slot,
			.slot_count = first_count,
		};

		ret = dect_phy_mac_sa_map_busy_foreign(map, offset,
						       DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
						       parent_frames, &foreign,
						       CLIENT_SA_PARENT_GUARD_SLOTS);
		if (ret) {
			return ret;
		}
	}

	if (end_slot > DECT_PHY_MAC_SA_FRAME_SLOTS) {
		int64_t offset = (int64_t)(parent->time_rcvd_mdm_ticks - own_beacon_time);
		uint8_t tail_count = MIN(end_slot - DECT_PHY_MAC_SA_FRAME_SLOTS,
					 (uint16_t)DECT_PHY_MAC_SA_FRAME_SLOTS);
		const struct dect_phy_mac_sa_foreign_place tail = {
			.first_frame = sfn + 1,
			.period_frames = period_frames,
			.validity_frames = validity_frames + 1,
			.start_slot = 0,
			.slot_count = tail_count,
		};

		ret = dect_phy_mac_sa_map_busy_foreign(map, offset,
						       DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
						       parent_frames, &tail,
						       CLIENT_SA_PARENT_GUARD_SLOTS);
	}

	return ret;
}

int dect_phy_mac_client_sa_map_busy_parents(struct dect_phy_mac_sa_map *map,
					    uint64_t own_beacon_time)
{
	int ret = 0;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		const struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];
		const struct dect_phy_mac_nbr_info_list_item *parent = association->target_nbr;
		int32_t interval_ms;
		uint16_t parent_frames;

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED ||
		    !association->sa_count || !parent || !parent->time_rcvd_mdm_ticks) {
			continue;
		}
		interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			parent->beacon_msg.cluster_beacon_period);
		if (interval_ms <= 0) {
			continue;
		}
		parent_frames = interval_ms / DECT_RADIO_FRAME_DURATION_MS;
		for (uint8_t p = 0; p < association->sa_count; p++) {
			const struct client_sa_place *place = &association->sa_place[p];
			const struct dect_phy_mac_sa_foreign_place foreign = {
				.first_frame = place->first_frame,
				.period_frames = place->period_frames,
				.validity_frames = client_sa_last_frame(parent),
				.start_slot = place->start_slot,
				.slot_count = place->slots,
			};

			ret = dect_phy_mac_sa_map_busy_foreign(
				map, (int64_t)(parent->time_rcvd_mdm_ticks - own_beacon_time),
				DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS, parent_frames, &foreign,
				CLIENT_SA_PARENT_GUARD_SLOTS);
			if (ret) {
				goto out_busy;
			}
		}
		ret = client_sa_map_busy_parent_ra(map, parent, own_beacon_time, parent_frames);
		if (ret) {
			goto out_busy;
		}
	}
out_busy:
	k_mutex_unlock(&client_lock);

	return ret;
}

void dect_phy_mac_client_sa_parent_cap_get(uint16_t own_cycle_frames,
					   struct dect_phy_mac_sa_cap *cap_out)
{
	uint64_t total_slots = 0;
	uint64_t ul_slots = 0;
	uint64_t dl_slots = 0;
	bool active = false;

	if (!cap_out) {
		return;
	}
	memset(cap_out, 0, sizeof(*cap_out));
	if (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	    !own_cycle_frames) {
		return;
	}

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		const struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];
		const struct dect_phy_mac_nbr_info_list_item *parent = association->target_nbr;
		dect_phy_mac_cluster_beacon_period_t period_code;
		int32_t interval_ms;
		uint16_t parent_frames;

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED) {
			continue;
		}
		active = true;
		if (!association->sa_count || !parent) {
			continue;
		}
		period_code = parent->beacon_msg.cluster_beacon_period;
		interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(period_code);
		if (interval_ms <= 0) {
			continue;
		}
		parent_frames = interval_ms / DECT_RADIO_FRAME_DURATION_MS;
		if (!parent_frames) {
			continue;
		}
		for (uint8_t p = 0; p < association->sa_count; p++) {
			const struct client_sa_place *place = &association->sa_place[p];
			uint32_t occ;

			if (!place->period_frames) {
				continue;
			}
			occ = parent_frames / place->period_frames;
			ul_slots += ((uint64_t)place->ul_slots * occ * own_cycle_frames) /
				    parent_frames;
			dl_slots += ((uint64_t)place->dl_slots * occ * own_cycle_frames) /
				    parent_frames;
			total_slots += ((uint64_t)(place->ul_slots + place->dl_slots) * occ *
					own_cycle_frames) / parent_frames;
		}
	}
	k_mutex_unlock(&client_lock);

	cap_out->active = active;
	cap_out->total_slots = (uint32_t)MIN(total_slots, (uint64_t)UINT32_MAX);
	cap_out->ul_slots = (uint32_t)MIN(ul_slots, (uint64_t)UINT32_MAX);
	cap_out->dl_slots = (uint32_t)MIN(dl_slots, (uint64_t)UINT32_MAX);
}

uint64_t dect_phy_mac_client_sa_parent_frame_align(uint64_t time)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t adjust = 0;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(client_data.associations); i++) {
		const struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];
		const struct dect_phy_mac_nbr_info_list_item *parent = association->target_nbr;

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED ||
		    !association->sa_count || !parent || !parent->time_rcvd_mdm_ticks) {
			continue;
		}
		adjust = (frame - (time % frame) + parent->time_rcvd_mdm_ticks % frame) % frame;
		break;
	}
	k_mutex_unlock(&client_lock);

	return adjust;
}
#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS */

void dect_phy_mac_client_status_print(dect_phy_mac_print_fn print, const void *context)
{
#if CONFIG_DECT_PHY_MAC_SAMPLE_STATUS_CAPTURE_SIZE > 0
	struct dect_phy_mac_print_capture capture = {
		.size = CONFIG_DECT_PHY_MAC_SAMPLE_STATUS_CAPTURE_SIZE,
	};

	/* A shell print can wait for the UART. Print after the lock is released so that the
	 * radio completion handlers, which need the lock, are not kept waiting.
	 */
	capture.buffer = dect_phy_mac_mem_alloc(capture.size);
	if (capture.buffer) {
		k_mutex_lock(&client_lock, K_FOREVER);
		dect_phy_mac_client_status_print_locked(dect_phy_mac_print_capture_line,
							&capture);
		k_mutex_unlock(&client_lock);
		if (!capture.full) {
			dect_phy_mac_print_capture_replay(&capture, print, context);
			dect_phy_mac_mem_free(capture.buffer);
			return;
		}
		dect_phy_mac_mem_free(capture.buffer);
	}
#endif
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_status_print_locked(print, context);
	k_mutex_unlock(&client_lock);
}

bool dect_phy_mac_client_associated_by_target_long_rd_id(uint32_t target_long_rd_id)
{
	bool associated;
	struct dect_phy_mac_client_association_data *association;

	k_mutex_lock(&client_lock, K_FOREVER);
	association = dect_phy_mac_client_association_data_get(target_long_rd_id);
	associated = association &&
		association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	k_mutex_unlock(&client_lock);
	return associated;
}

bool dect_phy_mac_client_association_exists(uint32_t target_long_rd_id)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(target_long_rd_id);
	bool exists = association &&
		association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED;

	k_mutex_unlock(&client_lock);
	return exists;
}

void dect_phy_mac_client_parent_resource_received(uint32_t long_rd_id)
{
	struct dect_phy_mac_client_association_data *association;

	k_mutex_lock(&client_lock, K_FOREVER);
	association = dect_phy_mac_client_association_data_get(long_rd_id);
	if (association) {
		dect_phy_mac_rach_resource_received(&association->rach);
	}
	k_mutex_unlock(&client_lock);
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.3.3: when the timer dectRachResourceFailure expires, the
 * RACH resources are invalid, the association is released (clause 5.8.6) and the selection
 * of an RD starts again (clause 5.1.4).
 */
static void client_rach_failure_worker_locked(struct k_work *work_item)
{
	struct dect_phy_mac_client_association_data *association =
		CONTAINER_OF(k_work_delayable_from_work(work_item),
			     struct dect_phy_mac_client_association_data, rach_failure_work);
	uint32_t now_ms = k_uptime_get_32();
	uint32_t remaining_ms;

	if (!association->rach.failure_running) {
		return;
	}
	remaining_ms = dect_phy_mac_rach_failure_remaining_ms(&association->rach, now_ms);
	if (remaining_ms) {
		/* The timer was stopped and started again after this work was queued */
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &association->rach_failure_work,
					    K_MSEC(remaining_ms));
		return;
	}
	association->rach.failure_running = false;
	if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
	    association->target_nbr) {
		struct dect_phy_mac_associate_params params = {
			.target_long_rd_id = association->target_long_rd_id,
			.tx_power_dbm = dect_common_settings_ref_get()->tx.power_dbm,
		};

		dect_mac_warn("Parent long RD ID %u: no random access response for %u ms; "
			      "releasing association for reacquisition",
			      params.target_long_rd_id, DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS);
		(void)dect_phy_mac_client_dissociate_locked(association->target_nbr, &params,
			DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY);
	} else if (association->state ==
		   DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP) {
		/* The response wait worker ends the association attempt */
		association->association_resp_deadline_ms = k_uptime_get();
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
					    &association->association_resp_wait_work, K_NO_WAIT);
	}
}

static void client_rach_failure_worker(struct k_work *work_item)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	client_rach_failure_worker_locked(work_item);
	k_mutex_unlock(&client_lock);
}

static void dect_phy_mac_client_associate_resp_timeout_worker(struct k_work *work_item)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_associate_resp_timeout_worker_locked(work_item);
	k_mutex_unlock(&client_lock);
}

int dect_phy_mac_client_rach_tx_start(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				    struct dect_phy_mac_rach_tx_params *params)
{
	int ret;

	k_mutex_lock(&client_lock, K_FOREVER);
	ret = dect_phy_mac_client_rach_tx_start_locked(target_nbr, params);
	k_mutex_unlock(&client_lock);
	return ret;
}

void dect_mac_client_rach_tx_stop(void)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_mac_client_rach_tx_stop_locked();
	k_mutex_unlock(&client_lock);
}

int dect_phy_mac_client_associate(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				struct dect_phy_mac_associate_params *params)
{
	int ret;

	k_mutex_lock(&client_lock, K_FOREVER);
	ret = dect_phy_mac_client_associate_locked(target_nbr, params);
	k_mutex_unlock(&client_lock);
	return ret;
}

bool dect_phy_mac_client_association_ongoing(void)
{
	bool ongoing = false;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state ==
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP ||
		    client_data.associations[i].mode_change_pending) {
			ongoing = true;
			break;
		}
	}
	k_mutex_unlock(&client_lock);
	return ongoing;
}

bool dect_phy_mac_client_is_active(void)
{
	bool active = false;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		if (client_data.associations[i].state !=
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED ||
		    client_data.associations[i].bg_scan_ongoing) {
			active = true;
			break;
		}
	}
	k_mutex_unlock(&client_lock);
	return active || dect_phy_mac_client_harq_tx_ongoing() ||
	       dect_phy_mac_client_rach_tx_ongoing();
}

int dect_phy_mac_client_parent_channels_get(uint16_t *channels)
{
	int count = 0;

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED &&
		    association->target_nbr) {
			channels[count++] = association->target_nbr->channel;
		}
	}
	k_mutex_unlock(&client_lock);
	return count;
}

void dect_phy_mac_client_association_op_completed(
	const struct dect_phy_common_op_completed_params *params)
{
	bool protected_parent =
		dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT;

	if ((!protected_parent && params->handle != DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE) ||
	    params->status == NRF_MODEM_DECT_PHY_SUCCESS) {
		return;
	}

	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->mode_change_pending &&
		    association->association_tx_phy_handle == params->handle) {
			dect_phy_mac_client_mode_change_complete(association,
				DECT_PHY_MAC_CLIENT_MODE_UNCONFIRMED);
			break;
		}
		if (association->state !=
		    DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP ||
		    (protected_parent &&
		     association->association_tx_phy_handle != params->handle)) {
			continue;
		}
		dect_phy_mac_sample_association_failed(association->target_long_rd_id, -EIO);
		dect_phy_mac_client_association_abort(association);
		if (protected_parent) {
			dect_mac_warn("Parent association TX failed: FT %u, status %d",
				  association->target_long_rd_id, params->status);
			break;
		}
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
			DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE);
		int err = nrf_modem_dect_phy_cancel(DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE);

		if (err) {
			dect_mac_warn("Cannot cancel association response RX after TX failure: %d",
				  err);
		}
		dect_mac_warn("Association request TX failed for FT %u (status %d): "
			  "periodic traffic stopped and queued data discarded",
			  association->target_long_rd_id, params->status);
		break;
	}
	k_mutex_unlock(&client_lock);
}

int dect_phy_mac_client_dissociate(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				 struct dect_phy_mac_associate_params *params)
{
	int ret;

	k_mutex_lock(&client_lock, K_FOREVER);
	ret = dect_phy_mac_client_dissociate_locked(target_nbr, params,
		DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION);
	k_mutex_unlock(&client_lock);
	return ret;
}

void dect_phy_mac_client_associate_resp_handle(
	dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_resp_t *association_resp, uint32_t rx_handle,
	const dect_phy_mac_rd_capability_ie_t *capability)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_associate_resp_handle_locked(
		common_header, association_resp, rx_handle, capability);
	k_mutex_unlock(&client_lock);
}

void dect_phy_mac_client_association_rel_handle(uint16_t ft_short_rd_id,
					      dect_phy_mac_association_rel_t *association_rel)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_association_rel_handle_locked(ft_short_rd_id, association_rel);
	k_mutex_unlock(&client_lock);
}

void dect_phy_mac_client_cdd_request_queued(uint32_t parent_long_rd_id)
{
	struct dect_phy_mac_client_association_data *association_data =
		dect_phy_mac_client_association_data_get(parent_long_rd_id);

	if (association_data == NULL ||
	    association_data->state != DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED) {
		return;
	}

	k_mutex_lock(&client_lock, K_FOREVER);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	association_data->paging_keep_alive_pending = true;
	association_data->ft_buffer_poll_count = 0;
	if (association_data->reply_poll_count < DECT_PHY_MAC_CLIENT_CDD_REPLY_POLL_COUNT) {
		association_data->reply_poll_count = DECT_PHY_MAC_CLIENT_CDD_REPLY_POLL_COUNT;
		association_data->reply_poll_at_ms = 0;
	}
	if (!dect_phy_mac_client_harq_tx_busy(parent_long_rd_id)) {
		(void)dect_phy_mac_client_keep_alive_tx(association_data, "CDD request to");
	}
	dect_phy_mac_client_harq_occasion_check(association_data);
#else
	(void)dect_phy_mac_client_keep_alive_tx(association_data, "CDD request to");
#endif
	k_mutex_unlock(&client_lock);
}

int dect_phy_mac_client_paging_handle(uint32_t ft_long_rd_id)
{
	int ret;

	k_mutex_lock(&client_lock, K_FOREVER);
	ret = dect_phy_mac_client_paging_handle_locked(ft_long_rd_id);
	k_mutex_unlock(&client_lock);
	return ret;
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
static void dect_phy_mac_client_harq_occasion_worker(struct k_work *work_item)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_harq_occasion_worker_locked(work_item);
	k_mutex_unlock(&client_lock);
}

static void dect_phy_mac_client_harq_watchdog_worker(struct k_work *work_item)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_harq_watchdog_worker_locked(work_item);
	k_mutex_unlock(&client_lock);
}

bool dect_phy_mac_client_harq_phy_op_is_tx(uint32_t phy_op_handle)
{
	bool result;

	k_mutex_lock(&client_lock, K_FOREVER);
	result = dect_phy_mac_client_harq_phy_op_is_tx_locked(phy_op_handle);
	k_mutex_unlock(&client_lock);
	return result;
}

bool dect_phy_mac_client_harq_op_peer_get(uint32_t phy_op_handle, uint32_t *long_rd_id)
{
	bool found = false;

	if (phy_op_handle == 0) {
		return false;
	}
	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; !found && i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			if (client_data.associations[i].harq[p].harq_tx_phy_handle ==
				    phy_op_handle ||
			    client_data.associations[i].harq[p].harq_rx_phy_handle ==
				    phy_op_handle) {
				*long_rd_id = client_data.associations[i].target_long_rd_id;
				found = true;
				break;
			}
		}
	}
	k_mutex_unlock(&client_lock);
	return found;
}

bool dect_phy_mac_client_harq_phy_op_is_rx(uint32_t phy_op_handle)
{
	bool result;

	k_mutex_lock(&client_lock, K_FOREVER);
	result = dect_phy_mac_client_harq_phy_op_is_rx_locked(phy_op_handle);
	k_mutex_unlock(&client_lock);
	return result;
}

void dect_phy_mac_client_harq_pcc_handle(struct dect_phy_common_op_pcc_rcv_params *params)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_harq_pcc_handle_locked(params);
	k_mutex_unlock(&client_lock);
}

void dect_phy_mac_client_harq_op_completed(
	const struct dect_phy_common_op_completed_params *params)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			struct client_harq_process *slot = &association->harq[p];

			if (params->handle != 0 && params->handle == slot->harq_tx_phy_handle) {
				if (!slot->harq_timing.tx_observed &&
				    (params->status == NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE ||
				     params->status == NRF_MODEM_DECT_PHY_ERR_LBT_START_TIME_LATE ||
				     params->status == NRF_MODEM_DECT_PHY_ERR_RF_START_TIME_LATE)) {
					association->rach_refill.late++;
				}
				if (!slot->harq_timing.tx_observed &&
				    params->status == NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY) {
					/* Shift maintenance phase away from colliding siblings */
					association->liveness_phase_offset =
						(association->liveness_phase_offset + 1U +
						 (sys_rand32_get() % 3U)) % 7U;
				}
				slot->harq_timing.tx_completed = params->time;
				slot->harq_timing.tx_status = params->status;
				slot->harq_timing.tx_observed = true;
			} else if (params->handle != 0 &&
				   params->handle == slot->harq_rx_phy_handle) {
				slot->harq_timing.rx_completed = params->time;
				slot->harq_timing.rx_status = params->status;
				slot->harq_timing.rx_observed = true;
			}
		}
	}
	k_mutex_unlock(&client_lock);
}

bool dect_phy_mac_client_harq_rx_completed(uint32_t phy_op_handle)
{
	bool result;

	k_mutex_lock(&client_lock, K_FOREVER);
	result = dect_phy_mac_client_harq_rx_completed_locked(phy_op_handle);
	k_mutex_unlock(&client_lock);
	return result;
}

void dect_phy_mac_client_parent_rx_activity(uint16_t parent_short_rd_id)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		if (association->state == DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED &&
		    association->target_nbr != NULL &&
		    association->target_nbr->short_rd_id == parent_short_rd_id) {
			client_liveness_response(association);
			break;
		}
	}
	k_mutex_unlock(&client_lock);
}

void dect_phy_mac_client_harq_tx_op_failed(uint32_t phy_op_handle)
{
	k_mutex_lock(&client_lock, K_FOREVER);
	dect_phy_mac_client_harq_tx_op_failed_locked(phy_op_handle);
	k_mutex_unlock(&client_lock);
}

bool dect_phy_mac_client_harq_tx_ongoing(void)
{
	bool result;

	k_mutex_lock(&client_lock, K_FOREVER);
	result = dect_phy_mac_client_harq_tx_ongoing_locked();
	k_mutex_unlock(&client_lock);
	return result;
}
#endif

static int dect_phy_mac_client_init(void)
{
	k_work_init_delayable(&client_rach_tx_work_data.work, dect_phy_mac_client_rach_tx_worker);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	client_data.next_harq_phy_op_handle = DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START;
#endif
	dect_phy_mac_client_association_data_init();

	return 0;
}

SYS_INIT(dect_phy_mac_client_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
