/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>

FAKE_VALUE_FUNC(int, test_loss_work_submit, struct k_work_q *, struct k_work *);
#define k_work_submit_to_queue test_loss_work_submit
#include "dect_phy_mac_nbr_bg_scan.c"
#undef k_work_submit_to_queue

FAKE_VALUE_FUNC(int, dect_phy_ctrl_msgq_non_data_op_add, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_pdu_cluster_beacon_period_in_ms,
		dect_phy_mac_cluster_beacon_period_t);
DECLARE_FAKE_VALUE_FUNC(uint64_t, dect_app_modem_time_now);
DECLARE_FAKE_VALUE_FUNC(enum dect_phy_mac_device_type, dect_common_settings_mac_device_type_get);
DECLARE_FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_cancel, uint32_t);

extern const k_tid_t dect_phy_api_scheduler_th;
void test_scheduler_purge(void);

static void before(void *fixture)
{
	k_thread_suspend(dect_phy_api_scheduler_th);
	test_scheduler_purge();
	memset(&bg_scan_timing, 0, sizeof(bg_scan_timing));
	memset(nbr_bg_scan_data, 0, sizeof(nbr_bg_scan_data));
	nbr_bg_scan_data[0].running = true;
	nbr_bg_scan_data[0].params.phy_op_handle = 1006;
	nbr_bg_scan_data[0].generation = 1;
	RESET_FAKE(dect_phy_ctrl_msgq_non_data_op_add);
	RESET_FAKE(dect_phy_mac_pdu_cluster_beacon_period_in_ms);
	RESET_FAKE(dect_common_settings_mac_device_type_get);
	RESET_FAKE(test_loss_work_submit);
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT;
	dect_phy_mac_pdu_cluster_beacon_period_in_ms_fake.return_val = 2000;
}

static void after(void *fixture)
{
	dect_common_settings_ref_get()->common.band_nbr = 0;
	test_scheduler_purge();
	for (int i = 0; i < ARRAY_SIZE(nbr_bg_scan_data); i++) {
		if (nbr_bg_scan_data[i].reservation) {
			zassert_ok(dect_phy_mac_radio_cancel(nbr_bg_scan_data[i].reservation));
			nbr_bg_scan_data[i].reservation = 0;
		}
	}
}

static void submit(uint32_t handle, uint64_t start)
{
	struct dect_phy_common_op_completed_params params = {
		.handle = handle,
		.time = start,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb(&params, start);
}

ZTEST(bg_scan_timing, test_single_role_pt_widens_after_two_missed_beacons)
{
	struct dect_phy_mac_nbr_info_list_item nbr = {0};
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	scan->params.target_nbr = &nbr;
	scan->missed_beacons = 1;
	zassert_equal(bg_scan_duration_get(1006, 0), 0);
	scan->missed_beacons = 2;
	zassert_equal(bg_scan_duration_get(1006, 0), MS_TO_MODEM_TICKS(2000));
	zassert_true(scan->phase_probe);
	submit(1006, MS_TO_MODEM_TICKS(100));
	struct dect_phy_mac_nbr_bg_scan_timing timing;

	zassert_true(dect_phy_mac_nbr_bg_scan_timing_get(1006, MS_TO_MODEM_TICKS(425), &timing));
	zassert_equal(timing.end - timing.start, MS_TO_MODEM_TICKS(2000));
}

ZTEST(bg_scan_timing, test_dual_role_tracking_does_not_widen_into_child_service)
{
	struct dect_phy_mac_nbr_info_list_item nbr = {0};

	nbr_bg_scan_data[0].params.target_nbr = &nbr;
	nbr_bg_scan_data[0].missed_beacons = 19;
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_equal(bg_scan_duration_get(1006, 0), 0);
	zassert_false(nbr_bg_scan_data[0].phase_probe);
}

ZTEST(bg_scan_timing, test_reacquired_beacon_restores_normal_window)
{
	struct dect_phy_mac_nbr_info_list_item nbr = {0};
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	scan->params.target_nbr = &nbr;
	scan->params.target_long_rd_id = 42;
	scan->missed_beacons = 2;
	RESET_FAKE(nrf_modem_dect_phy_cancel);
	zassert_equal(bg_scan_duration_get(1006, 0), MS_TO_MODEM_TICKS(2000));
	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, MS_TO_MODEM_TICKS(425), 0);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, 1006);
	zassert_equal(scan->missed_beacons, 0);
	zassert_equal(bg_scan_duration_get(1006, 0), 0);
	zassert_false(scan->phase_probe);
}

