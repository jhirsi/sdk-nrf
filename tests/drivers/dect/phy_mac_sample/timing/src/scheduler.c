/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>
#include <stdio.h>

/* Include the scheduler to observe wakeup events independently of its worker thread. */
#include "dect_phy_api_scheduler.c"
#include "dect_phy_mac_radio.h"
#include "dect_phy_mac_channel.c"
#include "dect_phy_scan.c"

FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_tx, const struct nrf_modem_dect_phy_tx_params *);
FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_tx_rx, const struct nrf_modem_dect_phy_tx_rx_params *);
FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_rssi, const struct nrf_modem_dect_phy_rssi_params *);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_min_margin_between_ops_get);
FAKE_VALUE_FUNC(int8_t, dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_api_scheduler_mdm_op_req_failed_evt_send,
		struct dect_phy_common_op_completed_params *);
FAKE_VOID_FUNC(dect_phy_api_scheduler_suspended_evt_send);
FAKE_VOID_FUNC(dect_phy_api_scheduler_resumed_evt_send);
DECLARE_FAKE_VALUE_FUNC(int, dect_phy_common_rx_op,
		       const struct nrf_modem_dect_phy_rx_params *);
DECLARE_FAKE_VALUE_FUNC(uint64_t, dect_app_modem_time_now);
DECLARE_FAKE_VALUE_FUNC(enum dect_phy_mac_device_type, dect_common_settings_mac_device_type_get);

static dect_phy_mac_radio_token_t reservation;
static const char *const *expected_output;
static size_t expected_output_count;
static size_t output_count;

void dect_phy_mac_sample_log(enum dect_phy_mac_sample_log_level level, const char *fmt, ...)
{
	char line[1024];
	va_list args;

	if (!expected_output) {
		return;
	}
	va_start(args, fmt);
	int len = vsnprintf(line, sizeof(line), fmt, args);

	va_end(args);
	zassert_true(len >= 0 && len < sizeof(line), "Truncated scan output");
	zassert_is_null(strpbrk(line, "\r\n"), "Embedded line break: %s", line);
	zassert_true(output_count < expected_output_count, "Unexpected line: %s", line);
	zassert_equal(strcmp(line, expected_output[output_count]), 0,
		      "Line %zu: %s", output_count, line);
	output_count++;
}

void test_scheduler_purge(void)
{
	dect_phy_api_scheduler_list_purge();
}

static void before(void *fixture)
{
	k_thread_suspend(dect_phy_api_scheduler_th);
	k_timer_stop(&scheduler_timer);
	dect_phy_api_scheduler_list_purge();
	k_msgq_purge(&dect_phy_api_scheduler_op_event_msgq);
	scheduler_data.state = SCHEDULER_STATE_NORMAL;
	atomic_set(&pending_mdm_op_count, 0);
	RESET_FAKE(nrf_modem_dect_phy_tx);
	RESET_FAKE(nrf_modem_dect_phy_tx_rx);
	RESET_FAKE(dect_phy_common_rx_op);
	RESET_FAKE(dect_app_modem_time_now);
	RESET_FAKE(nrf_modem_dect_phy_rssi);
	RESET_FAKE(dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel);
	dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel_fake.return_val = 19;
	k_work_cancel(&channel_work);
	k_work_cancel_delayable(&channel_watchdog_work);
	zassert_false(survey.active);
	reservation = 0;
	expected_output = NULL;
	output_count = 0;
}

static void after(void *fixture)
{
	expected_output = NULL;
	k_timer_stop(&scheduler_timer);
	dect_phy_api_scheduler_list_purge();
	k_msgq_purge(&dect_phy_api_scheduler_op_event_msgq);
	zassert_true(dect_phy_api_scheduler_done_list_is_empty());
	zassert_equal(k_mem_slab_num_used_get(&inflight_slab), 0);
	if (reservation) {
		zassert_ok(dect_phy_mac_radio_cancel(reservation));
	}
}

static void add_rx(dect_phy_api_scheduling_priority_t priority, uint64_t frame_time)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	zassert_not_null(item);
	item->priority = priority;
	conf->frame_time = frame_time;
	conf->length_slots = 1;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
}

static void assert_immediate_wakeup(void)
{
	struct dect_phy_api_scheduler_event event;

	zassert_ok(k_msgq_get(&dect_phy_api_scheduler_op_event_msgq, &event, K_NO_WAIT));
	zassert_equal(event.id, DECT_PHY_API_EVENT_SCHEDULER_NEXT_FRAME);
}

static void add_first_rx(uint64_t frame_time)
{
	add_rx(DECT_PRIORITY1_RX, frame_time);
	assert_immediate_wakeup();
	k_timer_stop(&scheduler_timer);
}

ZTEST(scheduler_timing, test_empty_list_add_wakes_immediately)
{
	add_rx(DECT_PRIORITY1_RX, MS_TO_MODEM_TICKS(100));
	assert_immediate_wakeup();
}

ZTEST(scheduler_timing, test_force_rx_bypasses_nonempty_list_delay)
{
	add_first_rx(MS_TO_MODEM_TICKS(200));
	add_rx(DECT_PRIORITY0_FORCE_RX, MS_TO_MODEM_TICKS(100));
	assert_immediate_wakeup();
}

ZTEST(scheduler_timing, test_force_tx_bypasses_nonempty_list_delay)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item;

	add_first_rx(MS_TO_MODEM_TICKS(200));
	item = dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY0_FORCE_TX;
	conf->frame_time = MS_TO_MODEM_TICKS(100);
	conf->length_slots = 1;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	assert_immediate_wakeup();
}

ZTEST(scheduler_timing, test_normal_rx_preserves_batching_delay)
{
	struct dect_phy_api_scheduler_event event;

	add_first_rx(MS_TO_MODEM_TICKS(200));
	add_rx(DECT_PRIORITY1_RX, MS_TO_MODEM_TICKS(100));
	zassert_equal(k_msgq_get(&dect_phy_api_scheduler_op_event_msgq, &event, K_NO_WAIT),
		      -ENOMSG);
	zassert_true(k_timer_remaining_get(&scheduler_timer) > 0);
}

ZTEST(scheduler_timing, test_channel_results_use_separate_log_lines)
{
	static const char *const lines[] = {
		"-----------------------------------------------------------------------------",
		"RSSI scanning results (meas #1 mdm time 1234):",
		"  channel                               1693",
		"  total scanning count                  201",
		ANSI_COLOR_GREEN "  highest RSSI                          -91" ANSI_RESET_ALL,
		"  lowest RSSI                           -107",
		"Subslot count based results:",
		"  total subslots: 9648",
		"  free subslots: 9648, possible subslots: 0, busy subslots: 0",
		"  not measured subslots: 0, saturated subslots: 0",
		"  Final verdict " ANSI_COLOR_GREEN "FREE" ANSI_RESET_ALL
			" based on SCAN_SUITABLE 75%:",
		"    free: 100.00%, possible: 100.00%",
	};

	memset(&survey, 0, sizeof(survey));
	survey.channel = 1693;
	survey.start = 1234;
	survey.free_threshold = -90;
	survey.busy_threshold = -70;
	survey.expected_symbols = 9648 * DECT_RADIO_SUBSLOT_SYMBOL_COUNT;
	survey.symbols = survey.expected_symbols;
	survey.diagnostics.reports = 201;
	survey.diagnostics.high = -91;
	survey.diagnostics.low = -107;
	survey.diagnostics.free = 9648;
	dect_common_settings_ref_get()->rssi_scan.type_subslots_params.scan_suitable_percent = 75;
	expected_output = lines;
	expected_output_count = ARRAY_SIZE(lines);
	channel_results_print();
	zassert_equal(output_count, ARRAY_SIZE(lines));
}

