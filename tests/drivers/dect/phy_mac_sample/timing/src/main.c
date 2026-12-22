/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>

FAKE_VALUE_FUNC(uint32_t, test_cycle_get_32);

static uint32_t real_cycle_get_32(void)
{
	return k_cycle_get_32();
}

/* Include the beacon to exercise restart timing without starting radio operations. */
#define k_cycle_get_32 test_cycle_get_32
#include "dect_phy_mac_cluster_beacon.c"
#undef k_cycle_get_32

DEFINE_FFF_GLOBALS;

struct k_work_q dect_phy_ctrl_work_q;
static struct dect_phy_settings settings;
static struct nrf_modem_dect_phy_rx_params submitted_rx;
static uint64_t ra_start;
static uint64_t ra_end;

FAKE_VALUE_FUNC(uint64_t, dect_app_modem_time_now);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_for_next_op_get, bool);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_tx_to_rx_idle_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_rx_to_rx_idle_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_rx_stop_get);
FAKE_VALUE_FUNC(enum dect_phy_mac_device_type, dect_common_settings_mac_device_type_get);
FAKE_VALUE_FUNC(int8_t, dect_common_settings_mac_min_sensitivity_get);
FAKE_VALUE_FUNC(int, dect_phy_mac_client_parent_service_check, uint64_t);
FAKE_VALUE_FUNC(int, dect_phy_common_rx_op, const struct nrf_modem_dect_phy_rx_params *);
FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_cancel, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_harq_resp_complete, uint32_t, bool);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_release_complete, uint32_t, bool);
FAKE_VALUE_FUNC(bool, dect_phy_mac_ft_assoc_release_is_current, uint32_t);
FAKE_VALUE_FUNC(bool, dect_phy_mac_ft_assoc_release_submitting, uint32_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_pt_add_with_mcs_limit, uint32_t, uint16_t, uint8_t,
		uint8_t, bool);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_peer_mcs_update_complete, uint32_t, uint16_t, uint8_t);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_peer_mcs_update_cancel, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_tx_occasion_complete, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_pt_ul_period_set, uint32_t, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_peer_capability_set, uint32_t,
		const dect_phy_mac_rd_capability_ie_t *, bool);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_mode_update, uint32_t, uint16_t,
		const dect_phy_mac_association_req_t *);
FAKE_VALUE_FUNC(int, dect_phy_mac_rd_id_association_check, uint32_t, uint16_t);
FAKE_VOID_FUNC(dect_phy_mac_rd_id_short_refresh);
FAKE_VALUE_FUNC(int, dect_phy_mac_client_parent_channels_get, uint16_t *);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_pt_add_negotiated, uint32_t, uint16_t, uint8_t,
		uint8_t, bool, uint8_t, uint8_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_paging_rd_ids_get, uint16_t *, int, bool);
FAKE_VALUE_FUNC(bool, dect_phy_mac_mesh_route_get, dect_phy_mac_route_info_t *);
FAKE_VALUE_FUNC(dect_phy_mac_sdu_t *, dect_phy_mac_sdu_alloc, uint16_t);
FAKE_VALUE_FUNC(uint8_t *, dect_phy_mac_pdu_type_header_encode, dect_phy_mac_type_header_t *,
		uint8_t *);
FAKE_VALUE_FUNC(uint8_t *, dect_phy_mac_pdu_common_header_encode, dect_phy_mac_common_header_t *,
		uint8_t *);
FAKE_VALUE_FUNC(uint8_t *, dect_phy_mac_pdu_sdus_encode, uint8_t *, sys_dlist_t *);
FAKE_VALUE_FUNC(int, dect_phy_mac_pdu_sdu_list_add_padding, uint8_t **, sys_dlist_t *, uint8_t);

struct dect_phy_settings *dect_common_settings_ref_get(void)
{
	return &settings;
}

static int rx_submit(const struct nrf_modem_dect_phy_rx_params *rx)
{
	submitted_rx = *rx;
	return 0;
}