ZTEST(bg_scan_timing, test_stopped_or_unknown_scan_cannot_request_full_period)
{
	struct dect_phy_mac_nbr_info_list_item nbr = {0};

	nbr_bg_scan_data[0].params.target_nbr = &nbr;
	nbr_bg_scan_data[0].missed_beacons = 2;
	zassert_equal(bg_scan_duration_get(1007, 0), 0);
	nbr_bg_scan_data[0].running = false;
	zassert_equal(bg_scan_duration_get(1006, 0), 0);
}

ZTEST(bg_scan_timing, test_snapshot_selects_current_window_not_prequeued_next_scan)
{
	struct dect_phy_mac_nbr_bg_scan_timing timing;

	submit(1006, MS_TO_MODEM_TICKS(100));
	submit(1006, MS_TO_MODEM_TICKS(2100));
	zassert_true(dect_phy_mac_nbr_bg_scan_timing_get(1006, MS_TO_MODEM_TICKS(103), &timing));
	zassert_equal(timing.start, MS_TO_MODEM_TICKS(100));
	zassert_equal(timing.end - timing.start, 15 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	zassert_false(timing.completed);
	zassert_false(dect_phy_mac_nbr_bg_scan_timing_get(1007, timing.start, &timing));
	zassert_false(dect_phy_mac_nbr_bg_scan_timing_get(0, 0, &timing));
}

ZTEST(bg_scan_timing, test_out_of_order_completion_matches_handle_and_start)
{
	struct dect_phy_mac_nbr_bg_scan_timing timing;
	struct dect_phy_common_op_completed_params params = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(107),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	submit(1006, MS_TO_MODEM_TICKS(100));
	submit(1006, MS_TO_MODEM_TICKS(2100));
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&params, MS_TO_MODEM_TICKS(100));
	zassert_true(dect_phy_mac_nbr_bg_scan_timing_get(1006, MS_TO_MODEM_TICKS(103), &timing));
	zassert_true(timing.completed);
	zassert_equal(timing.completion_time, params.time);
	zassert_equal(timing.completion_status, params.status);
	zassert_true(dect_phy_mac_nbr_bg_scan_timing_get(1006, MS_TO_MODEM_TICKS(2103), &timing));
	zassert_false(timing.completed);
}

ZTEST(bg_scan_timing, test_overwritten_history_is_explicitly_unavailable)
{
	struct dect_phy_mac_nbr_bg_scan_timing timing;

	submit(1006, MS_TO_MODEM_TICKS(100));
	for (int i = 0; i < ARRAY_SIZE(bg_scan_timing.windows); i++) {
		submit(1007, MS_TO_MODEM_TICKS(200 + i));
	}
	zassert_false(dect_phy_mac_nbr_bg_scan_timing_get(1006, MS_TO_MODEM_TICKS(103), &timing));
}

ZTEST(bg_scan_timing, test_submission_failure_is_not_reported_as_completed_reception)
{
	struct dect_phy_mac_nbr_bg_scan_timing timing;
	struct dect_phy_common_op_completed_params params = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(100),
		.status = DECT_SCHEDULER_OP_TO_MODEM_ERROR,
	};

	dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb(&params, params.time);
	zassert_true(dect_phy_mac_nbr_bg_scan_timing_get(1006, params.time, &timing));
	zassert_equal(timing.submission_status, DECT_SCHEDULER_OP_TO_MODEM_ERROR);
	zassert_false(timing.completed);
}

ZTEST(bg_scan_timing, test_stopped_scan_completion_only_updates_history)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(107),
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};
	struct dect_phy_mac_nbr_bg_scan_timing timing;

	submit(1006, MS_TO_MODEM_TICKS(100));
	nbr_bg_scan_data[0].running = false;
	RESET_FAKE(dect_phy_ctrl_msgq_non_data_op_add);
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, MS_TO_MODEM_TICKS(100));
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 0);
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 0);
	zassert_true(dect_phy_mac_nbr_bg_scan_timing_get(1006, completed.time, &timing));
	zassert_true(timing.completed);
}

ZTEST(bg_scan_timing, test_history_matches_generation_when_handle_and_frame_repeat)
{
	uint64_t frame = MS_TO_MODEM_TICKS(100);
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = frame + MS_TO_MODEM_TICKS(7),
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	submit(1006, frame);
	nbr_bg_scan_data[0].generation++;
	submit(1006, frame);
	RESET_FAKE(dect_phy_ctrl_msgq_non_data_op_add);
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, frame);
	zassert_true(bg_scan_timing.windows[0].completed);
	zassert_false(bg_scan_timing.windows[1].completed);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 0);
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 0);
}