ZTEST(scheduler_timing, test_saved_rssi_results_use_separate_log_lines)
{
	static const char *const lines[] = {
		"Latest RSSI scanning results:",
		"  channel           1693",
		"  scanning count    201",
		ANSI_COLOR_GREEN "  highest RSSI      -91" ANSI_RESET_ALL,
		"  lowest RSSI       -107",
		"Subslot count based results:",
		"  total subslots: 9648",
		"  free subslots: 9648, possible subslots: 0, busy subslots: 0",
		"  Final verdict " ANSI_COLOR_GREEN ANSI_COLOR_GREEN "FREE"
			ANSI_RESET_ALL ANSI_RESET_ALL " based on SCAN_SUITABLE 75%:",
		"    free: 100.00%, possible: 100.00%",
		"Latest RSSI scanning results listing done.",
	};

	memset(&rssi_scan_data, 0, sizeof(rssi_scan_data));
	rssi_scan_data.results_index = 1;
	rssi_scan_data.total_time_subslots = 9648;
	rssi_scan_data.cmd_params.free_rssi_limit = -90;
	rssi_scan_data.cmd_params.busy_rssi_limit = -70;
	rssi_scan_data.cmd_params.result_verdict_type =
		DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT;
	rssi_scan_data.results[0] = (struct dect_phy_rssi_scan_data_result){
		.channel = 1693,
		.result = DECT_PHY_RSSI_SCAN_VERDICT_FREE,
		.rssi_high_level = -91,
		.rssi_low_level = -107,
		.total_scan_count = 201,
		.subslot_count_type_results = {
			.free_subslot_count = 9648,
			.free_percent = 100,
			.possible_percent = 100,
		},
	};
	dect_common_settings_ref_get()->rssi_scan.type_subslots_params.scan_suitable_percent = 75;
	expected_output = lines;
	expected_output_count = ARRAY_SIZE(lines);
	dect_phy_scan_rssi_latest_results_print();
	zassert_equal(output_count, ARRAY_SIZE(lines));
}

ZTEST(scheduler_timing, test_rssi_subslot_counts_accumulate_without_frame_storage)
{
	static int8_t meas[DECT_RADIO_FRAME_SYMBOL_COUNT];
	const struct nrf_modem_dect_phy_rssi_event event = {
		.meas_start_time = 1234,
		.carrier = 1665,
		.meas_len = ARRAY_SIZE(meas),
		.meas = meas,
	};
	const char *const lines[] = {
		"Subslot count based results:",
		"  total subslots: 14400",
		"  free subslots: 13200, possible subslots: 300, busy subslots: 600",
		"  not measured subslots: 300, saturated subslots: 300",
		"  Final verdict " ANSI_COLOR_GREEN "FREE" ANSI_RESET_ALL
			" based on SCAN_SUITABLE 75%:",
		"    free: 93.62%, possible: 95.74%",
	};
	const struct dect_phy_rssi_scan_data_result_verdict_type_subslot_count *counts =
		&rssi_scan_data.results[0].subslot_count_type_results;

	/* Subslots 0-4: possible, busy, saturated, not measured; the rest are free. */
	memset(meas, -100, sizeof(meas));
	memset(&meas[1 * DECT_RADIO_SUBSLOT_SYMBOL_COUNT], -80, DECT_RADIO_SUBSLOT_SYMBOL_COUNT);
	memset(&meas[2 * DECT_RADIO_SUBSLOT_SYMBOL_COUNT], -60, DECT_RADIO_SUBSLOT_SYMBOL_COUNT);
	meas[3 * DECT_RADIO_SUBSLOT_SYMBOL_COUNT + 1] = 5;
	meas[4 * DECT_RADIO_SUBSLOT_SYMBOL_COUNT + 2] = NRF_MODEM_DECT_PHY_RSSI_NOT_MEASURED;

	memset(&rssi_scan_data, 0, sizeof(rssi_scan_data));
	rssi_scan_data.on_going = true;
	rssi_scan_data.current_channel = 1665;
	rssi_scan_data.total_time_subslots = 14400;
	rssi_scan_data.cmd_params.free_rssi_limit = -90;
	rssi_scan_data.cmd_params.busy_rssi_limit = -70;
	rssi_scan_data.cmd_params.result_verdict_type =
		DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT;
	dect_common_settings_ref_get()->rssi_scan.type_subslots_params.scan_suitable_percent = 75;

	/* Three seconds of reports exceeded the former per-frame heap storage. */
	for (int i = 0; i < 300; i++) {
		dect_phy_scan_rssi_cb_handle(NRF_MODEM_DECT_PHY_SUCCESS, &event);
	}
	zassert_equal(rssi_scan_data.current_scan_count, 300);
	zassert_equal(rssi_scan_data.subslots.measured, 300 * (DECT_RADIO_FRAME_SUBSLOT_COUNT - 1));

	expected_output = lines;
	expected_output_count = ARRAY_SIZE(lines);
	dect_phy_rssi_scan_data_subslot_count_based_results(true);
	zassert_equal(output_count, ARRAY_SIZE(lines));
	zassert_equal(rssi_scan_data.results[0].result, DECT_PHY_RSSI_SCAN_VERDICT_FREE);
	zassert_equal(counts->free_subslot_count, 13200);
	zassert_equal(counts->possible_subslot_count, 300);
	zassert_equal(counts->busy_subslot_count, 600);
	zassert_equal(counts->saturated_subslot_count, 300);
	zassert_equal(counts->not_measured_subslot_count, 300);
	zassert_equal(rssi_scan_data.free_channels[0], 1665);
	output_count = 0;
	dect_phy_rssi_scan_data_subslot_count_based_results(false);
	zassert_equal(output_count, ARRAY_SIZE(lines));
	zassert_equal(counts->free_subslot_count, 13200, "Printing must not add counts twice");
	rssi_scan_data.on_going = false;
}

ZTEST(scheduler_timing, test_rssi_long_scan_clamps_saved_counts_not_verdict)
{
	static int8_t meas[DECT_RADIO_FRAME_SYMBOL_COUNT];
	const struct nrf_modem_dect_phy_rssi_event event = {
		.carrier = 1665,
		.meas_len = ARRAY_SIZE(meas),
		.meas = meas,
	};
	const struct dect_phy_rssi_scan_data_result *result = &rssi_scan_data.results[0];

	memset(&rssi_scan_data, 0, sizeof(rssi_scan_data));
	memset(meas, -100, sizeof(meas));
	rssi_scan_data.on_going = true;
	rssi_scan_data.current_channel = 1665;
	rssi_scan_data.cmd_params.free_rssi_limit = -90;
	rssi_scan_data.cmd_params.busy_rssi_limit = -70;
	rssi_scan_data.cmd_params.result_verdict_type =
		DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT;
	dect_common_settings_ref_get()->rssi_scan.type_subslots_params.scan_suitable_percent = 75;

	for (int i = 0; i < 2000; i++) {
		dect_phy_scan_rssi_cb_handle(NRF_MODEM_DECT_PHY_SUCCESS, &event);
	}
	zassert_equal(rssi_scan_data.subslots.free, 96000);
	dect_phy_rssi_scan_data_subslot_count_based_results(true);
	zassert_equal(result->subslot_count_type_results.free_subslot_count, UINT16_MAX);
	zassert_equal(result->subslot_count_type_results.free_percent, 100);
	zassert_equal(result->result, DECT_PHY_RSSI_SCAN_VERDICT_FREE);
	rssi_scan_data.on_going = false;
}

static struct dect_phy_api_scheduler_list_item *owned_rx(uint64_t start)
{
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = start,
		.duration = MS_TO_MODEM_TICKS(20),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1665,
	};
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	zassert_not_null(item);
	zassert_ok(dect_phy_mac_radio_reserve(&window, &reservation));
	item->phy_op_handle = 1006;
	conf->frame_time = start;
	conf->channel = window.channel;
	conf->duration = MS_TO_MODEM_TICKS(5);
	conf->radio_reservation = reservation;
	conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
	conf->cb_radio_retire = dect_phy_mac_radio_retire;
	return item;
}

static void complete(uint32_t handle)
{
	struct dect_phy_common_op_completed_params params = {
		.handle = handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = UINT32_MAX,
	};

	dect_phy_api_scheduler_done_list_mdm_op_complete(&params, NULL);
}

static void assert_operations(unsigned int count)
{
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, count);
	zassert_equal(status.submitted, count);
}

static int selected_status;
static uint16_t selected_channel;
static struct nrf_modem_dect_phy_rssi_params selected_rssi;

static int selection_rssi_capture(const struct nrf_modem_dect_phy_rssi_params *params)
{
	selected_rssi = *params;
	return 0;
}

static void selection_finished(int status, uint16_t channel)
{
	selected_status = status;
	selected_channel = channel;
}