static void before(void *fixture)
{
	RESET_FAKE(dect_common_settings_mac_device_type_get);
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_FT;
	RESET_FAKE(dect_phy_mac_client_parent_service_check);
	memset(&settings, 0, sizeof(settings));
	settings.rach.start_subslot = DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT;
	settings.rach.length_slots = DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS;
	settings.rach.response_window_length = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN;
	memset(&submitted_rx, 0, sizeof(submitted_rx));
	RESET_FAKE(dect_app_modem_time_now);
	RESET_FAKE(dect_phy_ctrl_modem_latency_for_next_op_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_rx_stop_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_tx_to_rx_idle_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get);
	RESET_FAKE(dect_phy_common_rx_op);
	RESET_FAKE(dect_phy_mac_harq_resp_complete);
	RESET_FAKE(test_cycle_get_32);
	test_cycle_get_32_fake.custom_fake = real_cycle_get_32;
	dect_phy_common_rx_op_fake.custom_fake = rx_submit;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = US_TO_MODEM_TICKS(100);
	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(485);
	beacon_data.running = true;
	beacon_data.ra_dect_delay = false;
	beacon_data.reservation = 0;
	memset(&beacon_data.start_params, 0, sizeof(beacon_data.start_params));
	beacon_data.start_params.beacon_channel = 1334;
	beacon_data.last_tx_frame_time = MS_TO_MODEM_TICKS(100);
	ra_start = beacon_data.last_tx_frame_time +
		DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT *
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	ra_end = ra_start + DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS *
		DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	dect_app_modem_time_now_fake.return_val = ra_start;
	ra_rx_restart.ongoing = false;
	ra_rx_restart.busy_until = 0;
	ra_rx_restart.recovery_window_end = 0;
	ra_rx_restart.recovery_retried = false;
	ra_rx_restart.recovery_sequence = 0;
	ra_rx_restart.failed_handle = 0;
	ra_resp_tx.pending = false;
	ra_resp_tx.submitted = false;
	memset(&ra_rx_restart.harq_tx, 0, sizeof(ra_rx_restart.harq_tx));
	memset(&ra_rx_restart.response_tx, 0, sizeof(ra_rx_restart.response_tx));
	memset(&ra_rx_restart.timing, 0, sizeof(ra_rx_restart.timing));
	k_work_cancel(&beacon_ra_rx_timing_work);
	k_msgq_purge(&beacon_ra_rx_timing_msgq);
	atomic_set(&ra_rx_timing_dropped, 0);
}

static void after(void *fixture)
{
	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie) {
			dect_phy_mac_cluster_beacon_direct_complete(cluster_direct_ops[i].handle);
		}
	}
	if (beacon_data.reservation) {
		zassert_ok(dect_phy_mac_radio_cancel(beacon_data.reservation));
		beacon_data.reservation = 0;
	}
}

static void test_root_ownership(void)
{
	if (!beacon_data.reservation) {
		struct dect_phy_mac_radio_window window = {
			.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
			.start = 1,
			.duration = MS_TO_MODEM_TICKS(1900),
			.period = MS_TO_MODEM_TICKS(2000),
			.channel = 1334,
		};

		zassert_ok(dect_phy_mac_radio_reserve(&window, &beacon_data.reservation));
	}
}

static void test_owned_restart(uint64_t event_time, uint64_t not_before)
{
	test_root_ownership();
	dect_phy_mac_cluster_beacon_ra_rx_restart(event_time, not_before);
}

#define dect_phy_mac_cluster_beacon_ra_rx_restart test_owned_restart

/* Recovered failures and recovery progress are only reported in verbose builds */
static void skip_without_verbose_reports(void)
{
	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		ztest_test_skip();
	}
}

static void assert_restart(uint64_t expected_start)
{
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(submitted_rx.start_time, expected_start);
	zassert_equal(submitted_rx.duration, ra_end - expected_start);
	zassert_equal(submitted_rx.mode, NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS);
	zassert_true(ra_rx_restart.ongoing);
}

ZTEST(mac_timing, test_response_window_uses_zero_based_phy_length)
{
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = ra_start,
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
	};
	uint64_t window = (DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS +
			   DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN + 1) *
			  DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t limit = ra_end + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	for (int length = 0; length < 16; length++) {
		pdc.last_received_pcc_phy_len = length;
		zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc),
			      MIN(ra_start + (length + 1) *
				  DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS + window, limit));
		pdc.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SUBSLOTS;
		zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc),
			      MIN(ra_start + (length + 1) *
				  DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS + window, limit));
		pdc.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	}
}

