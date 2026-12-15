/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log.h>

#include <dk_buttons_and_leds.h>

#include "dect_phy_common.h"

#include "dect_app_time.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_stats.h"
#include "dect_phy_mac_capture.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_common_rx.h"

#include "dect_phy_ctrl.h"

#include "dect_phy_api_scheduler_integration.h"
#include "dect_phy_api_scheduler.h"
#include "dect_common_utils.h"

LOG_MODULE_REGISTER(dect_phy_api_scheduler, LOG_LEVEL_INF);

/* Flow control thresholds */
#define DECT_FC_THRESHOLD_HIGH 18  /* Block new operations when this many are pending */
#define DECT_FC_THRESHOLD_LOW  12  /* Resume operations when count drops to this */

/* Dynamic max count thresholds and values */
#define DECT_DYNAMIC_MAX_COUNT_VERY_LOW_THRESHOLD  8  /* Threshold for very low load */
#define DECT_DYNAMIC_MAX_COUNT_VERY_LOW_VALUE      12 /* Max ops to send when very low load */
#define DECT_DYNAMIC_MAX_COUNT_LOW_VALUE           10 /* Max ops to send when low load */
#define DECT_DYNAMIC_MAX_COUNT_MEDIUM_VALUE        6  /* Max ops to send when medium load */
#define DECT_DYNAMIC_MAX_COUNT_HIGH_VALUE          3  /* Max ops to send when high load */
#define DECT_DYNAMIC_MAX_COUNT_CRITICAL_VALUE      1  /* Max ops to send when approaching mdm max */
#define DECT_DYNAMIC_MAX_COUNT_MODEM_MAX           31 /* Mdm max capacity for ongoing operations */
#define DECT_DYNAMIC_MAX_COUNT_CRITICAL_THRESHOLD  24 /* Threshold for critical load */

/* Flow control signal for external notification */
struct k_poll_signal scheduler_fc_signal;

/* Atomic counter for pending modem operations */
static atomic_t pending_mdm_op_count;

/* Atomic counter for items in done_list (used to optimize event raising to scheduler thread) */
static atomic_t done_list_item_count;

/* Internals */

/* Internal events to scheduler thread */
#define DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME			1
#define DECT_PHY_API_EVENT_SCHEDULER_OP_COMPLETED		2
#define DECT_PHY_API_EVENT_SCHEDULER_OP_LIST_PURGE		4
#define DECT_PHY_API_EVENT_SCHEDULER_OP_LIST_ITEM_RM_DEALLOC	5
#define DECT_PHY_API_EVENT_SCHEDULER_LED_TX_ON			6
#define DECT_PHY_API_EVENT_SCHEDULER_LED_TX_OFF			7
#define DECT_PHY_API_EVENT_SCHEDULER_OP_SUSPEND			8
#define DECT_PHY_API_EVENT_SCHEDULER_OP_RESUME			9
#define DECT_PHY_API_EVENT_SCHEDULER_TX_CANCEL_STALE		10

/* Bounded by modem operations in flight plus a few control events. */
#define DECT_PHY_API_SCHEDULER_EVENT_QUEUE_LEN 64

/* Event payloads are carried inline so that raising an event never allocates. */
struct dect_phy_api_scheduler_event {
	uint8_t id;
	/* Cycle counter when the event was queued, for the stall statistics */
	uint32_t put_cycles;
	union {
		struct dect_phy_common_op_completed_params op_completed;
		uint32_t phy_handle;
		uint32_t receiver_long_rd_id;
	};
};

/* Scheduler states */
enum dect_phy_api_scheduler_state {
	SCHEDULER_STATE_NORMAL = 0,
	SCHEDULER_STATE_SUSPENDED,
};

/* Scheduler data */
static struct dect_phy_api_scheduler_data {
	enum dect_phy_api_scheduler_state state;
} scheduler_data;

/* Avoid sending a non-urgent modem IPC while an already-submitted operation is
 * inside its startup and LBT launch window: handling a new IPC inside the last
 * ~1.5 ms before an in-flight LBT TX starts can cause ERR_OP_START_TIME_LATE
 * in the modem even when the operation was submitted well ahead of time. Keep
 * the base window tight (1800 us + 250 us) so back-to-back SA burst PDUs still
 * leave open IPC gaps, and add 1000 us only when the queued TX performs
 * dispatch-time payload preparation (e.g. Mode 1 beacon encoding ~600-800 us).
 */
#define DECT_SCHED_INFLIGHT_LAUNCH_URGENT_MS   5U
#define DECT_SCHED_INFLIGHT_LAUNCH_BEFORE_US   1800U
#define DECT_SCHED_INFLIGHT_LAUNCH_PREPARE_US  1000U
#define DECT_SCHED_INFLIGHT_LAUNCH_AFTER_US    250U
#define DECT_SCHED_INFLIGHT_LAUNCH_MARGIN_US   100U
#define DECT_SCHED_INFLIGHT_LAUNCH_MAX_WAIT_US 3200U

/* Completion bookkeeping for one operation accepted by radio resource admission. A combined
 * TX/RX operation uses one record for both modem completions.
 */
struct dect_phy_api_scheduler_inflight {
	sys_dnode_t dnode;
	uint64_t frame_time;
	uint64_t radio_cookie;
	uint64_t radio_submit_time;
	dect_phy_api_scheduler_op_completed_callback_t cb_op_completed;
	void (*cb_radio_retire)(uint64_t cookie);
	uint32_t phy_op_handle;
	uint32_t radio_rx_handle;
	uint32_t scheduler_generation;
	uint32_t receiver_long_rd_id;
	uint32_t security_epoch;
	bool radio_tx_completed;
	bool radio_rx_completed;
	bool radio_lbt_tx;
};

/* One record per modem operation in flight; dispatch waits when the pool is empty. */
#define DECT_PHY_API_SCHEDULER_INFLIGHT_MAX (DECT_DYNAMIC_MAX_COUNT_MODEM_MAX + 1)

K_MEM_SLAB_DEFINE_STATIC(inflight_slab, sizeof(struct dect_phy_api_scheduler_inflight),
			 DECT_PHY_API_SCHEDULER_INFLIGHT_MAX, 8);

/* Scheduler lists */
static sys_dlist_t to_be_sheduled_list;
static sys_dlist_t done_sheduled_list;

K_MUTEX_DEFINE(to_be_sheduled_list_mutex);
K_MSGQ_DEFINE(dect_phy_api_scheduler_op_event_msgq, sizeof(struct dect_phy_api_scheduler_event),
	      DECT_PHY_API_SCHEDULER_EVENT_QUEUE_LEN, 8);

/* Private function prototypes */

static int dect_phy_api_scheduler_raise_event(uint16_t event_id);
static int dect_phy_api_scheduler_event_put(struct dect_phy_api_scheduler_event *event);

static void dect_phy_api_scheduler_timer_handler(struct k_timer *timer_id);
#if defined(CONFIG_DK_LIBRARY)
static void dect_phy_api_scheduler_led_off_timer_handler(struct k_timer *timer_id);
#endif

static bool dect_phy_api_scheduler_list_remove_from_tail(void);
static void dect_phy_api_scheduler_list_purge(void);

static struct dect_phy_api_scheduler_inflight *
dect_phy_api_scheduler_done_list_item_find_by_phy_handle(uint32_t handle);
static void dect_phy_api_scheduler_done_list_item_remove_n_dealloc_by_item(
	struct dect_phy_api_scheduler_inflight *record);
static void dect_phy_api_scheduler_done_list_purge(void);

static void dect_phy_api_scheduler_th_handler(void);
static void dect_phy_api_scheduler_core_tick_th_schedule_next_frame(void);
static int
dect_phy_api_scheduler_core_mdm_phy_op(struct dect_phy_api_scheduler_list_item *list_item,
				       uint64_t op_start_time,
				       struct dect_phy_api_scheduler_inflight **radio_item);

/**************************************************************************************************/

static int dect_phy_api_scheduler_event_put(struct dect_phy_api_scheduler_event *event)
{
	event->put_cycles = k_cycle_get_32();
	if (k_msgq_put(&dect_phy_api_scheduler_op_event_msgq, event, K_NO_WAIT)) {
		dect_mac_error("Scheduler event queue full, event %d dropped", event->id);
		return -ENOBUFS;
	}
	return 0;
}

static int dect_phy_api_scheduler_raise_event(uint16_t event_id)
{
	struct dect_phy_api_scheduler_event event = {
		.id = event_id,
	};

	return dect_phy_api_scheduler_event_put(&event);
}

/**************************************************************************************************/

K_TIMER_DEFINE(scheduler_timer, dect_phy_api_scheduler_timer_handler, NULL);

static void dect_phy_api_scheduler_timer_handler(struct k_timer *timer_id)
{
	dect_phy_api_scheduler_raise_event(DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME);
}

/**************************************************************************************************/

/* Timing of the scheduler thread, for the statistics of late dispatches. Only the scheduler
 * thread uses it.
 */
static struct {
	struct dect_phy_mac_stats_sched_context context;
	uint32_t pass_start_cycles;
	uint32_t previous_end_cycles;
	bool previous_end_valid;
	enum dect_phy_mac_stats_sched_deferral pass_deferral;
} sched_diag;

static uint32_t sched_diag_us_since(uint32_t cycles)
{
	return k_cyc_to_us_floor32(k_cycle_get_32() - cycles);
}

static void sched_diag_event_begin(const struct dect_phy_api_scheduler_event *event,
				   uint32_t start_cycles)
{
	struct dect_phy_mac_stats_sched_context *ctx = &sched_diag.context;

	/* The previous event fields of the context keep their values from the end of it. */
	ctx->event_wait_us = k_cyc_to_us_floor32(start_cycles - event->put_cycles);
	ctx->previous_end_ago_us = sched_diag.previous_end_valid ?
		k_cyc_to_us_floor32(start_cycles - sched_diag.previous_end_cycles) : 0;
	ctx->list_lock_wait_us = 0;
	ctx->pass_us = 0;
	ctx->modem_submit_max_us = 0;
	sched_diag.pass_start_cycles = start_cycles;
	sched_diag.pass_deferral = DECT_PHY_MAC_STATS_SCHED_DEFERRAL_NONE;
	dect_phy_mac_stats_sched_span(DECT_PHY_MAC_STATS_SCHED_SPAN_EVENT_WAIT, ctx->event_wait_us);
}