ZTEST(scheduler_timing, test_channel_survey_real_scheduler_pins_and_drains_cancelled_scan)
{
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint16_t parent = dect_common_utils_channel_min_on_band(1);

	settings->rssi_scan.busy_threshold = -71;
	nrf_modem_dect_phy_rssi_fake.custom_fake = selection_rssi_capture;
	zassert_ok(dect_phy_mac_channel_start(1, &parent, 1, 0, selection_finished));
	channel_worker(&channel_work);
	zassert_true(survey.pending, "survey failed: %d", selected_status);
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(survey.handle);

	zassert_not_null(item);
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, survey.start, &snapshot));
	zassert_equal(nrf_modem_dect_phy_rssi_fake.call_count, 1);
	zassert_equal(selected_rssi.carrier, survey.channel);
	zassert_equal(selected_rssi.start_time, survey.start);
	zassert_equal(selected_rssi.duration, DECT_RADIO_FRAME_SUBSLOT_COUNT);
	assert_operations(1);
	dect_phy_api_scheduler_list_item_dealloc(item);
	dect_phy_mac_channel_stop();
	channel_worker(&channel_work);
	zassert_true(dect_phy_mac_channel_active());
	assert_operations(1);
	complete(survey.handle);
	assert_operations(0);
	channel_worker(&channel_work);
	zassert_false(dect_phy_mac_channel_active());
	zassert_equal(selected_status, -ECANCELED);
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
}

ZTEST(scheduler_timing, test_channel_survey_completion_releases_scan_but_preserves_parent)
{
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 1, .generation = 1},
		.start = 0, .duration = MS_TO_MODEM_TICKS(30),
		.period = MS_TO_MODEM_TICKS(2000), .channel = 1331,
	};
	struct dect_phy_api_scheduler_inflight *snapshot;

	zassert_ok(dect_phy_mac_radio_reserve(&parent, &reservation));
	nrf_modem_dect_phy_rssi_fake.custom_fake = selection_rssi_capture;
	zassert_ok(dect_phy_mac_channel_start(1, &parent.channel, 1, 0, selection_finished));
	channel_worker(&channel_work);
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(survey.handle);

	zassert_not_null(item);
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, survey.start, &snapshot));
	dect_phy_api_scheduler_list_item_dealloc(item);
	assert_operations(1);
	int8_t values[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = selected_rssi.handle, .carrier = selected_rssi.carrier,
		.meas_start_time = selected_rssi.start_time,
		.meas = values, .meas_len = ARRAY_SIZE(values),
	};

	memset(values, -90, sizeof(values));
	zassert_true(dect_phy_mac_channel_rssi(&event));
	complete(selected_rssi.handle);
	assert_operations(0);
	channel_worker(&channel_work);
	uint16_t first_channel = event.carrier;

	zassert_true(dect_phy_mac_channel_active());
	while (dect_phy_mac_channel_active()) {
		item = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(survey.handle);
		zassert_not_null(item);
		zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, survey.start, &snapshot));
		dect_phy_api_scheduler_list_item_dealloc(item);
		event.handle = selected_rssi.handle;
		event.carrier = selected_rssi.carrier;
		event.meas_start_time = selected_rssi.start_time;
		memset(values, -30, sizeof(values));
		zassert_true(dect_phy_mac_channel_rssi(&event));
		complete(selected_rssi.handle);
		channel_worker(&channel_work);
	}
	zassert_ok(selected_status);
	zassert_equal(selected_channel, first_channel);
	zassert_false(dect_phy_mac_channel_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_false(dect_phy_mac_radio_available(&parent));
}

ZTEST(scheduler_timing, test_channel_survey_enqueue_failure_releases_reservation)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t start = dect_phy_ctrl_modem_latency_for_next_op_get(false) +
		US_TO_MODEM_TICKS(settings->scheduler.scheduling_delay_us) +
		MS_TO_MODEM_TICKS(CHANNEL_LEAD_MS);

	add_rx(DECT_PRIORITY1_RX, start);
	zassert_ok(dect_phy_mac_channel_start(1, NULL, 0, 0, selection_finished));
	channel_worker(&channel_work);
	zassert_equal(selected_status, -EBUSY);
	zassert_false(dect_phy_mac_channel_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
	zassert_equal(nrf_modem_dect_phy_rssi_fake.call_count, 0);
}

ZTEST(scheduler_timing, test_ft_survey_owns_entire_multiframe_measurement_until_completion)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	struct dect_phy_api_scheduler_inflight *snapshot;

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_FT;
	settings->rssi_scan.time_per_channel_ms = 2010;
	nrf_modem_dect_phy_rssi_fake.custom_fake = selection_rssi_capture;
	zassert_ok(dect_phy_mac_channel_start(1, NULL, 0, 0, selection_finished));
	channel_worker(&channel_work);
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(survey.handle);

	zassert_not_null(item);
	zassert_equal(item->sched_config.duration, MS_TO_MODEM_TICKS(2010));
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, survey.start, &snapshot));
	zassert_equal(selected_rssi.duration, 201 * DECT_RADIO_FRAME_SUBSLOT_COUNT);
	dect_phy_api_scheduler_list_item_dealloc(item);
	struct dect_phy_mac_radio_window overlap = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 1, .generation = 1},
		.start = selected_rssi.start_time + MS_TO_MODEM_TICKS(2000),
		.duration = MS_TO_MODEM_TICKS(10), .channel = selected_rssi.carrier,
	};

	zassert_false(dect_phy_mac_radio_available(&overlap));
	dect_phy_mac_channel_stop();
	channel_worker(&channel_work);
	assert_operations(1);
	zassert_false(dect_phy_mac_radio_available(&overlap));
	complete(selected_rssi.handle);
	channel_worker(&channel_work);
	assert_operations(0);
	zassert_true(dect_phy_mac_radio_available(&overlap));
	zassert_equal(selected_status, -ECANCELED);
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT;
	settings->rssi_scan.time_per_channel_ms = 0;
}

ZTEST(scheduler_timing, test_owned_rx_is_pinned_before_submission_and_retired_on_completion)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;

	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	zassert_not_null(snapshot);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	assert_operations(1);
	dect_phy_api_scheduler_done_list_purge();
	assert_operations(1);
	complete(1006);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_retired_owner_never_reaches_modem)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;

	zassert_ok(dect_phy_mac_radio_cancel(reservation));
	reservation = 0;
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item,
		item->sched_config.frame_time, &snapshot), -ENOENT);
	zassert_is_null(snapshot);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_overlapping_repeated_handle_cannot_replace_completion_owner)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot, *second;

	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item,
		item->sched_config.frame_time + MS_TO_MODEM_TICKS(2000), &second), -EBUSY);
	zassert_is_null(second);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	assert_operations(1);
	complete(1006);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_combined_transaction_retains_airtime_until_both_completions)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;

	item->priority = DECT_PRIORITY0_FORCE_TX;
	conf->length_slots = 1;
	conf->duration = 0;
	conf->tx.encoded_payload_pdu = dect_phy_mac_mem_calloc(1, 1);
	zassert_not_null(conf->tx.encoded_payload_pdu);
	conf->tx.combined_tx_rx_use = true;
	conf->tx.combined_rx_op.handle = 1007;
	conf->tx.combined_rx_op.start_time = MS_TO_MODEM_TICKS(1);
	conf->tx.combined_rx_op.duration = MS_TO_MODEM_TICKS(5);
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot));
	zassert_equal(nrf_modem_dect_phy_tx_rx_fake.call_count, 1);
	assert_operations(1);
	/* Completion order is not part of the ownership contract. */
	complete(1007);
	assert_operations(1);
	complete(1006);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_complete_transaction_must_fit_reservation)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;

	item->priority = DECT_PRIORITY0_FORCE_TX;
	conf->length_slots = 1;
	conf->tx.combined_tx_rx_use = true;
	conf->tx.combined_rx_op.handle = 1007;
	conf->tx.combined_rx_op.start_time = MS_TO_MODEM_TICKS(1);
	conf->tx.combined_rx_op.duration = MS_TO_MODEM_TICKS(20);
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time,
							    &snapshot), -EINVAL);
	zassert_is_null(snapshot);
	zassert_equal(nrf_modem_dect_phy_tx_rx_fake.call_count, 0);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_owned_combined_transaction_rejects_ambiguous_handles)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;

	item->priority = DECT_PRIORITY0_FORCE_TX;
	conf->length_slots = 1;
	conf->tx.combined_tx_rx_use = true;
	conf->tx.combined_rx_op.duration = MS_TO_MODEM_TICKS(5);
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot),
		      -EINVAL);
	zassert_is_null(snapshot);
	conf->tx.combined_rx_op.handle = item->phy_op_handle;
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot),
		      -EINVAL);
	zassert_is_null(snapshot);
	zassert_equal(nrf_modem_dect_phy_tx_rx_fake.call_count, 0);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_one_shot_queue_removal_releases_unsubmitted_reservation)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_mac_radio_status status;

	item->sched_config.cb_radio_release = dect_phy_mac_radio_release;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	reservation = 0;
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(item->phy_op_handle);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
}

