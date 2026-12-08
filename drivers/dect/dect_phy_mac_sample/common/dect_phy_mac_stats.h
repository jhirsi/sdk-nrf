/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_STATS_H
#define DECT_PHY_MAC_STATS_H

/**
 * @file
 * @brief Error statistics of the DECT MAC sample and rate limiting of its repeated warnings.
 *
 * The counters tell which kind of failure happens how often, also when the log of a burst is
 * suppressed. They count since boot or since dect_phy_mac_stats_reset(). Without
 * CONFIG_DECT_PHY_MAC_SAMPLE_STATS the functions do nothing and no message is suppressed.
 */

#include <stdbool.h>
#include <stdint.h>

#include "dect_phy_mac_sample_log.h"

/** Operation classes of the failure counters, named after what the operation does. */
enum dect_phy_mac_stats_op_class {
	DECT_PHY_MAC_STATS_OP_CLUSTER_BEACON_TX,
	DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX,
	DECT_PHY_MAC_STATS_OP_RA_RX,
	DECT_PHY_MAC_STATS_OP_RA_RESPONSE_TX,
	DECT_PHY_MAC_STATS_OP_CLIENT_DATA_TX,
	DECT_PHY_MAC_STATS_OP_ASSOCIATION,
	DECT_PHY_MAC_STATS_OP_KEEP_ALIVE,
	DECT_PHY_MAC_STATS_OP_HARQ,
	DECT_PHY_MAC_STATS_OP_FT_DATA_TX,
	DECT_PHY_MAC_STATS_OP_DIRECT,
	DECT_PHY_MAC_STATS_OP_CHILD_RELEASE,
	DECT_PHY_MAC_STATS_OP_SCAN,
	DECT_PHY_MAC_STATS_OP_OTHER,
	DECT_PHY_MAC_STATS_OP_COUNT,
};

/** Failure kinds of an operation. */
enum dect_phy_mac_stats_op_failure {
	/** The modem got the operation too late. */
	DECT_PHY_MAC_STATS_FAIL_LATE_START,
	/** Listen before talk found the channel busy. */
	DECT_PHY_MAC_STATS_FAIL_LBT_BUSY,
	/** The scheduler dispatched the operation after its start time. */
	DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED,
	DECT_PHY_MAC_STATS_FAIL_OTHER,
	DECT_PHY_MAC_STATS_FAIL_COUNT,
};

/** Counters that do not belong to an operation class. */
enum dect_phy_mac_stats_counter {
	/** A new operation was dropped because it overlaps with another one. */
	DECT_PHY_MAC_STATS_SCHED_OVERLAP,
	/** HARQ data was discarded after the last retransmission. */
	DECT_PHY_MAC_STATS_HARQ_DISCARD,
	/** A log message was suppressed by the rate limit. */
	DECT_PHY_MAC_STATS_LOG_SUPPRESSED,
	DECT_PHY_MAC_STATS_COUNTER_COUNT,
};

/** Spans of the scheduler thread, of which the counters keep the longest. */
enum dect_phy_mac_stats_sched_span {
	/** An event waited in the queue until the scheduler thread took it. */
	DECT_PHY_MAC_STATS_SCHED_SPAN_EVENT_WAIT,
	/** The thread waited for the lock of the operation list. */
	DECT_PHY_MAC_STATS_SCHED_SPAN_LIST_LOCK_WAIT,
	/** The thread handled a next frame event, which dispatches the due operations. */
	DECT_PHY_MAC_STATS_SCHED_SPAN_PASS,
	/** The thread handled any other event. */
	DECT_PHY_MAC_STATS_SCHED_SPAN_OTHER_EVENT,
	/** The thread submitted one operation to the modem. */
	DECT_PHY_MAC_STATS_SCHED_SPAN_MODEM_SUBMIT,
	DECT_PHY_MAC_STATS_SCHED_SPAN_COUNT,
};

/** Reasons why a dispatch pass of the scheduler ends before all due operations are handled. */
enum dect_phy_mac_stats_sched_deferral {
	DECT_PHY_MAC_STATS_SCHED_DEFERRAL_NONE,
	/** The dynamic limit of operations sent to the modem in one pass was reached. */
	DECT_PHY_MAC_STATS_SCHED_DEFERRAL_OP_LIMIT,
	/** The pool of in-flight operation records is empty. */
	DECT_PHY_MAC_STATS_SCHED_DEFERRAL_POOL,
	/** Too many operations are pending in the modem for an operation that is not urgent. */
	DECT_PHY_MAC_STATS_SCHED_DEFERRAL_FLOW_CONTROL,
	DECT_PHY_MAC_STATS_SCHED_DEFERRAL_COUNT,
};