static void sched_diag_event_end(uint8_t event_id, uint32_t start_cycles)
{
	struct dect_phy_mac_stats_sched_context *ctx = &sched_diag.context;
	uint32_t duration_us = sched_diag_us_since(start_cycles);

	dect_phy_mac_stats_sched_span(event_id == DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME ?
				      DECT_PHY_MAC_STATS_SCHED_SPAN_PASS :
				      DECT_PHY_MAC_STATS_SCHED_SPAN_OTHER_EVENT, duration_us);
	ctx->previous_event_id = event_id;
	ctx->previous_event_us = duration_us;
	if (event_id == DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME) {
		ctx->previous_deferral = sched_diag.pass_deferral;
	}
	sched_diag.previous_end_cycles = k_cycle_get_32();
	sched_diag.previous_end_valid = true;
}

static void sched_diag_deferred(enum dect_phy_mac_stats_sched_deferral reason)
{
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)) {
		sched_diag.pass_deferral = reason;
		dect_phy_mac_stats_sched_deferred(reason);
	}
}

/**************************************************************************************************/

#if defined(CONFIG_DK_LIBRARY)
static void dect_phy_api_scheduler_led_off_timer_handler(struct k_timer *timer_id);

K_TIMER_DEFINE(scheduler_led_off_timer, dect_phy_api_scheduler_led_off_timer_handler, NULL);

static void dect_phy_api_scheduler_led_off_timer_handler(struct k_timer *timer_id)
{
	dect_phy_api_scheduler_raise_event(DECT_PHY_API_EVENT_SCHEDULER_LED_TX_OFF);
}
#endif

/**************************************************************************************************/

/* Scheduler list */

/* Completion copies never own TX payload or a one-shot reservation. */
static bool dect_phy_api_scheduler_list_remove_from_tail(void)
{
	sys_dnode_t *node; /* list item */
	struct dect_phy_api_scheduler_list_item *list_item;
	bool return_value = false;

	if (sys_dlist_is_empty(&to_be_sheduled_list)) {
		return_value = false;
		goto exit;
	}

	return_value = true;
	node = sys_dlist_peek_tail(&to_be_sheduled_list);

	list_item = CONTAINER_OF(node, struct dect_phy_api_scheduler_list_item, dnode);
	__ASSERT_NO_MSG(node != NULL && list_item != NULL);
	sys_dlist_remove(node);
	dect_phy_api_scheduler_list_item_dealloc(list_item);

exit:
	return return_value;
}

bool dect_phy_api_scheduler_list_is_empty(void)
{
	return sys_dlist_is_empty(&to_be_sheduled_list);
}

static void dect_phy_api_scheduler_list_purge(void)
{
	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	while (dect_phy_api_scheduler_list_remove_from_tail()) {
	}
	sys_dlist_init(&to_be_sheduled_list);
	__ASSERT_NO_MSG(sys_dlist_is_empty(&to_be_sheduled_list));

	k_mutex_unlock(&to_be_sheduled_list_mutex);
}

void dect_phy_api_scheduler_list_delete_all_items(void)
{
	dect_phy_api_scheduler_raise_event(DECT_PHY_API_EVENT_SCHEDULER_OP_LIST_PURGE);
}

bool dect_phy_api_scheduler_list_item_remove_by_item(struct dect_phy_api_scheduler_list_item *item)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	bool found = false;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		if (iterator == item) {
			found = true;
			break;
		}
	}

	if (!found) {
		k_mutex_unlock(&to_be_sheduled_list_mutex);
		return false;
	}
	sys_dlist_remove(&item->dnode);
	k_mutex_unlock(&to_be_sheduled_list_mutex);

	return true;
}

struct dect_phy_api_scheduler_list_item *
dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(uint32_t handle)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	bool found = false;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		if (iterator->phy_op_handle == handle) {
			found = true;
			break;
		}
	}

	if (found) {
		sys_dlist_remove(&iterator->dnode);
	} else {
		iterator = NULL;
	}
	k_mutex_unlock(&to_be_sheduled_list_mutex);
	return iterator;
}

bool dect_phy_api_scheduler_list_item_running_by_phy_op_handle(uint32_t handle)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	bool found = false;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		if (iterator->phy_op_handle == handle) {
			found = true;
			break;
		}
	}

	k_mutex_unlock(&to_be_sheduled_list_mutex);
	return found;
}

void dect_phy_api_scheduler_th_list_item_remove_dealloc_by_phy_op_handle(uint32_t handle)
{
	struct dect_phy_api_scheduler_event event = {
		.id = DECT_PHY_API_EVENT_SCHEDULER_OP_LIST_ITEM_RM_DEALLOC,
		.phy_handle = handle,
	};

	(void)dect_phy_api_scheduler_event_put(&event);
}

void dect_phy_api_scheduler_th_stale_tx_cancel(uint32_t receiver_long_rd_id)
{
	struct dect_phy_api_scheduler_event event = {
		.id = DECT_PHY_API_EVENT_SCHEDULER_TX_CANCEL_STALE,
		.receiver_long_rd_id = receiver_long_rd_id,
	};

	(void)dect_phy_api_scheduler_event_put(&event);
}

static void dect_phy_api_scheduler_stale_tx_cancel(uint32_t receiver_long_rd_id)
{
	uint32_t current_epoch = dect_phy_mac_security_epoch_get(receiver_long_rd_id);
	struct dect_phy_api_scheduler_list_item *item, *safe_item;
	struct dect_phy_api_scheduler_inflight *record;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER_SAFE(&to_be_sheduled_list, item, safe_item, dnode) {
		struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;

		if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(item->priority) &&
		    conf->security_epoch &&
		    conf->address_info.receiver_long_rd_id == receiver_long_rd_id &&
		    conf->security_epoch != current_epoch) {
			sys_dlist_remove(&item->dnode);
			dect_phy_api_scheduler_list_item_dealloc(item);
		}
	}
	k_mutex_unlock(&to_be_sheduled_list_mutex);

	SYS_DLIST_FOR_EACH_CONTAINER(&done_sheduled_list, record, dnode) {
		if (record->security_epoch &&
		    record->receiver_long_rd_id == receiver_long_rd_id &&
		    record->security_epoch != current_epoch) {
			(void)nrf_modem_dect_phy_cancel(record->phy_op_handle);
			record->security_epoch = 0;
		}
	}
}

void dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(uint32_t handle)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;

	iterator = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(handle);
	dect_phy_api_scheduler_list_item_dealloc(iterator);
}

void dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_range(uint32_t range_start,
									    uint32_t range_end)
{
	for (int i = range_start; i <= range_end; i++) {
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(i);
	}
}

void dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle(
	uint32_t handle, uint8_t *new_encoded_payload_pdu, uint16_t size)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	bool found = false;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		if (iterator->phy_op_handle == handle &&
		    DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(iterator->priority)) {
			found = true;
			break;
		}
	}

	if (found) {
		if (size <= iterator->sched_config.tx.payload_buffer_capacity &&
		    iterator->sched_config.tx.encoded_payload_pdu != NULL) {
			memcpy(iterator->sched_config.tx.encoded_payload_pdu,
			       new_encoded_payload_pdu, size);
		} else {
			dect_mac_error("(%s): cannot update pdu: input size too big: %d (max %zu)",
				   (__func__), size,
				   iterator->sched_config.tx.payload_buffer_capacity);
		}
	} else {
		dect_mac_error("(%s): cannot update pdu: item handle id %d not found", (__func__),
			   handle);
	}
	k_mutex_unlock(&to_be_sheduled_list_mutex);
}

void dect_phy_api_scheduler_list_item_sched_config_frame_time_update_by_phy_op_handle(
	uint32_t handle, int64_t frame_time_diff)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	bool found = false;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		if (iterator->phy_op_handle == handle) {
			found = true;
			break;
		}
	}

	if (found) {
		iterator->sched_config.frame_time += (frame_time_diff);
	}
	k_mutex_unlock(&to_be_sheduled_list_mutex);
}

int dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
	uint32_t range_start, uint32_t range_end, int64_t shift, uint64_t not_before, bool apply)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	int count = 0;
	int ret = 0;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		uint64_t frame_time = iterator->sched_config.frame_time;
		uint64_t moved;

		if (iterator->phy_op_handle < range_start || iterator->phy_op_handle > range_end) {
			continue;
		}
		if ((shift < 0 && (uint64_t)(-(shift + 1)) + 1 > frame_time) ||
		    (shift > 0 && (uint64_t)shift > UINT64_MAX - frame_time)) {
			ret = -ERANGE;
			break;
		}
		moved = shift < 0 ? frame_time - ((uint64_t)(-(shift + 1)) + 1) :
				    frame_time + (uint64_t)shift;
		if (MIN(frame_time, moved) < not_before) {
			ret = -EBUSY;
			break;
		}
		count++;
	}
	if (!ret && apply) {
		SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
			struct dect_phy_api_scheduler_list_item_config *conf =
				&iterator->sched_config;

			if (iterator->phy_op_handle < range_start ||
			    iterator->phy_op_handle > range_end) {
				continue;
			}
			conf->frame_time += (uint64_t)shift;
			if (conf->interval_period_mdm_ticks) {
				conf->interval_period_start += (uint64_t)shift;
			}
			if (iterator->priority == DECT_PRIORITY1_RX_RSSI) {
				conf->rssi.rssi_op_params.start_time += (uint64_t)shift;
			}
		}
	}
	k_mutex_unlock(&to_be_sheduled_list_mutex);
	return ret ? ret : count;
}

int dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range(
	uint32_t range_start, uint32_t range_end, uint16_t channel, uint64_t *frame_time_out)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	uint64_t earliest = UINT64_MAX;
	int count = 0;

	k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		if (iterator->phy_op_handle < range_start || iterator->phy_op_handle > range_end) {
			continue;
		}
		iterator->sched_config.channel = channel;
		if (iterator->priority == DECT_PRIORITY1_RX_RSSI) {
			iterator->sched_config.rssi.rssi_op_params.carrier = channel;
		}
		earliest = MIN(earliest, iterator->sched_config.frame_time);
		count++;
	}
	k_mutex_unlock(&to_be_sheduled_list_mutex);
	if (frame_time_out) {
		*frame_time_out = earliest;
	}
	return count;
}

int dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
	uint32_t handle, uint16_t channel, uint64_t *frame_time_out)
{
	return dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range(
		handle, handle, channel, frame_time_out);
}