ZTEST(mac_timing, test_response_window_ends_one_subslot_after_ra_resource)
{
	uint64_t subslot = DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	uint64_t window = (DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS +
			   DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN + 1) * subslot;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = ra_end - 6 * subslot,
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SUBSLOTS,
		.last_received_pcc_phy_len = 1,
	};

	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc), ra_end + subslot);

	/* The same request in a later frame of the RA repetition */
	pdc.time += 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc),
		      ra_end + 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS + subslot);

	/* Outside of the RA resource, for example a request in a HARQ response window */
	pdc.time = ra_end + subslot;
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc),
		      pdc.time + 2 * subslot + window);

	/* Without a beacon frame grid */
	beacon_data.last_tx_frame_time = 0;
	pdc.time = ra_end - 6 * subslot;
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc),
		      pdc.time + 2 * subslot + window);
}

ZTEST(mac_timing, test_response_starts_near_request_end_not_window_end)
{
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = ra_start,
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
	};
	uint64_t request_end = ra_start + 4 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t expected = request_end +
		DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAY_SUBSLOTS *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_start_time_get(&pdc), expected);
	pdc.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SUBSLOTS;
	expected = ra_start + (4 + DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAY_SUBSLOTS) *
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_start_time_get(&pdc), expected);
}

ZTEST(mac_timing, test_delayed_response_window_starts_half_frame_after_request_start)
{
	uint64_t subslot = DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = ra_end - 6 * subslot,
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SUBSLOTS,
		.last_received_pcc_phy_len = 1,
	};
	uint64_t window_start = pdc.time + DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAYED_WIN_START;

	beacon_data.ra_dect_delay = true;
	/* Not limited to the end of the RA resource */
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc),
		      window_start + (DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN + 1) * subslot);
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_start_time_get(&pdc),
		      window_start + subslot);

	/* nRF9151 standby latencies (stop_to_rf_off, scheduled_operation_startup plus TX
	 * idle_to_active) fit in the delayed window.
	 */
	dect_phy_ctrl_modem_latency_rx_stop_get_fake.return_val = 14169;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = 87782 + 29030;
	dect_app_modem_time_now_fake.return_val = pdc.time + 2 * subslot +
						  US_TO_MODEM_TICKS(500);
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_start_time_get(&pdc),
		      window_start + subslot);
}

ZTEST(mac_timing, test_advertised_window_covers_observed_secured_response)
{
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = 12594470579ULL,
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 1,
	};
	uint64_t observed_end = 12594799201ULL;
	uint64_t deadline = dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc);
	uint64_t old_window = deadline - 5 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	zassert_equal(DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN + 1, 16);
	zassert_true(observed_end > old_window);
	zassert_true(observed_end <= deadline);
}

