/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/ztest.h>

#include <nrf_modem_dect_phy.h>

#include "dect_phy_api_scheduler.h"
#include "dect_phy_mac_print_capture.h"
#include "dect_phy_mac_stats.h"
#include "dect_phy_ops.h"

#define MAX_LINES 24
#define LINE_SIZE 256

static char lines[MAX_LINES][LINE_SIZE];
static int line_count;

static void collect_print(const void *context, const char *fmt, ...)
{
	va_list args;

	ARG_UNUSED(context);
	zassert_true(line_count < MAX_LINES);
	va_start(args, fmt);
	vsnprintf(lines[line_count++], LINE_SIZE, fmt, args);
	va_end(args);
}

static bool has_line(const char *text)
{
	for (int i = 0; i < line_count; i++) {
		if (strstr(lines[i], text)) {
			return true;
		}
	}
	return false;
}

static void print_stats(void)
{
	line_count = 0;
	dect_phy_mac_stats_print(collect_print, NULL);
}

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	dect_phy_mac_stats_reset();
	line_count = 0;
}

ZTEST_SUITE(dect_mac_stats, NULL, NULL, before, NULL, NULL);

ZTEST(dect_mac_stats, test_handles_map_to_the_operation_that_uses_them)
{
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_TX_HANDLE),
		      DECT_PHY_MAC_STATS_OP_CLUSTER_BEACON_TX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_NW_TX_HANDLE),
		      DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_RA_RX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END),
		      DECT_PHY_MAC_STATS_OP_RA_RX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE),
		      DECT_PHY_MAC_STATS_OP_RA_RESPONSE_TX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CLIENT_RA_TX_HANDLE),
		      DECT_PHY_MAC_STATS_OP_CLIENT_DATA_TX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_CLIENT_DATA_TX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE),
		      DECT_PHY_MAC_STATS_OP_ASSOCIATION);
	zassert_equal(dect_phy_mac_stats_op_class_get(
			      DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_ASSOCIATION);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE),
		      DECT_PHY_MAC_STATS_OP_KEEP_ALIVE);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_HARQ);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_HARQ);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE),
		      DECT_PHY_MAC_STATS_OP_FT_DATA_TX);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_DIRECT);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_CHILD_RELEASE_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_CHILD_RELEASE);
	zassert_equal(dect_phy_mac_stats_op_class_get(DECT_PHY_MAC_MESH_SCAN_HANDLE_START),
		      DECT_PHY_MAC_STATS_OP_SCAN);
	zassert_equal(dect_phy_mac_stats_op_class_get(0xdeadbeef), DECT_PHY_MAC_STATS_OP_OTHER);
	zassert_str_equal(dect_phy_mac_stats_handle_name(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START),
			  "RA RX");
}

ZTEST(dect_mac_stats, test_failures_are_counted_by_kind)
{
	const uint32_t handle = DECT_PHY_MAC_BEACON_NW_TX_HANDLE;

	zassert_equal(dect_phy_mac_stats_op_failed(
			      handle, NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE),
		      DECT_PHY_MAC_STATS_FAIL_LATE_START);
	zassert_equal(dect_phy_mac_stats_op_failed(
			      handle, NRF_MODEM_DECT_PHY_ERR_LBT_START_TIME_LATE),
		      DECT_PHY_MAC_STATS_FAIL_LATE_START);
	zassert_equal(dect_phy_mac_stats_op_failed(
			      handle, NRF_MODEM_DECT_PHY_ERR_RF_START_TIME_LATE),
		      DECT_PHY_MAC_STATS_FAIL_LATE_START);
	zassert_equal(dect_phy_mac_stats_op_failed(handle, NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY),
		      DECT_PHY_MAC_STATS_FAIL_LBT_BUSY);
	zassert_equal(dect_phy_mac_stats_op_failed(handle, DECT_SCHEDULER_DELAYED_ERROR),
		      DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED);
	zassert_equal(dect_phy_mac_stats_op_failed(handle, DECT_SCHEDULER_OP_TO_MODEM_ERROR),
		      DECT_PHY_MAC_STATS_FAIL_OTHER);

	zassert_equal(dect_phy_mac_stats_op_failures_get(DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX,
							 DECT_PHY_MAC_STATS_FAIL_LATE_START), 3);
	zassert_equal(dect_phy_mac_stats_op_failures_get(DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX,
							 DECT_PHY_MAC_STATS_FAIL_LBT_BUSY), 1);
	zassert_equal(dect_phy_mac_stats_op_failures_get(DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX,
							 DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED), 1);
	zassert_equal(dect_phy_mac_stats_op_failures_get(DECT_PHY_MAC_STATS_OP_RA_RX,
							 DECT_PHY_MAC_STATS_FAIL_LATE_START), 0);
}