ZTEST(bg_scan_timing, test_old_completion_cannot_update_restarted_scan)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(107),
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	submit(1006, MS_TO_MODEM_TICKS(100));
	nbr_bg_scan_data[0].first_frame_time = MS_TO_MODEM_TICKS(2100);
	nbr_bg_scan_data[0].generation++;
	RESET_FAKE(dect_phy_ctrl_msgq_non_data_op_add);
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, MS_TO_MODEM_TICKS(100));
	zassert_true(nbr_bg_scan_data[0].running);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 0);
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 0);
	submit(1006, MS_TO_MODEM_TICKS(2100));
	completed.time = MS_TO_MODEM_TICKS(2107);
	completed.scheduler_generation = nbr_bg_scan_data[0].generation;
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, MS_TO_MODEM_TICKS(2100));
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 1);
	zassert_equal(nbr_bg_scan_data[0].last_submitted_frame_time, MS_TO_MODEM_TICKS(2100));
}

ZTEST(bg_scan_timing, test_old_submission_cannot_disable_debug_or_change_new_scan)
{
	struct dect_phy_common_op_completed_params submitted = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(100),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	nbr_bg_scan_data[0].generation++;
	nbr_bg_scan_data[0].first_frame_time = MS_TO_MODEM_TICKS(2100);
	nbr_bg_scan_data[0].last_submitted_frame_time = MS_TO_MODEM_TICKS(2100);
	dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb(&submitted, submitted.time);
	zassert_equal(nbr_bg_scan_data[0].last_submitted_frame_time, MS_TO_MODEM_TICKS(2100));
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 0);
}

ZTEST(bg_scan_timing, test_restart_selects_frame_after_previously_submitted_future_window)
{
	struct dect_phy_mac_nbr_info_list_item neighbor = {
		.time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100),
	};
	struct dect_phy_mac_nbr_bg_scan_params params = {
		.phy_op_handle = 1006,
		.target_nbr = &neighbor,
		.target_long_rd_id = 1,
	};
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(5007),
	};

	submit(1006, MS_TO_MODEM_TICKS(5000));
	nbr_bg_scan_data[0].running = false;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(100);
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	zassert_true(nbr_bg_scan_data[0].first_frame_time > MS_TO_MODEM_TICKS(5000));
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, MS_TO_MODEM_TICKS(5000));
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 0);
	zassert_true(nbr_bg_scan_data[0].running);
	uint64_t current = nbr_bg_scan_data[0].first_frame_time;

	completed.time = current + MS_TO_MODEM_TICKS(7);
	submit(1006, current);
	completed.scheduler_generation = nbr_bg_scan_data[0].generation;
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, current);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 1);
}

ZTEST(bg_scan_timing, test_restart_keeps_next_beacon_when_old_scan_is_in_past)
{
	struct dect_phy_mac_nbr_info_list_item neighbor = {
		.time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100),
	};
	struct dect_phy_mac_nbr_bg_scan_params params = {
		.phy_op_handle = 1006,
		.target_nbr = &neighbor,
		.target_long_rd_id = 1,
	};

	submit(1006, MS_TO_MODEM_TICKS(100));
	nbr_bg_scan_data[0].running = false;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(200);
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	zassert_equal(nbr_bg_scan_data[0].first_frame_time,
		      MS_TO_MODEM_TICKS(2100) - 5 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
}

static struct dect_phy_mac_nbr_info_list_item protected_neighbor;

static void start_protected_scan(void)
{
	protected_neighbor = (struct dect_phy_mac_nbr_info_list_item){
		.time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100),
		.channel = 1665,
	};
	struct dect_phy_mac_nbr_bg_scan_params params = {
		.phy_op_handle = 1006,
		.target_nbr = &protected_neighbor,
		.target_long_rd_id = 42,
		.max_beacon_rx_failures = 20,
		.max_search_channels = 37,
	};

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(100);
	nbr_bg_scan_data[0].running = false;
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
}