ZTEST(scheduler_timing, test_one_shot_dispatch_releases_grant_but_pins_entire_transaction)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;
	struct dect_phy_mac_radio_status status;

	item->priority = DECT_PRIORITY0_FORCE_TX;
	conf->length_slots = 1;
	conf->duration = 0;
	conf->tx.encoded_payload_pdu = dect_phy_mac_mem_calloc(1, 1);
	zassert_not_null(conf->tx.encoded_payload_pdu);
	conf->tx.combined_tx_rx_use = true;
	conf->tx.combined_rx_op.handle = 1007;
	conf->tx.combined_rx_op.start_time = MS_TO_MODEM_TICKS(1);
	conf->tx.combined_rx_op.duration = MS_TO_MODEM_TICKS(5);
	conf->cb_radio_release = dect_phy_mac_radio_release;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	reservation = 0;
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(nrf_modem_dect_phy_tx_rx_fake.call_count, 1);
	zassert_equal(atomic_get(&pending_mdm_op_count), 2);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	assert_operations(1);
	dect_phy_api_scheduler_done_list_purge();
	complete(1006);
	assert_operations(1);
	complete(1007);
	assert_operations(0);
}

ZTEST(scheduler_timing, test_owned_combined_duration_overflow_never_reaches_modem)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;

	item->priority = DECT_PRIORITY0_FORCE_TX;
	item->sched_config.length_slots = 1;
	item->sched_config.tx.combined_tx_rx_use = true;
	item->sched_config.tx.combined_rx_op.start_time = UINT64_MAX;
	item->sched_config.tx.combined_rx_op.duration = 1;
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item,
		item->sched_config.frame_time, &snapshot), -ERANGE);
	zassert_is_null(snapshot);
	zassert_equal(nrf_modem_dect_phy_tx_rx_fake.call_count, 0);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_retired_parent_queued_transaction_never_reaches_modem)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_mac_radio_status status;

	item->sched_config.cb_radio_release = dect_phy_mac_radio_release;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	reservation = 0;
	dect_phy_mac_radio_parent_retire(42);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
	zassert_true(dect_phy_api_scheduler_list_is_empty());
}

ZTEST(scheduler_timing, test_one_shot_modem_rejection_releases_all_ownership)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_mac_radio_status status;

	item->sched_config.cb_radio_release = dect_phy_mac_radio_release;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_common_rx_op_fake.return_val = -EIO;
	reservation = 0;
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
	zassert_true(dect_phy_api_scheduler_done_list_is_empty());
}

ZTEST(scheduler_timing, test_dispatch_rejection_retires_owned_snapshot)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));

	dect_app_modem_time_now_fake.return_val = 0;
	dect_phy_common_rx_op_fake.return_val = -EIO;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	assert_operations(0);
	zassert_true(dect_phy_api_scheduler_list_is_empty());
}

ZTEST(scheduler_timing, test_stale_timestamp_cannot_retire_reused_owned_handle)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;

	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(50);
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	struct dect_phy_common_op_completed_params old = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(49),
	};

	dect_phy_api_scheduler_done_list_mdm_op_complete(&old, NULL);
	assert_operations(1);
	old.time = MS_TO_MODEM_TICKS(105);
	dect_phy_api_scheduler_done_list_mdm_op_complete(&old, NULL);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_requeue_failure_does_not_retire_accepted_airtime)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *blocker =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	zassert_not_null(blocker);
	conf->frame_time = MS_TO_MODEM_TICKS(2100);
	conf->length_slots = 1;
	blocker->priority = DECT_PRIORITY0_FORCE_RX;
	blocker->phy_op_handle = 9000;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(blocker));
	item->sched_config.interval_mdm_ticks = MS_TO_MODEM_TICKS(2000);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	assert_operations(1);
	complete(1006);
	assert_operations(0);
}

static uint32_t submitted_generation;
static uint32_t completed_generation;
static uint64_t completed_frame;

static void generation_submitted(struct dect_phy_common_op_completed_params *params,
				 uint64_t frame_time)
{
	submitted_generation = params->scheduler_generation;
}

static void generation_completed(struct dect_phy_common_op_completed_params *params,
				 uint64_t frame_time)
{
	completed_generation = params->scheduler_generation;
	completed_frame = frame_time;
}

static struct dect_phy_api_scheduler_list_item *generation_rx(uint64_t start)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(start);

	item->sched_config.scheduler_generation = 7;
	item->sched_config.cb_op_to_mdm = generation_submitted;
	item->sched_config.cb_op_completed = generation_completed;
	submitted_generation = 0;
	completed_generation = 0;
	completed_frame = 0;
	return item;
}

ZTEST(scheduler_timing, test_callbacks_keep_submitted_generation_after_periodic_requeue)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	struct dect_phy_api_scheduler_list_item *item = generation_rx(start);

	item->sched_config.interval_mdm_ticks = MS_TO_MODEM_TICKS(2000);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(submitted_generation, 7);
	zassert_equal(completed_generation, 0);
	item = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(1006);
	zassert_not_null(item);
	zassert_equal(item->sched_config.frame_time, MS_TO_MODEM_TICKS(2100));
	item->sched_config.scheduler_generation = 8;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	complete(1006);
	zassert_equal(completed_generation, 7);
	zassert_equal(completed_frame, start);
	assert_operations(0);
}

ZTEST(scheduler_timing, test_modem_rejection_callbacks_keep_scheduled_generation)
{
	struct dect_phy_api_scheduler_list_item *item = generation_rx(MS_TO_MODEM_TICKS(100));

	dect_phy_common_rx_op_fake.return_val = -EIO;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(submitted_generation, 7);
	zassert_equal(completed_generation, 7);
	zassert_equal(completed_frame, MS_TO_MODEM_TICKS(100));
	assert_operations(0);
}

ZTEST(scheduler_timing, test_suspended_repeating_rx_completes_without_in_flight_record)
{
	struct dect_phy_api_scheduler_list_item *item = generation_rx(MS_TO_MODEM_TICKS(100));

	item->sched_config.interval_mdm_ticks = MS_TO_MODEM_TICKS(2000);
	scheduler_data.state = SCHEDULER_STATE_SUSPENDED;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_equal(completed_generation, 7);
	zassert_equal(completed_frame, MS_TO_MODEM_TICKS(100));
	zassert_true(dect_phy_api_scheduler_done_list_is_empty());
	zassert_equal(k_mem_slab_num_used_get(&inflight_slab), 0);

	/* The next occurrence must reach the modem once the scheduler resumes. */
	scheduler_data.state = SCHEDULER_STATE_NORMAL;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(1700);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(2105),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_api_scheduler_done_list_mdm_op_complete(&completed, NULL);
	zassert_equal(completed_frame, MS_TO_MODEM_TICKS(2100));
	assert_operations(0);
}

ZTEST(scheduler_timing, test_in_flight_pool_exhaustion_defers_dispatch)
{
	struct dect_phy_api_scheduler_list_item *item = generation_rx(MS_TO_MODEM_TICKS(100));
	void *blocks[DECT_PHY_API_SCHEDULER_INFLIGHT_MAX];
	unsigned int failures =
		dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count;

	for (int i = 0; i < ARRAY_SIZE(blocks); i++) {
		zassert_ok(k_mem_slab_alloc(&inflight_slab, &blocks[i], K_NO_WAIT));
	}
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_equal(submitted_generation, 0);
	zassert_equal(completed_generation, 0);
	zassert_equal(dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count, failures);
	k_mem_slab_free(&inflight_slab, blocks[0]);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(submitted_generation, 7);
	complete(1006);
	zassert_equal(completed_generation, 7);
	for (int i = 1; i < ARRAY_SIZE(blocks); i++) {
		k_mem_slab_free(&inflight_slab, blocks[i]);
	}
	assert_operations(0);
}

ZTEST(scheduler_timing, test_delayed_callbacks_keep_scheduled_generation)
{
	struct dect_phy_api_scheduler_list_item *item = generation_rx(MS_TO_MODEM_TICKS(100));

	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(200);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_equal(submitted_generation, 7);
	zassert_equal(completed_generation, 7);
	zassert_equal(completed_frame, MS_TO_MODEM_TICKS(100));
}

static uint32_t late_rx_duration;
static uint32_t observed_rx_duration;
static unsigned int late_payload_calls;
static int late_payload_result;
static size_t late_payload_capacity;

static uint32_t late_rx_get(uint32_t handle, uint64_t frame_time)
{
	zassert_equal(handle, 1006);
	zassert_equal(frame_time, MS_TO_MODEM_TICKS(100));
	assert_operations(0);
	return late_rx_duration;
}