ZTEST(mac_timing, test_stale_event_and_busy_time_use_current_submission_time)
{
	uint64_t now = ra_start + US_TO_MODEM_TICKS(500);
	uint64_t margin = dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val;

	dect_app_modem_time_now_fake.return_val = now;
	ra_rx_restart.busy_until = ra_start;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, ra_start + margin);
	assert_restart(now + margin + US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

ZTEST(mac_timing, test_restart_waits_for_future_tx_end)
{
	uint64_t recovery = dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val;

	ra_rx_restart.busy_until = ra_start + US_TO_MODEM_TICKS(1000);
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	assert_restart(ra_rx_restart.busy_until + recovery);
}

/* The last beacon frame time is set when the modem accepts the beacon, which is before its
 * transmission, so the window of a request can be in the previous beacon period.
 */
ZTEST(mac_timing, test_restart_before_last_beacon_frame_uses_previous_period_grid)
{
	uint64_t margin = dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val;

	beacon_data.last_tx_frame_time += 21 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	assert_restart(ra_start + margin +
		       US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

ZTEST(mac_timing, test_tx_idle_recovery_exhausts_window)
{
	uint64_t recovery = dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val;

	ra_rx_restart.busy_until =
		ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS - recovery + 1;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_false(ra_rx_restart.ongoing);
}

ZTEST(mac_timing, test_submission_guard_wins_after_tx_has_finished)
{
	uint64_t margin = dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val;
	uint64_t now = ra_start + US_TO_MODEM_TICKS(1000);

	ra_rx_restart.busy_until = now - US_TO_MODEM_TICKS(50);
	dect_app_modem_time_now_fake.return_val = now;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	assert_restart(now + margin + US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

ZTEST(mac_timing, test_restart_preserves_later_requested_start)
{
	uint64_t requested = ra_start + US_TO_MODEM_TICKS(1000);

	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, requested);
	assert_restart(requested);
}

ZTEST(mac_timing, test_exhausted_window_is_not_submitted)
{
	dect_app_modem_time_now_fake.return_val = ra_end;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_false(ra_rx_restart.ongoing);
}

ZTEST(mac_timing, test_exactly_one_slot_remaining_is_submitted)
{
	uint64_t margin = dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val;
	uint64_t start = ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

	dect_app_modem_time_now_fake.return_val =
		start - margin - US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US);
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	assert_restart(start);
}

ZTEST(mac_timing, test_less_than_one_slot_remaining_is_not_submitted)
{
	uint64_t margin = dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val;

	dect_app_modem_time_now_fake.return_val =
		ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS - margin -
		US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US) + 1;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_false(ra_rx_restart.ongoing);
}

ZTEST(mac_timing, test_ongoing_restart_is_not_duplicated)
{
	ra_rx_restart.ongoing = true;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_true(ra_rx_restart.ongoing);
}

ZTEST(mac_timing, test_success_does_not_queue_timing_report)
{
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
	zassert_true(ra_rx_restart.timing.submit_complete);
}

static void complete_restart(int status)
{
	struct dect_phy_common_op_completed_params params = {
		.handle = submitted_rx.handle,
		.status = status,
		.time = ra_end,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&params);
}

static void record_harq_tx(void)
{
	union nrf_modem_dect_phy_hdr header = {0};
	struct dect_phy_header_type2_format1_t *tx_header = (void *)&header;
	struct nrf_modem_dect_phy_tx_params tx = {
		.handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START,
		.start_time = ra_start,
		.phy_header = &header,
	};

	tx_header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	dect_phy_mac_cluster_beacon_ra_rx_busy_set(&tx);
}

static void complete_harq_tx(int status)
{
	struct dect_phy_common_op_completed_params params = {
		.handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START,
		.status = status,
		.time = ra_start + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&params);
}

ZTEST(mac_timing, test_restart_failure_snapshots_preceding_tx_completion)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	record_harq_tx();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	complete_harq_tx(NRF_MODEM_DECT_PHY_SUCCESS);
	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_true(report.harq_tx.completed);
	zassert_equal(report.harq_tx.status, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(report.harq_tx.start, ra_start);
	zassert_equal(report.harq_tx.end, ra_start + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	zassert_equal(report.harq_tx.completion_time, report.harq_tx.end);
}

ZTEST(mac_timing, test_one_slot_harq_tx_uses_idle_recovery_budget)
{
	uint64_t recovery = dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val;

	record_harq_tx();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	assert_restart(ra_start + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS + recovery);
	zassert_equal(ra_rx_restart.timing.tx_to_rx, recovery);
}

ZTEST(mac_timing, test_restart_failure_marks_unobserved_tx_completion)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	record_harq_tx();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	complete_harq_tx(NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_false(report.harq_tx.completed);
}

ZTEST(mac_timing, test_restart_after_failed_tx_preserves_completion_status)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	record_harq_tx();
	complete_harq_tx(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_true(report.harq_tx.completed);
	zassert_equal(report.harq_tx.status, NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
}

ZTEST(mac_timing, test_old_completion_cannot_overwrite_new_tx_timing)
{
	struct dect_phy_common_op_completed_params old = {
		.handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START + 1,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE,
		.time = ra_start,
	};

	record_harq_tx();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&old);
	zassert_false(ra_rx_restart.harq_tx.completed);
	zassert_false(ra_rx_restart.timing.harq_tx.completed);
	zassert_equal(dect_phy_mac_harq_resp_complete_fake.arg0_val, old.handle);
	zassert_false(dect_phy_mac_harq_resp_complete_fake.arg1_val);
	complete_harq_tx(NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_true(ra_rx_restart.harq_tx.completed);
	zassert_true(ra_rx_restart.timing.harq_tx.completed);
}

ZTEST(mac_timing, test_old_snapshot_matches_its_handle_not_latest_tx)
{
	record_harq_tx();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	ra_rx_restart.harq_tx.handle++;
	complete_harq_tx(NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(ra_rx_restart.harq_tx.completed);
	zassert_true(ra_rx_restart.timing.harq_tx.completed);
	zassert_equal(ra_rx_restart.timing.harq_tx.handle,
		      DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START);
}

ZTEST(mac_timing, test_late_completion_preserves_failed_attempt_snapshot)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	uint64_t failed_start = submitted_rx.start_time;

	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_false(ra_rx_restart.ongoing);
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, ra_start + US_TO_MODEM_TICKS(1000));
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.status, NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_equal(report.start, failed_start);
	zassert_equal(report.now, ra_start);
	zassert_equal(report.end, ra_end);
	zassert_equal(report.completion_time, ra_end);
	zassert_true(report.submit_complete);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_NO_ROOM);
	zassert_equal(report.recovery_sequence, 1);
	zassert_equal(report.end, ra_end);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_SUBMITTED);
	zassert_equal(report.recovery_sequence, 1);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
}

static int rx_reject(const struct nrf_modem_dect_phy_rx_params *rx)
{
	k_busy_wait(100);
	return -ENOMEM;
}

ZTEST(mac_timing, test_submission_failure_is_deferred_and_measured)
{
	struct dect_phy_mac_ra_rx_timing report;

	dect_phy_common_rx_op_fake.custom_fake = rx_reject;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_false(ra_rx_restart.ongoing);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.status, -ENOMEM);
	zassert_true(report.submit_complete);
	zassert_true(report.submit_us >= 100);
}