static uint64_t dect_phy_api_scheduler_interval_window_align(
	const struct dect_phy_api_scheduler_list_item_config *conf, uint64_t frame_time)
{
	uint64_t offset;

	if (!conf->interval_period_mdm_ticks || frame_time < conf->interval_period_start) {
		return frame_time;
	}
	offset = (frame_time - conf->interval_period_start) % conf->interval_period_mdm_ticks;
	if (offset > conf->interval_window_mdm_ticks) {
		frame_time += conf->interval_period_mdm_ticks - offset;
	}
	return frame_time;
}

/* True when a requeued item now precedes the item the list iteration visits next. */
static bool dect_phy_api_scheduler_requeued_before(struct dect_phy_api_scheduler_list_item *item,
						   struct dect_phy_api_scheduler_list_item *next)
{
	sys_dnode_t *node = &item->dnode;

	if (next == NULL) {
		return true;
	}
	while ((node = sys_dlist_peek_next(&to_be_sheduled_list, node)) != NULL) {
		if (node == &next->dnode) {
			return true;
		}
	}
	return false;
}

/* A TX payload encoded before scheduling keeps only its encoded size while queued */
static void dect_phy_api_scheduler_tx_payload_trim(struct dect_phy_api_scheduler_list_item *item)
{
	struct dect_phy_api_scheduler_list_item_config_tx *tx = &item->sched_config.tx;

	if (!DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(item->priority) ||
	    tx->cb_payload_prepare != NULL || tx->encoded_payload_pdu == NULL ||
	    tx->encoded_payload_pdu_size == 0 ||
	    tx->encoded_payload_pdu_size >= tx->payload_buffer_capacity) {
		return;
	}
	tx->encoded_payload_pdu =
		dect_phy_mac_mem_shrink(tx->encoded_payload_pdu, tx->encoded_payload_pdu_size);
	tx->payload_buffer_capacity = tx->encoded_payload_pdu_size;
}

/* Reports an operation that overlaps with a queued one. A dropped operation is counted. The
 * message tells which operations collide and by how much, and is rate limited because a stall
 * of the radio timeline repeats it for every occurrence of a repeating operation.
 */
static void scheduler_overlap_report(bool dropped,
				     const struct dect_phy_api_scheduler_list_item *new_item,
				     uint64_t new_start, uint64_t new_end,
				     const struct dect_phy_api_scheduler_list_item *current,
				     uint64_t current_start, uint64_t current_end)
{
	uint32_t suppressed;

	if (dropped) {
		dect_phy_mac_stats_count(DECT_PHY_MAC_STATS_SCHED_OVERLAP);
	}
	if (!dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_SCHED_OVERLAP, &suppressed)) {
		return;
	}
	if (suppressed) {
		dect_mac_warn("Scheduler: %u similar overlaps were not logged", suppressed);
	}
	dect_mac_warn("Scheduler: new %s (handle %d) %s: it starts %lld us after and ends %lld us "
		      "after the start and end of %s (handle %d)",
		      dect_phy_mac_stats_handle_name(new_item->phy_op_handle),
		      new_item->phy_op_handle,
		      dropped ? "is dropped, overlapping" : "is queued, overlapping",
		      ((int64_t)new_start - (int64_t)current_start) * 1000 /
			      NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ,
		      ((int64_t)new_end - (int64_t)current_end) * 1000 /
			      NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ,
		      dect_phy_mac_stats_handle_name(current->phy_op_handle),
		      current->phy_op_handle);
}

/* Reports an overlap found by dect_phy_api_scheduler_list_item_add() with its local variables */
#define SCHEDULER_OVERLAP_REPORT(dropped)                                                          \
	scheduler_overlap_report(dropped, new_list_item, new_start_time, new_end_time, iterator,   \
				 list_start_time, list_end_time)