static int rx_duration_capture(const struct nrf_modem_dect_phy_rx_params *params)
{
	observed_rx_duration = params->duration;
	return 0;
}

static uint32_t full_period_rx_get(uint32_t handle, uint64_t frame_time)
{
	return MS_TO_MODEM_TICKS(1000);
}

static void full_period_tracking_check(void)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	struct dect_phy_api_scheduler_list_item *item = generation_rx(start);

	/* Plain PT tracking has no periodic reservation and can widen to a full period. */
	zassert_ok(dect_phy_mac_radio_cancel(reservation));
	reservation = 0;
	item->sched_config.radio_reservation = 0;
	item->sched_config.cb_radio_prepare = NULL;
	item->sched_config.cb_radio_retire = NULL;
	item->sched_config.cb_rx_duration_get = full_period_rx_get;
	item->sched_config.interval_mdm_ticks = MS_TO_MODEM_TICKS(1000);
	unsigned int failures =
		dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(item->sched_config.frame_time, MS_TO_MODEM_TICKS(1100));
	struct dect_phy_api_scheduler_inflight *snapshot =
		dect_phy_api_scheduler_done_list_item_find_by_phy_handle(1006);

	zassert_not_null(snapshot);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(700);
	for (int i = 0; i < 3; i++) {
		dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
		zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
		zassert_equal(completed_generation, 0);
		zassert_equal(item->sched_config.frame_time, MS_TO_MODEM_TICKS(1100));
		zassert_equal_ptr(dect_phy_api_scheduler_done_list_item_find_by_phy_handle(1006),
				  snapshot);
	}
	struct dect_phy_api_scheduler_list_item_config *other_conf;
	struct dect_phy_api_scheduler_list_item *other =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&other_conf);

	zassert_not_null(other);
	other->phy_op_handle = 9000;
	other_conf->frame_time = MS_TO_MODEM_TICKS(1150);
	other_conf->duration = MS_TO_MODEM_TICKS(5);
	other_conf->channel = 1665;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(other));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	struct dect_phy_common_op_completed_params completed = {
		.handle = 9000,
		.time = MS_TO_MODEM_TICKS(1155),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_api_scheduler_done_list_mdm_op_complete(&completed, NULL);
	/* Even a late next occurrence must not fabricate completion for the live RX. */
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(1101);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(completed_generation, 0);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	complete(1006);
	zassert_equal(completed_generation, 7);
	zassert_equal(completed_frame, start);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(item->sched_config.frame_time, MS_TO_MODEM_TICKS(2100));
	zassert_equal(completed_frame, start);
	zassert_equal(dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count, failures);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(1700);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 3);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(2700);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 3);
	completed = (struct dect_phy_common_op_completed_params){
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(3100),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_api_scheduler_done_list_mdm_op_complete(&completed, NULL);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(3101);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(item->sched_config.frame_time, MS_TO_MODEM_TICKS(4100));
	zassert_equal(completed_frame, MS_TO_MODEM_TICKS(2100));
	zassert_equal(dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count, failures);
	for (int i = 0; i < 3; i++) {
		uint64_t frame = item->sched_config.frame_time;

		dect_app_modem_time_now_fake.return_val = frame - MS_TO_MODEM_TICKS(400);
		dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
		zassert_equal(dect_phy_common_rx_op_fake.call_count, 4 + i);
		dect_app_modem_time_now_fake.return_val = frame + MS_TO_MODEM_TICKS(600);
		dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
		completed.time = frame + MS_TO_MODEM_TICKS(1001);
		dect_phy_api_scheduler_done_list_mdm_op_complete(&completed, NULL);
		dect_app_modem_time_now_fake.return_val = completed.time;
		dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
		zassert_equal(item->sched_config.frame_time, frame + MS_TO_MODEM_TICKS(2000));
		zassert_equal(completed_frame, frame);
		zassert_equal(dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count,
			      failures);
	}
}

ZTEST(scheduler_timing, test_full_period_tracking_waits_for_previous_terminal_callback)
{
	full_period_tracking_check();
}

ZTEST(scheduler_timing, test_late_rx_duration_precedes_admission)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;

	item->sched_config.cb_rx_duration_get = late_rx_get;
	late_rx_duration = MS_TO_MODEM_TICKS(12);
	dect_phy_common_rx_op_fake.custom_fake = rx_duration_capture;
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	zassert_equal(observed_rx_duration, late_rx_duration);
	zassert_equal(item->sched_config.duration, MS_TO_MODEM_TICKS(5));
	complete(1006);
	late_rx_duration = 0;
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	zassert_equal(observed_rx_duration, MS_TO_MODEM_TICKS(5));
	complete(1006);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_late_rx_rejects_oversize_and_outside_owned_envelope)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_inflight *snapshot;

	item->sched_config.cb_rx_duration_get = late_rx_get;
	late_rx_duration = UINT32_MAX;
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							     &snapshot), -ERANGE);
	late_rx_duration = MS_TO_MODEM_TICKS(21);
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							     &snapshot), -EINVAL);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

static int late_payload(uint8_t *buffer, size_t capacity, uint64_t start,
			 size_t *length, void *context)
{
	assert_operations(1);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_equal(start, MS_TO_MODEM_TICKS(100));
	late_payload_calls++;
	late_payload_capacity = capacity;
	if (late_payload_result) {
		return late_payload_result;
	}
	memset(buffer, 0xa5, capacity);
	*length = capacity;
	return 0;
}

static struct dect_phy_api_scheduler_list_item *late_tx(void)
{
	struct dect_phy_api_scheduler_list_item *item = owned_rx(MS_TO_MODEM_TICKS(100));
	struct dect_phy_api_scheduler_list_item_config_tx *config = &item->sched_config.tx;
	struct dect_phy_header_type2_format1_t *header = (void *)&config->phy_header;

	item->priority = DECT_PRIORITY1_TX;
	item->sched_config.duration = 0;
	item->sched_config.length_slots = 1;
	config->header_type = DECT_PHY_HEADER_TYPE2;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	header->packet_length = 0;
	header->df_mcs = 0;
	config->encoded_payload_pdu = dect_phy_mac_mem_calloc(64, 1);
	zassert_not_null(config->encoded_payload_pdu);
	config->payload_buffer_capacity = 64;
	config->cb_payload_prepare = late_payload;
	late_payload_calls = 0;
	late_payload_result = 0;
	return item;
}

ZTEST(scheduler_timing, test_owned_late_payload_uses_transport_block_capacity)
{
	struct dect_phy_api_scheduler_list_item *item = late_tx();
	struct dect_phy_api_scheduler_inflight *snapshot;

	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	zassert_equal(late_payload_calls, 1);
	zassert_equal(late_payload_capacity, MIN(64, dect_common_utils_slots_in_bytes(1, 0)));
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(item->sched_config.tx.encoded_payload_pdu_size, late_payload_capacity);
	zassert_equal(item->sched_config.tx.encoded_payload_pdu[0], 0xa5);
	complete(1006);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_late_payload_skip_and_error_never_submit)
{
	struct dect_phy_api_scheduler_list_item *item = late_tx();
	struct dect_phy_api_scheduler_inflight *snapshot;

	late_payload_result = -ENODATA;
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							     &snapshot), -ENODATA);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	complete(1006);
	late_payload_result = -EIO;
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							     &snapshot), -EIO);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	complete(1006);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

static int observed_submission_status;

static void submission_capture(struct dect_phy_common_op_completed_params *params,
				uint64_t frame_time)
{
	observed_submission_status = params->status;
}

ZTEST(scheduler_timing, test_skipped_dispatch_reports_skip_and_releases_owned_airtime)
{
	struct dect_phy_api_scheduler_list_item *item = late_tx();
	struct dect_phy_mac_radio_status status;

	late_payload_result = -ENODATA;
	observed_submission_status = 0;
	item->sched_config.cb_op_to_mdm = submission_capture;
	item->sched_config.cb_radio_release = dect_phy_mac_radio_release;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	reservation = 0;
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(observed_submission_status, DECT_SCHEDULER_OP_SKIPPED);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_equal(atomic_get(&pending_mdm_op_count), 0);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
	zassert_equal(status.reservations, 0);
}

