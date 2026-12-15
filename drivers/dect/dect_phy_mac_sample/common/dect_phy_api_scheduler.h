/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_API_SCHEDULER_H
#define DECT_PHY_API_SCHEDULER_H

#include <zephyr/kernel.h>
#include <dect_radio_resource_ctrl.h>
#include "dect_common.h"
#include "dect_phy_common.h"

/* Following defines the time how much in advance is scheduled to modem */
#define DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS 500
#define DECT_PHY_API_SCHEDULER_OP_MAX_COUNT	 30

#define DECT_SCHEDULER_DELAYED_ERROR			6666
#define DECT_SCHEDULER_FATAL_MEM_ALLOC_ERROR		6667
#define DECT_SCHEDULER_OP_TO_MODEM_ERROR		6668
#define DECT_SCHEDULER_OP_SKIPPED			6669

/**************************************************************************************************/

/* RX handle of the HARQ feedback RX combined with a TX, kept outside the RACH RX handle range */
#define DECT_HARQ_FEEDBACK_RX_HANDLE 1033

/**************************************************************************************************/

/* Callback definitions from DECT PHY API scheduler */
typedef void (*dect_phy_api_scheduler_op_completed_callback_t)(
	struct dect_phy_common_op_completed_params *params, uint64_t frame_time);

/**************************************************************************************************/
typedef enum {
	DECT_PRIORITY_NONE,
	DECT_PRIORITY0_FORCE_TX, /* Possible to schedule past of the scheduler mdm TX window */
	DECT_PRIORITY0_FORCE_RX, /* Possible to schedule past of the scheduler mdm RX window */
	DECT_PRIORITY1_TX,
	DECT_PRIORITY1_RX,
	DECT_PRIORITY1_RX_RSSI,
	DECT_PRIORITY2_TX,
	DECT_PRIORITY2_RX,
	DECT_PRIORITY_LOWEST_RX
} dect_phy_api_scheduling_priority_t;

#define DECT_PHY_API_SCHEDULER_PRIORITY_IS_RX(x)                                                   \
	((x == DECT_PRIORITY1_RX) || (x == DECT_PRIORITY2_RX) || (x == DECT_PRIORITY_LOWEST_RX) || \
	 (x == DECT_PRIORITY0_FORCE_RX))
#define DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(x)                                                   \
	((x == DECT_PRIORITY1_TX) || (x == DECT_PRIORITY2_TX) || (x == DECT_PRIORITY0_FORCE_TX))
#define DECT_PHY_API_SCHEDULER_PRIORITY_IS_WITH_FORCE(x)                                           \
	((x == DECT_PRIORITY0_FORCE_TX) || (x == DECT_PRIORITY0_FORCE_RX))

struct dect_phy_api_scheduler_list_item_config_tx {
	dect_phy_header_type_t header_type;
	union nrf_modem_dect_phy_hdr phy_header;

	uint32_t phy_lbt_period;
	int8_t phy_lbt_rssi_threshold_max;

	uint16_t encoded_payload_pdu_size;
	uint8_t *encoded_payload_pdu;
	/* Optional TX late binding after shared admission. Capacity is clamped to the allocation
	 * and the configured PHY transport block. Timing, carrier and PHY length/MCS
	 * must remain unchanged. -ENODATA skips without submitting to the modem.
	 */
	dect_radio_resource_ctrl_payload_cb_t cb_payload_prepare;
	void *payload_context;
	size_t payload_buffer_capacity;

	/* HARQ */
	bool harq_feedback_requested;

	/* Combined TX & RX req  */
	bool combined_tx_rx_use;

	/* RX operation data structure must be fully filled.
	 * Note that RX start time is relative to TX end.
	 */
	struct nrf_modem_dect_phy_rx_params combined_rx_op;
};

struct dect_phy_api_scheduler_list_item_config_rx {
	int8_t expected_rssi_level;
	uint32_t network_id; /* Whole network id: 32bit */
	struct nrf_modem_dect_phy_rx_filter filter;
	enum nrf_modem_dect_phy_rx_mode mode;
};