/* Queue ordering only: global airtime is already reserved or will be claimed at dispatch. */
struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_add(
	struct dect_phy_api_scheduler_list_item *new_list_item)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	uint32_t scheduler_offset = dect_phy_ctrl_modem_latency_min_margin_between_ops_get();

	if (new_list_item == NULL) {
		return NULL;
	}
	dect_phy_api_scheduler_tx_payload_trim(new_list_item);

	const uint64_t new_frame_time = new_list_item->sched_config.frame_time;
	const uint64_t next_frame_time = new_frame_time + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t new_op_start_offset = new_list_item->sched_config.subslot_used
						? (new_list_item->sched_config.start_subslot *
							DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS)
						: (new_list_item->sched_config.start_slot *
							DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	const uint64_t new_start_time = new_frame_time + new_op_start_offset;
	const uint64_t new_length_mdm_ticks =
		(new_list_item->sched_config.subslot_used)
			? (new_list_item->sched_config.length_subslots *
				DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS)
			: (new_list_item->sched_config.length_slots *
				DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	const uint64_t new_duration = (new_list_item->sched_config.duration > 0)
					? new_list_item->sched_config.duration
						: new_length_mdm_ticks;
	const dect_phy_api_scheduling_priority_t entry_prio = new_list_item->priority;
	const uint64_t new_end_time = new_start_time + new_duration + scheduler_offset;
	const bool windowed = new_list_item->sched_config.interval_period_mdm_ticks != 0;

	if (new_list_item->priority != DECT_PRIORITY0_FORCE_TX) {
		/* RX and RSSI duration can fill or exceed a frame. */
		if (!DECT_PHY_API_SCHEDULER_PRIORITY_IS_RX(new_list_item->priority) &&
		    new_list_item->priority != DECT_PRIORITY1_RX_RSSI &&
		    new_end_time >= next_frame_time) {
			/* Note: this restriction is a DeSH specific.
			 * According to MAC spec:
			 * TX to RACH resource can be over frame boundaries,
			 * they just need to fit into the RACH resource.
			 */
			dect_mac_error(
				"(%s): new list item (handle %d, end_time %llu) cannot fit into "
				"a frame (next_frame_time %llu)",
				(__func__), new_list_item->phy_op_handle, new_end_time,
				next_frame_time);
			return NULL;
		}
	}

	if (k_mutex_lock(&to_be_sheduled_list_mutex, K_SECONDS(1)) == 0) {
	} else {
		dect_mac_warn("warn: to_be_sheduled_list_mutex was locked?!\n");
	}

	bool list_was_empty_at_entry = dect_phy_api_scheduler_list_is_empty();

	SYS_DLIST_FOR_EACH_CONTAINER(&to_be_sheduled_list, iterator, dnode) {
		const uint64_t list_frame_time = iterator->sched_config.frame_time;
		const uint64_t list_op_start_offset =
			iterator->sched_config.subslot_used
				? (iterator->sched_config.start_subslot *
				   DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS)
				: (iterator->sched_config.start_slot *
				   DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);

		const uint64_t list_start_time = list_frame_time + list_op_start_offset;
		const uint64_t list_length_mdm_ticks =
			(iterator->sched_config.subslot_used)
				? (iterator->sched_config.length_subslots *
				   DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS)
				: (iterator->sched_config.length_slots *
				   DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
		const uint64_t list_duration = (iterator->sched_config.duration > 0)
						       ? iterator->sched_config.duration
						       : list_length_mdm_ticks;
		const uint64_t list_end_time = list_frame_time + list_duration + scheduler_offset;

		if (new_frame_time < list_frame_time) {
			/* Not starting in same frame */
			if (list_start_time <= new_end_time && list_end_time >= new_start_time) {
				/* Not starting in same frame but with RX we could have over frame
				 * duration and this seems to be overlapping -> insert new one only
				 * if prio allows and if allows, probably either one id failing in
				 * mdm.
				 */
				if (windowed && entry_prio >= iterator->priority) {
					/* Queue after it, as a preinstalled occurrence would be */
					continue;
				}
				if (entry_prio >= iterator->priority) {
					SCHEDULER_OVERLAP_REPORT(true);
					new_list_item = NULL;
					goto exit;
				} else {
					/* Do not print warnings if wanted as we know that there
					 * most probably are collisions
					 */
					if (!new_list_item->silent_fail) {
						SCHEDULER_OVERLAP_REPORT(false);
					}
				}
			}
			sys_dlist_insert(&iterator->dnode, &new_list_item->dnode);
			goto exit;
		} else if (new_frame_time == list_frame_time) {
			/* Trying to fit in same frame, check if overlapping */
			if (list_start_time <= new_end_time && list_end_time >= new_start_time) {
				/* Overlapping */
				if (windowed && entry_prio >= iterator->priority) {
					continue;
				}
				if (entry_prio >= iterator->priority) {
					SCHEDULER_OVERLAP_REPORT(true);
					new_list_item = NULL;
					goto exit;
				} else {
					/* Do not print warnings if wanted as we know that there
					 * most probably are collisions
					 */
					if (!new_list_item->silent_fail) {
						SCHEDULER_OVERLAP_REPORT(false);
					}
					/* Overlapping and priority item: insert before the list
					 * item
					 */
					sys_dlist_insert(&iterator->dnode, &new_list_item->dnode);
					goto exit;
				}
			}

			/* Check where to insert according to start_time */
			if (new_start_time < list_start_time) {
				/* Insert before the current list item */
				sys_dlist_insert(&iterator->dnode, &new_list_item->dnode);
				goto exit;
			}

			/* Insert after the current list item - check next item's start_time */
			sys_dnode_t *next =
				sys_dlist_peek_next(&to_be_sheduled_list, &iterator->dnode);

			if (!next) {
				/* No next item - append at end */
				break;
			}

			struct dect_phy_api_scheduler_list_item *next_item =
				CONTAINER_OF(next, struct dect_phy_api_scheduler_list_item, dnode);
			const uint64_t next_frame_time = next_item->sched_config.frame_time;

			/* Check if we should insert before next item */
			bool insert_before_next = false;

			if (next_frame_time != new_frame_time) {
				/* Next item is in a different frame - insert before it */
				insert_before_next = true;
			} else {
				/* Next item is in the same frame - check start_time */
				const uint64_t next_op_start_offset =
					next_item->sched_config.subslot_used ?
						(next_item->sched_config.start_subslot *
						 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS) :
						(next_item->sched_config.start_slot *
						 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
				const uint64_t next_start_time =
					next_frame_time + next_op_start_offset;

				if (new_start_time < next_start_time) {
					/* Insert between current and next item */
					insert_before_next = true;
				}
			}

			if (insert_before_next) {
				sys_dlist_insert(next, &new_list_item->dnode);
				goto exit;
			}
			/* Otherwise, continue iteration to find the right position */
		} else if (new_frame_time > list_frame_time) {
			/* New item is in a later frame - continue to find insertion point */
			/* Not starting in same frame: check still overlappings */
			if (list_start_time <= new_end_time && list_end_time >= new_start_time) {
				/* Overlapping
				 * -> insert new one only if prio allows and if allows, probably
				 * either one id failing in mdm.
				 */
				if (windowed && entry_prio >= iterator->priority) {
					continue;
				}
				if (entry_prio >= iterator->priority) {
					SCHEDULER_OVERLAP_REPORT(true);
					new_list_item = NULL;
					goto exit;
				} else {
					/* Do not print warnings if wanted as we know that there
					 * most probably are collisions
					 */
					if (!new_list_item->silent_fail) {
						SCHEDULER_OVERLAP_REPORT(false);
					}
				}
				sys_dlist_insert(&iterator->dnode, &new_list_item->dnode);
				goto exit;
			}
		}
	}
	sys_dlist_append(&to_be_sheduled_list, &new_list_item->dnode);

exit:
	k_mutex_unlock(&to_be_sheduled_list_mutex);

	/* Do not spend short-notice operations' submission margin on the batching timer. */
	if (list_was_empty_at_entry ||
	    (new_list_item != NULL &&
	     (entry_prio == DECT_PRIORITY0_FORCE_TX || entry_prio == DECT_PRIORITY0_FORCE_RX))) {
		dect_phy_api_scheduler_next_frame();
	} else {
		k_timer_start(&scheduler_timer, K_MSEC(5), K_NO_WAIT);
	}

	return new_list_item;
}
#undef SCHEDULER_OVERLAP_REPORT

struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_alloc_tx_element(
	struct dect_phy_api_scheduler_list_item_config **item_conf)
{
	struct dect_phy_api_scheduler_list_item *p_elem =
		dect_phy_mac_mem_calloc(1, sizeof(struct dect_phy_api_scheduler_list_item));

	if (p_elem == NULL) {
		return NULL;
	}
	uint8_t *payload = dect_phy_mac_mem_calloc(DECT_DATA_MAX_LEN, sizeof(uint8_t));

	if (!payload) {
		dect_phy_mac_mem_free(p_elem);
		return NULL;
	}

	p_elem->priority = DECT_PRIORITY1_TX;
	p_elem->silent_fail = false;
	p_elem->sched_config.tx.encoded_payload_pdu = payload;
	p_elem->sched_config.tx.payload_buffer_capacity = DECT_DATA_MAX_LEN;
	*item_conf = &p_elem->sched_config;

	return p_elem;
}

struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_alloc_rx_element(
	struct dect_phy_api_scheduler_list_item_config **item_conf)
{
	struct dect_phy_api_scheduler_list_item *p_elem =
		dect_phy_mac_mem_calloc(1, sizeof(struct dect_phy_api_scheduler_list_item));

	if (p_elem == NULL) {
		printk("%s: cannot allocate memory for scheduler list item\n", (__func__));
		return NULL;
	}
	p_elem->priority = DECT_PRIORITY_LOWEST_RX;
	p_elem->silent_fail = false;
	*item_conf = &p_elem->sched_config;

	return p_elem;
}

struct dect_phy_api_scheduler_list_item *dect_phy_api_scheduler_list_item_alloc_rssi_element(
	struct dect_phy_api_scheduler_list_item_config **item_conf)
{
	struct dect_phy_api_scheduler_list_item *p_elem =
		dect_phy_mac_mem_calloc(1, sizeof(struct dect_phy_api_scheduler_list_item));

	if (p_elem == NULL) {
		printk("%s: cannot allocate memory for scheduler list item\n", (__func__));
		return NULL;
	}
	p_elem->priority = DECT_PRIORITY1_RX_RSSI;
	p_elem->silent_fail = false;
	*item_conf = &p_elem->sched_config;

	return p_elem;
}

void dect_phy_api_scheduler_list_item_dealloc(struct dect_phy_api_scheduler_list_item *list_item)
{
	if (list_item != NULL) {
		if (list_item->sched_config.cb_radio_release) {
			list_item->sched_config.cb_radio_release(
				list_item->sched_config.radio_reservation);
		}
		if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority) &&
		    list_item->sched_config.tx.encoded_payload_pdu != NULL) {
			dect_phy_mac_mem_free(list_item->sched_config.tx.encoded_payload_pdu);
		}
		dect_phy_mac_mem_free(list_item);
	}
}

/**************************************************************************************************/

/* Scheduler done list (i.e. the operations that are sent to modem but not completed there yet) */
static void
dect_phy_api_scheduler_done_list_item_add(struct dect_phy_api_scheduler_inflight *record)
{
	sys_dlist_append(&done_sheduled_list, &record->dnode);
	atomic_inc(&done_list_item_count);
}

static void dect_phy_api_scheduler_done_list_item_remove_n_dealloc_by_item(
	struct dect_phy_api_scheduler_inflight *record)
{
	if (record != NULL) {
		sys_dlist_remove(&record->dnode);
		atomic_dec(&done_list_item_count);
		k_mem_slab_free(&inflight_slab, record);
	}
}

static void dect_phy_api_scheduler_done_list_purge(void)
{
	struct dect_phy_api_scheduler_inflight *record, *safe;

	SYS_DLIST_FOR_EACH_CONTAINER_SAFE(&done_sheduled_list, record, safe, dnode) {
		if (record->radio_cookie) {
			dect_mac_warn("Retaining accepted radio ownership for handle %u",
				  record->phy_op_handle);
			continue;
		}
		dect_phy_api_scheduler_done_list_item_remove_n_dealloc_by_item(record);
	}
}

/**************************************************************************************************/

bool dect_phy_api_scheduler_done_list_is_empty(void)
{
	return sys_dlist_is_empty(&done_sheduled_list);
}

static struct dect_phy_api_scheduler_inflight *
dect_phy_api_scheduler_done_list_item_find_by_phy_handle(uint32_t handle)
{
	struct dect_phy_api_scheduler_inflight *record;

	SYS_DLIST_FOR_EACH_CONTAINER(&done_sheduled_list, record, dnode) {
		if (record->phy_op_handle == handle ||
		    (record->radio_cookie && record->radio_rx_handle &&
		     record->radio_rx_handle == handle)) {
			return record;
		}
	}
	return NULL;
}

static void dect_phy_api_scheduler_done_list_mdm_op_complete(
	struct dect_phy_common_op_completed_params *params,
	struct dect_phy_api_scheduler_inflight *record)
{
	struct dect_phy_api_scheduler_inflight *found = record;
	bool radio_complete = true;

	if (!record) {
		found = dect_phy_api_scheduler_done_list_item_find_by_phy_handle(params->handle);
	}

	if (found) {
		if (!record && found->radio_cookie && params->time < found->radio_submit_time) {
			dect_mac_warn("Ignoring stale completion for owned handle %u",
				      params->handle);
			return;
		}
		if (found->radio_cookie && found->radio_rx_handle) {
			if (params->handle == found->radio_rx_handle) {
				found->radio_rx_completed = true;
			} else {
				found->radio_tx_completed = true;
			}
			radio_complete = found->radio_tx_completed && found->radio_rx_completed;
		}
		if (found->radio_cookie && radio_complete) {
			found->cb_radio_retire(found->radio_cookie);
			found->radio_cookie = 0;
		}
		if (found->cb_op_completed) {
			params->scheduler_generation = found->scheduler_generation;
			found->cb_op_completed(params, found->frame_time);
		}
	}
	if (!record && radio_complete) {
		dect_phy_api_scheduler_done_list_item_remove_n_dealloc_by_item(found);
	}
}

static uint32_t dect_phy_api_scheduler_inflight_launch_wait_us(uint64_t time_now,
							       bool late_payload)
{
	uint64_t guard_before = US_TO_MODEM_TICKS(DECT_SCHED_INFLIGHT_LAUNCH_BEFORE_US +
		(late_payload ? DECT_SCHED_INFLIGHT_LAUNCH_PREPARE_US : 0U));
	uint64_t guard_after = US_TO_MODEM_TICKS(DECT_SCHED_INFLIGHT_LAUNCH_AFTER_US);
	uint64_t defer_until = 0;
	struct dect_phy_api_scheduler_inflight *it;

	SYS_DLIST_FOR_EACH_CONTAINER(&done_sheduled_list, it, dnode) {
		if (!it->radio_lbt_tx) {
			continue;
		}
		uint64_t win_start = it->frame_time > guard_before ?
			it->frame_time - guard_before : 0;
		uint64_t win_end = it->frame_time + guard_after;

		if (time_now >= win_start && time_now < win_end) {
			defer_until = MAX(defer_until, win_end);
		}
	}
	if (defer_until <= time_now) {
		return 0;
	}
	uint64_t wait_us = ((defer_until - time_now) * 1000) /
				   NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ +
			   DECT_SCHED_INFLIGHT_LAUNCH_MARGIN_US;

	return MIN(wait_us, DECT_SCHED_INFLIGHT_LAUNCH_MAX_WAIT_US);
}

/* Completes an operation that never got an in-flight record. */
static void dect_phy_api_scheduler_list_item_op_complete(
	struct dect_phy_common_op_completed_params *params,
	const struct dect_phy_api_scheduler_list_item *item, uint64_t frame_time)
{
	if (item->sched_config.cb_op_completed) {
		params->scheduler_generation = item->sched_config.scheduler_generation;
		item->sched_config.cb_op_completed(params, frame_time);
	}
}

static void dect_phy_api_scheduler_submission_failed(
	struct dect_phy_common_op_completed_params *params,
	struct dect_phy_api_scheduler_inflight *record)
{
	record->radio_rx_handle = 0;
	dect_phy_api_scheduler_done_list_mdm_op_complete(params, record);
	dect_phy_api_scheduler_done_list_item_remove_n_dealloc_by_item(record);
}

/**************************************************************************************************/

int dect_phy_api_scheduler_suspend(void)
{
	return dect_phy_api_scheduler_raise_event(DECT_PHY_API_EVENT_SCHEDULER_OP_SUSPEND);
}

int dect_phy_api_scheduler_resume(void)
{
	return dect_phy_api_scheduler_raise_event(DECT_PHY_API_EVENT_SCHEDULER_OP_RESUME);
}

int dect_phy_api_scheduler_next_frame(void)
{
	return dect_phy_api_scheduler_raise_event(DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME);
}

/**************************************************************************************************/

int dect_phy_api_scheduler_mdm_op_completed(
	struct dect_phy_common_op_completed_params *params)
{
	/* Decrement pending operation count when operation completes */
	/* Use CAS to prevent counter from going negative (operations may bypass scheduler) */
	atomic_val_t old_val, new_val;
	int ret = 0;

	dect_phy_mac_stats_mdm_op_completed(params->handle);
	do {
		old_val = atomic_get(&pending_mdm_op_count);
		if (old_val == 0) {
			/* Counter already at 0 - don't decrement to prevent going negative */
			/* This can happen if operations bypass the scheduler */
			break;
		}
		new_val = old_val - 1;
	} while (!atomic_cas(&pending_mdm_op_count, old_val, new_val));

	/* Only raise event if there are items in done_list that need completion handling.
	 * This optimization avoids unnecessary message queue operations when
	 * no callbacks are registered
	 */
	if (atomic_get(&done_list_item_count) > 0) {
		struct dect_phy_api_scheduler_event event = {
			.id = DECT_PHY_API_EVENT_SCHEDULER_OP_COMPLETED,
			.op_completed = *params,
		};

		ret = dect_phy_api_scheduler_event_put(&event);
	}
	return ret;
}

/**************************************************************************************************/

/* Scheduler core logics */

struct scheduler_payload_context {
	dect_radio_resource_ctrl_payload_cb_t callback;
	void *context;
	uint64_t tx_start;
};

static int scheduler_payload_bind(uint8_t *buffer, size_t capacity, uint64_t start,
				  size_t *length, void *context)
{
	struct scheduler_payload_context *binding = context;

	return binding->callback(buffer, capacity, binding->tx_start, length, binding->context);
}

static int
dect_phy_api_scheduler_core_mdm_phy_op(struct dect_phy_api_scheduler_list_item *list_item,
				       uint64_t op_start_time,
				       struct dect_phy_api_scheduler_inflight **radio_item)
{
	int err = 0;
	uint16_t carrier = list_item->sched_config.channel;
	uint64_t rx_duration = list_item->sched_config.duration;

	*radio_item = NULL;
	if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_RX(list_item->priority)) {
		struct dect_phy_api_scheduler_list_item_config *conf = &list_item->sched_config;

		if (!rx_duration) {
			rx_duration = conf->subslot_used ?
				(uint64_t)conf->length_subslots *
					DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS :
				(uint64_t)conf->length_slots *
					DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
		}
		if (conf->cb_rx_duration_get) {
			uint32_t late_duration = conf->cb_rx_duration_get(
				list_item->phy_op_handle, conf->frame_time);

			if (late_duration) {
				rx_duration = late_duration;
			}
		}
		if (rx_duration > UINT32_MAX ||
		    (conf->cb_rx_duration_get && (!rx_duration || rx_duration == UINT32_MAX)) ||
		    rx_duration > UINT64_MAX - op_start_time) {
			LOG_ERR("Invalid late RX duration");
			return -ERANGE;
		}
	}

	if (scheduler_data.state == SCHEDULER_STATE_SUSPENDED) {
		/* Don't schedule to modem when suspended. Complete immediately. */
		err = -EAGAIN; /* We use this error value for this purpose */
	} else if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority) &&
		   list_item->sched_config.security_epoch &&
		   dect_phy_mac_security_epoch_get(
			   list_item->sched_config.address_info.receiver_long_rd_id) !=
			   list_item->sched_config.security_epoch) {
		/* Drop pre-encrypted TX from a previous security epoch before modem submission. */
		err = -ESTALE;
	} else {
		{
			struct dect_phy_api_scheduler_list_item_config *conf =
				&list_item->sched_config;
			uint64_t admission_start = op_start_time ?
				op_start_time : dect_app_modem_time_now();
			uint64_t duration = conf->subslot_used ?
				conf->length_subslots * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS :
				conf->length_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

			/* Ownership covers an entire transaction, not just its TX prefix. */
			if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority)) {
				if (!conf->cb_radio_prepare) {
					const struct dect_phy_ctrl_field_common *header =
						(const void *)&conf->tx.phy_header;

					duration = (uint64_t)(header->packet_length + 1) *
						(header->packet_length_type ?
						 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
						 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
				}
				if (conf->tx.phy_lbt_period > admission_start ||
				    conf->tx.phy_lbt_period > UINT64_MAX - duration) {
					LOG_ERR("Owned TX LBT duration overflow");
					return -ERANGE;
				}
				admission_start -= conf->tx.phy_lbt_period;
				duration += conf->tx.phy_lbt_period;
				if (conf->tx.combined_tx_rx_use) {
					if (conf->tx.combined_rx_op.start_time >
					    UINT64_MAX - duration ||
					    conf->tx.combined_rx_op.duration >
					    UINT64_MAX - duration -
						conf->tx.combined_rx_op.start_time) {
						dect_mac_error("Owned TX/RX duration overflow");
						return -ERANGE;
					}
					duration += conf->tx.combined_rx_op.start_time +
						    conf->tx.combined_rx_op.duration;
				} else if (conf->tx.harq_feedback_requested) {
					const struct dect_phy_settings *settings =
						dect_common_settings_ref_get();

					duration +=
						(uint64_t)(settings->harq
							.harq_feedback_rx_delay_subslot_count +
							settings->harq
							.harq_feedback_rx_subslot_count) *
						DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
				}
			} else if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_RX(list_item->priority)) {
				duration = rx_duration;
			} else if (list_item->priority == DECT_PRIORITY1_RX_RSSI) {
				admission_start = conf->rssi.rssi_op_params.start_time ?
					conf->rssi.rssi_op_params.start_time :
					dect_app_modem_time_now();
				carrier = conf->rssi.rssi_op_params.carrier;
				if (conf->rssi.rssi_op_params.handle != list_item->phy_op_handle) {
					LOG_ERR("RSSI operation and scheduler handles differ");
					return -EINVAL;
				}
				duration = (uint64_t)conf->rssi.rssi_op_params.duration *
					   DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
			} else {
				dect_mac_error(
					"Radio ownership unsupported for this operation type");
				return -ENOTSUP;
			}
			if (conf->cb_radio_prepare &&
			    (!conf->cb_radio_retire || !conf->radio_reservation)) {
				dect_mac_error("Incomplete radio ownership callbacks");
				return -EINVAL;
			}
			if (conf->cb_radio_release && conf->interval_mdm_ticks) {
				dect_mac_error("One-shot radio ownership cannot repeat");
				return -EINVAL;
			}
			/* Allocate completion bookkeeping before the modem can accept airtime. */
			struct dect_phy_api_scheduler_inflight *record;

			if (k_mem_slab_alloc(&inflight_slab, (void **)&record, K_NO_WAIT)) {
				dect_mac_error("No in-flight record for handle %u",
					       list_item->phy_op_handle);
				return -ENOMEM;
			}
			*record = (struct dect_phy_api_scheduler_inflight){
				.frame_time = conf->frame_time,
				.cb_op_completed = conf->cb_op_completed,
				.cb_radio_retire = conf->cb_radio_retire,
				.phy_op_handle = list_item->phy_op_handle,
				.scheduler_generation = conf->scheduler_generation,
				.receiver_long_rd_id = conf->address_info.receiver_long_rd_id,
				.security_epoch = conf->security_epoch,
			};
			if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority)) {
				if (conf->tx.combined_tx_rx_use) {
					record->radio_rx_handle = conf->tx.combined_rx_op.handle;
				} else if (conf->tx.harq_feedback_requested) {
					record->radio_rx_handle = DECT_HARQ_FEEDBACK_RX_HANDLE;
				}
			}
			if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority) &&
			    (conf->tx.combined_tx_rx_use || conf->tx.harq_feedback_requested) &&
			    (!record->radio_rx_handle ||
			     record->radio_rx_handle == list_item->phy_op_handle)) {
				k_mem_slab_free(&inflight_slab, record);
				dect_mac_error("Owned TX/RX requires distinct nonzero handles");
				return -EINVAL;
			}
			if (dect_phy_api_scheduler_done_list_item_find_by_phy_handle(
				    list_item->phy_op_handle) ||
			    (record->radio_rx_handle &&
			     dect_phy_api_scheduler_done_list_item_find_by_phy_handle(
				     record->radio_rx_handle))) {
				k_mem_slab_free(&inflight_slab, record);
				dect_mac_error("Handle %u already submitted",
					       list_item->phy_op_handle);
				return -EBUSY;
			}
			record->radio_submit_time = dect_app_modem_time_now();
			record->radio_lbt_tx =
				DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority) &&
				conf->tx.phy_lbt_period > 0;
			if (conf->cb_radio_prepare) {
				err = conf->cb_radio_prepare(conf->radio_reservation,
					list_item->phy_op_handle, admission_start, duration,
					carrier, &record->radio_cookie);
			} else {
				uint64_t transition =
					dect_phy_ctrl_modem_latency_min_margin_between_ops_get();
				struct dect_radio_resource_ctrl_window window = {
					.owner = {
						.role = DECT_RADIO_RESOURCE_CTRL_API,
						.link_id = list_item->phy_op_handle,
						.generation = conf->scheduler_generation ?
							conf->scheduler_generation : 1,
					},
					.start = admission_start,
					.duration = duration,
					.channel = carrier,
					.in_place = conf->radio_in_place,
				};

				if (transition > UINT32_MAX) {
					LOG_ERR("API radio transition allowance overflow");
					k_mem_slab_free(&inflight_slab, record);
					return -ERANGE;
				}
				window.after = transition;
				err = dect_radio_resource_ctrl_claim(
					&window, list_item->phy_op_handle, &record->radio_cookie);
				if (!err) {
					err = dect_radio_resource_ctrl_submitted(
						record->radio_cookie);
					if (err) {
						(void)dect_radio_resource_ctrl_cancel(
							record->radio_cookie);
					}
				}
				record->cb_radio_retire = dect_radio_resource_ctrl_retire;
			}
			if (err) {
				k_mem_slab_free(&inflight_slab, record);
				return err;
			}
			dect_phy_mac_stats_airtime(list_item->phy_op_handle, duration);
			dect_phy_api_scheduler_done_list_item_add(record);
			*radio_item = record;
		}
		if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(list_item->priority)) {
			union nrf_modem_dect_phy_hdr phy_header;
			static struct nrf_modem_dect_phy_tx_params tx_op;
			struct dect_phy_api_scheduler_list_item_config_tx *config =
				&list_item->sched_config.tx;

			if (config->cb_payload_prepare) {
				int block_size;
				uint64_t header_duration;

				if (config->header_type == DECT_PHY_HEADER_TYPE1) {
					struct dect_phy_header_type1_format0_t *header =
						(void *)&config->phy_header;

					block_size = header->packet_length_type ?
						dect_common_utils_slots_in_bytes(
							header->packet_length + 1, header->df_mcs) :
						dect_common_utils_subslots_in_bytes(
							header->packet_length + 1, header->df_mcs);
					header_duration = (uint64_t)(header->packet_length + 1) *
						(header->packet_length_type ?
						 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
						 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
				} else {
					struct dect_phy_header_type2_format1_t *header =
						(void *)&config->phy_header;

					block_size = header->packet_length_type ?
						dect_common_utils_slots_in_bytes(
							header->packet_length + 1, header->df_mcs) :
						dect_common_utils_subslots_in_bytes(
							header->packet_length + 1, header->df_mcs);
					header_duration = (uint64_t)(header->packet_length + 1) *
						(header->packet_length_type ?
						 DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
						 DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
				}
				uint64_t scheduled_duration = list_item->sched_config.subslot_used ?
					(uint64_t)list_item->sched_config.length_subslots *
						DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS :
					(uint64_t)list_item->sched_config.length_slots *
						DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

				if (block_size <= 0 || header_duration > scheduled_duration ||
				    !config->payload_buffer_capacity) {
					LOG_ERR("Invalid late payload transport block or capacity");
					return -EINVAL;
				}
				size_t capacity = MIN((size_t)block_size,
						     config->payload_buffer_capacity);
				size_t length;
				struct scheduler_payload_context binding = {
					.callback = config->cb_payload_prepare,
					.context = config->payload_context,
					.tx_start = op_start_time,
				};

				capacity = MIN(capacity, DECT_DATA_MAX_LEN);
				err = dect_radio_resource_ctrl_bind((*radio_item)->radio_cookie,
					scheduler_payload_bind, &binding,
					config->encoded_payload_pdu, capacity, &length);
				if (err) {
					return err;
				}
				config->encoded_payload_pdu_size = length;
			}

			tx_op.bs_cqi = NRF_MODEM_DECT_PHY_BS_CQI_NOT_USED;
			tx_op.carrier = carrier;
			tx_op.handle = list_item->phy_op_handle;
			tx_op.network_id = list_item->sched_config.address_info.network_id;
			tx_op.start_time = op_start_time;
			if (list_item->sched_config.tx.header_type == DECT_PHY_HEADER_TYPE1) {
				tx_op.phy_type = DECT_PHY_HEADER_TYPE1;
				memcpy(&phy_header.type_1, &list_item->sched_config.tx.phy_header,
				       sizeof(phy_header.type_1));
			} else {
				tx_op.phy_type = DECT_PHY_HEADER_TYPE2;
				memcpy(&phy_header.type_2, &list_item->sched_config.tx.phy_header,
				       sizeof(phy_header.type_2));
			}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
			dect_phy_ctrl_tx_power_limit(carrier, &phy_header);
#endif
			tx_op.phy_header = &phy_header;

			__ASSERT_NO_MSG(list_item->sched_config.tx.encoded_payload_pdu != NULL);

			tx_op.data_size = list_item->sched_config.tx.encoded_payload_pdu_size;
			tx_op.data = list_item->sched_config.tx.encoded_payload_pdu;
			tx_op.lbt_period = list_item->sched_config.tx.phy_lbt_period;
			tx_op.lbt_rssi_threshold_max =
				list_item->sched_config.tx.phy_lbt_rssi_threshold_max;

			uint32_t combined_rx_handle = 0;

			/* Also HARQ feedback RX is using combined tx_rx */
			if (list_item->sched_config.tx.combined_tx_rx_use ||
			    list_item->sched_config.tx.harq_feedback_requested) {
				struct nrf_modem_dect_phy_tx_rx_params tx_rx_param;
				struct nrf_modem_dect_phy_rx_params rx_op = {
					.rssi_interval = NRF_MODEM_DECT_PHY_RSSI_INTERVAL_OFF,
					.filter = {0},
				};

				/* HARQ */
				if (list_item->sched_config.tx.harq_feedback_requested &&
				    !list_item->sched_config.tx.combined_tx_rx_use) {
					/* For catching the HARQ feedback response from the peer:
					 * open the RX after sending like instructed in settings.
					 */
					struct dect_phy_settings *current_settings =
						dect_common_settings_ref_get();
					int32_t harq_rx_duration =
						current_settings->harq
							.harq_feedback_rx_subslot_count *
						DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
					uint64_t harq_rx_start_time =
						current_settings->harq
							.harq_feedback_rx_delay_subslot_count *
						DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

					rx_op.network_id =
						list_item->sched_config.address_info.network_id;
					rx_op.filter.is_short_network_id_used = true;
					rx_op.filter.short_network_id =
						(uint8_t)(list_item->sched_config.address_info
								  .network_id &
							  0xFF);
					rx_op.filter.receiver_identity =
						list_item->sched_config.address_info
							.transmitter_long_rd_id;

					rx_op.carrier = tx_op.carrier;
					rx_op.duration = harq_rx_duration;
					rx_op.handle = DECT_HARQ_FEEDBACK_RX_HANDLE;
					rx_op.mode = NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT;
					rx_op.link_id = NRF_MODEM_DECT_PHY_LINK_UNSPECIFIED;
					rx_op.rssi_level = 0;
					rx_op.start_time = harq_rx_start_time;

				} else {
					__ASSERT_NO_MSG(
						list_item->sched_config.tx.combined_tx_rx_use ==
						true);
					rx_op = list_item->sched_config.tx.combined_rx_op;
				}

				tx_rx_param.tx = tx_op;
				tx_rx_param.rx = rx_op;
				combined_rx_handle = rx_op.handle;

				/* Use combined tx_rx */
				err = nrf_modem_dect_phy_tx_rx(&tx_rx_param);
			} else {
				err = nrf_modem_dect_phy_tx(&tx_op);
			}
			if (err) {
				printk("(%s): nrf_modem_dect_phy_tx failed: err %d, handle %d\n",
				       (__func__), err, tx_op.handle);
				goto exit;
			} else {
				/* Operation successfully sent to modem - increment counter */
				bool combined = list_item->sched_config.tx.combined_tx_rx_use ||
					list_item->sched_config.tx.harq_feedback_requested;

				dect_phy_mac_capture_tx(&tx_op);
				dect_phy_mac_stats_mdm_op_submitted(tx_op.handle, tx_op.data_size);
				if (combined) {
					dect_phy_mac_stats_mdm_op_submitted(combined_rx_handle, 0);
				}

				atomic_add(&pending_mdm_op_count, combined ? 2 : 1);
#if defined(CONFIG_DK_LIBRARY)
				dect_phy_api_scheduler_raise_event(
					DECT_PHY_API_EVENT_SCHEDULER_LED_TX_ON);
#endif
			}
		} else if (list_item->priority == DECT_PRIORITY1_RX_RSSI) {
			struct nrf_modem_dect_phy_rssi_params rssi_params =
				list_item->sched_config.rssi.rssi_op_params;

			err = nrf_modem_dect_phy_rssi(&rssi_params);
			if (err) {
				dect_mac_error("(%s): nrf_modem_dect_phy_rssi failed %d",
					(__func__), err);
			} else {
				/* Operation successfully sent to modem - increment counter */
				dect_phy_mac_stats_mdm_op_submitted(rssi_params.handle, 0);
				atomic_inc(&pending_mdm_op_count);
			}
		} else {
			struct nrf_modem_dect_phy_rx_params rx_op = {
				.rssi_interval = NRF_MODEM_DECT_PHY_RSSI_INTERVAL_OFF,
				.filter = {0},
			};

			rx_op.network_id = list_item->sched_config.rx.network_id;
			rx_op.filter = list_item->sched_config.rx.filter;
			rx_op.carrier = carrier;
			rx_op.handle = list_item->phy_op_handle;
			rx_op.mode = list_item->sched_config.rx.mode;
			rx_op.link_id = NRF_MODEM_DECT_PHY_LINK_UNSPECIFIED;
			rx_op.rssi_level = list_item->sched_config.rx.expected_rssi_level;
			rx_op.start_time = op_start_time;
			rx_op.duration = rx_duration;

			dect_mac_connect_trace("PHY RX submit: handle %u, channel %u, start %llu, "
					       "duration %u", rx_op.handle, rx_op.carrier,
					       (unsigned long long)rx_op.start_time,
					       rx_op.duration);
			err = dect_phy_common_rx_op(&rx_op);
			dect_mac_connect_trace("PHY RX submit returned %d, handle %u",
					       err, rx_op.handle);
			if (err) {
				dect_mac_error("nrf_modem_dect_phy_rx failed: err %d, handle %d",
					       err, rx_op.handle);
			} else {
				/* Operation successfully sent to modem - increment counter */
				atomic_inc(&pending_mdm_op_count);
			}
		}
	}
exit:
	return err;
}