ZTEST(scheduler_timing, test_late_tx_lbt_prefix_is_admitted_before_payload_build)
{
	struct dect_phy_api_scheduler_list_item *item = late_tx();
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_mac_radio_window envelope = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(99), .duration = MS_TO_MODEM_TICKS(21),
		.period = MS_TO_MODEM_TICKS(2000), .channel = 1665,
	};

	zassert_ok(dect_phy_mac_radio_replan(reservation, &envelope));
	item->sched_config.tx.phy_lbt_period = MS_TO_MODEM_TICKS(1);
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	dect_phy_mac_radio_release(reservation);
	reservation = 0;
	envelope.period = 0;
	envelope.start = MS_TO_MODEM_TICKS(99);
	envelope.duration = 1;
	zassert_false(dect_phy_mac_radio_available(&envelope));
	complete(1006);
	zassert_true(dect_phy_mac_radio_available(&envelope));
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_owned_tx_cannot_cross_frame)
{
	struct dect_phy_api_scheduler_list_item *item = late_tx();

	item->sched_config.length_slots = 30;
	zassert_is_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_list_item_dealloc(item);
}

static struct dect_phy_api_scheduler_list_item *plain_rx(void)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	zassert_not_null(item);
	item->phy_op_handle = 1006;
	conf->channel = 1665;
	conf->frame_time = MS_TO_MODEM_TICKS(100);
	conf->duration = MS_TO_MODEM_TICKS(5);
	return item;
}

ZTEST(scheduler_timing, test_plain_pt_rx_conflicts_with_raw_and_keeps_legacy_handle)
{
	struct dect_phy_api_scheduler_list_item *item = plain_rx();
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_radio_resource_ctrl_window raw = {
		.owner = {.role = DECT_RADIO_RESOURCE_CTRL_RAW, .generation = 1},
		.start = item->sched_config.frame_time,
		.duration = MS_TO_MODEM_TICKS(5), .channel = 1665,
	};
	dect_radio_resource_ctrl_token_t token;
	uint32_t handle;

	zassert_ok(dect_radio_resource_ctrl_admit(&raw, NULL, NULL, &token, &handle));
	zassert_ok(dect_radio_resource_ctrl_submitted(token));
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, raw.start, &snapshot), -EBUSY);
	zassert_is_null(snapshot);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_equal(dect_radio_resource_ctrl_cancel(token), -EINPROGRESS);
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, raw.start, &snapshot), -EBUSY);
	zassert_ok(dect_radio_resource_ctrl_complete_handle(handle, 0));
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, raw.start, &snapshot));
	zassert_equal(snapshot->phy_op_handle, item->phy_op_handle);
	zassert_not_equal(snapshot->radio_cookie, 0);
	zassert_false(dect_radio_resource_ctrl_available(&raw));
	dect_phy_api_scheduler_list_purge();
	assert_operations(1);
	complete(1006);
	assert_operations(0);
	zassert_true(dect_radio_resource_ctrl_available(&raw));
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_plain_pt_tx_claims_actual_header_lbt_and_transition)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_header_type2_format1_t *header = (void *)&conf->tx.phy_header;
	struct dect_radio_resource_ctrl_window other = {
		.owner = {.role = DECT_RADIO_RESOURCE_CTRL_DRIVER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(100) - 1, .duration = 1, .channel = 1665,
	};
	dect_radio_resource_ctrl_token_t token;
	uint32_t handle;

	zassert_not_null(item);
	item->phy_op_handle = 1006;
	conf->channel = 1665;
	conf->frame_time = MS_TO_MODEM_TICKS(100);
	conf->length_slots = 1;
	conf->tx.header_type = DECT_PHY_HEADER_TYPE2;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	header->packet_length = 1;
	conf->tx.phy_lbt_period = MS_TO_MODEM_TICKS(1);
	dect_phy_ctrl_modem_latency_min_margin_between_ops_get_fake.return_val = 100;
	zassert_ok(dect_radio_resource_ctrl_admit(&other, NULL, NULL, &token, &handle));
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot),
		      -EBUSY);
	zassert_ok(dect_radio_resource_ctrl_cancel(token));
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot));
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_false(dect_radio_resource_ctrl_available(&other));
	other.start = conf->frame_time + 2 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS + 99;
	zassert_false(dect_radio_resource_ctrl_available(&other));
	other.start++;
	zassert_true(dect_radio_resource_ctrl_available(&other));
	complete(1006);
	dect_phy_ctrl_modem_latency_min_margin_between_ops_get_fake.return_val = 0;
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_plain_rssi_uses_actual_operation_start_and_carrier)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_rssi_element(&conf);
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_radio_resource_ctrl_window other = {
		.owner = {.role = DECT_RADIO_RESOURCE_CTRL_DRIVER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(120), .duration = 1, .channel = 1667,
	};
	dect_radio_resource_ctrl_token_t token;

	zassert_not_null(item);
	item->phy_op_handle = 1008;
	conf->channel = 1665;
	conf->frame_time = MS_TO_MODEM_TICKS(100);
	conf->rssi.rssi_op_params = (struct nrf_modem_dect_phy_rssi_params){
		.handle = 1008, .start_time = other.start, .carrier = 1667, .duration = 48,
	};
	zassert_ok(dect_radio_resource_ctrl_reserve(&other, &token));
	zassert_equal(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot),
		      -EBUSY);
	zassert_equal(nrf_modem_dect_phy_rssi_fake.call_count, 0);
	zassert_ok(dect_radio_resource_ctrl_cancel(token));
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, conf->frame_time, &snapshot));
	zassert_equal(nrf_modem_dect_phy_rssi_fake.call_count, 1);
	zassert_false(dect_radio_resource_ctrl_available(&other));
	complete(1008);
	zassert_true(dect_radio_resource_ctrl_available(&other));
	dect_phy_api_scheduler_list_item_dealloc(item);
}

static void channel_item_add(uint32_t handle, uint64_t frame_time, bool rssi)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item =
		rssi ? dect_phy_api_scheduler_list_item_alloc_rssi_element(&conf) :
		       dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	zassert_not_null(item);
	item->phy_op_handle = handle;
	conf->channel = 1665;
	conf->frame_time = frame_time;
	conf->length_slots = 1;
	if (rssi) {
		conf->rssi.rssi_op_params.carrier = 1665;
	}
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
}

static uint16_t channel_item_channel(uint32_t handle, bool rssi)
{
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(handle);
	uint16_t channel;

	zassert_not_null(item);
	channel = item->sched_config.channel;
	if (rssi) {
		zassert_equal(item->sched_config.rssi.rssi_op_params.carrier, channel);
	}
	dect_phy_api_scheduler_list_item_dealloc(item);
	return channel;
}

ZTEST(scheduler_timing, test_channel_update_moves_queued_items_and_reports_earliest)
{
	uint64_t earliest = 0;

	channel_item_add(2001, MS_TO_MODEM_TICKS(300), false);
	channel_item_add(2002, MS_TO_MODEM_TICKS(200), true);
	channel_item_add(2003, MS_TO_MODEM_TICKS(100), false);
	channel_item_add(2010, MS_TO_MODEM_TICKS(50), false);

	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range(
			      2001, 2003, 1671, &earliest), 3);
	zassert_equal(earliest, MS_TO_MODEM_TICKS(100));
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
			      2002, 1673, &earliest), 1);
	zassert_equal(earliest, MS_TO_MODEM_TICKS(200));
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
			      2004, 1675, &earliest), 0);
	zassert_equal(earliest, UINT64_MAX);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle(
			      2003, 1677, NULL), 1);

	zassert_equal(channel_item_channel(2001, false), 1671);
	zassert_equal(channel_item_channel(2002, true), 1673);
	zassert_equal(channel_item_channel(2003, false), 1677);
	zassert_equal(channel_item_channel(2010, false), 1665);
}

static uint64_t channel_item_frame_time(uint32_t handle, uint64_t *period_start,
					 uint64_t *rssi_start)
{
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(handle);
	uint64_t frame_time;

	zassert_not_null(item);
	frame_time = item->sched_config.frame_time;
	*period_start = item->sched_config.interval_period_start;
	*rssi_start = item->sched_config.rssi.rssi_op_params.start_time;
	dect_phy_api_scheduler_list_item_dealloc(item);
	return frame_time;
}