ZTEST(mac_timing, test_submission_duration_handles_32bit_counter_wrap)
{
	uint32_t cycles[] = {UINT32_MAX - 9U, 10U};

	test_cycle_get_32_fake.custom_fake = NULL;
	SET_RETURN_SEQ(test_cycle_get_32, cycles, ARRAY_SIZE(cycles));
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(test_cycle_get_32_fake.call_count, 2);
	zassert_equal(ra_rx_restart.timing.submit_us, k_cyc_to_us_ceil64(20));
	zassert_true(ra_rx_restart.timing.submit_complete);
}

ZTEST(mac_timing, test_successful_completion_does_not_queue_failure)
{
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	complete_restart(NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
}

static int rx_complete_before_return(const struct nrf_modem_dect_phy_rx_params *rx)
{
	submitted_rx = *rx;
	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	return 0;
}

ZTEST(mac_timing, test_completion_before_api_return_marks_duration_unavailable)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	dect_phy_common_rx_op_fake.custom_fake = rx_complete_before_return;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_false(report.submit_complete);
	zassert_equal(report.submit_us, 0);
	zassert_false(ra_rx_restart.ongoing);
}

ZTEST(mac_timing, test_canceled_completion_does_not_queue_failure)
{
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_CANCELED);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
}

ZTEST(mac_timing, test_full_failure_queue_counts_dropped_reports)
{
	struct dect_phy_mac_ra_rx_timing timing = {0};

	for (int i = 0; i < 9; i++) {
		dect_phy_mac_cluster_beacon_ra_rx_timing_report(&timing, -ENOMEM);
	}
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 8);
	zassert_equal(atomic_get(&ra_rx_timing_dropped), 1);
}

/* RX stop budget plus two RX startups, after modem late starts on hardware */
static uint64_t non_harq_recovery(void)
{
	return dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val +
	       2 * dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val;
}

static void complete_non_harq_rx(uint64_t time)
{
	test_root_ownership();
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
		.time = time,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
}