/**
 * @brief Calculate dynamic maximum operation count based on pending operations
 *
 * Dynamic limits based on pending operation count using configurable thresholds and values.
 * Made quite conservative as a default to prevent modem out-of-memory errors:
 * - < DECT_DYNAMIC_MAX_COUNT_VERY_LOW_THRESHOLD: send DECT_DYNAMIC_MAX_COUNT_VERY_LOW_VALUE
 *   operations per pass (very low load, plenty of capacity)
 * - >= DECT_DYNAMIC_MAX_COUNT_VERY_LOW_THRESHOLD, < DECT_FC_THRESHOLD_LOW: send
 *   DECT_DYNAMIC_MAX_COUNT_LOW_VALUE operations per pass (low load, below LOW threshold)
 * - >= DECT_FC_THRESHOLD_LOW, < DECT_FC_THRESHOLD_HIGH: send DECT_DYNAMIC_MAX_COUNT_MEDIUM_VALUE
 *   operations per pass (medium load, between LOW and HIGH thresholds)
 * - >= DECT_FC_THRESHOLD_HIGH, < DECT_DYNAMIC_MAX_COUNT_CRITICAL_THRESHOLD: send
 *   DECT_DYNAMIC_MAX_COUNT_HIGH_VALUE operations per pass (high load, approaching critical)
 * - >= DECT_DYNAMIC_MAX_COUNT_CRITICAL_THRESHOLD, < DECT_DYNAMIC_MAX_COUNT_MODEM_MAX: send
 *   DECT_DYNAMIC_MAX_COUNT_CRITICAL_VALUE operations per pass (critical load, very close to
 *   modem max)
 * - >= DECT_DYNAMIC_MAX_COUNT_MODEM_MAX: return 0 (modem at maximum capacity)
 *
 * @param pending_count Current number of pending modem operations
 * @return Maximum number of operations to send in this scheduling pass
 */