ZTEST(bg_scan_timing, test_dual_role_tracking_has_periodic_owner_and_dispatch_hooks)
{
	start_protected_scan();
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(1006);

	zassert_not_null(item);
	zassert_not_equal(item->sched_config.radio_reservation, 0);
	zassert_equal(item->sched_config.cb_radio_prepare, dect_phy_mac_radio_prepare);
	zassert_equal(item->sched_config.cb_radio_retire, dect_phy_mac_radio_retire);
	zassert_equal(nbr_bg_scan_data[0].reservation_window.period, MS_TO_MODEM_TICKS(2000));
	zassert_equal(nbr_bg_scan_data[0].reservation_window.owner.link_id, 42);
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(bg_scan_timing, test_slow_parent_tracking_uses_full_width_beacon_period)
{
	dect_phy_mac_pdu_cluster_beacon_period_in_ms_fake.return_val = 32000;
	start_protected_scan();
	zassert_equal(nbr_bg_scan_data[0].reservation_window.period, MS_TO_MODEM_TICKS(32000ULL));
	zassert_equal(nbr_bg_scan_data[0].first_frame_time,
		      MS_TO_MODEM_TICKS(32100ULL) - 5 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
}

ZTEST(bg_scan_timing, test_tracking_replan_preserves_received_timing_on_conflict)
{
	start_protected_scan();
	struct dect_phy_mac_radio_window obstacle = nbr_bg_scan_data[0].reservation_window;
	uint64_t original = obstacle.start;
	dect_phy_mac_radio_token_t other;

	obstacle.start += MS_TO_MODEM_TICKS(100);
	obstacle.owner.role = DECT_PHY_MAC_RADIO_CLUSTER;
	obstacle.channel++;
	zassert_ok(dect_phy_mac_radio_reserve(&obstacle, &other));
	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, MS_TO_MODEM_TICKS(2200),
						     MS_TO_MODEM_TICKS(100));
	zassert_equal(nbr_bg_scan_data[0].last_updated_rcv_time_mdm_ticks,
		      MS_TO_MODEM_TICKS(2200));
	zassert_equal(nbr_bg_scan_data[0].reservation_window.start, original);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_info_time_shift_updated_count, 0);
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(1006);

	zassert_not_null(item);
	zassert_equal(item->sched_config.frame_time, original);
	dect_phy_api_scheduler_list_item_dealloc(item);
	zassert_ok(dect_phy_mac_radio_cancel(other));
}

ZTEST(bg_scan_timing, test_tracking_drift_moves_reservation_and_queued_operation_together)
{
	start_protected_scan();
	uint64_t original = nbr_bg_scan_data[0].reservation_window.start;

	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, MS_TO_MODEM_TICKS(2100),
						     -MS_TO_MODEM_TICKS(1));
	zassert_equal(nbr_bg_scan_data[0].reservation_window.start,
		      original - MS_TO_MODEM_TICKS(1));
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(1006);

	zassert_not_null(item);
	zassert_equal(item->sched_config.frame_time, original - MS_TO_MODEM_TICKS(1));
	dect_phy_api_scheduler_list_item_dealloc(item);
}

ZTEST(bg_scan_timing, test_parent_unreachable_retains_dual_role_tracking)
{
	start_protected_scan();
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = MS_TO_MODEM_TICKS(200000ULL),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	dect_app_modem_time_now_fake.return_val = completed.time;
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed,
		nbr_bg_scan_data[0].first_frame_time);
	zassert_true(nbr_bg_scan_data[0].running);
	zassert_true(nbr_bg_scan_data[0].degraded);
	zassert_not_equal(nbr_bg_scan_data[0].reservation, 0);
	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, completed.time, 0);
	zassert_false(nbr_bg_scan_data[0].degraded);
}

ZTEST(bg_scan_timing, test_stop_keeps_accepted_tracking_operation_until_completion)
{
	start_protected_scan();
	uint64_t cookie;
	struct dect_phy_mac_radio_window window = nbr_bg_scan_data[0].reservation_window;

	zassert_ok(dect_phy_mac_radio_prepare(nbr_bg_scan_data[0].reservation, 1006,
		window.start, window.duration, window.channel, &cookie));
	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.submitted, 1);
	dect_phy_mac_radio_retire(cookie);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
}

ZTEST(bg_scan_timing, test_old_generation_completion_cannot_update_corrected_restart)
{
	start_protected_scan();
	uint32_t old_generation = nbr_bg_scan_data[0].generation;
	uint64_t old_frame = nbr_bg_scan_data[0].first_frame_time;

	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	start_protected_scan();
	zassert_not_equal(nbr_bg_scan_data[0].generation, old_generation);
	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, MS_TO_MODEM_TICKS(2100),
						     -MS_TO_MODEM_TICKS(1));
	zassert_true(old_frame >= nbr_bg_scan_data[0].reservation_window.start);
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = old_frame + MS_TO_MODEM_TICKS(7),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = old_generation,
	};

	RESET_FAKE(dect_phy_ctrl_msgq_non_data_op_add);
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, old_frame);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 0);
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 0);
	zassert_true(nbr_bg_scan_data[0].running);
	completed.scheduler_generation = nbr_bg_scan_data[0].generation;
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, old_frame);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 1);
}

