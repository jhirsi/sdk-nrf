/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include <nrf_modem_dect_phy.h>

#include "dect_phy_api_scheduler.h"
#include "dect_phy_mac_stats.h"
#include "dect_phy_ops.h"

/* Transmitters kept apart in the CRC error statistics. Any more are counted as unknown. */
#define STATS_CRC_PEER_COUNT 8

/* Handles 1006 to 1029 are the associated background scans, see dect_phy_ops.h. */
#define STATS_BG_SCAN_HANDLE_END 1029

struct stats_crc_peer {
	uint16_t short_rd_id;
	uint32_t count;
};

struct stats_log_limit {
	int64_t next_ms;
	uint32_t suppressed;
};

static const char *const op_class_names[DECT_PHY_MAC_STATS_OP_COUNT] = {
	[DECT_PHY_MAC_STATS_OP_CLUSTER_BEACON_TX] = "Cluster Beacon TX",
	[DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX] = "Network Beacon TX",
	[DECT_PHY_MAC_STATS_OP_RA_RX] = "RA RX",
	[DECT_PHY_MAC_STATS_OP_RA_RESPONSE_TX] = "RA response TX",
	[DECT_PHY_MAC_STATS_OP_CLIENT_DATA_TX] = "PT data TX",
	[DECT_PHY_MAC_STATS_OP_ASSOCIATION] = "Association",
	[DECT_PHY_MAC_STATS_OP_KEEP_ALIVE] = "Keep Alive",
	[DECT_PHY_MAC_STATS_OP_HARQ] = "HARQ",
	[DECT_PHY_MAC_STATS_OP_FT_DATA_TX] = "FT data TX",
	[DECT_PHY_MAC_STATS_OP_DIRECT] = "Direct FT TX/RX",
	[DECT_PHY_MAC_STATS_OP_CHILD_RELEASE] = "Child release",
	[DECT_PHY_MAC_STATS_OP_SCAN] = "Scan",
	[DECT_PHY_MAC_STATS_OP_OTHER] = "Other operation",
};

static const char *const failure_names[DECT_PHY_MAC_STATS_FAIL_COUNT] = {
	[DECT_PHY_MAC_STATS_FAIL_LATE_START] = "late start",
	[DECT_PHY_MAC_STATS_FAIL_LBT_BUSY] = "LBT busy",
	[DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED] = "scheduler delayed",
	[DECT_PHY_MAC_STATS_FAIL_OTHER] = "other",
};

static const char *const sec_gate_names[DECT_PHY_MAC_STATS_SEC_GATE_COUNT] = {
	[DECT_PHY_MAC_STATS_SEC_GATE_NONE] = "none",
	[DECT_PHY_MAC_STATS_SEC_GATE_ENTROPY] = "entropy needed",
	[DECT_PHY_MAC_STATS_SEC_GATE_NOT_INITIALIZED] = "link not initialized",
	[DECT_PHY_MAC_STATS_SEC_GATE_RESYNC] = "resync waits for HARQ PDUs in flight",
	[DECT_PHY_MAC_STATS_SEC_GATE_HPC] = "HARQ PDU in flight uses the previous HPC",
	[DECT_PHY_MAC_STATS_SEC_GATE_WINDOW] = "HARQ PDU in flight is outside the replay window",
};

static const char *const sched_deferral_names[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_COUNT] = {
	[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_NONE] = "no reason",
	[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_OP_LIMIT] = "the operation limit",
	[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_POOL] = "an empty in-flight pool",
	[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_FLOW_CONTROL] = "flow control",
};

static atomic_t op_failures[DECT_PHY_MAC_STATS_OP_COUNT][DECT_PHY_MAC_STATS_FAIL_COUNT];
static atomic_t counters[DECT_PHY_MAC_STATS_COUNTER_COUNT];
static atomic_t sec_gates[DECT_PHY_MAC_STATS_SEC_GATE_COUNT];
static atomic_t sec_gate_last;
static atomic_t crc_counts[2];

static struct k_spinlock stats_lock;
static struct stats_crc_peer crc_peers[STATS_CRC_PEER_COUNT];
static uint32_t crc_unknown;
static uint32_t sched_late_max_us;
static struct dect_phy_mac_stats_sched_context sched_late_context;
static uint32_t sched_span_max_us[DECT_PHY_MAC_STATS_SCHED_SPAN_COUNT];
static uint32_t sched_deferrals[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_COUNT];
static struct stats_log_limit log_limits[DECT_PHY_MAC_STATS_LOG_COUNT];