static uint16_t dect_phy_api_scheduler_get_dynamic_max_count(uint16_t pending_count)
{
	if (pending_count < DECT_DYNAMIC_MAX_COUNT_VERY_LOW_THRESHOLD) {
		/* Very low load: send more operations aggressively */
		return DECT_DYNAMIC_MAX_COUNT_VERY_LOW_VALUE;
	} else if (pending_count >= DECT_DYNAMIC_MAX_COUNT_VERY_LOW_THRESHOLD &&
		   pending_count < DECT_FC_THRESHOLD_LOW) {
		/* Low load: below LOW threshold, still send good batch */
		return DECT_DYNAMIC_MAX_COUNT_LOW_VALUE;
	} else if (pending_count >= DECT_FC_THRESHOLD_LOW &&
		   pending_count < DECT_FC_THRESHOLD_HIGH) {
		/* Medium load: between LOW and HIGH thresholds, moderate batch */
		return DECT_DYNAMIC_MAX_COUNT_MEDIUM_VALUE;
	} else if (pending_count >= DECT_FC_THRESHOLD_HIGH &&
		   pending_count < DECT_DYNAMIC_MAX_COUNT_CRITICAL_THRESHOLD) {
		/* High load: at/above HIGH threshold but below critical, be conservative */
		return DECT_DYNAMIC_MAX_COUNT_HIGH_VALUE;
	} else if (pending_count >= DECT_DYNAMIC_MAX_COUNT_CRITICAL_THRESHOLD &&
		   pending_count < DECT_DYNAMIC_MAX_COUNT_MODEM_MAX) {
		/* Critical load: very close to modem max, send only 1 operation at a time */
		return DECT_DYNAMIC_MAX_COUNT_CRITICAL_VALUE;
	}
	/* Very high load (>= modem max): modem at maximum capacity, don't send more */
	return 0;
}