ZTEST(bg_scan_timing, test_old_generation_submission_cannot_update_restarted_scan)
{
	start_protected_scan();
	struct dect_phy_common_op_completed_params submitted = {
		.handle = 1006,
		.time = nbr_bg_scan_data[0].first_frame_time,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	start_protected_scan();
	RESET_FAKE(dect_phy_ctrl_msgq_non_data_op_add);
	dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb(&submitted, submitted.time);
	zassert_equal(nbr_bg_scan_data[0].last_submitted_frame_time, 0);
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 0);
	submitted.scheduler_generation = nbr_bg_scan_data[0].generation;
	dect_phy_mac_nbr_bg_scan_scheduler_op_to_mdm_cb(&submitted, submitted.time);
	zassert_equal(nbr_bg_scan_data[0].last_submitted_frame_time, submitted.time);
	zassert_equal(dect_phy_ctrl_msgq_non_data_op_add_fake.call_count, 1);
}

ZTEST(bg_scan_timing, test_tracking_generation_exhaustion_rejects_restart)
{
	start_protected_scan();
	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	nbr_bg_scan_data[0].generation = UINT32_MAX;
	struct dect_phy_mac_nbr_bg_scan_params params = nbr_bg_scan_data[0].params;

	zassert_equal(dect_phy_mac_nbr_bg_scan_start(&params), -ERANGE);
	zassert_false(nbr_bg_scan_data[0].running);
	zassert_equal(nbr_bg_scan_data[0].reservation, 0);
	zassert_false(dect_phy_api_scheduler_list_item_running_by_phy_op_handle(1006));
}

ZTEST(bg_scan_timing, test_current_generation_accepts_negatively_corrected_frame)
{
	start_protected_scan();
	uint64_t original = nbr_bg_scan_data[0].first_frame_time;

	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, MS_TO_MODEM_TICKS(2100),
						     -MS_TO_MODEM_TICKS(1));
	uint64_t shifted = nbr_bg_scan_data[0].reservation_window.start;
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = shifted + MS_TO_MODEM_TICKS(7),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	zassert_true(shifted < original);
	submit(1006, shifted);
	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, shifted);
	zassert_equal(nbr_bg_scan_data[0].last_submitted_frame_time, shifted);
	zassert_equal(nbr_bg_scan_data[0].metrics.scan_started_ok_count, 1);
}

ZTEST(bg_scan_timing, test_single_role_scan_also_advances_generation_on_restart)
{
	struct dect_phy_mac_nbr_info_list_item neighbor = {
		.time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100),
	};
	struct dect_phy_mac_nbr_bg_scan_params params = {
		.phy_op_handle = 1006,
		.target_nbr = &neighbor,
		.target_long_rd_id = 1,
	};

	nbr_bg_scan_data[0].running = false;
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	uint32_t generation = nbr_bg_scan_data[0].generation;

	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	zassert_equal(nbr_bg_scan_data[0].generation, generation + 1);
	zassert_equal(nbr_bg_scan_data[0].reservation, 0);
	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	nbr_bg_scan_data[0].generation = UINT32_MAX;
	zassert_equal(dect_phy_mac_nbr_bg_scan_start(&params), -ERANGE);
	zassert_false(nbr_bg_scan_data[0].running);
}

static unsigned int loss_notifications;
static struct dect_phy_mac_nbr_bg_scan_op_completed_info last_loss;

static void loss_notification(struct dect_phy_mac_nbr_bg_scan_op_completed_info *info)
{
	loss_notifications++;
	last_loss = *info;
}

static void complete_tracking(uint64_t frame, int status)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = 1006,
		.time = frame + MS_TO_MODEM_TICKS(7),
		.status = status,
		.scheduler_generation = nbr_bg_scan_data[0].generation,
	};

	dect_phy_mac_nbr_bg_scan_scheduler_op_completed_cb(&completed, frame);
}

ZTEST(bg_scan_timing, test_loss_threshold_is_exact_and_notification_is_deferred)
{
	start_protected_scan();
	nbr_bg_scan_data[0].params.cb_op_completed = loss_notification;
	loss_notifications = 0;
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;
	uint64_t period = MS_TO_MODEM_TICKS(2000);

	for (int i = 0; i < 19; i++) {
		complete_tracking(frame + i * period, NRF_MODEM_DECT_PHY_SUCCESS);
	}
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 19);
	zassert_equal(test_loss_work_submit_fake.call_count, 0);
	complete_tracking(frame + 19 * period, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 20);
	zassert_equal(test_loss_work_submit_fake.call_count, 1);
	zassert_equal(loss_notifications, 0);
	dect_phy_mac_nbr_bg_scan_loss_worker(&nbr_bg_scan_data[0].loss_work);
	zassert_equal(loss_notifications, 1);
	zassert_equal(last_loss.missed_beacons, 20);
	zassert_equal(last_loss.target_long_rd_id, 42);
	zassert_equal(last_loss.generation, nbr_bg_scan_data[0].generation);
	zassert_true(dect_phy_mac_nbr_bg_scan_loss_is_current(1006, last_loss.generation));
}