/** What the scheduler thread did before it dispatched an operation late. */
struct dect_phy_mac_stats_sched_context {
	/** Time the event of this pass waited in the queue. */
	uint32_t event_wait_us;
	/** Time the thread waited for the lock of the operation list in this pass. */
	uint32_t list_lock_wait_us;
	/** Time from the start of this pass to the late dispatch. */
	uint32_t pass_us;
	/** Longest modem submission of this pass so far. */
	uint32_t modem_submit_max_us;
	/** Time the previous event took in the thread. */
	uint32_t previous_event_us;
	/** Time since the previous event ended, when this pass started. */
	uint32_t previous_end_ago_us;
	/** Operations that were pending in the modem. */
	uint16_t pending_ops;
	/** Identifier of the previous event. */
	uint8_t previous_event_id;
	/** Why the previous pass ended early. */
	enum dect_phy_mac_stats_sched_deferral previous_deferral;
};

/** Reasons why the security layer holds back the TX of a PDU with -EAGAIN. */
enum dect_phy_mac_stats_sec_gate {
	DECT_PHY_MAC_STATS_SEC_GATE_NONE,
	/** The TX counters are unavailable in this context and need entropy. */
	DECT_PHY_MAC_STATS_SEC_GATE_ENTROPY,
	/** The link has no TX counters yet. */
	DECT_PHY_MAC_STATS_SEC_GATE_NOT_INITIALIZED,
	/** The HARQ PDUs in flight must drain before the resynchronization. */
	DECT_PHY_MAC_STATS_SEC_GATE_RESYNC,
	/** The oldest HARQ PDU in flight uses the previous HPC. */
	DECT_PHY_MAC_STATS_SEC_GATE_HPC,
	/** The oldest HARQ PDU in flight is too old for the replay window. */
	DECT_PHY_MAC_STATS_SEC_GATE_WINDOW,
	DECT_PHY_MAC_STATS_SEC_GATE_COUNT,
};

/** Message kinds with their own rate limit. The operation classes come first. */
enum dect_phy_mac_stats_log {
	DECT_PHY_MAC_STATS_LOG_OP_BASE,
	DECT_PHY_MAC_STATS_LOG_SCHED_OVERLAP = DECT_PHY_MAC_STATS_LOG_OP_BASE +
					       DECT_PHY_MAC_STATS_OP_COUNT,
	DECT_PHY_MAC_STATS_LOG_RX_CRC,
	DECT_PHY_MAC_STATS_LOG_COUNT,
};

/** Minimum time between two logged messages of one kind. */
#define DECT_PHY_MAC_STATS_LOG_INTERVAL_MS 2000

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_STATS)

/** Returns the operation class of a PHY operation handle. */
enum dect_phy_mac_stats_op_class dect_phy_mac_stats_op_class_get(uint32_t handle);

/** Returns the name of the operation that uses the handle, for example "RA RX". */
const char *dect_phy_mac_stats_handle_name(uint32_t handle);

/**
 * Count a failed operation.
 *
 * @param handle PHY operation handle.
 * @param status Status of the completed operation.
 *
 * @return Failure kind that was counted.
 */
enum dect_phy_mac_stats_op_failure dect_phy_mac_stats_op_failed(uint32_t handle, int status);

/** Count an event. */
void dect_phy_mac_stats_count(enum dect_phy_mac_stats_counter counter);

/** Returns the value of a counter. */
uint32_t dect_phy_mac_stats_get(enum dect_phy_mac_stats_counter counter);

/** Returns how many operations of a class failed in the given way. */
uint32_t dect_phy_mac_stats_op_failures_get(enum dect_phy_mac_stats_op_class op_class,
					    enum dect_phy_mac_stats_op_failure failure);

/**
 * Record the radio time that the scheduler reserved for an operation, for the airtime
 * statistics. The time is the whole reservation of the operation, which also covers the
 * listen before talk period and the HARQ feedback or the response window that belongs to a TX.
 *
 * @param handle PHY operation handle.
 * @param duration_ticks Duration of the reservation in modem time ticks.
 */
void dect_phy_mac_stats_airtime(uint32_t handle, uint64_t duration_ticks);

/**
 * Record how late the scheduler dispatched an operation.
 *
 * @param late_us Delay in microseconds.
 * @param context What the scheduler thread did before. The counters keep it for the longest
 *	delay.
 */
void dect_phy_mac_stats_sched_late(uint32_t late_us,
				   const struct dect_phy_mac_stats_sched_context *context);

/** Record the time that the scheduler thread spent in a span, in microseconds. */
void dect_phy_mac_stats_sched_span(enum dect_phy_mac_stats_sched_span span, uint32_t us);

/** Count a dispatch pass of the scheduler that ended early. */
void dect_phy_mac_stats_sched_deferred(enum dect_phy_mac_stats_sched_deferral reason);

/**
 * Record an operation that was submitted to the modem, for the statistics of the operations
 * that are in flight in the modem and of the TX data that the modem holds.
 *
 * @param handle PHY operation handle.
 * @param tx_bytes Bytes of the TX data of the operation, zero for an RX or an RSSI operation.
 */
void dect_phy_mac_stats_mdm_op_submitted(uint32_t handle, uint32_t tx_bytes);

/** Record that the modem completed the operation of the handle. */
void dect_phy_mac_stats_mdm_op_completed(uint32_t handle);