static void scheduler_advance_phy_op_handle(struct dect_phy_api_scheduler_list_item *iterator)
{
	uint32_t next_handle = iterator->phy_op_handle + 1;
	uint32_t range_end = iterator->sched_config.phy_op_handle_range_end;

	if (next_handle > range_end) {
		next_handle = iterator->sched_config.phy_op_handle_range_start;
	}
	iterator->phy_op_handle = next_handle;
}

static void dect_phy_api_scheduler_core_tick_th_schedule_next_frame(void)
{
	struct dect_phy_api_scheduler_list_item *iterator = NULL;
	struct dect_phy_api_scheduler_list_item *safe = NULL;
	struct dect_phy_api_scheduler_inflight *scheduled_record = NULL;
	int ret = 0;
	bool remove_from_list = true;
	bool dealloc_list_item = true;
	bool revisit = false;
	uint16_t op_count_trials_to_mdm = 0;
	uint16_t dynamic_max_count = 0;
	struct dect_phy_common_op_completed_params sched_op_completed_params;

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)) {
		uint32_t lock_start_cycles = k_cycle_get_32();

		k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
		sched_diag.context.list_lock_wait_us = sched_diag_us_since(lock_start_cycles);
		dect_phy_mac_stats_sched_span(DECT_PHY_MAC_STATS_SCHED_SPAN_LIST_LOCK_WAIT,
					      sched_diag.context.list_lock_wait_us);
	} else {
		k_mutex_lock(&to_be_sheduled_list_mutex, K_FOREVER);
	}

	/* Calculate dynamic max count based on current pending operations */
	{
		uint16_t pending_count = atomic_get(&pending_mdm_op_count);

		dynamic_max_count = dect_phy_api_scheduler_get_dynamic_max_count(pending_count);
	}

	SYS_DLIST_FOR_EACH_CONTAINER_SAFE(&to_be_sheduled_list, iterator, safe, dnode) {
		bool rach_admission_deferred = false;
		remove_from_list = true;
		dealloc_list_item = true;
		revisit = false;
		scheduled_record = NULL;
		uint64_t time_now = dect_app_modem_time_now();
		uint64_t frame_time = iterator->sched_config.frame_time;
		int64_t time_to_frame = frame_time - time_now;

		sched_op_completed_params.scheduler_generation =
			iterator->sched_config.scheduler_generation;
		if (iterator->sched_config.interval_mdm_ticks &&
		    dect_phy_api_scheduler_done_list_item_find_by_phy_handle(
			    iterator->phy_op_handle)) {
			/* A widened RX may outlive the next occurrence's submission lead. */
			if (DECT_PHY_API_SCHEDULER_PRIORITY_IS_RX(iterator->priority) &&
			    iterator->sched_config.cb_rx_duration_get) {
				iterator->rx_interval_deferred = true;
			}
			k_timer_start(&scheduler_timer, K_MSEC(5), K_NO_WAIT);
			continue;
		}
		if (iterator->rx_interval_deferred) {
			uint64_t earliest = time_now +
				dect_phy_ctrl_modem_latency_min_margin_between_ops_get();
			uint64_t interval = iterator->sched_config.interval_mdm_ticks;

			iterator->rx_interval_deferred = false;
			if (interval && frame_time <= earliest) {
				/* Preserve phase when skipping overlap-deferred RX. */
				uint64_t next = earliest - (earliest - frame_time) % interval +
					interval;

				dect_phy_api_scheduler_list_item_remove_by_item(iterator);
				iterator->sched_config.frame_time =
					dect_phy_api_scheduler_interval_window_align(
						&iterator->sched_config, next);
				if (!dect_phy_api_scheduler_list_item_add(iterator)) {
					printk("(%s): cannot requeue deferred RX %u\n",
					       __func__, iterator->phy_op_handle);
					dect_phy_api_scheduler_list_item_dealloc(iterator);
				}
				k_timer_start(&scheduler_timer, K_MSEC(5), K_NO_WAIT);
				continue;
			}
		}
		if (time_to_frame < 0) {
			sched_diag.context.pass_us =
				sched_diag_us_since(sched_diag.pass_start_cycles);
			sched_diag.context.pending_ops =
				MIN((uint32_t)atomic_get(&pending_mdm_op_count), UINT16_MAX);
			dect_phy_mac_stats_sched_late(
				MIN((uint64_t)UINT32_MAX,
				    ((uint64_t)-time_to_frame * 1000) /
					    NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ),
				&sched_diag.context);
			ret = DECT_SCHEDULER_DELAYED_ERROR;
			sched_op_completed_params.handle = iterator->phy_op_handle;
			sched_op_completed_params.time = time_now;
			sched_op_completed_params.temperature =
				NRF_MODEM_DECT_PHY_TEMP_NOT_MEASURED;
			sched_op_completed_params.status = ret;

			/* Complete item */
			if (iterator->sched_config.cb_op_to_mdm) {
				iterator->sched_config.cb_op_to_mdm(
					&sched_op_completed_params,
					iterator->sched_config.frame_time);
			}

			dect_phy_api_scheduler_list_item_op_complete(
				&sched_op_completed_params, iterator, frame_time);
			dect_phy_api_scheduler_mdm_op_req_failed_evt_send(
				&sched_op_completed_params);

			if (iterator->sched_config.interval_mdm_ticks) {
				/* Remove from list and modify frame time and move back to scheduler
				 * list
				 * Note: Do NOT increment handle here because operation never
				 * reached modem.
				 * Handle will be incremented only when operation is successfully
				 * sent.
				 */
				uint64_t new_frame_time =
					dect_phy_api_scheduler_interval_window_align(
						&iterator->sched_config,
						frame_time +
							iterator->sched_config.interval_mdm_ticks);

				dect_phy_api_scheduler_list_item_remove_by_item(iterator);
				iterator->sched_config.frame_time = new_frame_time;
				if (iterator->priority == DECT_PRIORITY1_RX_RSSI) {
					iterator->sched_config.rssi.rssi_op_params.start_time =
						new_frame_time;
				}

				if (!dect_phy_api_scheduler_list_item_add(iterator)) {
					printk("(%s)/1: dect_phy_api_scheduler_list_item_add for "
					       "failed\n",
					       (__func__));
				} else {
					remove_from_list = false;
					dealloc_list_item = false;
					revisit = true;
				}
			}
			if (remove_from_list) {
				dect_phy_api_scheduler_list_item_remove_by_item(iterator);
			}
			if (dealloc_list_item) {
				dect_phy_api_scheduler_list_item_dealloc(iterator);
			}
		} else if (dynamic_max_count == 0 || op_count_trials_to_mdm >= dynamic_max_count ||
			   !k_mem_slab_num_free_get(&inflight_slab)) {
			/* We have sent enough operations based on dynamic limit. Retry later */
			if (MODEM_TICKS_TO_MS(time_to_frame) <=
			    DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS) {
				sched_diag_deferred(!k_mem_slab_num_free_get(&inflight_slab) ?
						    DECT_PHY_MAC_STATS_SCHED_DEFERRAL_POOL :
						    DECT_PHY_MAC_STATS_SCHED_DEFERRAL_OP_LIMIT);
			}
			k_timer_start(&scheduler_timer, K_MSEC(5), K_NO_WAIT);
			goto exit;
		} else if (MODEM_TICKS_TO_MS(time_to_frame) >
			   DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS) {
			/* frame_time much later. Let's come back later */
			k_timer_start(&scheduler_timer,
				      K_MSEC(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS / 5),
				      K_NO_WAIT);
			goto exit;
		} else {
			/* Flow control: check if too many operations are pending */
			uint16_t pending_count = atomic_get(&pending_mdm_op_count);

			/* Allow time-critical operations to bypass flow control to prevent
			 * them from becoming too late
			 */
			uint32_t time_to_frame_ms = MODEM_TICKS_TO_MS(time_to_frame);
			bool is_time_critical = (time_to_frame_ms <
				(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS / 4));

			if (pending_count >= DECT_FC_THRESHOLD_HIGH && !is_time_critical) {
				/* Too many operations pending and operation is not time-critical -
				 * skip for now.
				 * Schedule a short timer to retry when operations may have
				 * completed
				 */
				sched_diag_deferred(DECT_PHY_MAC_STATS_SCHED_DEFERRAL_FLOW_CONTROL);
				k_timer_start(&scheduler_timer, K_MSEC(5), K_NO_WAIT);
				goto exit;
			}

			if (time_to_frame >
			    MS_TO_MODEM_TICKS(DECT_SCHED_INFLIGHT_LAUNCH_URGENT_MS)) {
				bool late_payload =
					DECT_PHY_API_SCHEDULER_PRIORITY_IS_TX(iterator->priority) &&
					iterator->sched_config.tx.cb_payload_prepare != NULL;
				uint32_t launch_wait_us =
					dect_phy_api_scheduler_inflight_launch_wait_us(
						dect_app_modem_time_now(), late_payload);

				if (launch_wait_us) {
					k_timer_start(&scheduler_timer, K_USEC(launch_wait_us),
						      K_NO_WAIT);
					goto exit;
				}
			}

			const uint64_t op_start_offset =
				iterator->sched_config.subslot_used
					? (iterator->sched_config.start_subslot *
					   DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS)
					: (iterator->sched_config.start_slot *
					   DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
			uint64_t start_time = frame_time + op_start_offset;
			uint32_t submitted_handle = iterator->phy_op_handle;

			uint32_t submit_start_cycles = k_cycle_get_32();

			ret = dect_phy_api_scheduler_core_mdm_phy_op(iterator, start_time,
								    &scheduled_record);
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)) {
				uint32_t submit_us = sched_diag_us_since(submit_start_cycles);

				sched_diag.context.modem_submit_max_us =
					MAX(sched_diag.context.modem_submit_max_us, submit_us);
				dect_phy_mac_stats_sched_span(
					DECT_PHY_MAC_STATS_SCHED_SPAN_MODEM_SUBMIT, submit_us);
			}
			bool modem_accepted = ret == 0;

			/**************************************************************************/

			if (iterator->sched_config.cb_op_to_mdm) {
				sched_op_completed_params.status = NRF_MODEM_DECT_PHY_SUCCESS;
				sched_op_completed_params.handle = submitted_handle;
				sched_op_completed_params.time = start_time;
				sched_op_completed_params.temperature =
					NRF_MODEM_DECT_PHY_TEMP_NOT_MEASURED;
				if (ret != 0) {
					sched_op_completed_params.status =
						(ret == -ENODATA || ret == -ESTALE)
							? DECT_SCHEDULER_OP_SKIPPED
							: DECT_SCHEDULER_OP_TO_MODEM_ERROR;
				}
				iterator->sched_config.cb_op_to_mdm(
					&sched_op_completed_params,
					iterator->sched_config.frame_time);
			}

			/**************************************************************************/

			if (iterator->sched_config.interval_mdm_ticks) {
				if (!modem_accepted && ret == -EBUSY &&
				    iterator->sched_config.phy_op_handle_range_used &&
				    DECT_PHY_API_SCHEDULER_PRIORITY_IS_RX(iterator->priority)) {
					/* Pool full: retry this occasion, do not skip ahead. */
					rach_admission_deferred = true;
					remove_from_list = false;
					dealloc_list_item = false;
					k_timer_start(&scheduler_timer, K_MSEC(5), K_NO_WAIT);
				} else {
					uint64_t new_frame_time =
						dect_phy_api_scheduler_interval_window_align(
							&iterator->sched_config,
							iterator->sched_config.frame_time +
								iterator->sched_config
									.interval_mdm_ticks);

					/* Remove from list and modify frame_time and add back */
					dect_phy_api_scheduler_list_item_remove_by_item(iterator);
					iterator->sched_config.frame_time = new_frame_time;
					if (iterator->sched_config.phy_op_handle_range_used) {
						scheduler_advance_phy_op_handle(iterator);
					}

					if (iterator->priority == DECT_PRIORITY1_RX_RSSI) {
						iterator->sched_config.rssi.rssi_op_params
							.start_time = new_frame_time;
					}

					if (!dect_phy_api_scheduler_list_item_add(iterator)) {
						dect_mac_error("(%s): "
							       "dect_phy_api_scheduler_list_item_add "
							       "failed - op with interval will be "
							       "concluded (phy handle %d)",
							       (__func__),
							       iterator->phy_op_handle);

						ret = DECT_SCHEDULER_FATAL_MEM_ALLOC_ERROR;
					} else {
						remove_from_list = false;
						dealloc_list_item = false;
						revisit = modem_accepted;
					}
				}
			}

			/**************************************************************************/

			if (ret && !rach_admission_deferred) {
				sched_op_completed_params.handle = modem_accepted ?
					iterator->phy_op_handle : submitted_handle;
				sched_op_completed_params.status = NRF_MODEM_DECT_PHY_SUCCESS;
				sched_op_completed_params.time = time_now;
				sched_op_completed_params.temperature =
					NRF_MODEM_DECT_PHY_TEMP_NOT_MEASURED;

				if (ret == -ENODATA || ret == -ESTALE) {
					sched_op_completed_params.status =
						DECT_SCHEDULER_OP_SKIPPED;
				} else if (ret != -EAGAIN) {
					/* A suspended scheduler is not an operation error. */
					sched_op_completed_params.status =
						DECT_SCHEDULER_OP_TO_MODEM_ERROR;
				}

				if (!modem_accepted) {
					/* Admitted but rejected operations release their record */
					if (scheduled_record) {
						dect_phy_api_scheduler_submission_failed(
							&sched_op_completed_params,
							scheduled_record);
						scheduled_record = NULL;
					} else {
						dect_phy_api_scheduler_list_item_op_complete(
							&sched_op_completed_params, iterator,
							frame_time);
					}
				}

				/* Note: Don't call dect_phy_api_scheduler_mdm_op_completed() here
				 * because the operation never made it to the modem, so the counter
				 * was never incremented. Only call it for operations that actually
				 * reached the modem.
				 */
				dect_phy_api_scheduler_mdm_op_req_failed_evt_send(
					&sched_op_completed_params);

				/* Something went wrong already when trying to send operation
				 * to modem. So, let's break out for this time and come back later.
				 */
				/* Set to dynamic max to prevent further attempts in this pass */
				{
					uint16_t pending_count = atomic_get(&pending_mdm_op_count);

					op_count_trials_to_mdm =
						dect_phy_api_scheduler_get_dynamic_max_count(
							pending_count);
				}
			} else {
				op_count_trials_to_mdm++;
			}

			if (remove_from_list) {
				dect_phy_api_scheduler_list_item_remove_by_item(iterator);
			} else {
				remove_from_list = true;
			}
			if (dealloc_list_item) {
				dect_phy_api_scheduler_list_item_dealloc(iterator);
			} else {
				dealloc_list_item = true;
			}
		}
		if (revisit && dect_phy_api_scheduler_requeued_before(iterator, safe)) {
			/* Serve the next occurrence in this pass; the timer may be 100 ms away. */
			safe = iterator;
		}
	}