ZTEST(bg_scan_timing, test_failed_duplicate_and_out_of_order_windows_do_not_add_misses)
{
	start_protected_scan();
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;

	complete_tracking(frame, DECT_SCHEDULER_OP_TO_MODEM_ERROR);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 0);
	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	complete_tracking(frame - MS_TO_MODEM_TICKS(1), NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 1);
	/* A later window also counts the beacon periods that had no window. */
	complete_tracking(frame + MS_TO_MODEM_TICKS(8000), NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 5);
}

ZTEST(bg_scan_timing, test_window_skipped_after_full_period_probe_counts_as_missed)
{
	start_protected_scan();
	nbr_bg_scan_data[0].params.max_beacon_rx_failures = 10;
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;
	uint64_t period = MS_TO_MODEM_TICKS(2000);

	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	complete_tracking(frame + period, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 2);
	/* The full-period probe overlaps the next window, so the scheduler skips it. */
	complete_tracking(frame + 2 * period, NRF_MODEM_DECT_PHY_SUCCESS);
	complete_tracking(frame + 4 * period, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 5);
	complete_tracking(frame + 6 * period, NRF_MODEM_DECT_PHY_SUCCESS);
	complete_tracking(frame + 8 * period, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 9);
	zassert_equal(test_loss_work_submit_fake.call_count, 0);
	complete_tracking(frame + 10 * period, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 11);
	zassert_equal(test_loss_work_submit_fake.call_count, 1,
		      "First completed probe beyond the threshold must trigger recovery");
}

ZTEST(bg_scan_timing, test_valid_beacon_resets_misses_and_cancels_pending_loss)
{
	start_protected_scan();
	nbr_bg_scan_data[0].params.cb_op_completed = loss_notification;
	loss_notifications = 0;
	nbr_bg_scan_data[0].params.max_beacon_rx_failures = 1;
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;

	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(test_loss_work_submit_fake.call_count, 1);
	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, frame + MS_TO_MODEM_TICKS(2), 0);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 0);
	dect_phy_mac_nbr_bg_scan_loss_worker(&nbr_bg_scan_data[0].loss_work);
	zassert_equal(loss_notifications, 0);
	zassert_false(dect_phy_mac_nbr_bg_scan_loss_is_current(1006,
		nbr_bg_scan_data[0].generation));
	complete_tracking(frame + MS_TO_MODEM_TICKS(2000), NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 1);
}

ZTEST(bg_scan_timing, test_beacon_received_in_window_is_not_a_miss)
{
	start_protected_scan();
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;

	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, frame + MS_TO_MODEM_TICKS(2), 0);
	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 0);
	zassert_false(nbr_bg_scan_data[0].degraded);
}

ZTEST(bg_scan_timing, test_disabled_trigger_saturates_counter_without_releasing)
{
	start_protected_scan();
	nbr_bg_scan_data[0].params.max_beacon_rx_failures = 0;
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;

	for (int i = 0; i < 260; i++) {
		complete_tracking(frame + i * MS_TO_MODEM_TICKS(2000),
			NRF_MODEM_DECT_PHY_SUCCESS);
	}
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 255);
	zassert_equal(test_loss_work_submit_fake.call_count, 0);
	zassert_true(nbr_bg_scan_data[0].running);
}

ZTEST(bg_scan_timing, test_stale_loss_work_cannot_release_restarted_scan)
{
	start_protected_scan();
	nbr_bg_scan_data[0].params.max_beacon_rx_failures = 1;
	complete_tracking(nbr_bg_scan_data[0].first_frame_time, NRF_MODEM_DECT_PHY_SUCCESS);
	uint32_t old_generation = nbr_bg_scan_data[0].generation;

	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	start_protected_scan();
	nbr_bg_scan_data[0].params.cb_op_completed = loss_notification;
	loss_notifications = 0;
	dect_phy_mac_nbr_bg_scan_loss_worker(&nbr_bg_scan_data[0].loss_work);
	zassert_equal(loss_notifications, 0);
	zassert_false(dect_phy_mac_nbr_bg_scan_loss_is_current(1006, old_generation));
}