ZTEST(scheduler_timing, test_frame_time_shift_moves_queued_items_after_a_check)
{
	struct dect_phy_api_scheduler_list_item *item;
	uint64_t period_start;
	uint64_t rssi_start;
	uint64_t shift = US_TO_MODEM_TICKS(100);

	channel_item_add(2101, MS_TO_MODEM_TICKS(300), false);
	channel_item_add(2102, MS_TO_MODEM_TICKS(200), true);
	channel_item_add(2110, MS_TO_MODEM_TICKS(50), false);
	item = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(2101);
	zassert_not_null(item);
	item->sched_config.interval_period_mdm_ticks = MS_TO_MODEM_TICKS(500);
	item->sched_config.interval_period_start = MS_TO_MODEM_TICKS(300);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	item = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(2102);
	zassert_not_null(item);
	item->sched_config.rssi.rssi_op_params.start_time = MS_TO_MODEM_TICKS(200);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	/* The check alone changes nothing */
	zassert_equal(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			      2101, 2102, shift, MS_TO_MODEM_TICKS(100), false), 2);
	/* An item that would be before the limit blocks the whole move */
	zassert_equal(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			      2101, 2102, shift, MS_TO_MODEM_TICKS(250), true), -EBUSY);
	zassert_equal(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			      2101, 2102, -(int64_t)shift, MS_TO_MODEM_TICKS(200), true), -EBUSY);
	/* A move that would wrap the time is refused */
	zassert_equal(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			      2110, 2110, -(int64_t)MS_TO_MODEM_TICKS(60), 0, true), -ERANGE);
	zassert_equal(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			      2101, 2102, shift, MS_TO_MODEM_TICKS(100), true), 2);
	zassert_equal(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range(
			      2101, 2102, -(int64_t)(shift / 4), MS_TO_MODEM_TICKS(100), true), 2);

	zassert_equal(channel_item_frame_time(2101, &period_start, &rssi_start),
		      MS_TO_MODEM_TICKS(300) + shift - shift / 4);
	zassert_equal(period_start, MS_TO_MODEM_TICKS(300) + shift - shift / 4);
	zassert_equal(channel_item_frame_time(2102, &period_start, &rssi_start),
		      MS_TO_MODEM_TICKS(200) + shift - shift / 4);
	zassert_equal(rssi_start, MS_TO_MODEM_TICKS(200) + shift - shift / 4);
	zassert_equal(period_start, 0, "No interval period, no start moved");
	zassert_equal(channel_item_frame_time(2110, &period_start, &rssi_start),
		      MS_TO_MODEM_TICKS(50));
}

ZTEST(scheduler_timing, test_plain_rx_late_policy_and_generation_safe_completion)
{
	struct dect_phy_api_scheduler_list_item *item = plain_rx();
	struct dect_phy_api_scheduler_inflight *snapshot;
	struct dect_phy_common_op_completed_params stale = {.handle = 1006, .time = 9};

	item->sched_config.cb_rx_duration_get = late_rx_get;
	late_rx_duration = MS_TO_MODEM_TICKS(12);
	dect_phy_common_rx_op_fake.custom_fake = rx_duration_capture;
	dect_app_modem_time_now_fake.return_val = 10;
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	uint64_t cookie = snapshot->radio_cookie;

	zassert_equal(observed_rx_duration, late_rx_duration);
	dect_phy_api_scheduler_done_list_mdm_op_complete(&stale, NULL);
	assert_operations(1);
	stale.time = 10;
	dect_phy_api_scheduler_done_list_mdm_op_complete(&stale, NULL);
	assert_operations(0);
	dect_app_modem_time_now_fake.return_val = 20;
	zassert_ok(dect_phy_api_scheduler_core_mdm_phy_op(item, item->sched_config.frame_time,
							 &snapshot));
	zassert_not_equal(snapshot->radio_cookie, cookie);
	dect_phy_api_scheduler_done_list_mdm_op_complete(&stale, NULL);
	assert_operations(1);
	stale.time = 20;
	dect_phy_api_scheduler_done_list_mdm_op_complete(&stale, NULL);
	assert_operations(0);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_plain_late_tx_skip_releases_claim_without_envelope)
{
	struct dect_phy_api_scheduler_list_item *item = late_tx();
	struct dect_phy_mac_radio_status status;

	zassert_ok(dect_phy_mac_radio_cancel(reservation));
	reservation = 0;
	item->sched_config.cb_radio_prepare = NULL;
	item->sched_config.cb_radio_retire = NULL;
	item->sched_config.radio_reservation = 0;
	late_payload_result = -ENODATA;
	item->sched_config.cb_op_to_mdm = submission_capture;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(observed_submission_status, DECT_SCHEDULER_OP_SKIPPED);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
	zassert_equal(status.reservations, 0);
}

static struct dect_phy_api_scheduler_list_item *windowed_rx(uint64_t start, uint32_t window)
{
	struct dect_phy_api_scheduler_list_item *item = plain_rx();

	item->priority = DECT_PRIORITY2_RX;
	item->phy_op_handle = 101;
	item->sched_config.frame_time = start;
	item->sched_config.interval_mdm_ticks = MS_TO_MODEM_TICKS(20);
	item->sched_config.interval_period_start = start;
	item->sched_config.interval_period_mdm_ticks = MS_TO_MODEM_TICKS(2000);
	item->sched_config.interval_window_mdm_ticks = window;
	item->sched_config.phy_op_handle_range_used = true;
	item->sched_config.phy_op_handle_range_start = 101;
	item->sched_config.phy_op_handle_range_end = 103;
	return item;
}

ZTEST(scheduler_timing, test_interval_window_keeps_last_occasion_and_skips_to_next_period)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	uint64_t period = MS_TO_MODEM_TICKS(2000);
	uint64_t window = MS_TO_MODEM_TICKS(1000);
	struct dect_phy_api_scheduler_list_item *item = windowed_rx(start, window);
	struct dect_phy_api_scheduler_list_item_config *conf = &item->sched_config;

	zassert_equal(dect_phy_api_scheduler_interval_window_align(conf, start - 1), start - 1);
	zassert_equal(dect_phy_api_scheduler_interval_window_align(conf, start + window),
		      start + window);
	zassert_equal(dect_phy_api_scheduler_interval_window_align(
			      conf, start + window + MS_TO_MODEM_TICKS(20)),
		      start + period);
	zassert_equal(dect_phy_api_scheduler_interval_window_align(
			      conf, start + period + MS_TO_MODEM_TICKS(20)),
		      start + period + MS_TO_MODEM_TICKS(20));
	conf->interval_period_mdm_ticks = 0;
	zassert_equal(dect_phy_api_scheduler_interval_window_align(
			      conf, start + window + MS_TO_MODEM_TICKS(20)),
		      start + window + MS_TO_MODEM_TICKS(20));
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(scheduler_timing, test_windowed_interval_queues_behind_higher_priority_overlap)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	struct dect_phy_api_scheduler_list_item *blocker;
	struct dect_phy_api_scheduler_list_item *spanning;
	struct dect_phy_api_scheduler_list_item *item =
		windowed_rx(start, MS_TO_MODEM_TICKS(20));
	struct dect_phy_api_scheduler_list_item *legacy = plain_rx();
	struct dect_phy_api_scheduler_list_item_config *conf;

	add_rx(DECT_PRIORITY1_RX, start);
	blocker = SYS_DLIST_PEEK_HEAD_CONTAINER(&to_be_sheduled_list, blocker, dnode);
	legacy->priority = DECT_PRIORITY2_RX;
	zassert_is_null(dect_phy_api_scheduler_list_item_add(legacy),
			"Unwindowed lower priority overlap is still rejected");
	dect_phy_api_scheduler_list_item_dealloc(legacy);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	zassert_equal_ptr(SYS_DLIST_PEEK_NEXT_CONTAINER(&to_be_sheduled_list, blocker, dnode),
			  item);

	spanning = dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);
	zassert_not_null(spanning);
	spanning->priority = DECT_PRIORITY1_RX;
	conf->frame_time = start + MS_TO_MODEM_TICKS(10);
	conf->duration = MS_TO_MODEM_TICKS(15);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(spanning));
	item = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(101);
	zassert_not_null(item);
	item->sched_config.frame_time = start + MS_TO_MODEM_TICKS(20);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item),
			 "A later occasion overlapped by an earlier RX must stay queued");
	zassert_equal_ptr(SYS_DLIST_PEEK_NEXT_CONTAINER(&to_be_sheduled_list, spanning, dnode),
			  item);
	item = dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(101);
	zassert_not_null(item);
	item->sched_config.frame_time = start + MS_TO_MODEM_TICKS(9);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item),
			 "An earlier occasion overlapping a later RX must stay queued");
	zassert_equal_ptr(SYS_DLIST_PEEK_NEXT_CONTAINER(&to_be_sheduled_list, spanning, dnode),
			  item);
}

static uint32_t windowed_handles[4];
static unsigned int windowed_submissions;