struct dect_phy_api_scheduler_list_item_config_rx_rssi {
	struct nrf_modem_dect_phy_rssi_params rssi_op_params;
};

struct dect_phy_api_scheduler_list_item_config {
	/* Optional radio ownership envelope. When set, the producer must call
	 * dect_phy_mac_radio_reserve() (or reserve_next) before list_item_add(), store the token
	 * in radio_reservation, and wire the cb_radio_* handlers. list_item_add() checks only
	 * this scheduler's pending queue, not dect_radio_resource_ctrl. At dispatch,
	 * cb_radio_prepare() acquires the reserved window; cb_radio_retire() and cb_radio_release()
	 * complete it. Without prepare/retire/release, dispatch claims airtime with
	 * dect_radio_resource_ctrl_claim() at submit time. Other modem callers need their own
	 * admission adapter.
	 */
	uint64_t radio_reservation;
	int (*cb_radio_prepare)(uint64_t reservation, uint32_t handle, uint64_t start,
				uint64_t duration, uint16_t channel, uint64_t *cookie);
	void (*cb_radio_retire)(uint64_t cookie);
	/* One-shot reservation owned by this queued item, not by its completion copies. */
	void (*cb_radio_release)(uint64_t reservation);

	dect_mac_address_info_t address_info;

	dect_phy_api_scheduler_op_completed_callback_t cb_op_to_mdm;
	/* Preserved in occurrence snapshots for submission and completion callbacks. */
	uint32_t scheduler_generation;
	/* Nonzero for pre-encrypted TX items: skipped or cancelled if the peer's security epoch
	 * advances before transmission.
	 */
	uint32_t security_epoch;

	/* The item is in a scheduled access place of the parent of this device. The admission of
	 * its airtime then overlaps a reservation that yields to places (the own cluster of a
	 * relay).
	 */
	bool radio_in_place;

	dect_phy_api_scheduler_op_completed_callback_t cb_op_completed;

	/* Late RX policy, called before admission without the backend spinlock.
	 * The scheduler worker holds its existing list mutex. Zero keeps normal duration.
	 * Nonzero values are modem ticks, checked against overflow and ownership.
	 */
	uint32_t (*cb_rx_duration_get)(uint32_t handle, uint64_t frame_time);

	/* Optional interval window: occurrences repeat every interval_mdm_ticks within the first
	 * interval_window_mdm_ticks of each interval_period_mdm_ticks from interval_period_start.
	 * A later occurrence moves to the start of the next period. The next occurrence stays
	 * queued behind overlapping items of equal or higher priority instead of failing,
	 * matching occurrences that would have been queued before those items.
	 */
	uint64_t interval_period_start;
	uint32_t interval_period_mdm_ticks;
	uint32_t interval_window_mdm_ticks;

	uint32_t interval_mdm_ticks; /* If non-zero, scheduler re-schedules at next interval */

	/* Can be used only with interval_mdm_ticks is used */
	uint32_t phy_op_handle_range_start;
	uint32_t phy_op_handle_range_end;

	/** @brief scheduled frame in modem time (ticks) */
	uint64_t frame_time;

	/* Airtime in modem ticks for RX and RSSI items. Zero uses length_slots/length_subslots,
	 * which TX items always do.
	 */
	uint32_t duration;

	uint16_t channel;

	/** @brief scheduled slot within a frame in modem time */
	uint16_t length_slots;
	uint16_t length_subslots;
	uint8_t start_slot;    /* 0 = 1st slot */
	uint8_t start_subslot; /* 0 = 1st subslot */
	bool subslot_used;     /* Default: false, slots used.*/

	bool phy_op_handle_range_used;

	/* Only the member matching the item priority is valid. */
	union {
		struct dect_phy_api_scheduler_list_item_config_rx rx;        /* RX specifics */
		struct dect_phy_api_scheduler_list_item_config_tx tx;        /* TX specifics */
		struct dect_phy_api_scheduler_list_item_config_rx_rssi rssi; /* RSSI specifics */
	};
};