ZTEST(bg_scan_timing, test_restart_captures_new_threshold)
{
	start_protected_scan();
	struct dect_phy_mac_nbr_bg_scan_params params = nbr_bg_scan_data[0].params;

	params.max_beacon_rx_failures = 1;
	complete_tracking(nbr_bg_scan_data[0].first_frame_time, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(test_loss_work_submit_fake.call_count, 0);
	zassert_equal(nbr_bg_scan_data[0].params.max_beacon_rx_failures, 20);
	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	complete_tracking(nbr_bg_scan_data[0].first_frame_time, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(test_loss_work_submit_fake.call_count, 1);
}

ZTEST(bg_scan_timing, test_single_role_tracking_uses_same_loss_threshold)
{
	start_protected_scan();
	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT;
	struct dect_phy_mac_nbr_bg_scan_params params = nbr_bg_scan_data[0].params;

	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	zassert_equal(nbr_bg_scan_data[0].reservation, 0);
	nbr_bg_scan_data[0].params.max_beacon_rx_failures = 1;
	complete_tracking(nbr_bg_scan_data[0].first_frame_time, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(nbr_bg_scan_data[0].missed_beacons, 1);
	zassert_equal(test_loss_work_submit_fake.call_count, 1);
}

ZTEST(bg_scan_timing, test_failed_loss_work_submission_is_retried_on_next_miss)
{
	start_protected_scan();
	nbr_bg_scan_data[0].params.max_beacon_rx_failures = 1;
	test_loss_work_submit_fake.return_val = -EBUSY;
	uint64_t frame = nbr_bg_scan_data[0].first_frame_time;

	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(test_loss_work_submit_fake.call_count, 1);
	test_loss_work_submit_fake.return_val = 1;
	complete_tracking(frame + MS_TO_MODEM_TICKS(2000), NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(test_loss_work_submit_fake.call_count, 2);
}

#define TRACKING_PERIOD MS_TO_MODEM_TICKS(2000)

/* The scheduler advances a periodic item once its occurrence is handed to the modem. */
static void tracking_dispatch(void)
{
	dect_phy_api_scheduler_list_item_sched_config_frame_time_update_by_phy_op_handle(
		1006, TRACKING_PERIOD);
}

static uint16_t tracking_item_channel(void)
{
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_remove_by_phy_op_handle(1006);
	uint16_t channel;

	zassert_not_null(item);
	channel = item->sched_config.channel;
	dect_phy_api_scheduler_list_item_dealloc(item);
	return channel;
}

ZTEST(bg_scan_timing, test_parent_next_channel_moves_tracking_and_dual_role_window)
{
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];
	uint64_t cookie;

	dect_common_settings_ref_get()->common.band_nbr = 1;
	start_protected_scan();
	uint64_t frame = scan->first_frame_time;

	tracking_dispatch();
	dect_phy_mac_nbr_bg_scan_parent_channel_set(42, 1671);
	zassert_equal(scan->channel, 1671);
	zassert_equal(scan->reservation_window.channel, 1671);
	zassert_equal(scan->channel_frame_time, frame + TRACKING_PERIOD);

	/* The occurrence already in the modem listened to the old channel. */
	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(scan->missed_beacons, 0);
	complete_tracking(frame + TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(scan->missed_beacons, 1);

	struct dect_phy_mac_radio_window window = scan->reservation_window;

	zassert_equal(dect_phy_mac_radio_prepare(scan->reservation, 1006,
		window.start + TRACKING_PERIOD, window.duration, 1665, &cookie), -EINVAL);
	zassert_ok(dect_phy_mac_radio_prepare(scan->reservation, 1006,
		window.start + TRACKING_PERIOD, window.duration, 1671, &cookie));
	dect_phy_mac_radio_retire(cookie);
	zassert_equal(tracking_item_channel(), 1671);
}

ZTEST(bg_scan_timing, test_parent_channel_ignores_other_rd_same_and_unsupported_channel)
{
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	dect_common_settings_ref_get()->common.band_nbr = 1;
	start_protected_scan();
	dect_phy_mac_nbr_bg_scan_parent_channel_set(43, 1671);
	dect_phy_mac_nbr_bg_scan_parent_channel_set(42, 1665);
	dect_phy_mac_nbr_bg_scan_parent_channel_set(42, 1700);
	dect_phy_mac_nbr_bg_scan_parent_channel_set(42, 0);
	zassert_equal(scan->channel, 1665);
	zassert_equal(scan->reservation_window.channel, 1665);
	zassert_equal(scan->channel_frame_time, 0);
	zassert_equal(tracking_item_channel(), 1665);
}

ZTEST(bg_scan_timing, test_lost_parent_searches_band_once_before_release)
{
	static const uint16_t order[] = {
		1667, 1669, 1671, 1673, 1675, 1677, 1657, 1659, 1661, 1663,
	};
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	dect_common_settings_ref_get()->common.band_nbr = 1;
	start_protected_scan();
	scan->params.cb_op_completed = loss_notification;
	scan->params.max_beacon_rx_failures = 1;
	loss_notifications = 0;
	uint64_t frame = scan->first_frame_time;

	for (int i = 0; i < ARRAY_SIZE(order); i++) {
		tracking_dispatch();
		complete_tracking(frame + i * TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
		zassert_equal(test_loss_work_submit_fake.call_count, i + 1);
		dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
		zassert_equal(loss_notifications, 0);
		zassert_equal(scan->search_home, 1665);
		zassert_equal(scan->channel, order[i]);
		zassert_equal(scan->reservation_window.channel, order[i]);
		zassert_equal(scan->channel_frame_time, frame + (i + 1) * TRACKING_PERIOD);
	}
	tracking_dispatch();
	complete_tracking(frame + ARRAY_SIZE(order) * TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
	dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
	zassert_equal(loss_notifications, 1);
	zassert_equal(last_loss.target_long_rd_id, 42);
	zassert_true(dect_phy_mac_nbr_bg_scan_loss_is_current(1006, last_loss.generation));
}

ZTEST(bg_scan_timing, test_search_ends_on_reception_and_restarts_from_found_channel)
{
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	dect_common_settings_ref_get()->common.band_nbr = 1;
	start_protected_scan();
	zassert_ok(dect_phy_mac_nbr_bg_scan_stop(1006));
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT;
	struct dect_phy_mac_nbr_bg_scan_params params = scan->params;

	params.cb_op_completed = loss_notification;
	params.max_beacon_rx_failures = 1;
	loss_notifications = 0;
	zassert_ok(dect_phy_mac_nbr_bg_scan_start(&params));
	zassert_equal(scan->reservation, 0);
	uint64_t frame = scan->first_frame_time;

	tracking_dispatch();
	complete_tracking(frame, NRF_MODEM_DECT_PHY_SUCCESS);
	dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
	zassert_equal(scan->channel, 1667);
	zassert_equal(scan->search_home, 1665);

	/* The beacon handler follows the channel the parent was received on. */
	dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(42, frame + TRACKING_PERIOD +
						     MS_TO_MODEM_TICKS(2), 0);
	dect_phy_mac_nbr_bg_scan_parent_channel_set(42, 1667);
	zassert_equal(scan->search_home, 0);
	zassert_equal(scan->missed_beacons, 0);
	zassert_equal(scan->channel, 1667);
	tracking_dispatch();
	complete_tracking(frame + TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(scan->missed_beacons, 0);

	tracking_dispatch();
	complete_tracking(frame + 2 * TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
	dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
	zassert_equal(loss_notifications, 0);
	zassert_equal(scan->search_home, 1667);
	zassert_equal(scan->channel, 1669);
	zassert_equal(tracking_item_channel(), 1669);
}

ZTEST(bg_scan_timing, test_search_stops_at_channel_limit)
{
	static const uint16_t order[] = {1667, 1669, 1671};
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	dect_common_settings_ref_get()->common.band_nbr = 1;
	start_protected_scan();
	scan->params.cb_op_completed = loss_notification;
	scan->params.max_beacon_rx_failures = 1;
	scan->params.max_search_channels = ARRAY_SIZE(order);
	loss_notifications = 0;
	uint64_t frame = scan->first_frame_time;

	for (int i = 0; i < ARRAY_SIZE(order); i++) {
		tracking_dispatch();
		complete_tracking(frame + i * TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
		dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
		zassert_equal(loss_notifications, 0);
		zassert_equal(scan->search_home, 1665);
		zassert_equal(scan->search_count, i + 1);
		zassert_equal(scan->channel, order[i]);
	}
	tracking_dispatch();
	complete_tracking(frame + ARRAY_SIZE(order) * TRACKING_PERIOD, NRF_MODEM_DECT_PHY_SUCCESS);
	dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
	zassert_equal(loss_notifications, 1);
	zassert_equal(scan->channel, 1671);
	zassert_true(dect_phy_mac_nbr_bg_scan_loss_is_current(1006, last_loss.generation));
}

ZTEST(bg_scan_timing, test_zero_search_limit_releases_at_threshold)
{
	struct dect_phy_mac_nbr_bg_scan_data *scan = &nbr_bg_scan_data[0];

	dect_common_settings_ref_get()->common.band_nbr = 1;
	start_protected_scan();
	scan->params.cb_op_completed = loss_notification;
	scan->params.max_beacon_rx_failures = 1;
	scan->params.max_search_channels = 0;
	loss_notifications = 0;
	tracking_dispatch();
	complete_tracking(scan->first_frame_time, NRF_MODEM_DECT_PHY_SUCCESS);
	dect_phy_mac_nbr_bg_scan_loss_worker(&scan->loss_work);
	zassert_equal(loss_notifications, 1);
	zassert_equal(scan->search_home, 0);
	zassert_equal(scan->channel, 1665);
	zassert_equal(tracking_item_channel(), 1665);
}

ZTEST_SUITE(bg_scan_timing, NULL, NULL, before, after, NULL);