/* Operations in flight in the modem. The modem accepts at most 31. */
#define STATS_MDM_OP_MAX 36

static struct {
	uint32_t handle;
	uint32_t tx_bytes;
	bool used;
} mdm_ops[STATS_MDM_OP_MAX];
struct stats_mdm {
	uint32_t in_flight;
	uint32_t in_flight_peak;
	uint32_t tx_in_flight;
	uint32_t tx_in_flight_peak;
	uint32_t tx_bytes;
	uint32_t tx_bytes_peak;
	uint32_t tx_bytes_largest;
	uint32_t table_full;
};
static struct stats_mdm mdm_stats;
/* Radio time reserved by the scheduler, by operation class, since boot or the latest reset */
static uint64_t airtime_ticks[DECT_PHY_MAC_STATS_OP_COUNT];
static uint32_t airtime_ops[DECT_PHY_MAC_STATS_OP_COUNT];
static int64_t airtime_start_ms;

enum dect_phy_mac_stats_op_class dect_phy_mac_stats_op_class_get(uint32_t handle)
{
	if (handle == DECT_PHY_MAC_BEACON_TX_HANDLE) {
		return DECT_PHY_MAC_STATS_OP_CLUSTER_BEACON_TX;
	}
	if (handle == DECT_PHY_MAC_BEACON_NW_TX_HANDLE) {
		return DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX;
	}
	if (DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(handle)) {
		return DECT_PHY_MAC_STATS_OP_RA_RX;
	}
	if (handle == DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE) {
		return DECT_PHY_MAC_STATS_OP_RA_RESPONSE_TX;
	}
	if (handle == DECT_PHY_MAC_CLIENT_RA_TX_HANDLE ||
	    handle == DECT_PHY_MAC_CLIENT_RA_TX_CONTINUOUS_HANDLE ||
	    (handle >= DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START &&
	     handle <= DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_END)) {
		return DECT_PHY_MAC_STATS_OP_CLIENT_DATA_TX;
	}
	if ((handle >= DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE &&
	     handle <= DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE) ||
	    DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_IN_RANGE(handle)) {
		return DECT_PHY_MAC_STATS_OP_ASSOCIATION;
	}
	if (handle == DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE ||
	    handle == DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE) {
		return DECT_PHY_MAC_STATS_OP_KEEP_ALIVE;
	}
	if (handle == DECT_HARQ_FEEDBACK_RX_HANDLE ||
	    handle == DECT_PHY_MAC_CLIENT_HARQ_RX_HANDLE ||
	    handle == DECT_PHY_MAC_CLIENT_HARQ_RETX_TX_HANDLE ||
	    (handle >= DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START &&
	     handle <= DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_END) ||
	    DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(handle)) {
		return DECT_PHY_MAC_STATS_OP_HARQ;
	}
	if (handle == DECT_PHY_MAC_BEACON_TX_DATA_HANDLE) {
		return DECT_PHY_MAC_STATS_OP_FT_DATA_TX;
	}
	if (DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(handle)) {
		return DECT_PHY_MAC_STATS_OP_DIRECT;
	}
	if (DECT_PHY_MAC_CHILD_RELEASE_HANDLE_IN_RANGE(handle)) {
		return DECT_PHY_MAC_STATS_OP_CHILD_RELEASE;
	}
	if (handle == DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE ||
	    (handle >= DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN &&
	     handle <= STATS_BG_SCAN_HANDLE_END) ||
	    (handle >= DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START &&
	     handle <= DECT_PHY_MAC_NWB_LISTEN_HANDLE_END)) {
		return DECT_PHY_MAC_STATS_OP_SCAN;
	}
	return DECT_PHY_MAC_STATS_OP_OTHER;
}

const char *dect_phy_mac_stats_handle_name(uint32_t handle)
{
	return op_class_names[dect_phy_mac_stats_op_class_get(handle)];
}

enum dect_phy_mac_stats_op_failure dect_phy_mac_stats_op_failed(uint32_t handle, int status)
{
	enum dect_phy_mac_stats_op_failure failure;