ZTEST(mac_timing, test_non_harq_rx_restart_includes_rx_idle_recovery)
{
	uint64_t now = ra_start + US_TO_MODEM_TICKS(300);
	uint64_t recovery = non_harq_recovery();

	dect_app_modem_time_now_fake.return_val = now;
	complete_non_harq_rx(ra_start);
	assert_restart(now + recovery + US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

ZTEST(mac_timing, test_non_harq_restart_covers_observed_admission_delay)
{
	uint64_t now = ra_start + US_TO_MODEM_TICKS(300);

	/* Five-device FT trace: RX budget 52530 ticks, startup 25920 ticks, and
	 * late-start completion up to 1249 us after the submission-time snapshot.
	 */
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = 52530;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = 25920;
	dect_app_modem_time_now_fake.return_val = now;
	complete_non_harq_rx(ra_start);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_true(submitted_rx.start_time >= now + US_TO_MODEM_TICKS(1249) + 25920,
		     "Restart must retain a full RX startup after the observed admission delay");
}

ZTEST(mac_timing, test_non_harq_rx_restart_uses_newer_event_time)
{
	uint64_t event = ra_start + US_TO_MODEM_TICKS(300);
	uint64_t recovery = non_harq_recovery();

	complete_non_harq_rx(event);
	assert_restart(event + recovery +
		       US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

ZTEST(mac_timing, test_non_harq_rx_recovery_preserves_one_slot_boundary)
{
	uint64_t recovery = non_harq_recovery();
	uint64_t now = ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS - recovery -
		       US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US);

	dect_app_modem_time_now_fake.return_val = now + 1;
	complete_non_harq_rx(now);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	dect_app_modem_time_now_fake.return_val = now;
	complete_non_harq_rx(now);
	assert_restart(ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
}

static void fail_restart_before_start(int status)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = submitted_rx.handle,
		.status = status,
		.time = submitted_rx.start_time - US_TO_MODEM_TICKS(50),
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
}

ZTEST(mac_timing, test_timeout_retries_once_after_failed_start)
{
	skip_without_verbose_reports();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	uint64_t failed_start = submitted_rx.start_time;

	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	zassert_equal(submitted_rx.start_time, failed_start + US_TO_MODEM_TICKS(485 + 150));
	zassert_true(ra_rx_restart.ongoing);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2, "Bound retries per RA window");
	zassert_false(ra_rx_restart.ongoing);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 3);
}

ZTEST(mac_timing, test_recovery_reports_submission_and_successful_completion)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_FAILURE);
	zassert_true(report.retry_allowed);
	zassert_false(report.retry_used);
	uint32_t failed_sequence = report.sequence;

	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_SUBMITTED);
	zassert_equal(report.recovery_sequence, failed_sequence);
	zassert_equal(report.sequence, failed_sequence + 1);
	zassert_equal(report.start, submitted_rx.start_time);
	zassert_true(report.submit_complete);
	zassert_ok(report.status);
	zassert_true(report.retry_used);
	complete_restart(NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_COMPLETED);
	zassert_equal(report.recovery_sequence, failed_sequence);
	zassert_equal(report.sequence, failed_sequence + 1);
	zassert_equal(report.completion_time, ra_end);
	zassert_ok(report.status);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_NO_ROOM);
	zassert_equal(report.recovery_sequence, failed_sequence);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
}

ZTEST(mac_timing, test_recovery_completion_records_first_matching_pcc)
{
	struct dect_phy_mac_ra_rx_timing report;
	uint32_t handle = DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE;

	skip_without_verbose_reports();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	uint64_t start = submitted_rx.start_time;

	dect_phy_mac_cluster_beacon_ra_rx_pcc_record(handle - 1, start, 1);
	dect_phy_mac_cluster_beacon_ra_rx_pcc_record(handle, start - 1, 1);
	dect_phy_mac_cluster_beacon_ra_rx_pcc_record(handle, ra_end, 1);
	zassert_equal(ra_rx_restart.timing.pcc_time, 0);
	dect_phy_mac_cluster_beacon_ra_rx_pcc_record(handle, start, 2);
	dect_phy_mac_cluster_beacon_ra_rx_pcc_record(handle, start + 1, 3);
	complete_restart(NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_COMPLETED);
	zassert_equal(report.pcc_time, start);
	zassert_equal(report.pcc_peer, 2);
}