ZTEST(dect_mac_stats, test_print_lists_only_what_happened)
{
	print_stats();
	zassert_equal(line_count, 2);
	zassert_true(has_line("none"));

	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
					   DECT_SCHEDULER_DELAYED_ERROR);
	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
					   DECT_SCHEDULER_DELAYED_ERROR);
	dect_phy_mac_stats_sched_late(12345, NULL);
	dect_phy_mac_stats_sched_late(500, NULL);
	print_stats();
	zassert_false(has_line("none"));
	zassert_true(has_line("RA RX: scheduler delayed 2"));
	zassert_true(has_line("at most 12.345 ms"));
	zassert_false(has_line("LBT busy"));
	zassert_false(has_line("CRC"));
}

ZTEST(dect_mac_stats, test_modem_operations_in_flight_are_counted)
{
	dect_phy_mac_stats_mdm_op_submitted(10, 0);
	dect_phy_mac_stats_mdm_op_submitted(11, 300);
	dect_phy_mac_stats_mdm_op_submitted(12, 700);
	dect_phy_mac_stats_mdm_op_completed(11);
	dect_phy_mac_stats_mdm_op_completed(99);
	print_stats();
	zassert_true(has_line("now 2, at most 3; TX now 1 (700 bytes of data), at most 2 "
			      "(1000 bytes), largest TX data 700 bytes"));

	dect_phy_mac_stats_mdm_op_completed(10);
	dect_phy_mac_stats_mdm_op_completed(12);
	dect_phy_mac_stats_reset();
	line_count = 0;
	print_stats();
	zassert_false(has_line("Operations in the modem"));
}

ZTEST(dect_mac_stats, test_scheduler_stall_context_is_kept_for_the_longest_delay)
{
	struct dect_phy_mac_stats_sched_context longest = {
		.event_wait_us = 871000,
		.list_lock_wait_us = 12,
		.pass_us = 871500,
		.modem_submit_max_us = 3400,
		.previous_event_us = 250,
		.previous_end_ago_us = 1500000,
		.pending_ops = 7,
		.previous_event_id = 2,
		.previous_deferral = DECT_PHY_MAC_STATS_SCHED_DEFERRAL_FLOW_CONTROL,
	};
	struct dect_phy_mac_stats_sched_context shorter = {
		.event_wait_us = 1,
		.pending_ops = 1,
	};

	dect_phy_mac_stats_sched_span(DECT_PHY_MAC_STATS_SCHED_SPAN_EVENT_WAIT, 871000);
	dect_phy_mac_stats_sched_span(DECT_PHY_MAC_STATS_SCHED_SPAN_EVENT_WAIT, 20);
	dect_phy_mac_stats_sched_span(DECT_PHY_MAC_STATS_SCHED_SPAN_MODEM_SUBMIT, 3400);
	dect_phy_mac_stats_sched_deferred(DECT_PHY_MAC_STATS_SCHED_DEFERRAL_NONE);
	dect_phy_mac_stats_sched_deferred(DECT_PHY_MAC_STATS_SCHED_DEFERRAL_POOL);
	dect_phy_mac_stats_sched_deferred(DECT_PHY_MAC_STATS_SCHED_DEFERRAL_POOL);
	dect_phy_mac_stats_sched_late(871500, &longest);
	dect_phy_mac_stats_sched_late(600, &shorter);
	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
					   DECT_SCHEDULER_DELAYED_ERROR);

	print_stats();
	zassert_true(has_line("event wait 871.000, list lock wait 0.012"));
	zassert_true(has_line("modem submit 3.400"));
	zassert_true(has_line("in-flight pool empty 2"));
	zassert_true(has_line("event wait 871.000, list lock wait 0.012, pass 871.500"));
	zassert_true(has_line("Previous event 2 took 0.250 ms, ended 1500.000 ms earlier"));
	zassert_true(has_line("7 operations pending in the modem, previous pass ended early for "
			      "flow control"));

	dect_phy_mac_stats_reset();
	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
					   DECT_SCHEDULER_DELAYED_ERROR);
	print_stats();
	zassert_true(has_line("in-flight pool empty 0"));
	zassert_true(has_line("event wait 0.000, list lock wait 0.000"));
}