struct dect_phy_api_scheduler_list_item {
	/* Common scheduler stuff to be filled */
	sys_dnode_t dnode;

	uint32_t phy_op_handle; /* Not applicable if range is used with repeating items */

	/* Matches the allocation function: TX, RX or RSSI kind must not change. */
	dect_phy_api_scheduling_priority_t priority;
	bool silent_fail;	/* If true, warnigs/errors are not printed by scheduler */

	/* Private internals used by scheduler */
	bool rx_interval_deferred;

	struct dect_phy_api_scheduler_list_item_config sched_config;
};

/**************************************************************************************************/

/* Scheduler list API */

struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_alloc_tx_element(
	struct dect_phy_api_scheduler_list_item_config **item_conf);
struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_alloc_rx_element(
	struct dect_phy_api_scheduler_list_item_config **item_conf);
struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_alloc_rssi_element(
	struct dect_phy_api_scheduler_list_item_config **item_conf);
void dect_phy_api_scheduler_list_item_dealloc(struct dect_phy_api_scheduler_list_item *list_item);

/* Insert a prepared item on the pending list (overlap and priority vs other queued items).
 * Does not reserve radio time; items with radio_reservation must already hold a token from
 * dect_phy_mac_radio_reserve(). Returns NULL on rejection; the caller must release any
 * reservation (for example cb_radio_release or dect_phy_mac_radio_release).
 */
struct dect_phy_api_scheduler_list_item *
dect_phy_api_scheduler_list_item_add(struct dect_phy_api_scheduler_list_item *list_item);

struct dect_phy_api_scheduler_list_item *
dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(uint32_t handle);

bool dect_phy_api_scheduler_list_item_running_by_phy_op_handle(uint32_t handle);

void dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(uint32_t handle);
void dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_range(uint32_t range_start,
									    uint32_t range_end);

void dect_phy_api_scheduler_th_list_item_remove_dealloc_by_phy_op_handle(uint32_t handle);
void dect_phy_api_scheduler_th_stale_tx_cancel(uint32_t receiver_long_rd_id);

void dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle(
	uint32_t handle, uint8_t *new_encoded_payload_pdu, uint16_t size);

void dect_phy_api_scheduler_list_item_sched_config_frame_time_update_by_phy_op_handle(
	uint32_t handle, int64_t frame_time_diff);

/* Moves the queued occurrences of the items with handles in the range by shift modem ticks:
 * the frame time, the start of the interval period and the start time of an RSSI item.
 * Occurrences already in the modem keep their time. The move is checked first and nothing
 * changes when any matching item would be, before or after the move, earlier than not_before
 * (-EBUSY) or the move would wrap the time (-ERANGE). With apply false only the check is
 * made. Returns the number of matching items, or a negative error.
 */
int dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
	uint32_t range_start, uint32_t range_end, int64_t shift, uint64_t not_before, bool apply);

/* Moves queued items to another channel; RSSI items also get the new carrier. Occurrences
 * already submitted to the modem keep their channel. Returns the number of updated items and
 * stores the earliest queued frame time of them, or UINT64_MAX when none was queued.
 */
int dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
	uint32_t handle, uint16_t channel, uint64_t *frame_time_out);
int dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range(
	uint32_t range_start, uint32_t range_end, uint16_t channel, uint64_t *frame_time_out);

void dect_phy_api_scheduler_list_delete_all_items(void); /* purge */

bool dect_phy_api_scheduler_list_is_empty(void);

/**************************************************************************************************/

/* Scheduler done list API */

bool dect_phy_api_scheduler_done_list_is_empty(void);

/**************************************************************************************************/

/* API to inform mdm operations */

int dect_phy_api_scheduler_mdm_op_completed(
	struct dect_phy_common_op_completed_params *params);

/**************************************************************************************************/

/* Scheduler control API */

int dect_phy_api_scheduler_suspend(void);
int dect_phy_api_scheduler_resume(void);

int dect_phy_api_scheduler_next_frame(void);

/**************************************************************************************************/

#endif /* DECT_PHY_API_SCHEDULER_H */