ZTEST(mac_timing, test_restart_failure_snapshots_response_tx_completion)
{
	struct dect_phy_mac_ra_rx_timing report;
	union nrf_modem_dect_phy_hdr header = {0};
	struct dect_phy_header_type2_format1_t *tx_header = (void *)&header;
	struct nrf_modem_dect_phy_tx_params tx = {
		.handle = DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
		.start_time = ra_start,
		.phy_header = &header,
	};
	struct dect_phy_common_op_completed_params completed = {
		.handle = tx.handle,
		.time = ra_start + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	tx_header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	dect_phy_mac_cluster_beacon_ra_rx_busy_set(&tx);
	ra_resp_tx.pending = true;
	ra_resp_tx.submitted = true;
	ra_resp_tx.tx_op = tx;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	complete_restart(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.response_tx.handle, tx.handle);
	zassert_equal(report.response_tx.start, tx.start_time);
	zassert_equal(report.response_tx.end, completed.time);
	zassert_equal(report.response_tx.completion_time, completed.time);
	zassert_ok(report.response_tx.status);
	zassert_true(report.response_tx.completed);
	zassert_false(report.response_pending);
	zassert_false(report.response_submitted);
}

ZTEST(mac_timing, test_recovery_submission_failure_is_explicit)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	dect_phy_common_rx_op_fake.custom_fake = rx_reject;
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_true(report.retry_allowed);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_FAILURE);
	zassert_equal(report.status, -ENOMEM);
	zassert_equal(report.recovery_sequence, 1);
	zassert_true(report.submit_complete);
	zassert_true(report.retry_used);
	zassert_false(ra_rx_restart.ongoing);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
}

ZTEST(mac_timing, test_late_retry_budget_resets_in_next_ra_window)
{
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	uint64_t next = ra_start + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	dect_app_modem_time_now_fake.return_val = next;
	dect_phy_mac_cluster_beacon_ra_rx_restart(next, 0);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 4);
}

ZTEST(mac_timing, test_late_retry_does_not_compete_with_pending_response)
{
	struct dect_phy_mac_ra_rx_timing report;

	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	ra_resp_tx.pending = true;
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_false(ra_rx_restart.ongoing);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_true(report.response_pending);
	zassert_false(report.retry_allowed);
	zassert_false(report.retry_used);
}

ZTEST(mac_timing, test_late_retry_requires_one_slot_before_ra_end)
{
	struct dect_phy_mac_ra_rx_timing report;

	skip_without_verbose_reports();
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start,
		ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_false(ra_rx_restart.ongoing);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_true(report.retry_allowed);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_RECOVERY_NO_ROOM);
	zassert_true(report.start + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS > report.end);
}

ZTEST(mac_timing, test_restart_failure_handle_is_owned_by_cluster_beacon)
{
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	uint32_t failed = submitted_rx.handle;

	zassert_false(dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(failed));
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_true(dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(failed));
	zassert_not_equal(submitted_rx.handle, failed, "Retry uses a new modem handle");
	zassert_false(dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(submitted_rx.handle));
	zassert_false(dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(0));
}