static int windowed_rx_capture(const struct nrf_modem_dect_phy_rx_params *params)
{
	if (windowed_submissions < ARRAY_SIZE(windowed_handles)) {
		windowed_handles[windowed_submissions] = params->handle;
	}
	windowed_submissions++;
	return 0;
}

ZTEST(scheduler_timing, test_windowed_interval_rotates_handles_and_skips_outside_window)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	struct dect_phy_api_scheduler_list_item *item =
		windowed_rx(start, MS_TO_MODEM_TICKS(20));

	windowed_submissions = 0;
	dect_phy_common_rx_op_fake.custom_fake = windowed_rx_capture;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(windowed_submissions, 2, "Both window occasions are served in one pass");
	zassert_equal(item->sched_config.frame_time, start + MS_TO_MODEM_TICKS(2000));
	zassert_equal(item->phy_op_handle, 103);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(windowed_submissions, 2, "Next period is outside the submission window");
	zassert_equal(windowed_handles[0], 101);
	zassert_equal(windowed_handles[1], 102);
	assert_operations(2);
	complete(101);
	complete(102);
	assert_operations(0);
}

static void occasion_complete(uint32_t handle, uint64_t time)
{
	struct dect_phy_common_op_completed_params params = {
		.handle = handle,
		.time = time,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = UINT32_MAX,
	};

	atomic_dec(&pending_mdm_op_count);
	dect_phy_api_scheduler_done_list_mdm_op_complete(&params, NULL);
}

ZTEST(scheduler_timing, test_repeating_occasions_stay_ahead_of_slow_scheduler_passes)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	uint64_t occasion = MS_TO_MODEM_TICKS(20);
	uint64_t window = MS_TO_MODEM_TICKS(1000);
	struct dect_phy_api_scheduler_list_item *item = windowed_rx(start, window);
	unsigned int completed = 0;

	item->sched_config.phy_op_handle_range_end = 998;
	windowed_submissions = 0;
	dect_phy_common_rx_op_fake.custom_fake = windowed_rx_capture;
	RESET_FAKE(dect_phy_api_scheduler_mdm_op_req_failed_evt_send);
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));
	/* A later item, such as the next beacon TX, ends each pass with the 100 ms recheck. */
	add_rx(DECT_PRIORITY1_RX, MS_TO_MODEM_TICKS(1500));

	for (uint64_t now = 0; now < MS_TO_MODEM_TICKS(1000); now += MS_TO_MODEM_TICKS(100)) {
		while (completed < windowed_submissions && start + completed * occasion < now) {
			occasion_complete(101 + completed, start + completed * occasion);
			completed++;
		}
		dect_app_modem_time_now_fake.return_val = now;
		dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
		zassert_true(item->sched_config.frame_time > now + MS_TO_MODEM_TICKS(100),
			     "Next occasion must survive the next 100 ms pass at %u ms",
			     (uint32_t)MODEM_TICKS_TO_MS(now));
	}
	zassert_equal(dect_phy_api_scheduler_mdm_op_req_failed_evt_send_fake.call_count, 0,
		      "No occasion may be late");
	zassert_equal(windowed_submissions, window / occasion + 1);
	zassert_equal(item->sched_config.frame_time, start + MS_TO_MODEM_TICKS(2000));
	while (completed < windowed_submissions) {
		occasion_complete(101 + completed, start + completed * occasion);
		completed++;
	}
	assert_operations(0);
}

static int launch_late_payload(uint8_t *buffer, size_t capacity, uint64_t start,
			       size_t *length, void *context)
{
	ARG_UNUSED(start);
	ARG_UNUSED(context);
	memset(buffer, 0xa5, capacity);
	*length = capacity;
	return 0;
}

ZTEST(scheduler_timing, test_non_urgent_submit_defers_during_inflight_launch_window)
{
	uint64_t first_start = MS_TO_MODEM_TICKS(50);
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item;
	struct dect_phy_header_type2_format1_t *header;

	/* Submit an in-flight LBT TX operation well ahead of its start time. */
	item = dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY0_FORCE_TX;
	item->phy_op_handle = 201;
	conf->channel = 1665;
	conf->frame_time = first_start;
	conf->length_slots = 1;
	conf->tx.header_type = DECT_PHY_HEADER_TYPE2;
	header = (void *)&conf->tx.phy_header;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	header->packet_length = 0;
	conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(10);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);

	/* A non-urgent plain RX outside the 1800 us base guard submits immediately, keeping
	 * IPC gaps open between back-to-back SA burst PDUs.
	 */
	item = dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY0_FORCE_RX;
	item->phy_op_handle = 205;
	conf->channel = 1665;
	conf->frame_time = first_start + MS_TO_MODEM_TICKS(25);
	conf->duration = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	conf->length_slots = 1;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	dect_app_modem_time_now_fake.return_val = first_start - US_TO_MODEM_TICKS(2100);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1,
		      "Plain RX outside 1800 us base window must not defer");

	/* A non-urgent RX must defer inside the 1800 us base launch window. */
	item = dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY0_FORCE_RX;
	item->phy_op_handle = 202;
	conf->channel = 1665;
	conf->frame_time = first_start + MS_TO_MODEM_TICKS(30);
	conf->duration = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	conf->length_slots = 1;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	dect_app_modem_time_now_fake.return_val = first_start - US_TO_MODEM_TICKS(1700);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1,
		      "Non-urgent IPC must defer during in-flight LBT TX launch window");

	/* Once past the launch window, the deferred RX submits cleanly. */
	dect_app_modem_time_now_fake.return_val = first_start + US_TO_MODEM_TICKS(300);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);

	/* A late-bound TX (cb_payload_prepare) gets the extra 1000 us lead and defers
	 * at -2100 us.
	 */
	item = dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY1_TX;
	item->phy_op_handle = 206;
	conf->channel = 1665;
	conf->frame_time = first_start + MS_TO_MODEM_TICKS(35);
	conf->length_slots = 1;
	conf->tx.header_type = DECT_PHY_HEADER_TYPE2;
	header = (void *)&conf->tx.phy_header;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	header->packet_length = 0;
	header->df_mcs = 0;
	conf->tx.payload_buffer_capacity = DECT_DATA_MAX_LEN;
	conf->tx.cb_payload_prepare = launch_late_payload;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	dect_app_modem_time_now_fake.return_val = first_start - US_TO_MODEM_TICKS(2100);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1,
		      "Late-bound TX must defer early enough to cover Mode 1 payload prep");

	dect_app_modem_time_now_fake.return_val = first_start + US_TO_MODEM_TICKS(300);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 2);

	/* An urgent operation (<= 5 ms away) is never deferred by an LBT TX launch window. */
	item = dect_phy_api_scheduler_list_item_alloc_tx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY0_FORCE_TX;
	item->phy_op_handle = 204;
	conf->channel = 1665;
	conf->frame_time = first_start + MS_TO_MODEM_TICKS(40);
	conf->length_slots = 1;
	conf->tx.header_type = DECT_PHY_HEADER_TYPE2;
	header = (void *)&conf->tx.phy_header;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	header->packet_length = 0;
	conf->tx.phy_lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	dect_app_modem_time_now_fake.return_val = first_start + MS_TO_MODEM_TICKS(10);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 3);

	item = dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);
	zassert_not_null(item);
	item->priority = DECT_PRIORITY0_FORCE_RX;
	item->phy_op_handle = 203;
	conf->channel = 1665;
	conf->frame_time = first_start + MS_TO_MODEM_TICKS(40) + MS_TO_MODEM_TICKS(2);
	conf->duration = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	conf->length_slots = 1;
	zassert_not_null(dect_phy_api_scheduler_list_item_add(item));

	dect_app_modem_time_now_fake.return_val =
		first_start + MS_TO_MODEM_TICKS(40) - US_TO_MODEM_TICKS(550);
	dect_phy_api_scheduler_core_tick_th_schedule_next_frame();
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 3,
		      "Urgent IPC must not be deferred");

	occasion_complete(201, first_start + MS_TO_MODEM_TICKS(1));
	occasion_complete(205, first_start + MS_TO_MODEM_TICKS(26));
	occasion_complete(202, first_start + MS_TO_MODEM_TICKS(31));
	occasion_complete(206, first_start + MS_TO_MODEM_TICKS(36));
	occasion_complete(204, first_start + MS_TO_MODEM_TICKS(41));
	occasion_complete(203, first_start + MS_TO_MODEM_TICKS(43));
	assert_operations(0);
}

ZTEST_SUITE(scheduler_timing, NULL, NULL, before, after, NULL);