ZTEST(dect_mac_stats, test_the_summary_is_one_line_and_silent_without_errors)
{
	line_count = 0;
	dect_phy_mac_stats_summary_print(collect_print, NULL);
	zassert_equal(line_count, 0);

	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_TX_HANDLE,
					   DECT_SCHEDULER_DELAYED_ERROR);
	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_TX_HANDLE,
					   NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY);
	dect_phy_mac_stats_rx_crc(true, 4);
	dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_WINDOW);
	dect_phy_mac_stats_count(DECT_PHY_MAC_STATS_HARQ_DISCARD);
	dect_phy_mac_stats_summary_print(collect_print, NULL);
	zassert_equal(line_count, 1);
	zassert_true(has_line("2 failed operations, 1 CRC errors, 0 overlaps, 1 TX held back, "
			      "1 HARQ discards"));
}

ZTEST(dect_mac_stats, test_crc_errors_are_counted_by_transmitter)
{
	dect_phy_mac_stats_rx_crc(true, 5);
	dect_phy_mac_stats_rx_crc(true, 5);
	dect_phy_mac_stats_rx_crc(true, 6);
	dect_phy_mac_stats_rx_crc(false, 0);
	zassert_equal(dect_phy_mac_stats_rx_crc_get(true), 3);
	zassert_equal(dect_phy_mac_stats_rx_crc_get(false), 1);

	print_stats();
	zassert_true(has_line("control part 1, data part 3"));
	zassert_true(has_line("short RD ID 5: 2"));
	zassert_true(has_line("short RD ID 6: 1"));
	zassert_true(has_line("Transmitter unknown: 1"));
}

ZTEST(dect_mac_stats, test_crc_errors_of_many_transmitters_do_not_overflow_the_table)
{
	for (uint16_t id = 1; id <= 20; id++) {
		dect_phy_mac_stats_rx_crc(true, id);
	}
	zassert_equal(dect_phy_mac_stats_rx_crc_get(true), 20);

	line_count = 0;
	dect_phy_mac_stats_print(collect_print, NULL);
	zassert_true(has_line("Transmitter unknown: 12"));
}

ZTEST(dect_mac_stats, test_security_gate_reasons_are_counted)
{
	dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_NONE);
	dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_WINDOW);
	dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_WINDOW);
	dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_RESYNC);

	zassert_equal(dect_phy_mac_stats_sec_gate_get(DECT_PHY_MAC_STATS_SEC_GATE_WINDOW), 2);
	zassert_equal(dect_phy_mac_stats_sec_gate_get(DECT_PHY_MAC_STATS_SEC_GATE_RESYNC), 1);
	zassert_equal(dect_phy_mac_stats_sec_gate_get(DECT_PHY_MAC_STATS_SEC_GATE_NONE), 0);
	zassert_not_null(strstr(dect_phy_mac_stats_sec_gate_last_name(), "resync"));

	print_stats();
	zassert_true(has_line("security TX counter gate: 3"));
}

ZTEST(dect_mac_stats, test_the_log_rate_limit_counts_what_it_suppresses)
{
	uint32_t suppressed = 99;

	zassert_true(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed));
	zassert_equal(suppressed, 0);
	zassert_false(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed));
	zassert_false(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed));
	/* Other message kinds have their own interval */
	zassert_true(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_SCHED_OVERLAP,
						    &suppressed));
	zassert_equal(dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_LOG_SUPPRESSED), 2);

	k_msleep(DECT_PHY_MAC_STATS_LOG_INTERVAL_MS + 10);
	zassert_true(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed));
	zassert_equal(suppressed, 2);
	zassert_false(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed));

	print_stats();
	zassert_true(has_line("suppressed by the rate limit: 3"));
}