exit:
	k_mutex_unlock(&to_be_sheduled_list_mutex);
}

/**************************************************************************************************/

static int dect_phy_api_scheduler_init(void)
{
	sys_dlist_init(&to_be_sheduled_list);
	sys_dlist_init(&done_sheduled_list);
	scheduler_data.state = SCHEDULER_STATE_NORMAL;
	atomic_set(&pending_mdm_op_count, 0);
	atomic_set(&done_list_item_count, 0);

	return 0;
}

SYS_INIT(dect_phy_api_scheduler_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

static void dect_phy_api_scheduler_th_handler(void)
{
	struct dect_phy_api_scheduler_event event;

	while (true) {
		k_msgq_get(&dect_phy_api_scheduler_op_event_msgq, &event, K_FOREVER);

		uint32_t event_start_cycles = k_cycle_get_32();

		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)) {
			sched_diag_event_begin(&event, event_start_cycles);
		}

		switch (event.id) {
		case DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME: {
			dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
			break;
		}

#if defined(CONFIG_DK_LIBRARY)
		case DECT_PHY_API_EVENT_SCHEDULER_LED_TX_ON: {
			dk_set_led_on(DECT_TX_STATUS_LED);
			k_timer_start(&scheduler_led_off_timer, K_MSEC(300), K_NO_WAIT);
			break;
		}
		case DECT_PHY_API_EVENT_SCHEDULER_LED_TX_OFF: {
			dk_set_led_off(DECT_TX_STATUS_LED);
			break;
		}
#endif
		case DECT_PHY_API_EVENT_SCHEDULER_OP_COMPLETED: {
			dect_phy_api_scheduler_done_list_mdm_op_complete(&event.op_completed,
									 NULL);
			break;
		}
		case DECT_PHY_API_EVENT_SCHEDULER_OP_LIST_PURGE: {
			dect_phy_api_scheduler_list_purge();
			dect_phy_api_scheduler_done_list_purge();
			break;
		}
		case DECT_PHY_API_EVENT_SCHEDULER_OP_LIST_ITEM_RM_DEALLOC: {
			dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(
				event.phy_handle);
			break;
		}
		case DECT_PHY_API_EVENT_SCHEDULER_OP_SUSPEND: {
			scheduler_data.state = SCHEDULER_STATE_SUSPENDED;
			dect_phy_api_scheduler_suspended_evt_send();
			break;
		}
		case DECT_PHY_API_EVENT_SCHEDULER_OP_RESUME: {
			scheduler_data.state = SCHEDULER_STATE_NORMAL;
			dect_phy_api_scheduler_resumed_evt_send();
			break;
		}
		case DECT_PHY_API_EVENT_SCHEDULER_TX_CANCEL_STALE: {
			dect_phy_api_scheduler_stale_tx_cancel(event.receiver_long_rd_id);
			break;
		}
		default:
			dect_mac_warn("DECT SCHEDULER TH: Unknown event %d received", event.id);
			break;
		}

		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)) {
			sched_diag_event_end(event.id, event_start_cycles);
		}
	}
}

#define DECT_PHY_API_SCHEDULER_TICK_THREAD_STACK_SIZE \
	CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULER_STACK_SIZE
#define DECT_PHY_API_SCHEDULER_TICK_THREAD_PRIORITY   K_PRIO_COOP(5) /* -11 */

K_THREAD_DEFINE(dect_phy_api_scheduler_th, DECT_PHY_API_SCHEDULER_TICK_THREAD_STACK_SIZE,
		dect_phy_api_scheduler_th_handler, NULL, NULL, NULL,
		DECT_PHY_API_SCHEDULER_TICK_THREAD_PRIORITY, 0, 0);