	switch (status) {
	case NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE:
	case NRF_MODEM_DECT_PHY_ERR_LBT_START_TIME_LATE:
	case NRF_MODEM_DECT_PHY_ERR_RF_START_TIME_LATE:
		failure = DECT_PHY_MAC_STATS_FAIL_LATE_START;
		break;
	case NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY:
		failure = DECT_PHY_MAC_STATS_FAIL_LBT_BUSY;
		break;
	case DECT_SCHEDULER_DELAYED_ERROR:
		failure = DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED;
		break;
	default:
		failure = DECT_PHY_MAC_STATS_FAIL_OTHER;
		break;
	}
	atomic_inc(&op_failures[dect_phy_mac_stats_op_class_get(handle)][failure]);
	return failure;
}

void dect_phy_mac_stats_count(enum dect_phy_mac_stats_counter counter)
{
	if (counter < DECT_PHY_MAC_STATS_COUNTER_COUNT) {
		atomic_inc(&counters[counter]);
	}
}

uint32_t dect_phy_mac_stats_get(enum dect_phy_mac_stats_counter counter)
{
	return counter < DECT_PHY_MAC_STATS_COUNTER_COUNT ? (uint32_t)atomic_get(&counters[counter])
							  : 0;
}

uint32_t dect_phy_mac_stats_op_failures_get(enum dect_phy_mac_stats_op_class op_class,
					    enum dect_phy_mac_stats_op_failure failure)
{
	if (op_class >= DECT_PHY_MAC_STATS_OP_COUNT || failure >= DECT_PHY_MAC_STATS_FAIL_COUNT) {
		return 0;
	}
	return (uint32_t)atomic_get(&op_failures[op_class][failure]);
}

void dect_phy_mac_stats_airtime(uint32_t handle, uint64_t duration_ticks)
{
	enum dect_phy_mac_stats_op_class op_class = dect_phy_mac_stats_op_class_get(handle);
	k_spinlock_key_t key = k_spin_lock(&stats_lock);

	airtime_ticks[op_class] += duration_ticks;
	airtime_ops[op_class]++;
	k_spin_unlock(&stats_lock, key);
}

void dect_phy_mac_stats_sched_late(uint32_t late_us,
				   const struct dect_phy_mac_stats_sched_context *context)
{
	k_spinlock_key_t key = k_spin_lock(&stats_lock);

	if (late_us > sched_late_max_us) {
		sched_late_max_us = late_us;
		if (context) {
			sched_late_context = *context;
		}
	}
	k_spin_unlock(&stats_lock, key);
}

void dect_phy_mac_stats_sched_span(enum dect_phy_mac_stats_sched_span span, uint32_t us)
{
	k_spinlock_key_t key;

	if (span >= DECT_PHY_MAC_STATS_SCHED_SPAN_COUNT) {
		return;
	}
	key = k_spin_lock(&stats_lock);
	sched_span_max_us[span] = MAX(sched_span_max_us[span], us);
	k_spin_unlock(&stats_lock, key);
}

void dect_phy_mac_stats_sched_deferred(enum dect_phy_mac_stats_sched_deferral reason)
{
	k_spinlock_key_t key;

	if (reason <= DECT_PHY_MAC_STATS_SCHED_DEFERRAL_NONE ||
	    reason >= DECT_PHY_MAC_STATS_SCHED_DEFERRAL_COUNT) {
		return;
	}
	key = k_spin_lock(&stats_lock);
	sched_deferrals[reason]++;
	k_spin_unlock(&stats_lock, key);
}

void dect_phy_mac_stats_mdm_op_submitted(uint32_t handle, uint32_t tx_bytes)
{
	k_spinlock_key_t key = k_spin_lock(&stats_lock);
	int free_index = -1;

	for (int i = 0; i < STATS_MDM_OP_MAX; i++) {
		if (!mdm_ops[i].used) {
			free_index = i;
			break;
		}
	}
	if (free_index < 0) {
		mdm_stats.table_full++;
		k_spin_unlock(&stats_lock, key);
		return;
	}
	mdm_ops[free_index].used = true;
	mdm_ops[free_index].handle = handle;
	mdm_ops[free_index].tx_bytes = tx_bytes;
	mdm_stats.in_flight++;
	mdm_stats.in_flight_peak = MAX(mdm_stats.in_flight_peak, mdm_stats.in_flight);
	if (tx_bytes) {
		mdm_stats.tx_in_flight++;
		mdm_stats.tx_bytes += tx_bytes;
		mdm_stats.tx_in_flight_peak = MAX(mdm_stats.tx_in_flight_peak,
						  mdm_stats.tx_in_flight);
		mdm_stats.tx_bytes_peak = MAX(mdm_stats.tx_bytes_peak, mdm_stats.tx_bytes);
		mdm_stats.tx_bytes_largest = MAX(mdm_stats.tx_bytes_largest, tx_bytes);
	}
	k_spin_unlock(&stats_lock, key);
}