ZTEST(mac_timing, test_quiet_logs_report_only_unrecovered_failure)
{
	struct dect_phy_mac_ra_rx_timing report;

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		ztest_test_skip();
	}
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0,
		      "Recovered failure and recovery progress are not reported");
	fail_restart_before_start(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_ok(k_msgq_get(&beacon_ra_rx_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.report, DECT_PHY_MAC_RA_RX_FAILURE);
	zassert_false(report.retry_allowed);
	zassert_equal(report.status, NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
}

ZTEST(mac_timing, test_restart_snapshot_drops_tx_from_earlier_window)
{
	struct dect_phy_mac_ra_rx_tx_timing old_tx = {
		.handle = DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
		.start = beacon_data.last_tx_frame_time - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
		.end = beacon_data.last_tx_frame_time - 1,
		.completed = true,
	};

	ra_rx_restart.response_tx = old_tx;
	ra_rx_restart.harq_tx = old_tx;
	ra_rx_restart.harq_tx.handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START;
	dect_phy_mac_cluster_beacon_ra_rx_restart(ra_start, 0);
	zassert_equal(ra_rx_restart.timing.response_tx.handle, 0);
	zassert_equal(ra_rx_restart.timing.harq_tx.handle, 0);
	zassert_equal(ra_rx_restart.response_tx.handle, DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
		      "Only the report snapshot is filtered");
}

ZTEST(mac_timing, test_dual_role_cluster_phase_avoids_parent_on_other_carrier)
{
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(1000),
		.duration = MS_TO_MODEM_TICKS(10),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1665,
	};
	dect_phy_mac_radio_token_t parent_token;
	uint64_t start = MS_TO_MODEM_TICKS(100);

	zassert_ok(dect_phy_mac_radio_reserve(&parent, &parent_token));
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_cluster_beacon_radio_plan(&start, 1667));
	zassert_true(start > parent.start + parent.duration);
	zassert_true(start <= MS_TO_MODEM_TICKS(2100));
	zassert_not_equal(beacon_data.reservation, 0);
	zassert_ok(dect_phy_mac_radio_cancel(parent_token));
}

ZTEST(mac_timing, test_cluster_rejects_unserviceable_period_without_partial_reservation)
{
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(1000),
		.duration = MS_TO_MODEM_TICKS(1500),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1665,
	};
	dect_phy_mac_radio_token_t parent_token;
	uint64_t start = MS_TO_MODEM_TICKS(100);

	zassert_ok(dect_phy_mac_radio_reserve(&parent, &parent_token));
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_equal(dect_phy_mac_cluster_beacon_radio_plan(&start, 1667), -EBUSY);
	zassert_equal(start, MS_TO_MODEM_TICKS(100));
	zassert_equal(beacon_data.reservation, 0);
	zassert_ok(dect_phy_mac_radio_cancel(parent_token));
}

ZTEST(mac_timing, test_single_role_cluster_preserves_existing_phase)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_ok(dect_phy_mac_cluster_beacon_radio_plan(&start, 1667));
	zassert_equal(start, MS_TO_MODEM_TICKS(100));
	zassert_not_equal(beacon_data.reservation, 0);
}

ZTEST(mac_timing, test_cluster_phase_search_preserves_upstream_service_not_only_beacons)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	int service[] = {-EBUSY, 0};

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	SET_RETURN_SEQ(dect_phy_mac_client_parent_service_check, service, ARRAY_SIZE(service));
	zassert_ok(dect_phy_mac_cluster_beacon_radio_plan(&start, 1667));
	zassert_equal(start, MS_TO_MODEM_TICKS(110));
	zassert_equal(dect_phy_mac_client_parent_service_check_fake.call_count, 2);
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
}

ZTEST(mac_timing, test_cluster_admission_rolls_back_if_all_phases_starve_the_parent)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	struct dect_phy_mac_radio_status status;

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_client_parent_service_check_fake.return_val = -EBUSY;
	zassert_equal(dect_phy_mac_cluster_beacon_radio_plan(&start, 1667), -EBUSY);
	zassert_equal(start, MS_TO_MODEM_TICKS(100));
	zassert_equal(beacon_data.reservation, 0);
	zassert_equal(dect_phy_mac_client_parent_service_check_fake.call_count, 201);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
}

ZTEST(mac_timing, test_cluster_rolls_back_when_parent_observation_needs_refresh)
{
	uint64_t start = MS_TO_MODEM_TICKS(100);
	struct dect_phy_mac_radio_status status;

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_client_parent_service_check_fake.return_val = -EAGAIN;
	zassert_equal(dect_phy_mac_cluster_beacon_radio_plan(&start, 1667), -EAGAIN);
	zassert_equal(start, MS_TO_MODEM_TICKS(100));
	zassert_equal(beacon_data.reservation, 0);
	zassert_equal(dect_phy_mac_client_parent_service_check_fake.call_count, 1);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
}

ZTEST_SUITE(mac_timing, NULL, NULL, before, after, NULL);