/**
 * Count a frame that failed the CRC check.
 *
 * @param pdc The data part failed. The control part failed otherwise.
 * @param transmitter_short_rd_id Short RD ID of the transmitter from the PHY header, or 0 when
 *	the transmitter is unknown.
 */
void dect_phy_mac_stats_rx_crc(bool pdc, uint16_t transmitter_short_rd_id);

/** Returns how many frames failed the CRC check. The count is of the data part when pdc. */
uint32_t dect_phy_mac_stats_rx_crc_get(bool pdc);

/** Count a PDU that the security layer held back, and remember the reason. */
void dect_phy_mac_stats_sec_gate(enum dect_phy_mac_stats_sec_gate reason);

/** Returns the number of PDUs held back for a reason. */
uint32_t dect_phy_mac_stats_sec_gate_get(enum dect_phy_mac_stats_sec_gate reason);

/** Returns the name of the latest reason. */
const char *dect_phy_mac_stats_sec_gate_last_name(void);

/**
 * Rate limit for a message kind.
 *
 * @param log Message kind.
 * @param suppressed Receives the number of messages of this kind suppressed since the latest
 *	logged one. Valid when the function returns true.
 *
 * @retval true The message can be logged. It starts a new interval.
 * @retval false The message is within the interval of the previous one and is only counted.
 */
bool dect_phy_mac_stats_log_allowed(enum dect_phy_mac_stats_log log, uint32_t *suppressed);

/** Clear all counters. */
void dect_phy_mac_stats_reset(void);

/** Print the counters that are not zero. */
void dect_phy_mac_stats_print(dect_phy_mac_print_fn print, const void *context);

/**
 * Print one line with the totals, or nothing when no error was counted. The line points to the
 * full print.
 */
void dect_phy_mac_stats_summary_print(dect_phy_mac_print_fn print, const void *context);

#else

/* The counters are not kept and every message is logged. */

static inline enum dect_phy_mac_stats_op_class dect_phy_mac_stats_op_class_get(uint32_t handle)
{
	(void)handle;
	return DECT_PHY_MAC_STATS_OP_OTHER;
}

static inline const char *dect_phy_mac_stats_handle_name(uint32_t handle)
{
	(void)handle;
	return "PHY";
}

static inline enum dect_phy_mac_stats_op_failure
dect_phy_mac_stats_op_failed(uint32_t handle, int status)
{
	(void)handle;
	(void)status;
	return DECT_PHY_MAC_STATS_FAIL_OTHER;
}

static inline void dect_phy_mac_stats_count(enum dect_phy_mac_stats_counter counter)
{
	(void)counter;
}

static inline uint32_t dect_phy_mac_stats_get(enum dect_phy_mac_stats_counter counter)
{
	(void)counter;
	return 0;
}

static inline uint32_t dect_phy_mac_stats_op_failures_get(
	enum dect_phy_mac_stats_op_class op_class, enum dect_phy_mac_stats_op_failure failure)
{
	(void)op_class;
	(void)failure;
	return 0;
}

static inline void dect_phy_mac_stats_airtime(uint32_t handle, uint64_t duration_ticks)
{
	(void)handle;
	(void)duration_ticks;
}

static inline void
dect_phy_mac_stats_sched_late(uint32_t late_us,
			      const struct dect_phy_mac_stats_sched_context *context)
{
	(void)late_us;
	(void)context;
}

static inline void dect_phy_mac_stats_sched_span(enum dect_phy_mac_stats_sched_span span,
						 uint32_t us)
{
	(void)span;
	(void)us;
}

static inline void dect_phy_mac_stats_sched_deferred(enum dect_phy_mac_stats_sched_deferral reason)
{
	(void)reason;
}

static inline void dect_phy_mac_stats_mdm_op_submitted(uint32_t handle, uint32_t tx_bytes)
{
	(void)handle;
	(void)tx_bytes;
}

static inline void dect_phy_mac_stats_mdm_op_completed(uint32_t handle)
{
	(void)handle;
}

static inline void dect_phy_mac_stats_rx_crc(bool pdc, uint16_t transmitter_short_rd_id)
{
	(void)pdc;
	(void)transmitter_short_rd_id;
}

static inline uint32_t dect_phy_mac_stats_rx_crc_get(bool pdc)
{
	(void)pdc;
	return 0;
}

static inline void dect_phy_mac_stats_sec_gate(enum dect_phy_mac_stats_sec_gate reason)
{
	(void)reason;
}

static inline uint32_t dect_phy_mac_stats_sec_gate_get(enum dect_phy_mac_stats_sec_gate reason)
{
	(void)reason;
	return 0;
}

static inline const char *dect_phy_mac_stats_sec_gate_last_name(void)
{
	return "unknown";
}

static inline bool dect_phy_mac_stats_log_allowed(enum dect_phy_mac_stats_log log,
						  uint32_t *suppressed)
{
	(void)log;
	*suppressed = 0;
	return true;
}

static inline void dect_phy_mac_stats_reset(void)
{
}

#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_STATS */

#endif /* DECT_PHY_MAC_STATS_H */