void dect_phy_mac_stats_mdm_op_completed(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&stats_lock);

	for (int i = 0; i < STATS_MDM_OP_MAX; i++) {
		if (mdm_ops[i].used && mdm_ops[i].handle == handle) {
			mdm_ops[i].used = false;
			mdm_stats.in_flight--;
			if (mdm_ops[i].tx_bytes) {
				mdm_stats.tx_in_flight--;
				mdm_stats.tx_bytes -= mdm_ops[i].tx_bytes;
			}
			break;
		}
	}
	k_spin_unlock(&stats_lock, key);
}

void dect_phy_mac_stats_rx_crc(bool pdc, uint16_t transmitter_short_rd_id)
{
	k_spinlock_key_t key;
	struct stats_crc_peer *free_slot = NULL;
	bool counted = false;

	atomic_inc(&crc_counts[pdc ? 1 : 0]);
	key = k_spin_lock(&stats_lock);
	for (int i = 0; transmitter_short_rd_id && i < ARRAY_SIZE(crc_peers); i++) {
		if (crc_peers[i].count && crc_peers[i].short_rd_id == transmitter_short_rd_id) {
			crc_peers[i].count++;
			counted = true;
			break;
		}
		if (!crc_peers[i].count && !free_slot) {
			free_slot = &crc_peers[i];
		}
	}
	if (!counted && free_slot) {
		*free_slot = (struct stats_crc_peer){
			.short_rd_id = transmitter_short_rd_id,
			.count = 1,
		};
		counted = true;
	}
	if (!counted) {
		crc_unknown++;
	}
	k_spin_unlock(&stats_lock, key);
}

uint32_t dect_phy_mac_stats_rx_crc_get(bool pdc)
{
	return (uint32_t)atomic_get(&crc_counts[pdc ? 1 : 0]);
}

void dect_phy_mac_stats_sec_gate(enum dect_phy_mac_stats_sec_gate reason)
{
	if (reason <= DECT_PHY_MAC_STATS_SEC_GATE_NONE ||
	    reason >= DECT_PHY_MAC_STATS_SEC_GATE_COUNT) {
		return;
	}
	atomic_inc(&sec_gates[reason]);
	atomic_set(&sec_gate_last, reason);
}

uint32_t dect_phy_mac_stats_sec_gate_get(enum dect_phy_mac_stats_sec_gate reason)
{
	return reason < DECT_PHY_MAC_STATS_SEC_GATE_COUNT ?
		       (uint32_t)atomic_get(&sec_gates[reason]) : 0;
}

const char *dect_phy_mac_stats_sec_gate_last_name(void)
{
	return sec_gate_names[atomic_get(&sec_gate_last)];
}

bool dect_phy_mac_stats_log_allowed(enum dect_phy_mac_stats_log log, uint32_t *suppressed)
{
	int64_t now = k_uptime_get();
	k_spinlock_key_t key;
	bool allowed;

	if (log >= DECT_PHY_MAC_STATS_LOG_COUNT) {
		*suppressed = 0;
		return true;
	}
	key = k_spin_lock(&stats_lock);
	allowed = now >= log_limits[log].next_ms;
	if (allowed) {
		*suppressed = log_limits[log].suppressed;
		log_limits[log].suppressed = 0;
		log_limits[log].next_ms = now + DECT_PHY_MAC_STATS_LOG_INTERVAL_MS;
	} else {
		log_limits[log].suppressed++;
	}
	k_spin_unlock(&stats_lock, key);
	if (!allowed) {
		dect_phy_mac_stats_count(DECT_PHY_MAC_STATS_LOG_SUPPRESSED);
	}
	return allowed;
}