ZTEST(dect_mac_stats, test_airtime_is_summed_by_operation_class)
{
	const uint64_t five_ms = 5ULL * NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;

	print_stats();
	zassert_false(has_line("Radio time reserved"), "Nothing reserved yet");

	for (int i = 0; i < 3; i++) {
		dect_phy_mac_stats_airtime(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START + i, five_ms);
	}
	dect_phy_mac_stats_airtime(DECT_PHY_MAC_BEACON_TX_HANDLE, five_ms / 5);
	k_msleep(100);
	print_stats();
	zassert_true(has_line("Radio time reserved by the scheduler"));
	zassert_true(has_line("RA RX: 3 operations, 15.0 ms"));
	zassert_true(has_line("Cluster Beacon TX: 1 operations, 1.0 ms"));
	zassert_true(has_line("Total reserved"));
	zassert_false(has_line("PT data TX"));
}

ZTEST(dect_mac_stats, test_reset_clears_everything)
{
	uint32_t suppressed;

	(void)dect_phy_mac_stats_op_failed(DECT_PHY_MAC_BEACON_TX_HANDLE,
					   DECT_SCHEDULER_DELAYED_ERROR);
	dect_phy_mac_stats_count(DECT_PHY_MAC_STATS_SCHED_OVERLAP);
	dect_phy_mac_stats_count(DECT_PHY_MAC_STATS_HARQ_DISCARD);
	dect_phy_mac_stats_rx_crc(true, 3);
	dect_phy_mac_stats_sec_gate(DECT_PHY_MAC_STATS_SEC_GATE_HPC);
	dect_phy_mac_stats_sched_late(1000, NULL);
	dect_phy_mac_stats_airtime(DECT_PHY_MAC_BEACON_TX_HANDLE, 1000);
	(void)dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed);
	(void)dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed);

	dect_phy_mac_stats_reset();
	print_stats();
	zassert_true(has_line("none"));
	zassert_false(has_line("Radio time reserved"));
	zassert_equal(dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_SCHED_OVERLAP), 0);
	zassert_equal(dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_HARQ_DISCARD), 0);
	zassert_equal(dect_phy_mac_stats_rx_crc_get(true), 0);
	/* The first message after the reset is logged at once */
	zassert_true(dect_phy_mac_stats_log_allowed(DECT_PHY_MAC_STATS_LOG_RX_CRC, &suppressed));
}

ZTEST(dect_mac_stats, test_captured_lines_are_replayed_in_order)
{
	char buffer[64];
	struct dect_phy_mac_print_capture capture = {
		.buffer = buffer,
		.size = sizeof(buffer),
	};

	dect_phy_mac_print_capture_line(&capture, "first %u", 1);
	dect_phy_mac_print_capture_line(&capture, "second %s", "line with 100%");
	zassert_false(capture.full);

	line_count = 0;
	dect_phy_mac_print_capture_replay(&capture, collect_print, NULL);
	zassert_equal(line_count, 2);
	zassert_str_equal(lines[0], "first 1");
	zassert_str_equal(lines[1], "second line with 100%");
}

ZTEST(dect_mac_stats, test_a_line_that_does_not_fit_marks_the_capture_full)
{
	char buffer[24];
	struct dect_phy_mac_print_capture capture = {
		.buffer = buffer,
		.size = sizeof(buffer),
	};

	dect_phy_mac_print_capture_line(&capture, "short");
	zassert_false(capture.full);
	dect_phy_mac_print_capture_line(&capture, "%s", "this line is longer than the room left");
	zassert_true(capture.full);
	/* Nothing is stored after the line that did not fit */
	dect_phy_mac_print_capture_line(&capture, "x");

	line_count = 0;
	dect_phy_mac_print_capture_replay(&capture, collect_print, NULL);
	zassert_equal(line_count, 1);
	zassert_str_equal(lines[0], "short");
}