void dect_phy_mac_stats_reset(void)
{
	k_spinlock_key_t key = k_spin_lock(&stats_lock);

	memset(op_failures, 0, sizeof(op_failures));
	memset(counters, 0, sizeof(counters));
	memset(sec_gates, 0, sizeof(sec_gates));
	memset(crc_counts, 0, sizeof(crc_counts));
	atomic_clear(&sec_gate_last);
	memset(crc_peers, 0, sizeof(crc_peers));
	memset(log_limits, 0, sizeof(log_limits));
	crc_unknown = 0;
	sched_late_max_us = 0;
	memset(&sched_late_context, 0, sizeof(sched_late_context));
	memset(sched_span_max_us, 0, sizeof(sched_span_max_us));
	memset(sched_deferrals, 0, sizeof(sched_deferrals));
	memset(airtime_ticks, 0, sizeof(airtime_ticks));
	memset(airtime_ops, 0, sizeof(airtime_ops));
	airtime_start_ms = k_uptime_get();
	/* The operations in flight stay, the peaks start from them */
	mdm_stats.in_flight_peak = mdm_stats.in_flight;
	mdm_stats.tx_in_flight_peak = mdm_stats.tx_in_flight;
	mdm_stats.tx_bytes_peak = mdm_stats.tx_bytes;
	mdm_stats.tx_bytes_largest = 0;
	mdm_stats.table_full = 0;
	k_spin_unlock(&stats_lock, key);
}

static void stats_op_class_print(dect_phy_mac_print_fn print, const void *context,
				 enum dect_phy_mac_stats_op_class op_class)
{
	char line[96];
	size_t length = 0;

	for (int failure = 0; failure < DECT_PHY_MAC_STATS_FAIL_COUNT; failure++) {
		uint32_t count = dect_phy_mac_stats_op_failures_get(op_class, failure);

		if (!count) {
			continue;
		}
		length += snprintk(line + length, sizeof(line) - length, "%s%s %u",
				   length ? ", " : "", failure_names[failure], count);
		length = MIN(length, sizeof(line) - 1);
	}
	if (length) {
		print(context, "    %s: %s", op_class_names[op_class], line);
	}
}

/* Radio time that the scheduler reserved, by operation class, in milliseconds and in percent of
 * the time since boot or the reset. The time of a TX includes its HARQ feedback or response
 * window. The rest is time that nothing reserved.
 */
static void stats_airtime_print(dect_phy_mac_print_fn print, const void *context)
{
	uint64_t ticks[DECT_PHY_MAC_STATS_OP_COUNT];
	uint32_t ops[DECT_PHY_MAC_STATS_OP_COUNT];
	uint64_t total_ticks = 0;
	int64_t elapsed_ms;
	uint64_t elapsed_x10;
	uint64_t ms_x10;
	uint32_t pct_x10;
	k_spinlock_key_t key = k_spin_lock(&stats_lock);

	memcpy(ticks, airtime_ticks, sizeof(ticks));
	memcpy(ops, airtime_ops, sizeof(ops));
	elapsed_ms = k_uptime_get() - airtime_start_ms;
	k_spin_unlock(&stats_lock, key);

	for (int c = 0; c < DECT_PHY_MAC_STATS_OP_COUNT; c++) {
		total_ticks += ticks[c];
	}
	if (!total_ticks || elapsed_ms <= 0) {
		return;
	}
	elapsed_x10 = (uint64_t)elapsed_ms * 10U;
	print(context, "  Radio time reserved by the scheduler in %u.%03u s:",
	      (uint32_t)(elapsed_ms / 1000), (uint32_t)(elapsed_ms % 1000));
	for (int c = 0; c < DECT_PHY_MAC_STATS_OP_COUNT; c++) {
		if (!ops[c]) {
			continue;
		}
		ms_x10 = ticks[c] * 10U / NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
		pct_x10 = (uint32_t)(ms_x10 * 1000U / elapsed_x10);
		print(context, "    %s: %u operations, %u.%u ms, %u.%u%%", op_class_names[c],
		      ops[c], (uint32_t)(ms_x10 / 10U), (uint32_t)(ms_x10 % 10U), pct_x10 / 10U,
		      pct_x10 % 10U);
	}
	ms_x10 = total_ticks * 10U / NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
	pct_x10 = (uint32_t)MIN(ms_x10 * 1000U / elapsed_x10, 1000U);
	print(context, "    Total reserved %u.%u%%, not reserved %u.%u%%", pct_x10 / 10U,
	      pct_x10 % 10U, (1000U - pct_x10) / 10U, (1000U - pct_x10) % 10U);
}

void dect_phy_mac_stats_print(dect_phy_mac_print_fn print, const void *context)
{
	uint32_t crc_pcc = dect_phy_mac_stats_rx_crc_get(false);
	uint32_t crc_pdc = dect_phy_mac_stats_rx_crc_get(true);
	uint32_t gate_total = 0;
	uint32_t delayed = 0;
	uint32_t late_us;
	uint32_t unknown;
	uint32_t span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_COUNT];
	uint32_t deferrals[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_COUNT];
	struct dect_phy_mac_stats_sched_context late_context;
	struct stats_crc_peer peers[STATS_CRC_PEER_COUNT];
	k_spinlock_key_t key;
	struct stats_mdm mdm_snapshot;
	bool any_operation = false;

	for (int c = 0; c < DECT_PHY_MAC_STATS_OP_COUNT; c++) {
		delayed += dect_phy_mac_stats_op_failures_get(
			c, DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED);
		for (int f = 0; f < DECT_PHY_MAC_STATS_FAIL_COUNT; f++) {
			any_operation |= dect_phy_mac_stats_op_failures_get(c, f) != 0;
		}
	}
	for (int r = 0; r < DECT_PHY_MAC_STATS_SEC_GATE_COUNT; r++) {
		gate_total += dect_phy_mac_stats_sec_gate_get(r);
	}
	key = k_spin_lock(&stats_lock);
	memcpy(peers, crc_peers, sizeof(peers));
	unknown = crc_unknown;
	late_us = sched_late_max_us;
	late_context = sched_late_context;
	memcpy(span_us, sched_span_max_us, sizeof(span_us));
	memcpy(deferrals, sched_deferrals, sizeof(deferrals));
	k_spin_unlock(&stats_lock, key);

	stats_airtime_print(print, context);
	key = k_spin_lock(&stats_lock);
	mdm_snapshot = mdm_stats;
	k_spin_unlock(&stats_lock, key);
	if (mdm_snapshot.in_flight_peak) {
		print(context, "Operations in the modem (it accepts 31): now %u, at most %u; "
		      "TX now %u (%u bytes of data), at most %u (%u bytes), largest TX data %u "
		      "bytes%s",
		      mdm_snapshot.in_flight, mdm_snapshot.in_flight_peak,
		      mdm_snapshot.tx_in_flight, mdm_snapshot.tx_bytes,
		      mdm_snapshot.tx_in_flight_peak, mdm_snapshot.tx_bytes_peak,
		      mdm_snapshot.tx_bytes_largest,
		      mdm_snapshot.table_full ? ", some operations not counted" : "");
	}
	print(context, "Error statistics (counted since boot or since the latest reset):");
	if (!any_operation && !crc_pcc && !crc_pdc && !gate_total &&
	    !dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_SCHED_OVERLAP) &&
	    !dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_HARQ_DISCARD) &&
	    !dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_LOG_SUPPRESSED)) {
		print(context, "  none");
		return;
	}
	if (any_operation) {
		print(context, "  Failed operations:");
		for (int c = 0; c < DECT_PHY_MAC_STATS_OP_COUNT; c++) {
			stats_op_class_print(print, context, c);
		}
	}
	if (delayed) {
		print(context, "  Scheduler dispatched %u operations late, at most %u.%03u ms",
		      delayed, late_us / 1000, late_us % 1000);
		/* The longest spans tell whether the scheduler thread itself stalled. */
		print(context, "    Longest spans of the scheduler thread, in ms:");
		print(context, "      event wait %u.%03u, list lock wait %u.%03u, dispatch pass "
		      "%u.%03u, other event %u.%03u, modem submit %u.%03u",
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_EVENT_WAIT] / 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_EVENT_WAIT] % 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_LIST_LOCK_WAIT] / 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_LIST_LOCK_WAIT] % 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_PASS] / 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_PASS] % 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_OTHER_EVENT] / 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_OTHER_EVENT] % 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_MODEM_SUBMIT] / 1000,
		      span_us[DECT_PHY_MAC_STATS_SCHED_SPAN_MODEM_SUBMIT] % 1000);
		print(context, "    Dispatch passes that ended early: operation limit %u, "
		      "in-flight pool empty %u, flow control %u",
		      deferrals[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_OP_LIMIT],
		      deferrals[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_POOL],
		      deferrals[DECT_PHY_MAC_STATS_SCHED_DEFERRAL_FLOW_CONTROL]);
		print(context, "    Longest late dispatch, in ms: event wait %u.%03u, list lock "
		      "wait %u.%03u, pass %u.%03u, modem submit %u.%03u",
		      late_context.event_wait_us / 1000, late_context.event_wait_us % 1000,
		      late_context.list_lock_wait_us / 1000,
		      late_context.list_lock_wait_us % 1000,
		      late_context.pass_us / 1000, late_context.pass_us % 1000,
		      late_context.modem_submit_max_us / 1000,
		      late_context.modem_submit_max_us % 1000);
		print(context, "      Previous event %u took %u.%03u ms, ended %u.%03u ms earlier",
		      late_context.previous_event_id, late_context.previous_event_us / 1000,
		      late_context.previous_event_us % 1000,
		      late_context.previous_end_ago_us / 1000,
		      late_context.previous_end_ago_us % 1000);
		print(context, "      %u operations pending in the modem, previous pass ended "
		      "early for %s", late_context.pending_ops,
		      sched_deferral_names[late_context.previous_deferral]);
	}
	if (dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_SCHED_OVERLAP)) {
		print(context, "  Scheduler dropped %u overlapping operations",
		      dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_SCHED_OVERLAP));
	}
	if (crc_pcc || crc_pdc) {
		print(context, "  RX CRC errors: control part %u, data part %u", crc_pcc, crc_pdc);
		for (int i = 0; i < STATS_CRC_PEER_COUNT; i++) {
			if (peers[i].count) {
				print(context, "    Transmitter short RD ID %u: %u",
				      peers[i].short_rd_id, peers[i].count);
			}
		}
		if (unknown) {
			print(context, "    Transmitter unknown: %u", unknown);
		}
	}
	if (gate_total) {
		print(context, "  PDUs held back by the security TX counter gate: %u", gate_total);
		for (int r = DECT_PHY_MAC_STATS_SEC_GATE_NONE + 1;
		     r < DECT_PHY_MAC_STATS_SEC_GATE_COUNT; r++) {
			if (dect_phy_mac_stats_sec_gate_get(r)) {
				print(context, "    %s: %u", sec_gate_names[r],
				      dect_phy_mac_stats_sec_gate_get(r));
			}
		}
	}
	if (dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_HARQ_DISCARD)) {
		print(context, "  HARQ data discarded after the last retransmission: %u",
		      dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_HARQ_DISCARD));
	}
	if (dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_LOG_SUPPRESSED)) {
		print(context, "  Log messages suppressed by the rate limit: %u",
		      dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_LOG_SUPPRESSED));
	}
}

void dect_phy_mac_stats_summary_print(dect_phy_mac_print_fn print, const void *context)
{
	uint32_t operations = 0;
	uint32_t gate = 0;
	uint32_t crc = dect_phy_mac_stats_rx_crc_get(false) + dect_phy_mac_stats_rx_crc_get(true);

	for (int c = 0; c < DECT_PHY_MAC_STATS_OP_COUNT; c++) {
		for (int f = 0; f < DECT_PHY_MAC_STATS_FAIL_COUNT; f++) {
			operations += dect_phy_mac_stats_op_failures_get(c, f);
		}
	}
	for (int r = DECT_PHY_MAC_STATS_SEC_GATE_NONE + 1; r < DECT_PHY_MAC_STATS_SEC_GATE_COUNT;
	     r++) {
		gate += dect_phy_mac_stats_sec_gate_get(r);
	}
	if (!operations && !crc && !gate &&
	    !dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_SCHED_OVERLAP) &&
	    !dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_HARQ_DISCARD)) {
		return;
	}
	print(context,
	      "Errors: %u failed operations, %u CRC errors, %u overlaps, %u TX held back, "
	      "%u HARQ discards (see dect mac stats)",
	      operations, crc, dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_SCHED_OVERLAP), gate,
	      dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_HARQ_DISCARD));
}
