/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>
#include <zephyr/irq_offload.h>
#include <stdarg.h>
#include <stdio.h>
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
#include "dect_phy_mac_sec.h"
#endif

FAKE_VALUE_FUNC(uint32_t, test_cycle_get_32);

static uint32_t real_cycle_get_32(void)
{
	return k_cycle_get_32();
}

/* Access private handle allocation state to exercise wrap without millions of operations. */
#include "dect_phy_mac_harq.c"
#define k_cycle_get_32 test_cycle_get_32
#include "dect_phy_mac_cluster_beacon.c"
#undef k_cycle_get_32
#include "dect_phy_mac_channel.c"
#include "dect_phy_mac_route.c"
#include "dect_phy_mac_ssr.c"

DEFINE_FFF_GLOBALS;
static const dect_phy_mac_rd_capability_ie_t peer_capability = {
	.release = 1,
	.operating_mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_ONLY,
	.dlc_service_type = 4,
	.max_mcs = 4,
};
FAKE_VALUE_FUNC(bool, dect_common_settings_mac_backend_get);
FAKE_VALUE_FUNC(uint16_t, dect_common_settings_mac_max_neighbors_get);
FAKE_VALUE_FUNC(int8_t, dect_common_settings_mac_min_sensitivity_get);
FAKE_VALUE_FUNC(uint32_t, dect_common_settings_mac_neighbor_inactivity_get);
FAKE_VALUE_FUNC(uint32_t, dect_common_settings_dlc_release_window_ms_get);
FAKE_VALUE_FUNC(bool, dect_phy_mac_mesh_route_get, dect_phy_mac_route_info_t *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_mesh_parent_route_usable, uint32_t);
FAKE_VALUE_FUNC(bool, dect_phy_mac_mesh_stopping);
FAKE_VALUE_FUNC(int, dect_phy_mac_client_parent_ids_get, uint32_t *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_client_parent_matches, uint32_t, uint16_t);
FAKE_VALUE_FUNC(bool, dect_phy_mac_client_parent_mesh, uint32_t);
FAKE_VALUE_FUNC(uint8_t, dect_phy_mac_client_parent_queue_fill_percent);
FAKE_VALUE_FUNC(int, dect_phy_mac_client_parent_service_check, uint64_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_client_sa_map_busy_parents, struct dect_phy_mac_sa_map *,
		uint64_t);
FAKE_VOID_FUNC(dect_phy_mac_client_sa_parent_cap_get, uint16_t, struct dect_phy_mac_sa_cap *);
FAKE_VALUE_FUNC(uint64_t, dect_phy_mac_client_sa_parent_frame_align, uint64_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ctrl_routed_tx, uint32_t, const uint8_t *, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ctrl_direct_tx, uint32_t, const uint8_t *, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ctrl_extension_tx, uint32_t, const uint8_t *, uint16_t);
FAKE_VALUE_FUNC(uint64_t, dect_app_modem_time_now);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_for_next_op_get, bool);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_tx_to_rx_idle_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_rx_to_rx_idle_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_rx_stop_get);
FAKE_VALUE_FUNC(uint32_t, dect_phy_ctrl_modem_harq_soft_buf_size_get);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_modem_mcs_max_get, uint8_t *);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_modem_band_capability_get, uint8_t *, int8_t *);
FAKE_VALUE_FUNC(int, dect_phy_common_rx_op, const struct nrf_modem_dect_phy_rx_params *);
FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_cancel, uint32_t);
FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_tx, const struct nrf_modem_dect_phy_tx_params *);
FAKE_VALUE_FUNC(enum dect_phy_mac_device_type, dect_common_settings_mac_device_type_get);
FAKE_VALUE_FUNC(struct dect_phy_api_scheduler_list_item *,
		dect_phy_api_scheduler_list_item_alloc_rssi_element,
		struct dect_phy_api_scheduler_list_item_config **);
FAKE_VALUE_FUNC(struct dect_phy_api_scheduler_list_item *,
		dect_phy_api_scheduler_list_item_alloc_tx_element,
		struct dect_phy_api_scheduler_list_item_config **);
FAKE_VALUE_FUNC(struct dect_phy_api_scheduler_list_item *,
		dect_phy_api_scheduler_list_item_alloc_rx_element,
		struct dect_phy_api_scheduler_list_item_config **);
FAKE_VALUE_FUNC(struct dect_phy_api_scheduler_list_item *, dect_phy_api_scheduler_list_item_add,
		struct dect_phy_api_scheduler_list_item *);
FAKE_VOID_FUNC(dect_phy_api_scheduler_list_item_dealloc,
		struct dect_phy_api_scheduler_list_item *);
FAKE_VOID_FUNC(dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle, uint32_t);
FAKE_VOID_FUNC(dect_phy_api_scheduler_th_list_item_remove_dealloc_by_phy_op_handle, uint32_t);
FAKE_VOID_FUNC(dect_phy_api_scheduler_th_stale_tx_cancel, uint32_t);
FAKE_VOID_FUNC(dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_range,
	       uint32_t, uint32_t);
FAKE_VOID_FUNC(dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle,
	       uint32_t, uint8_t *, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle,
		uint32_t, uint16_t, uint64_t *);
FAKE_VALUE_FUNC(int, dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range,
		uint32_t, uint32_t, int64_t, uint64_t, bool);
FAKE_VALUE_FUNC(int, dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range,
		uint32_t, uint32_t, uint16_t, uint64_t *);
FAKE_VALUE_FUNC(int, dect_phy_mac_client_parent_channels_get, uint16_t *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_nbr_bg_scan_tracking_window_get,
		struct dect_phy_mac_radio_window *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_nbr_bg_scan_parent_ra_block_get, uint64_t *, uint64_t *);
FAKE_VOID_FUNC(dect_phy_mac_ctrl_cluster_beacon_stop, enum dect_phy_mac_ctrl_beacon_stop_cause);
FAKE_VALUE_FUNC(int, dect_phy_mac_rd_id_association_check, uint32_t, uint16_t);
FAKE_VOID_FUNC(dect_phy_mac_rd_id_short_refresh);
FAKE_VOID_FUNC(dect_phy_mac_rd_id_retire, uint32_t, uint16_t);
FAKE_VOID_FUNC(dect_phy_mac_rd_id_in_use, uint16_t);

static uint8_t ft_ra_resp_max_slots(void)
{
	return dect_phy_mac_cluster_beacon_ra_resp_policy_max_slots();
}

struct k_work_q dect_phy_ctrl_work_q;
static struct dect_phy_settings settings;
static struct nrf_modem_dect_phy_tx_params submitted_tx;
static union nrf_modem_dect_phy_hdr submitted_header;
static int submit_error;
static unsigned int submit_count;
static uint64_t pcc_time;
static uint32_t pcc_handle;
static dect_phy_mac_radio_token_t radio_tokens[32];
static int radio_token_count;

struct dect_phy_settings *dect_common_settings_ref_get(void)
{
	return &settings;
}

int nrf_modem_dect_phy_tx_harq(const struct nrf_modem_dect_phy_tx_params *params)
{
	submitted_tx = *params;
	submitted_header = *params->phy_header;
	submitted_tx.phy_header = &submitted_header;
	submit_count++;
	return submit_error;
}

static K_SEM_DEFINE(shell_reported, 0, 1);
static bool capture_scan_output;
static char scan_output[4096];
static size_t scan_output_length;
static struct dect_phy_mac_route_header delivered_header;
static uint8_t delivered_sdu[DECT_DATA_MAX_LEN];
static uint16_t delivered_length;
static unsigned int delivered_count;

void dect_phy_mac_route_sdu_received(const struct dect_phy_mac_route_header *header,
				    const uint8_t *data, uint16_t length)
{
	delivered_header = *header;
	delivered_length = length;
	zassert_true(length <= sizeof(delivered_sdu));
	memcpy(delivered_sdu, data, length);
	delivered_count++;
}

void dect_phy_mac_sample_log(enum dect_phy_mac_sample_log_level level, const char *fmt, ...)
{
	zassert_false(k_is_in_isr(), "Shell output must not run in ISR context");
	if (capture_scan_output) {
		va_list args;

		va_start(args, fmt);
		int length = vsnprintf(scan_output + scan_output_length,
			sizeof(scan_output) - scan_output_length, fmt, args);
		va_end(args);
		zassert_true(length >= 0);
		zassert_true(length < sizeof(scan_output) - scan_output_length);
		scan_output_length += length;
	}
	k_sem_give(&shell_reported);
}

static void before(void *fixture)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
	static const uint8_t zero_key[16];

	dect_phy_mac_security_configure(99, false, zero_key, zero_key);
#endif
	RESET_FAKE(dect_common_settings_mac_backend_get);
	RESET_FAKE(dect_common_settings_mac_max_neighbors_get);
	dect_common_settings_mac_max_neighbors_get_fake.return_val = DECT_PHY_MAC_FT_ASSOC_MAX_PTS;
	RESET_FAKE(dect_common_settings_mac_min_sensitivity_get);
	dect_common_settings_mac_min_sensitivity_get_fake.return_val = -100;
	RESET_FAKE(dect_common_settings_mac_neighbor_inactivity_get);
	RESET_FAKE(dect_common_settings_dlc_release_window_ms_get);
	delivered_count = 0;
	delivered_length = 0;
	memset(&route_cache, 0, sizeof(route_cache));
	k_work_cancel_delayable(&ssr_work);
	memset(&ssr, 0, sizeof(ssr));
	RESET_FAKE(dect_phy_mac_ctrl_extension_tx);
	RESET_FAKE(dect_phy_mac_client_parent_ids_get);
	RESET_FAKE(dect_phy_mac_client_parent_matches);
	RESET_FAKE(dect_phy_mac_client_parent_mesh);
	RESET_FAKE(dect_phy_mac_client_parent_queue_fill_percent);
	memset(&route_stats, 0, sizeof(route_stats));
	dect_phy_mac_client_parent_mesh_fake.return_val = true;
	RESET_FAKE(dect_phy_mac_client_parent_service_check);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_tracking_window_get);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_parent_ra_block_get);
	RESET_FAKE(dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range);
	RESET_FAKE(dect_phy_mac_ctrl_routed_tx);
	RESET_FAKE(dect_phy_mac_ctrl_direct_tx);
	RESET_FAKE(dect_phy_mac_mesh_route_get);
	RESET_FAKE(dect_phy_mac_mesh_parent_route_usable);
	RESET_FAKE(dect_phy_mac_mesh_stopping);
	dect_phy_mac_mesh_parent_route_usable_fake.return_val = true;
	capture_scan_output = false;
	scan_output_length = 0;
	scan_output[0] = '\0';
	memset(&settings, 0, sizeof(settings));
	settings.common.network_id = 42;
	settings.common.short_rd_id = 99;
	settings.rach.start_subslot = DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT;
	settings.rach.length_slots = DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS;
	settings.rach.max_transmission_length_slots = 4;
	settings.rach.response_window_length = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN;
	settings.rach.cw_min_sig = 1;
	settings.rach.cw_max_sig = 7;
	settings.rach.repetition = DECT_PHY_MAC_CLUSTER_BEACON_RA_REPETITION;
	settings.rach.fill_percentage = 50;
	k_work_cancel(&channel_work);
	zassert_false(survey.active);
	RESET_FAKE(dect_phy_api_scheduler_list_item_alloc_rssi_element);
	RESET_FAKE(dect_phy_api_scheduler_list_item_alloc_tx_element);
	RESET_FAKE(dect_phy_api_scheduler_list_item_alloc_rx_element);
	memset(&ft_beacon_phase, 0, sizeof(ft_beacon_phase));
	cluster_paused = false;
	nw_beacon_active = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON);
	nw_beacon_period_ms = 2000;
	RESET_FAKE(dect_phy_api_scheduler_list_item_add);
	RESET_FAKE(dect_phy_api_scheduler_list_item_dealloc);
	RESET_FAKE(dect_phy_api_scheduler_th_list_item_remove_dealloc_by_phy_op_handle);
	RESET_FAKE(dect_phy_mac_ctrl_cluster_beacon_stop);
	RESET_FAKE(dect_phy_mac_rd_id_association_check);
	RESET_FAKE(dect_phy_mac_rd_id_short_refresh);
	RESET_FAKE(dect_phy_mac_rd_id_retire);
	RESET_FAKE(dect_phy_mac_rd_id_in_use);
	RESET_FAKE(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle);
	RESET_FAKE(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range);
	RESET_FAKE(dect_phy_mac_client_parent_channels_get);
	k_work_cancel(&cluster_migration_lms_work);
	k_work_cancel(&cluster_migration_lbt_work);
	k_work_cancel_delayable(&cluster_migration_switch_work);
	memset(&migration, 0, sizeof(migration));
	beacon_data.running = true;
	beacon_data.reservation = 0;
	beacon_data.ra_dect_delay = false;
	memset(&beacon_data.start_params, 0, sizeof(beacon_data.start_params));
	beacon_data.next_sfn = 0;
	RESET_FAKE(dect_common_settings_mac_device_type_get);
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_FT;
	beacon_data.last_tx_frame_time = 0;
	beacon_data.first_tx_frame_time = 0;
	memset(&submitted_tx, 0, sizeof(submitted_tx));
	submit_count = 0;
	pcc_time = 0;
	pcc_handle = DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE;
	submit_error = 0;
	RESET_FAKE(dect_phy_common_rx_op);
	RESET_FAKE(nrf_modem_dect_phy_cancel);
	RESET_FAKE(nrf_modem_dect_phy_tx);
	memset(&ra_resp_tx, 0, sizeof(ra_resp_tx));
	not_assoc_rel_sent_ms = 0;
	RESET_FAKE(dect_app_modem_time_now);
	RESET_FAKE(test_cycle_get_32);
	test_cycle_get_32_fake.custom_fake = real_cycle_get_32;
	RESET_FAKE(dect_phy_ctrl_modem_latency_for_next_op_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_rx_stop_get);
	RESET_FAKE(dect_phy_ctrl_modem_harq_soft_buf_size_get);
	RESET_FAKE(dect_phy_ctrl_modem_mcs_max_get);
	dect_phy_ctrl_modem_mcs_max_get_fake.return_val = -ENODATA;
	RESET_FAKE(dect_phy_ctrl_modem_band_capability_get);
	dect_phy_ctrl_modem_band_capability_get_fake.return_val = -ENODATA;
	memset(&ra_response_timing, 0, sizeof(ra_response_timing));
	k_work_cancel(&beacon_ra_response_timing_work);
	k_msgq_purge(&beacon_ra_response_timing_msgq);
	atomic_set(&ra_response_timing_dropped, 0);
	RESET_FAKE(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_tx_to_rx_idle_get);
	ra_rx_restart.ongoing = false;
	ra_rx_restart.handle = 0;
	ra_rx_restart.busy_until = 0;
	ra_rx_restart.recovery_window_end = 0;
	ra_rx_restart.recovery_retried = false;
	k_work_cancel(&beacon_ra_rx_timing_work);
	k_msgq_purge(&beacon_ra_rx_timing_msgq);
	k_work_cancel(&beacon_harq_print_work);
	k_work_cancel(&beacon_harq_prepare_work);
	k_work_cancel(&beacon_paging_refresh_work);
	k_msgq_purge(&beacon_harq_print_msgq);
	atomic_set(&beacon_harq_print_dropped, 0);
	dect_phy_mac_ft_assoc_clear_all();
	for (int i = 1; i <= 3; i++) {
		dect_phy_mac_harq_peer_reset(i);
		zassert_ok(dect_phy_mac_ft_assoc_pt_add(
			i, i + 100, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	}
}

static void after(void *fixture)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
	static const uint8_t zero_key[16];

	dect_phy_mac_security_configure(99, false, zero_key, zero_key);
#endif
	beacon_data.running = false;
	for (int i = 0; i < ARRAY_SIZE(cluster_direct_ops); i++) {
		if (cluster_direct_ops[i].cookie) {
			dect_phy_mac_cluster_beacon_direct_complete(cluster_direct_ops[i].handle);
		}
	}
	for (int i = radio_token_count - 1; i >= 0; i--) {
		int ret = dect_phy_mac_radio_cancel(radio_tokens[i]);

		if (ret == -EINPROGRESS) {
			zassert_ok(dect_phy_mac_radio_complete(radio_tokens[i]));
		} else {
			zassert_true(ret == 0 || ret == -ENOENT);
		}
	}
	radio_token_count = 0;
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
}

static void prepare_process(uint32_t peer, uint8_t process, uint8_t value)
{
	union nrf_modem_dect_phy_hdr header = {0};
	uint8_t pdu[] = {value, 0x42};

	if (process != 0) {
		zassert_ok(dect_phy_mac_harq_peer_limits_set(peer, 2, 2));
	}
	zassert_ok(
		dect_phy_mac_harq_tx_prepare_process(peer, process, pdu, sizeof(pdu), &header, 0));
}

static void prepare(uint32_t peer, uint8_t value)
{
	prepare_process(peer, 0, value);
}

static int reserve_short(uint16_t short_rd_id, uint32_t *resolved, uint32_t *handle)
{
	struct dect_phy_header_type2_format0_t header = {0};
	enum dect_phy_mac_harq_tx_result result;

	return dect_phy_mac_ft_assoc_harq_pcc_handle(
		short_rd_id, 0, &header, resolved, handle, &result);
}

static uint32_t reserve(uint32_t peer)
{
	uint32_t handle, resolved;

	zassert_ok(reserve_short(peer + 100, &resolved, &handle));
	zassert_equal(resolved, peer);
	zassert_true(DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(handle));
	return handle;
}

static void select_process_data(uint32_t handle, uint8_t expected, uint8_t process)
{
	uint8_t pdu[8];
	uint16_t length;
	union nrf_modem_dect_phy_hdr header;

	zassert_ok(dect_phy_mac_harq_resp_data_get(handle, pdu, sizeof(pdu), &length, &header));
	zassert_equal(length, 2);
	zassert_equal(pdu[0], expected);
	const struct dect_phy_header_type2_format0_t *tx_header = (const void *)&header;

	zassert_equal(tx_header->df_harq_process_number, process);
}

static void select_data(uint32_t handle, uint8_t expected)
{
	select_process_data(handle, expected, 0);
}

static uint32_t start(uint32_t peer, uint8_t value)
{
	prepare(peer, value);
	uint32_t handle = reserve(peer);

	select_data(handle, value);
	return handle;
}

static void ack(uint32_t peer)
{
	dect_phy_feedback_t feedback = {0};

	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(peer, &feedback),
		      DECT_PHY_MAC_HARQ_TX_RESULT_ACK);
}

ZTEST(harq_ft, test_harq_response_data_fits_the_advertised_response_window)
{
	static const struct {
		uint8_t window;
		uint8_t slots;
	} cases[] = {
		{ 15, 4 }, { 8, 4 }, { 7, 3 }, { 5, 2 }, { 3, 1 }, { 1, 1 }, { 0, 1 },
	};

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		settings.rach.response_window_length = cases[i].window;
		zassert_equal(dect_phy_mac_cluster_beacon_harq_resp_max_slots(), cases[i].slots,
			      "window %u", cases[i].window);
	}
	settings.rach.response_window_length = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN;
}

ZTEST(harq_ft, test_interleaved_peer_completions_are_independent)
{
	uint32_t first = start(1, 0x11);
	uint32_t second = start(2, 0x22);

	zassert_not_equal(first, second);
	dect_phy_mac_harq_resp_complete(second, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_equal(dect_phy_mac_harq_tx_count_get(2), 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(first, true);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_ft, test_pipeline_same_peer_responses_bind_distinct_process_attempts)
{
	uint32_t first, second, current;
	dect_phy_feedback_t feedback = {0};

	prepare_process(1, 0, 0x11);
	prepare_process(1, 1, 0x22);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &first));
	select_process_data(first, 0x11, 0);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &second));
	select_process_data(second, 0x22, 1);
	feedback.format1.format = 1;
	feedback.format1.harq_process_number0 = 1;
	feedback.format1.transmission_feedback0 = 1;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &feedback),
		      DECT_PHY_MAC_HARQ_TX_RESULT_ACK);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	prepare_process(1, 1, 0x33);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &current));
	select_process_data(current, 0x33, 1);
	dect_phy_mac_harq_resp_complete(second, false);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(first, false);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(current, false);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_pipeline_only_expires_the_completed_attempt)
{
	uint32_t first, second, polled;
	enum dect_phy_mac_harq_tx_result result;
	struct dect_phy_header_type2_format0_t header = {0};
	uint32_t peer;

	prepare_process(1, 0, 0x11);
	prepare_process(1, 1, 0x22);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &first));
	select_process_data(first, 0x11, 0);
	dect_phy_mac_harq_resp_complete(first, true);
	zassert_ok(dect_phy_mac_ft_assoc_harq_pcc_handle(
		101, 100, &header, &peer, &polled, &result));
	zassert_equal(result, DECT_PHY_MAC_HARQ_TX_RESULT_NONE);
	select_process_data(polled, 0x22, 1);
	second = polled;

	zassert_equal(dect_phy_mac_harq_ft_feedback_expire(1, INT64_MAX),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_RETX);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(second, true);
	zassert_equal(dect_phy_mac_harq_ft_feedback_expire(1, INT64_MAX),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	zassert_equal(dect_phy_mac_harq_ft_feedback_expire(1, INT64_MAX),
		      DECT_PHY_MAC_HARQ_TX_RESULT_NONE);
}

ZTEST(harq_ft, test_pipeline_prepares_two_queued_downlink_pdus)
{
	static const uint8_t payload[600] = {0x42};
	union nrf_modem_dect_phy_hdr header;
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint16_t length;
	uint32_t response;

	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	for (int p = 0; p < 2; p++) {
		const struct dect_phy_header_type2_format0_t *tx_header = (const void *)&header;

		zassert_ok(dect_phy_mac_harq_resp_reserve(1, &response));
		zassert_ok(dect_phy_mac_harq_resp_data_get(
			response, pdu, sizeof(pdu), &length, &header));
		zassert_equal(tx_header->df_harq_process_number, p);
		dect_phy_mac_harq_resp_complete(response, true);
	}
	ack(1);
	zassert_equal(dect_phy_mac_ft_assoc_peer_mcs_update_begin(1, 0), -EBUSY);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_ft, test_pipeline_nack_prioritizes_its_retry_over_other_prepared_data)
{
	uint32_t first, second, retry;
	uint8_t pdu[8];
	uint16_t length;
	union nrf_modem_dect_phy_hdr header;
	const struct dect_phy_header_type2_format0_t *tx_header = (const void *)&header;
	dect_phy_feedback_t feedback = {0};

	prepare_process(1, 0, 0x11);
	prepare_process(1, 1, 0x22);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &first));
	select_process_data(first, 0x11, 0);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &second));
	select_process_data(second, 0x22, 1);
	dect_phy_mac_harq_resp_complete(first, true);
	dect_phy_mac_harq_resp_complete(second, true);
	ack(1);
	prepare_process(1, 0, 0x33);
	feedback.format1.format = 1;
	feedback.format1.harq_process_number0 = 1;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &feedback),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &retry));
	zassert_ok(dect_phy_mac_harq_resp_data_get(retry, pdu, sizeof(pdu), &length, &header));
	zassert_equal(length, 2);
	zassert_equal(pdu[0], 0x22);
	zassert_equal(tx_header->df_harq_process_number, 1);
	zassert_equal(tx_header->df_redundancy_version, 2);
	dect_phy_mac_harq_resp_complete(retry, false);
	zassert_equal(dect_phy_mac_harq_tx_process_count_get(1, 1), 1);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_RETX);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_pipeline_invalid_feedback_cannot_retry_an_unrelated_process)
{
	union nrf_modem_dect_phy_hdr header = {0};
	uint8_t pdu[] = {0x11, 0x42};
	dect_phy_feedback_t feedback = {0};

	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	for (int p = 0; p < 2; p++) {
		zassert_ok(dect_phy_mac_harq_tx_new_process(1, p, pdu, sizeof(pdu), &header, 0));
	}
	feedback.format1.format = 1;
	feedback.format1.harq_process_number0 = 7;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &feedback),
		      DECT_PHY_MAC_HARQ_TX_RESULT_NONE);
	feedback.format1.format = 6;
	feedback.format1.harq_process_number0 = 1;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &feedback),
		      DECT_PHY_MAC_HARQ_TX_RESULT_NONE);
	feedback.format1.format = 1;
	zassert_equal(dect_phy_mac_harq_tx_process_feedback_handle(1, 0, &feedback),
		      DECT_PHY_MAC_HARQ_TX_RESULT_NONE);
	for (int p = 0; p < 2; p++) {
		zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, p),
			      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	}
	zassert_equal(dect_phy_mac_harq_tx_process_feedback_handle(1, 1, NULL),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_ft, test_pipeline_limits_preserve_inflight_tx_rx_and_feedback_ownership)
{
	union nrf_modem_dect_phy_hdr header = {0};
	struct dect_phy_header_type2_format0_t *rx_header = (void *)&header;
	uint8_t pdu[] = {0x11, 0x42};
	dect_phy_feedback_t feedback;

	zassert_equal(dect_phy_mac_harq_tx_new_process(1, 1, pdu, sizeof(pdu), &header, 0),
		      -EINVAL);
	rx_header->df_harq_process_number = 1;
	dect_phy_mac_harq_rx_pcc_handle(100, 1, rx_header);
	zassert_false(dect_phy_mac_harq_rx_is_harq(100));
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	zassert_ok(dect_phy_mac_harq_tx_new_process(1, 1, pdu, sizeof(pdu), &header, 0));
	zassert_equal(dect_phy_mac_harq_peer_limits_set(1, 1, 1), -EBUSY);
	dect_phy_mac_harq_tx_process_flush(1, 1);
	dect_phy_mac_harq_rx_pcc_handle(101, 1, rx_header);
	zassert_equal(dect_phy_mac_harq_peer_limits_set(1, 1, 1), -EBUSY);
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.transmission_feedback0, 0);
	zassert_equal(dect_phy_mac_harq_peer_limits_set(1, 1, 1), -EBUSY);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle(101, 7));
	zassert_equal(dect_phy_mac_harq_peer_limits_set(1, 1, 1), -EBUSY);
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.transmission_feedback0, 1);
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 1, 1));
	zassert_equal(dect_phy_mac_harq_tx_new_process(1, 1, pdu, sizeof(pdu), &header, 0),
		      -EINVAL);
}

ZTEST(harq_ft, test_old_failure_cannot_rollback_new_pdu_for_same_peer)
{
	uint32_t old = start(1, 0x11);

	ack(1);
	uint32_t current = start(1, 0x33);

	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_harq_tx_count_get(1), 1);
	dect_phy_mac_harq_resp_complete(current, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_old_failure_cannot_rollback_new_retransmission)
{
	uint32_t old = start(1, 0x11);

	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, NULL),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	uint32_t current = reserve(1);

	select_data(current, 0x11);
	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_count_get(1), 2);
	dect_phy_mac_harq_resp_complete(current, false);
	zassert_equal(dect_phy_mac_harq_tx_count_get(1), 1);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_RETX);
}

/* Encodes the HARQ response without data and returns the decoded MAC SDUs of its payload */
static void harq_response_decode(sys_dlist_t *sdus, uint8_t *pdu, size_t *length)
{
	uint8_t *end = pdu;
	uint8_t header_len =
		dect_phy_mac_pdy_type_n_common_header_len_get(DECT_PHY_MAC_HEADER_TYPE_PDU);

	zassert_ok(dect_phy_mac_cluster_beacon_harq_resp_padding_encode(&end));
	*length = end - pdu;
	sys_dlist_init(sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + header_len, *length - header_len, sdus));
}

ZTEST(harq_ft, test_harq_response_has_no_status_ie_when_not_congested)
{
	uint8_t pdu[HARQ_RESP_MAX_LEN];
	size_t length;
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu;

	dect_phy_mac_client_parent_queue_fill_percent_fake.return_val =
		CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HIGH_PERCENT - 1;
	harq_response_decode(&sdus, pdu, &length);
	SYS_DLIST_FOR_EACH_CONTAINER(&sdus, sdu, dnode) {
		zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_PADDING);
	}
	zassert_equal(route_stats.flow_control_sent, 0);
	dect_phy_mac_pdu_sdu_list_free(&sdus);
}

ZTEST(harq_ft, test_harq_response_reports_memory_full_when_upstream_queue_is_high)
{
	uint8_t pdu[HARQ_RESP_MAX_LEN];
	size_t length;
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu;
	bool found = false;

	dect_phy_mac_client_parent_queue_fill_percent_fake.return_val =
		CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HIGH_PERCENT;
	harq_response_decode(&sdus, pdu, &length);
	zassert_equal(length, dect_common_utils_slots_in_bytes(HARQ_RESP_PACKET_LENGTH,
							       HARQ_RESP_MCS),
		      "The response keeps its full length");
	SYS_DLIST_FOR_EACH_CONTAINER(&sdus, sdu, dnode) {
		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE) {
			found = true;
			zassert_equal(sdu->message.radio_status.status,
				      DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL);
			zassert_equal(sdu->message.radio_status.duration,
				      dect_phy_mac_pdu_radio_device_status_duration_code(
					      CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HOLD_MS));
		}
	}
	zassert_true(found, "Memory full IE in the response");
	zassert_equal(route_stats.flow_control_sent, 1);
	dect_phy_mac_pdu_sdu_list_free(&sdus);
}

ZTEST(harq_ft, test_padding_response_failure_does_not_change_data)
{
	uint32_t padding = reserve(1);
	uint8_t pdu[8];
	uint16_t length;
	union nrf_modem_dect_phy_hdr header;

	zassert_equal(dect_phy_mac_harq_resp_data_get(
		padding, pdu, sizeof(pdu), &length, &header), -ENODATA);
	uint32_t data = start(1, 0x11);

	dect_phy_mac_harq_resp_complete(padding, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(data, true);
}

ZTEST(harq_ft, test_duplicate_completion_does_not_touch_reused_entry)
{
	uint32_t old = start(1, 0x11);

	dect_phy_mac_harq_resp_complete(old, false);
	uint32_t current = reserve(1);

	select_data(current, 0x11);
	dect_phy_mac_harq_resp_complete(old, false);
	dect_phy_mac_harq_resp_complete(0, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_ft, test_release_and_readd_reject_old_completion)
{
	uint32_t old = start(1, 0x11);

	dect_phy_mac_ft_assoc_pt_remove(1);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		1, 101, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	start(1, 0x33);
	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_harq_tx_count_get(1), 1);
}

ZTEST(harq_ft, test_reassociation_preserves_data_and_retires_old_response)
{
	uint32_t old = start(1, 0x11);
	uint32_t resolved, current;

	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		1, 201, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(reserve_short(101, &resolved, &current), -ENOENT);
	zassert_ok(reserve_short(201, &resolved, &current));
	select_data(current, 0x11);
	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_ft, test_capacity_exhaustion_does_not_consume_prepared_data)
{
	uint32_t handles[DECT_PHY_MAC_HARQ_RESP_MAX_OPS];
	uint32_t resolved, extra;

	prepare(1, 0x11);
	for (int i = 0; i < ARRAY_SIZE(handles); i++) {
		handles[i] = reserve(2);
	}
	zassert_equal(reserve_short(101, &resolved, &extra), -ENOSPC);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	dect_phy_mac_harq_resp_complete(handles[0], true);
	uint32_t current = reserve(1);

	select_data(current, 0x11);
}

ZTEST(harq_ft, test_wrap_skips_active_handles)
{
	harq_data.next_response_handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START;
	uint32_t first = reserve(1);

	harq_data.next_response_handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_END;
	uint32_t last = reserve(2);
	uint32_t wrapped = reserve(3);

	zassert_equal(last, DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_END);
	zassert_equal(wrapped, first + 1);
}

ZTEST(harq_ft, test_retired_reservation_cannot_select_new_association_data)
{
	uint32_t old = reserve(1);
	uint8_t pdu[8];
	uint16_t length;
	union nrf_modem_dect_phy_hdr header;

	dect_phy_mac_ft_assoc_pt_remove(1);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		1, 101, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	prepare(1, 0x33);
	zassert_equal(dect_phy_mac_harq_resp_data_get(old, pdu, sizeof(pdu), &length, &header),
		      -ENOENT);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_clear_all_retires_all_peers)
{
	uint32_t old = start(1, 0x11);
	uint32_t other = start(2, 0x22);

	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_harq_resp_complete(old, false);
	dect_phy_mac_harq_resp_complete(other, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		zassert_equal(harq_data.responses[i].handle, 0);
	}
}

ZTEST(harq_ft, test_flush_preserves_new_pdu_and_other_peer)
{
	uint32_t old = start(1, 0x11);
	uint32_t other = start(2, 0x22);

	dect_phy_mac_harq_tx_flush(1);
	start(1, 0x33);
	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(other, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_reassociation_reclaims_response_capacity)
{
	for (int i = 0; i < DECT_PHY_MAC_HARQ_RESP_MAX_OPS; i++) {
		reserve(2);
	}
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		2, 102, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	for (int i = 0; i < DECT_PHY_MAC_HARQ_RESP_MAX_OPS; i++) {
		reserve(1);
	}
}

ZTEST(harq_ft, test_paging_exhaustion_retires_only_unresponsive_peer)
{
	uint32_t old = start(1, 0x11);
	uint32_t other = start(2, 0x22);
	uint16_t paged[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];

	for (int i = 0; i <= CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_COUNT; i++) {
		dect_phy_mac_ft_assoc_paging_reset(2);
		dect_phy_mac_ft_assoc_paging_rd_ids_get(paged, ARRAY_SIZE(paged), true);
	}
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	start(1, 0x33);
	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(other, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_association_slot_reuse_does_not_change_other_peer_queue)
{
	uint8_t data[] = {0x42};
	uint32_t old = start(1, 0x11);
	uint16_t paged[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];

	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(2, data, sizeof(data), 0, 0));
	dect_phy_mac_ft_assoc_pt_remove(1);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		4, 101, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	prepare(4, 0x44);
	uint32_t resolved, current;

	zassert_ok(reserve_short(101, &resolved, &current));
	zassert_equal(resolved, 4);
	select_data(current, 0x44);
	dect_phy_mac_harq_resp_complete(old, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(4), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	int count = dect_phy_mac_ft_assoc_paging_rd_ids_get(paged, ARRAY_SIZE(paged), false);
	bool found = false;

	for (int i = 0; i < count; i++) {
		found |= paged[i] == 102;
	}
	zassert_true(found, "Other peer's queued data must still be paged");
}

static void root_test_ownership(void)
{
	if (beacon_data.reservation) {
		return;
	}
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = 1,
		.duration = MS_TO_MODEM_TICKS(1900),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1334,
	};

	beacon_data.start_params.beacon_channel = window.channel;
	zassert_ok(dect_phy_mac_radio_reserve(&window, &beacon_data.reservation));
	radio_tokens[radio_token_count++] = beacon_data.reservation;
}

static void receive_pcc(uint32_t peer, bool acknowledge)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	root_test_ownership();
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	/* Avoid starting background RX: its timing is covered by mac_timing. */
	pcc.pcc_status.handle = pcc_handle;
	pcc.stf_start_time = pcc_time;
	header->short_network_id = settings.common.network_id;
	header->receiver_identity_lo = settings.common.short_rd_id;
	header->transmitter_identity_lo = peer + 100;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	header->feedback.format1.format = 1;
	header->feedback.format1.transmission_feedback0 = acknowledge;
	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
}

ZTEST(harq_ft, test_pcc_submission_failure_rolls_back_only_selected_peer)
{
	prepare(1, 0x11);
	prepare(2, 0x22);
	receive_pcc(1, false);
	uint32_t first = submitted_tx.handle;

	zassert_equal(submit_count, 1);
	zassert_true(DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(
		dect_phy_mac_cluster_beacon_direct_logical_handle(first)));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	submit_error = -EBUSY;
	pcc_time += MS_TO_MODEM_TICKS(10);
	receive_pcc(2, false);
	zassert_equal(submit_count, 2);
	zassert_not_equal(first, submitted_tx.handle);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	struct dect_phy_common_op_completed_params completed = {
		.handle = first,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_pcc_padding_and_data_have_separate_identities)
{
	receive_pcc(1, false);
	uint32_t padding = submitted_tx.handle;

	prepare(2, 0x22);
	pcc_time += MS_TO_MODEM_TICKS(10);
	receive_pcc(2, false);
	uint32_t data = submitted_tx.handle;

	zassert_equal(submit_count, 2);
	zassert_not_equal(padding, data);
	dect_phy_mac_harq_resp_complete(
		dect_phy_mac_cluster_beacon_direct_logical_handle(padding), false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	dect_phy_mac_harq_resp_complete(
		dect_phy_mac_cluster_beacon_direct_logical_handle(data), false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_pcc_full_table_does_not_consume_feedback_or_data)
{
	start(1, 0x11);
	for (int i = 1; i < DECT_PHY_MAC_HARQ_RESP_MAX_OPS; i++) {
		reserve(2);
	}
	receive_pcc(1, true);
	zassert_equal(submit_count, 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_ft, test_buffer_status_levels)
{
	zassert_equal(dect_phy_mac_harq_buffer_status_get(0), 0);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(1), 1);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(16), 1);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(17), 2);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(128), 4);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(548), 7);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(16384), 11);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(131072), 14);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(131073), 15);
	zassert_equal(dect_phy_mac_harq_buffer_status_get(UINT32_MAX), 15);
}

ZTEST(harq_ft, test_harq_response_reports_queued_data_as_buffer_status)
{
	const struct dect_phy_header_type2_format0_t *header = (const void *)&submitted_header;
	uint8_t data[100] = {0};

	receive_pcc(1, false);
	zassert_equal(submit_count, 1);
	zassert_equal(header->feedback.format1.format, 1);
	zassert_equal(header->feedback.format1.buffer_status, 0);

	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 0, 0));
	pcc_time += MS_TO_MODEM_TICKS(10);
	receive_pcc(1, false);
	zassert_equal(submit_count, 2);
	zassert_equal(header->format, DECT_PHY_HEADER_FORMAT_001, "No data prepared yet");
	zassert_equal(header->feedback.format1.buffer_status, 4, "Queued data is reported");

	prepare(1, 0x11);
	pcc_time += MS_TO_MODEM_TICKS(10);
	receive_pcc(1, false);
	zassert_equal(submit_count, 3);
	zassert_equal(header->format, DECT_PHY_HEADER_FORMAT_000);
	zassert_equal(submitted_tx.data_size, 2, "Prepared data is piggybacked");
	zassert_equal(header->feedback.format1.buffer_status, 4,
		      "Data still queued after the piggybacked data is reported");
}

ZTEST(harq_ft, test_harq_response_buffer_status_counts_data_in_preparation)
{
	const struct dect_phy_header_type2_format0_t *header = (const void *)&submitted_header;
	struct dect_phy_mac_ft_assoc_tx_info info;
	union nrf_modem_dect_phy_hdr phy = {0};
	uint8_t data[100] = {0};
	sys_dlist_t sdus;
	int taken;

	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 0, 0));
	sys_dlist_init(&sdus);
	taken = dect_phy_mac_ft_assoc_tx_occasion(
		1, ft_ra_resp_max_slots(), DECT_PHY_MAC_PDU_HEADER_SIZE,
		&info, &sdus);
	zassert_true(taken > 0);
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_mem_free(
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode));
	}
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), 0);
	zassert_equal(dect_phy_mac_ft_assoc_tx_buffered_bytes_get(1), taken);

	receive_pcc(1, false);
	zassert_equal(submit_count, 1);
	zassert_equal(header->format, DECT_PHY_HEADER_FORMAT_001);
	zassert_equal(header->feedback.format1.buffer_status, 4,
		      "Data taken from the queue but not yet in HARQ is reported");

	zassert_ok(dect_phy_mac_ft_assoc_harq_tx_prepare(1, data, taken, &phy));
	zassert_equal(dect_phy_mac_ft_assoc_tx_buffered_bytes_get(1), taken,
		      "Data stored in HARQ is counted once");
	dect_phy_mac_ft_assoc_tx_occasion_complete(1);
	zassert_equal(dect_phy_mac_ft_assoc_tx_buffered_bytes_get(1), taken);
}

static struct dect_phy_common_op_pcc_rcv_params non_harq_pcc(uint32_t handle)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	root_test_ownership();
	beacon_data.last_tx_frame_time = MS_TO_MODEM_TICKS(100);
	pcc.stf_start_time = beacon_data.last_tx_frame_time +
		DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.pcc_status.handle = handle;
	header->short_network_id = settings.common.network_id;
	header->receiver_identity_lo = settings.common.short_rd_id;
	header->transmitter_identity_lo = 101;
	header->format = DECT_PHY_HEADER_FORMAT_001;
	header->packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(555);
	dect_app_modem_time_now_fake.return_val = pcc.stf_start_time;
	return pcc;
}

ZTEST(harq_ft, test_non_harq_pcc_waits_for_completion_before_rearming)
{
	struct dect_phy_common_op_pcc_rcv_params pcc =
		non_harq_pcc(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);

	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_equal(submit_count, 0, "Non-HARQ PCC must not send a HARQ response");
	struct dect_phy_common_op_completed_params completed = {
		.handle = pcc.pcc_status.handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
		.time = pcc.stf_start_time + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(ra_rx_restart.timing.start, completed.time +
		US_TO_MODEM_TICKS(555) + US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
}

ZTEST(harq_ft, test_non_harq_pcc_cannot_reuse_running_restart_handle)
{
	struct dect_phy_common_op_pcc_rcv_params pcc =
		non_harq_pcc(DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE);

	ra_rx_restart.ongoing = true;
	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
}

ZTEST(harq_ft, test_non_harq_pcc_leaves_unassociated_response_window_free)
{
	struct dect_phy_common_op_pcc_rcv_params pcc =
		non_harq_pcc(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);

	dect_phy_mac_ft_assoc_pt_remove(1);
	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_equal(submit_count, 0);
}

static struct nrf_modem_dect_phy_rx_params restart_rx;

static int restart_rx_capture(const struct nrf_modem_dect_phy_rx_params *rx)
{
	restart_rx = *rx;
	return dect_phy_common_rx_op_fake.return_val;
}

/* RA RX in the RA window of non_harq_pcc(), receiving from a transmitter that is not associated */
static struct dect_phy_common_op_pcc_rcv_params ra_request_rx(void)
{
	struct dect_phy_common_op_pcc_rcv_params pcc =
		non_harq_pcc(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);

	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_common_rx_op_fake.custom_fake = restart_rx_capture;
	/* Exact response times: request handling consumes no callback time */
	test_cycle_get_32_fake.custom_fake = NULL;
	dect_phy_mac_ft_assoc_pt_remove(1);
	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	return pcc;
}

/* Answers a request PDC received at time on rx_handle with a 1-subslot TX at start_time */
static int ra_request_answer(uint32_t rx_handle, uint64_t time, uint32_t tx_handle,
			     uint64_t start_time)
{
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.rx_status.handle = rx_handle,
		.time = time,
	};
	union nrf_modem_dect_phy_hdr header = {0};
	uint8_t payload[] = {0x42};
	struct nrf_modem_dect_phy_tx_params tx = {
		.handle = tx_handle,
		.carrier = 1334,
		.start_time = start_time,
		.phy_header = &header,
		.data = payload,
		.data_size = sizeof(payload),
	};

	return dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx);
}

static void ra_op_completed(uint32_t handle, uint64_t time, int status)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = handle, .time = time, .status = status,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
}

static void ra_request_response(uint32_t tx_handle, int restart_status)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = ra_request_rx();
	uint64_t ra_end =
		dect_phy_mac_cluster_beacon_ra_end_get(beacon_data.last_tx_frame_time, NULL);
	uint64_t tx_start = pcc.stf_start_time + MS_TO_MODEM_TICKS(1);
	uint64_t tx_end = tx_start + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	dect_phy_common_rx_op_fake.return_val = restart_status;
	zassert_ok(ra_request_answer(pcc.pcc_status.handle, pcc.stf_start_time, tx_handle,
				     tx_start));
	/* The modem stopped the semi-continuous RX at the request: nothing to cancel */
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_logical_handle(ra_resp_tx.tx_op.handle),
		      tx_handle);
	zassert_equal(ra_resp_tx.tx_op.start_time, tx_start);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op), tx_end);
	zassert_true(ra_resp_tx.pending);
	zassert_true(ra_resp_tx.submitted);
	zassert_equal(ra_response_timing.association,
		      tx_handle == DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE);
	/* The RA RX restart after the response TX is submitted in the same call */
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(restart_rx.handle, ra_rx_restart.handle);
	zassert_equal(restart_rx.mode, NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS);
	zassert_equal(restart_rx.start_time, tx_end + US_TO_MODEM_TICKS(200));
	zassert_equal(restart_rx.start_time + restart_rx.duration, ra_end);
	zassert_equal(ra_rx_restart.ongoing, !restart_status);
	if (!restart_status) {
		zassert_equal(dect_phy_mac_cluster_beacon_direct_logical_handle(restart_rx.handle),
			      DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE);
	}

	ra_op_completed(pcc.pcc_status.handle,
			pcc.stf_start_time + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
			NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1,
		      "Completion of the stopped RX must not put RX ahead of the response TX");

	dect_phy_common_rx_op_fake.return_val = 0;
	dect_app_modem_time_now_fake.return_val = tx_end;
	ra_op_completed(ra_resp_tx.tx_op.handle, tx_end, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(ra_resp_tx.pending);
	zassert_true(ra_rx_restart.ongoing);
	if (restart_status) {
		/* The response TX completion resumes the RA RX instead */
		zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
		zassert_equal(restart_rx.start_time, tx_end + US_TO_MODEM_TICKS(555) +
			      US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
	} else {
		zassert_equal(dect_phy_common_rx_op_fake.call_count, 1,
			      "The queued restart already follows the response TX");
	}
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

ZTEST(harq_ft, test_ra_request_submits_response_and_restarts_rx_after_it)
{
	ra_request_response(DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE, 0);
}

ZTEST(harq_ft, test_non_harq_keep_alive_response_restarts_rx_after_it)
{
	ra_request_response(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE, 0);
}

ZTEST(harq_ft, test_response_completion_resumes_rx_after_failed_restart)
{
	ra_request_response(DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE, -ENOMEM);
}

ZTEST(harq_ft, test_ra_request_on_restarted_rx_queues_successor_and_ignores_its_completion)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = ra_request_rx();
	uint64_t request_time;
	uint32_t stopped_rx;
	uint64_t tx_end;

	zassert_ok(ra_request_answer(pcc.pcc_status.handle, pcc.stf_start_time,
				     DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
				     pcc.stf_start_time + MS_TO_MODEM_TICKS(1)));
	tx_end = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op);
	ra_op_completed(ra_resp_tx.tx_op.handle, tx_end, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	stopped_rx = ra_rx_restart.handle;

	/* The modem stops the restarted RX at the next request */
	request_time = restart_rx.start_time + US_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = request_time;
	zassert_ok(ra_request_answer(stopped_rx, request_time,
				     DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
				     request_time + MS_TO_MODEM_TICKS(1)));
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 2);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	zassert_not_equal(ra_rx_restart.handle, stopped_rx);
	zassert_equal(restart_rx.handle, ra_rx_restart.handle);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_logical_handle(restart_rx.handle),
		      DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE);
	zassert_true(restart_rx.start_time >=
		     dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op) +
		     US_TO_MODEM_TICKS(200));
	zassert_true(ra_rx_restart.ongoing);

	/* The stopped RX completes after its successor is queued */
	ra_op_completed(stopped_rx, request_time + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS,
			NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	zassert_equal(ra_rx_restart.handle, restart_rx.handle);
	zassert_true(ra_rx_restart.ongoing);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_logical_handle(restart_rx.handle),
		      DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

ZTEST(harq_ft, test_ra_request_at_ra_end_skips_restart_without_room)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = ra_request_rx();
	uint64_t ra_end =
		dect_phy_mac_cluster_beacon_ra_end_get(beacon_data.last_tx_frame_time, NULL);
	uint64_t request_time = ra_end - DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	uint64_t tx_end;

	dect_app_modem_time_now_fake.return_val = request_time;
	/* The response window ends one subslot after the RA window */
	zassert_ok(ra_request_answer(pcc.pcc_status.handle, request_time,
				     DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE, ra_end));
	tx_end = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op);
	zassert_equal(tx_end, ra_resp_tx.window_end);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_false(ra_rx_restart.ongoing);

	ra_op_completed(pcc.pcc_status.handle,
			request_time + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS,
			NRF_MODEM_DECT_PHY_SUCCESS);
	dect_app_modem_time_now_fake.return_val = tx_end;
	ra_op_completed(ra_resp_tx.tx_op.handle, tx_end, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(ra_resp_tx.pending);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0,
		      "No RA RX fits after the response TX");
	zassert_false(ra_rx_restart.ongoing);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

static void ra_response_not_submitted(bool late)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = ra_request_rx();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {.time = pcc.stf_start_time};
	uint64_t now = pcc.stf_start_time;

	if (late) {
		/* The earliest start ends the response one tick after its window */
		now = dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc) -
		      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS -
		      US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US) + 1;
	} else {
		nrf_modem_dect_phy_tx_fake.return_val = -ENOMEM;
	}
	dect_app_modem_time_now_fake.return_val = now;
	zassert_equal(ra_request_answer(pcc.pcc_status.handle, pdc.time,
					DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
					pcc.stf_start_time + MS_TO_MODEM_TICKS(1)),
		      late ? -ETIME : -ENOMEM);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, !late);
	zassert_false(ra_resp_tx.pending);
	zassert_false(ra_resp_tx.submitted);
	/* No TX completion follows: the RA RX restarts right away */
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_logical_handle(restart_rx.handle),
		      DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE);
	zassert_true(restart_rx.start_time >= now + US_TO_MODEM_TICKS(555) +
		     US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
	zassert_equal(restart_rx.start_time + restart_rx.duration,
		      dect_phy_mac_cluster_beacon_ra_end_get(beacon_data.last_tx_frame_time, NULL));
	zassert_true(ra_rx_restart.ongoing);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

ZTEST(harq_ft, test_response_submission_failure_restarts_rx)
{
	ra_response_not_submitted(false);
}

ZTEST(harq_ft, test_response_missing_its_window_restarts_rx)
{
	ra_response_not_submitted(true);
}

ZTEST(harq_ft, test_failed_completion_rearm_is_reported)
{
	struct dect_phy_common_op_pcc_rcv_params pcc =
		non_harq_pcc(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
	struct dect_phy_common_op_completed_params completed = {
		.handle = pcc.pcc_status.handle,
		.time = pcc.stf_start_time + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_common_rx_op_fake.return_val = -ENOMEM;
	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
	zassert_false(ra_rx_restart.ongoing);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 0);
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_false(ra_rx_restart.ongoing);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_rx_timing_msgq), 1);
}

ZTEST(harq_ft, test_other_receiver_pcc_does_not_rearm_rx)
{
	struct dect_phy_common_op_pcc_rcv_params pcc =
		non_harq_pcc(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	header->receiver_identity_lo++;
	dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb(&pcc);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
}

static void owned_cluster(void)
{
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(100),
		.duration = MS_TO_MODEM_TICKS(100),
		.period = MS_TO_MODEM_TICKS(2000),
		.before = US_TO_MODEM_TICKS(485),
		.after = US_TO_MODEM_TICKS(485),
		.channel = 1334,
	};

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	beacon_data.start_params.beacon_channel = window.channel;
	beacon_data.last_tx_frame_time = window.start;
	settings.harq.harq_feedback_tx_delay_subslot_count = 2;
	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(485);
	zassert_ok(dect_phy_mac_radio_reserve(&window, &beacon_data.reservation));
	radio_tokens[radio_token_count++] = beacon_data.reservation;
}

static dect_phy_mac_radio_token_t owned_rx(uint32_t handle, uint64_t start)
{
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_prepare(beacon_data.reservation, handle, start,
		DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS *
			DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS, 1334, &token));
	radio_tokens[radio_token_count++] = token;
	return token;
}

static struct nrf_modem_dect_phy_tx_params direct_response(void)
{
	static union nrf_modem_dect_phy_hdr header;
	static uint8_t data[] = {0x42};

	memset(&header, 0, sizeof(header));
	((struct dect_phy_header_type2_format1_t *)&header)->packet_length_type =
		DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	return (struct nrf_modem_dect_phy_tx_params) {
		.handle = DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE,
		.start_time = MS_TO_MODEM_TICKS(110),
		.carrier = 1334,
		.data = data,
		.data_size = sizeof(data),
		.phy_header = &header,
	};
}

ZTEST(harq_ft, test_owned_harq_handoff_pins_response_and_restart_until_completion)
{
	owned_cluster();
	uint64_t rx_start = MS_TO_MODEM_TICKS(102) +
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS * 2;
	dect_phy_mac_radio_token_t rx = owned_rx(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
						 rx_start);

	pcc_handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START;
	pcc_time = rx_start + US_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = pcc_time;
	prepare(1, 0x11);
	receive_pcc(1, false);
	zassert_equal(submit_count, 1);
	zassert_true(DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(submitted_tx.handle));
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_true(DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(ra_rx_restart.handle));
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.submitted, 3);
	zassert_ok(dect_phy_mac_radio_complete(rx));
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 2);
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.cancel_pending, 2);
	struct dect_phy_common_op_completed_params completed = {
		.handle = submitted_tx.handle, .time = MS_TO_MODEM_TICKS(105),
		.status = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	completed.handle = ra_rx_restart.handle;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
}

ZTEST(harq_ft, test_owned_response_rejects_outside_envelope_without_modem_submission)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	tx.start_time = MS_TO_MODEM_TICKS(250);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_tx(&tx, false), -EINVAL);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

ZTEST(harq_ft, test_owned_response_api_rejection_releases_concrete_operation)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	nrf_modem_dect_phy_tx_fake.return_val = -EBUSY;
	zassert_equal(dect_phy_mac_cluster_beacon_direct_tx(&tx, false), -EBUSY);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_equal(status.operations, 0);
}

ZTEST(harq_ft, test_owned_direct_handles_prevent_stale_completion_retiring_later_response)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	uint32_t old = tx.handle;
	struct dect_phy_common_op_completed_params completed = {
		.handle = old, .time = MS_TO_MODEM_TICKS(111),
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	tx = direct_response();
	zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	zassert_not_equal(old, tx.handle);
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	completed.handle = tx.handle;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

static int stop_during_submit(const struct nrf_modem_dect_phy_tx_params *tx)
{
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	return 0;
}

ZTEST(harq_ft, test_stop_during_direct_submission_cancels_only_after_api_accepts)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	nrf_modem_dect_phy_tx_fake.custom_fake = stop_during_submit;
	zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, tx.handle);
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.cancel_pending, 1);
	zassert_equal(status.reservations, 0);
}

ZTEST(harq_ft, test_owned_direct_handle_wraps_to_range_start)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	struct dect_phy_common_op_completed_params completed = {
		.time = MS_TO_MODEM_TICKS(111),
	};
	uint32_t saved = cluster_direct_next_handle;

	cluster_direct_next_handle = DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_END;
	zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	zassert_equal(tx.handle, DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_END);
	completed.handle = tx.handle;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	tx = direct_response();
	zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	zassert_equal(tx.handle, DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_START);
	completed.handle = tx.handle;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	cluster_direct_next_handle = saved;
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 2);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

static void association_response_lifecycle_capability(int submit_status, int completion_status,
	bool existing, bool late, uint8_t dlc_service_type)
{
	owned_cluster();
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;
	bool accepted = dlc_service_type == 1 || dlc_service_type == 3 || dlc_service_type == 4;
	uint32_t id = existing ? 1 : 4;
	uint16_t short_id = existing ? 101 : 104;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = short_id,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
		.rx_mcs = 4,
	};
	dect_phy_mac_common_header_t common = {.transmitter_id = id};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = 1,
		.flow_id = DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1,
	};
	bool submitted = !submit_status && !late;

	dect_app_modem_time_now_fake.return_val =
		late ? dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc) : pdc.time;
	nrf_modem_dect_phy_tx_fake.return_val = submit_status;
	capability.dlc_service_type = dlc_service_type;
	capability.max_mcs = 0;
	dect_phy_mac_cluster_beacon_association_req_handle(
		&pdc, &common, &request, &capability);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, !late);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(ra_resp_tx.pending, submitted);
	zassert_equal(((const uint8_t *)ra_resp_tx.tx_op.phy_header)[4] & 0x0f, 0);
	zassert_equal(ra_resp_tx.tx_op.data_size, 50);
	zassert_equal(ra_resp_tx.association, accepted && submitted);
	zassert_equal(ra_resp_tx.data[11], 0x4b);
	zassert_equal(ra_resp_tx.data[13] >> 7, accepted);
	if (!accepted) {
		zassert_equal(ra_resp_tx.data[12], 2);
		zassert_equal(ra_resp_tx.data[14], 0x40, "Reject cause: other, timer: zero");
	}
	zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(id), existing);
	if (submitted) {
		struct dect_phy_common_op_completed_params completed = {
			.handle = ra_resp_tx.tx_op.handle,
			.time = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op),
			.status = completion_status,
		};

		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
		bool success = accepted && completion_status == NRF_MODEM_DECT_PHY_SUCCESS;

		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(id), existing || success);
		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(id), existing || success);
	} else {
		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(id), existing);
	}
	zassert_false(ra_resp_tx.pending);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
}

static void association_response_lifecycle(int submit_status, int completion_status,
					   bool existing, bool late)
{
	association_response_lifecycle_capability(submit_status, completion_status, existing,
						 late, 4);
}

static void association_rejection_check(int conflict, uint8_t reject_byte)
{
	owned_cluster();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = 104,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
		.rx_mcs = 4,
	};
	dect_phy_mac_common_header_t common = {.transmitter_id = 4};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = 1,
		.flow_id = DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1,
	};

	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_rd_id_association_check_fake.return_val = conflict;
	dect_phy_mac_cluster_beacon_association_req_handle(&pdc, &common, &request,
							   &peer_capability);
	zassert_equal(dect_phy_mac_rd_id_association_check_fake.call_count, 1);
	zassert_equal(dect_phy_mac_rd_id_association_check_fake.arg0_val, 4);
	zassert_equal(dect_phy_mac_rd_id_association_check_fake.arg1_val, 104);
	zassert_true(ra_resp_tx.pending);
	zassert_false(ra_resp_tx.association);
	zassert_equal(ra_resp_tx.data[11], 0x4b);
	zassert_equal(ra_resp_tx.data[13] >> 7, 0);
	zassert_equal(ra_resp_tx.data[12], 2);
	zassert_equal(ra_resp_tx.data[14], reject_byte);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(4));
}

ZTEST(harq_ft, test_conflicting_short_rd_id_rejected_with_conflict_cause)
{
	association_rejection_check(-EADDRINUSE, 0x20);
}

ZTEST(harq_ft, test_local_long_rd_id_rejected_with_other_cause)
{
	association_rejection_check(-EEXIST, 0x40);
}

ZTEST(harq_ft, test_child_limit_rejects_new_association_before_accepting)
{
	dect_common_settings_mac_max_neighbors_get_fake.return_val = 3;
	association_rejection_check(0, 0x10);
	zassert_equal(dect_phy_mac_ft_assoc_pt_add(
		4, 104, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1), -ENOMEM);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(4));
}

ZTEST(harq_ft, test_child_limit_allows_reassociation_and_reuse_after_release)
{
	dect_common_settings_mac_max_neighbors_get_fake.return_val = 3;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(
		1, 101, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1, 0, true));
	prepare(1, 0x42);
	association_response_lifecycle(0, 0, true, false);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_false(dect_phy_mac_ft_assoc_pt_add_allowed(4));
	dect_phy_mac_ft_assoc_pt_remove(3);
	zassert_true(dect_phy_mac_ft_assoc_pt_add_allowed(4));
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		4, 104, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1));
	zassert_false(dect_phy_mac_ft_assoc_pt_add_allowed(5));
}

static char status_lines[96][160];
static int status_line_count;

static void capture_status_print(const void *context, const char *fmt, ...)
{
	va_list args;

	if (status_line_count < ARRAY_SIZE(status_lines)) {
		va_start(args, fmt);
		vsnprintf(status_lines[status_line_count++], sizeof(status_lines[0]), fmt, args);
		va_end(args);
	}
}

static bool status_has(const char *text)
{
	for (int i = 0; i < status_line_count; i++) {
		if (strstr(status_lines[i], text)) {
			return true;
		}
	}
	return false;
}

ZTEST(harq_ft, test_child_status_shows_the_capability_and_the_nonce_waiver)
{
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;

	capability.operating_mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_ONLY;
	capability.power_class = 3;
	capability.rx_gain = 6;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		7, 70, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1));

	/* Nothing recorded yet */
	status_line_count = 0;
	dect_phy_mac_ft_assoc_status_print(capture_status_print, NULL);
	zassert_true(status_has("Child long RD ID 7"));
	zassert_false(status_has("RD capability:"));
	zassert_false(status_has("Beacon Nonce:"));

	dect_phy_mac_ft_assoc_peer_capability_set(7, &capability, false);
	status_line_count = 0;
	dect_phy_mac_ft_assoc_status_print(capture_status_print, NULL);
	zassert_true(status_has("      RD capability: release 1, PT only, Mesh no, MAC security "
				"none"));
	zassert_true(status_has("power class IV (max 10 dBm), RX gain 2 dB, max MCS 4,"));
	zassert_false(status_has("Beacon Nonce:"));

	dect_phy_mac_ft_assoc_peer_capability_set(7, &capability, true);
	status_line_count = 0;
	dect_phy_mac_ft_assoc_status_print(capture_status_print, NULL);
	zassert_true(status_has("Beacon Nonce:      none, Release 1 peer accepted"));
}

ZTEST(harq_ft, test_reassociation_retires_previous_short_rd_id)
{
	RESET_FAKE(dect_phy_mac_rd_id_retire);
	RESET_FAKE(dect_phy_mac_rd_id_in_use);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(5, 50, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1));
	zassert_equal(dect_phy_mac_rd_id_retire_fake.call_count, 0);
	zassert_equal(dect_phy_mac_rd_id_in_use_fake.call_count, 1);
	zassert_equal(dect_phy_mac_rd_id_in_use_fake.arg0_val, 50);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(5, 50, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1));
	zassert_equal(dect_phy_mac_rd_id_retire_fake.call_count, 0);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(5, 60, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1));
	zassert_equal(dect_phy_mac_rd_id_retire_fake.call_count, 1);
	zassert_equal(dect_phy_mac_rd_id_retire_fake.arg0_val, 5);
	zassert_equal(dect_phy_mac_rd_id_retire_fake.arg1_val, 50);
	zassert_equal(dect_phy_mac_rd_id_in_use_fake.call_count, 3);
	zassert_equal(dect_phy_mac_rd_id_in_use_fake.arg0_val, 60);
}

ZTEST(harq_ft, test_dlc_service_zero_child_rejected_without_deferred_creation)
{
	association_response_lifecycle_capability(0, 0, false, false, 0);
}

ZTEST(harq_ft, test_dlc_arq_only_child_rejected_without_deferred_creation)
{
	association_response_lifecycle_capability(0, 0, false, false, 2);
}

ZTEST(harq_ft, test_rejected_dlc_update_preserves_existing_child)
{
	prepare(1, 0x42);
	association_response_lifecycle_capability(0, 0, true, false, 2);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_dlc_service_one_child_accepted)
{
	association_response_lifecycle_capability(0, 0, false, false, 1);
}

ZTEST(harq_ft, test_dlc_service_three_capability_includes_service_one)
{
	association_response_lifecycle_capability(0, 0, false, false, 3);
}

ZTEST(harq_ft, test_incompatible_mode_update_does_not_change_child_role)
{
	owned_cluster();
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = 101,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
		.ft_mode_bit = 1,
	};

	capability.dlc_service_type = 2;
	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_association_req_handle(
		&pdc, &header, &request, &capability);
	zassert_true(ra_resp_tx.pending);
	zassert_false(ra_resp_tx.association);
	zassert_equal(ra_resp_tx.data[13] >> 7, 0);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_false(dect_phy_mac_ft_assoc_peer_is_ft(1));
}

ZTEST(harq_ft, test_association_is_published_only_after_response_tx_success)
{
	association_response_lifecycle(0, 0, false, false);
}

static void check_association_harq_limits(uint8_t requested_tx)
{
	owned_cluster();
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = 104,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	dect_phy_mac_common_header_t header = {.transmitter_id = 4};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.harq_tx_process_count = requested_tx,
		.harq_rx_process_count = 2,
		.max_harq_tx_retransmission_delay = 4,
		.max_harq_rx_retransmission_delay = 6,
	};
	uint8_t tx, rx;
	uint8_t expected_tx = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE) ? 2 : 1;
	uint8_t expected_rx = MIN(expected_tx, requested_tx);

	capability.harq_process_count = 1;
	dect_phy_ctrl_modem_harq_soft_buf_size_get_fake.return_val = 25344;
	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_association_req_handle(&pdc, &header, &request, &capability);
	zassert_true(ra_resp_tx.association);
	zassert_equal(ra_resp_tx.data[12], 3);
	zassert_equal(ra_resp_tx.data[13] & BIT(5), BIT(5));
	zassert_equal(ra_resp_tx.data[14], (expected_rx << 5) | 4);
	zassert_equal(ra_resp_tx.data[15], (expected_tx << 5) | 6);
	dect_phy_mac_harq_peer_limits_get(4, &tx, &rx);
	zassert_equal(tx, 1);
	zassert_equal(rx, 1);
	struct dect_phy_common_op_completed_params completed = {
		.handle = ra_resp_tx.tx_op.handle,
		.time = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(4));
	dect_phy_mac_harq_peer_limits_get(4, &tx, &rx);
	zassert_equal(tx, expected_tx);
	zassert_equal(rx, expected_rx);
}

ZTEST(harq_ft, test_association_negotiates_directional_harq_limits_on_completion)
{
	check_association_harq_limits(1);
}

ZTEST(harq_ft, test_association_negotiates_two_harq_processes_in_both_directions)
{
	check_association_harq_limits(2);
}

ZTEST(harq_ft, test_failed_association_tx_submission_does_not_create_child)
{
	association_response_lifecycle(-EIO, 0, false, false);
}

ZTEST(harq_ft, test_failed_association_tx_completion_does_not_create_child)
{
	association_response_lifecycle(0, -EIO, false, false);
}

ZTEST(harq_ft, test_missed_association_deadline_does_not_create_child)
{
	association_response_lifecycle(0, 0, false, true);
}

ZTEST(harq_ft, test_failed_reassociation_response_preserves_child)
{
	association_response_lifecycle(0, -EIO, true, false);
}

ZTEST(harq_ft, test_owned_response_shortens_request_rx_and_submits_at_once)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	uint64_t rx_start = tx.start_time - MS_TO_MODEM_TICKS(1);
	dect_phy_mac_radio_token_t rx = owned_rx(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
						 rx_start);
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = rx_start,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};

	dect_app_modem_time_now_fake.return_val = rx_start + US_TO_MODEM_TICKS(100);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_tx(&tx, false), -EBUSY);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	/* The request ends the RX, so the response fits right away */
	zassert_ok(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx));
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_true(DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(ra_resp_tx.tx_op.handle));
	zassert_true(ra_resp_tx.pending);
	zassert_true(ra_resp_tx.submitted);
	zassert_ok(dect_phy_mac_radio_complete(rx));
	beacon_data.running = false;
	struct dect_phy_common_op_completed_params completed = {
		.handle = ra_resp_tx.tx_op.handle, .time = MS_TO_MODEM_TICKS(111),
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_false(ra_resp_tx.pending);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

static void delayed_response_handling(enum dect_phy_mac_device_type type)
{
	owned_cluster();
	dect_common_settings_mac_device_type_get_fake.return_val = type;
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	uint64_t rx_start = tx.start_time - MS_TO_MODEM_TICKS(1);
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = rx_start,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};

	dect_phy_mac_radio_token_t rx = owned_rx(pdc.rx_status.handle, rx_start);
	/* The request is handled after the requested response start */
	uint64_t handled = tx.start_time + US_TO_MODEM_TICKS(250);

	tx.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	uint64_t expected = handled + US_TO_MODEM_TICKS(200) + tx.lbt_period +
		US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US);

	/* Exact response times: request handling consumes no callback time */
	test_cycle_get_32_fake.custom_fake = NULL;
	dect_app_modem_time_now_fake.return_val = handled;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = US_TO_MODEM_TICKS(200);
	zassert_ok(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx));
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(ra_resp_tx.tx_op.start_time, expected);
	zassert_equal(ra_rx_restart.busy_until,
		      dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op));
	zassert_equal(ra_rx_restart.response_tx.start, expected);
	zassert_true(ra_resp_tx.pending);
	zassert_true(ra_resp_tx.submitted);

	struct dect_phy_common_op_completed_params completed = {
		.handle = ra_resp_tx.tx_op.handle,
		.time = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	beacon_data.running = false;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_false(ra_resp_tx.pending);
	zassert_ok(dect_phy_mac_radio_complete(rx));
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

ZTEST(harq_ft, test_owned_response_refreshes_start_after_delayed_request_handling)
{
	delayed_response_handling(DECT_PHY_MAC_DEVICE_TYPE_PT_FT);
}

ZTEST(harq_ft, test_legacy_response_refreshes_start_after_delayed_request_handling)
{
	delayed_response_handling(DECT_PHY_MAC_DEVICE_TYPE_FT);
}

static void response_deadline_boundary(bool late)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	uint64_t duration = dect_phy_mac_cluster_beacon_tx_end_get(&tx) - tx.start_time;
	uint64_t deadline = dect_phy_mac_cluster_beacon_ra_resp_window_end(&pdc);

	/* Exact response times: request handling consumes no callback time */
	test_cycle_get_32_fake.custom_fake = NULL;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = US_TO_MODEM_TICKS(200);
	tx.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	dect_app_modem_time_now_fake.return_val = deadline - duration -
		US_TO_MODEM_TICKS(200) - tx.lbt_period -
		US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US) + late;
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx), late ? -ETIME : 0);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, !late);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	if (late) {
		zassert_false(ra_resp_tx.pending);
		zassert_false(ra_resp_tx.submitted);
		zassert_false(dect_phy_mac_cluster_beacon_direct_active());
		struct dect_phy_mac_radio_status status;

		dect_phy_mac_radio_status_get(&status);
		zassert_equal(status.operations, 0);
	} else {
		zassert_equal(dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op),
			      deadline);
		zassert_true(ra_resp_tx.submitted);
	}
}

ZTEST(harq_ft, test_response_ending_exactly_at_advertised_deadline_is_submitted)
{
	response_deadline_boundary(false);
}

ZTEST(harq_ft, test_response_exceeding_advertised_deadline_by_one_tick_is_not_submitted)
{
	response_deadline_boundary(true);
}

ZTEST(harq_ft, test_delayed_response_cannot_escape_cluster_reservation)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};

	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(201);
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx), -ETIME);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
}

ZTEST(harq_ft, test_owned_response_budget_exhaustion_retires_unsubmitted_operation)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	tx.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	dect_app_modem_time_now_fake.return_val = tx.start_time;
	zassert_equal(dect_phy_mac_cluster_beacon_direct_tx(&tx, false), -ETIME);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
}

ZTEST(harq_ft, test_response_rechecks_submission_budget_after_admission)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	uint64_t now = tx.start_time + US_TO_MODEM_TICKS(250);
	uint64_t times[] = {
		now, now + US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US + 50),
	};

	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = US_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val_seq = times;
	dect_app_modem_time_now_fake.return_val_seq_len = ARRAY_SIZE(times);
	ra_resp_tx.tx_op = tx;
	ra_resp_tx.window_end = now + MS_TO_MODEM_TICKS(5);
	ra_resp_tx.pending = true;
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_submit(), -ETIME);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	zassert_false(ra_resp_tx.submitted);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
}

ZTEST(harq_ft, test_failed_response_reports_immutable_submission_timing)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};

	tx.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_ctrl_modem_latency_rx_stop_get_fake.return_val = US_TO_MODEM_TICKS(100);
	/* Exact response times: request handling consumes no callback time */
	test_cycle_get_32_fake.custom_fake = NULL;
	dect_app_modem_time_now_fake.return_val = tx.start_time + US_TO_MODEM_TICKS(250);
	zassert_ok(dect_phy_mac_cluster_beacon_ra_resp_tx_typed(
		&pdc, &tx, DECT_PHY_MAC_RA_RESPONSE_MODE_UPDATE));
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_response_timing_msgq), 0);

	struct dect_phy_common_op_completed_params completed = {
		.handle = ra_resp_tx.tx_op.handle,
		.time = ra_resp_tx.tx_op.start_time + US_TO_MODEM_TICKS(10),
		.status = NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE,
	};
	uint64_t callback_time = completed.time + US_TO_MODEM_TICKS(300);

	beacon_data.running = false;
	dect_app_modem_time_now_fake.return_val = callback_time;
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_response_timing_msgq), 1);
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_response_timing_msgq), 1);

	struct dect_phy_mac_ra_response_timing report;

	memset(&ra_response_timing, 0, sizeof(ra_response_timing));
	zassert_ok(k_msgq_get(&beacon_ra_response_timing_msgq, &report, K_NO_WAIT));
	zassert_equal(report.handle, completed.handle);
	zassert_equal(report.rx_handle, pdc.rx_status.handle);
	zassert_equal(report.type, DECT_PHY_MAC_RA_RESPONSE_MODE_UPDATE);
	zassert_equal(report.request_time, pdc.time);
	zassert_equal(report.handled, tx.start_time + US_TO_MODEM_TICKS(250));
	zassert_equal(report.original_start, tx.start_time);
	zassert_equal(report.submit_time, report.handled);
	zassert_true(report.reserve_end_us >= report.reserve_begin_us);
	zassert_equal(report.startup, US_TO_MODEM_TICKS(200));
	zassert_equal(report.rx_stop, US_TO_MODEM_TICKS(100));
	zassert_equal(report.lbt, tx.lbt_period);
	zassert_equal(report.start, ra_resp_tx.tx_op.start_time);
	zassert_equal(report.completion_time, completed.time);
	zassert_equal(report.completion_now, callback_time);
	zassert_equal(report.status, completed.status);
	zassert_true(report.submitted);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

static void response_clock_reanchor(uint32_t initial_cycles, bool admission_delay)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	uint64_t request_now = tx.start_time - US_TO_MODEM_TICKS(700);
	/* After the RA resource, so that the RA end does not clip the response window */
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = request_now - US_TO_MODEM_TICKS(300),
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	uint32_t elapsed_cycles = k_us_to_cyc_ceil32(397);
	uint64_t elapsed_us = k_cyc_to_us_floor64(elapsed_cycles);
	uint64_t expected_now = request_now + US_TO_MODEM_TICKS(elapsed_us);
	uint64_t expected_start;
	uint32_t callback_cycles = initial_cycles + elapsed_cycles;
	uint32_t submit_cycles = callback_cycles +
		(admission_delay ? k_us_to_cyc_ceil32(214) : 0);
	/* Request handling, callback delay, radio reservation, and TX submission */
	uint32_t cycles[] = {
		initial_cycles, callback_cycles,
		submit_cycles, submit_cycles, submit_cycles, submit_cycles, submit_cycles,
		submit_cycles, submit_cycles + k_us_to_cyc_ceil32(31),
	};
	/* App modem time lags behind the elapsed callback time */
	uint64_t times[] = {request_now, request_now + US_TO_MODEM_TICKS(113)};

	tx.lbt_period = NRF_MODEM_DECT_LBT_PERIOD_MIN;
	expected_start = expected_now + 29030 + tx.lbt_period +
		US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_TX_SUBMISSION_GUARD_US);
	test_cycle_get_32_fake.custom_fake = NULL;
	test_cycle_get_32_fake.return_val_seq = cycles;
	test_cycle_get_32_fake.return_val_seq_len = admission_delay ? ARRAY_SIZE(cycles) : 2;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = 29030;
	dect_app_modem_time_now_fake.return_val_seq = times;
	dect_app_modem_time_now_fake.return_val_seq_len = ARRAY_SIZE(times);
	zassert_ok(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx));
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(ra_response_timing.handled, request_now);
	zassert_equal(ra_resp_tx.tx_op.start_time, expected_start);
	zassert_equal(ra_response_timing.submit_time,
		      admission_delay ? request_now + US_TO_MODEM_TICKS(
			      k_cyc_to_us_floor64(submit_cycles - initial_cycles)) : expected_now);
	if (admission_delay) {
		zassert_equal(ra_response_timing.submit_us,
			      k_cyc_to_us_ceil64(k_us_to_cyc_ceil32(31)));
	}
	zassert_equal(ra_rx_restart.busy_until,
		      dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op));
}

ZTEST(harq_ft, test_response_clock_preserves_elapsed_request_handling_time)
{
	response_clock_reanchor(0, false);
}

ZTEST(harq_ft, test_response_clock_preserves_elapsed_time_across_cycle_wrap)
{
	response_clock_reanchor(UINT32_MAX - k_us_to_cyc_ceil32(100), false);
}

ZTEST(harq_ft, test_response_budget_covers_observed_admission_and_api_time)
{
	response_clock_reanchor(0, true);
}

ZTEST(harq_ft, test_response_clock_keeps_newer_modem_time)
{
	test_cycle_get_32_fake.custom_fake = NULL;
	test_cycle_get_32_fake.return_val = k_us_to_cyc_ceil32(100);
	ra_response_handled_cycles = 0;
	ra_resp_tx.pending = true;
	ra_response_timing.handled = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(101);
	zassert_equal(dect_phy_mac_cluster_beacon_ra_response_now(), MS_TO_MODEM_TICKS(101));
}

ZTEST(harq_ft, test_response_timing_overflow_is_counted)
{
	for (int i = 0; i < 5; i++) {
		ra_response_timing.handle = i;
		dect_phy_mac_cluster_beacon_ra_response_timing_report(-ETIME);
	}
	zassert_equal(k_msgq_num_used_get(&beacon_ra_response_timing_msgq), 4);
	zassert_equal(atomic_get(&ra_response_timing_dropped), 1);
}

ZTEST(harq_ft, test_owned_cancel_failure_keeps_operation_pinned_until_completion)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	nrf_modem_dect_phy_cancel_fake.return_val = -EBUSY;
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.cancel_pending, 1);
	struct dect_phy_common_op_completed_params completed = {
		.handle = tx.handle, .time = MS_TO_MODEM_TICKS(111),
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

ZTEST(harq_ft, test_owned_restart_receives_harq_and_ignores_duplicate_old_rx_completion)
{
	owned_cluster();
	uint64_t rx_start = MS_TO_MODEM_TICKS(102) +
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS * 2;

	owned_rx(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START, rx_start);
	pcc_handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START;
	pcc_time = rx_start + US_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = pcc_time;
	receive_pcc(1, false);
	zassert_equal(submit_count, 1);
	uint32_t old_rx = ra_rx_restart.handle;

	pcc_handle = old_rx;
	pcc_time = ra_rx_restart.timing.start + US_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = pcc_time;
	receive_pcc(2, false);
	zassert_equal(submit_count, 2);
	struct dect_phy_common_op_completed_params completed = {
		.handle = old_rx,
		.time = pcc_time + DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
	zassert_not_equal(old_rx, ra_rx_restart.handle);
	zassert_true(ra_rx_restart.ongoing);
	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	zassert_true(ra_rx_restart.ongoing);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 2);
}

ZTEST(harq_ft, test_owned_direct_table_exhaustion_never_submits_without_ownership)
{
	owned_cluster();
	for (int i = 0; i < CLUSTER_DIRECT_OP_COUNT; i++) {
		struct nrf_modem_dect_phy_tx_params tx = direct_response();

		tx.handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START + i;
		tx.start_time += MS_TO_MODEM_TICKS((uint64_t)i);
		zassert_ok(dect_phy_mac_cluster_beacon_direct_tx(&tx, false));
	}
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	tx.handle = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START + CLUSTER_DIRECT_OP_COUNT;
	tx.start_time += MS_TO_MODEM_TICKS(CLUSTER_DIRECT_OP_COUNT);
	zassert_equal(dect_phy_mac_cluster_beacon_direct_tx(&tx, false), -ENOMEM);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, CLUSTER_DIRECT_OP_COUNT);
}

ZTEST(harq_ft, test_request_after_stop_never_submits_response)
{
	owned_cluster();
	struct nrf_modem_dect_phy_tx_params tx = direct_response();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};

	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_equal(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx), -ESHUTDOWN);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

static uint32_t child_release_claim(uint32_t peer)
{
	struct dect_phy_mac_ft_assoc_tx_info info;
	uint32_t handle;

	zassert_ok(dect_phy_mac_ft_assoc_release_claim(peer, &info, &handle));
	zassert_equal(info.short_rd_id, peer + 100);
	zassert_true(DECT_PHY_MAC_CHILD_RELEASE_HANDLE_IN_RANGE(handle));
	return handle;
}

static void release_complete(uint32_t handle, int status)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = handle, .status = status, .time = MS_TO_MODEM_TICKS(105),
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
}

static void release_complete_isr(const void *handle)
{
	release_complete(*(const uint32_t *)handle, NRF_MODEM_DECT_PHY_SUCCESS);
}

K_THREAD_STACK_DEFINE(release_report_stack, 4096);

ZTEST(harq_ft, test_child_release_completion_defers_shell_output_from_isr)
{
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	uint32_t handle = child_release_claim(1);

	k_work_queue_start(&dect_phy_ctrl_work_q, release_report_stack,
			   K_THREAD_STACK_SIZEOF(release_report_stack), 0, NULL);
	k_work_queue_drain(&dect_phy_ctrl_work_q, false);
	k_sem_reset(&shell_reported);
	irq_offload(release_complete_isr, &handle);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	zassert_ok(k_sem_take(&shell_reported, K_SECONDS(1)));
	k_work_queue_drain(&dect_phy_ctrl_work_q, true);
	zassert_ok(k_work_queue_stop(&dect_phy_ctrl_work_q, K_SECONDS(1)));
}

static void assert_release_pdu_cause(const struct nrf_modem_dect_phy_tx_params *tx,
				     dect_phy_mac_association_rel_cause_t cause)
{
	dect_phy_mac_type_header_t type;
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu;
	int releases = 0;

	zassert_true(dect_phy_mac_pdu_type_header_decode(tx->data, tx->data_size, &type));
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(tx->data + header_len,
						tx->data_size - header_len, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL) {
			releases++;
			zassert_equal(sdu->message.association_rel.rel_cause, cause);
		} else {
			zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_PADDING);
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(releases, 1);
	const struct dect_phy_header_type2_format1_t *header = (const void *)tx->phy_header;

	zassert_equal(header->format, DECT_PHY_HEADER_FORMAT_001);
}

static void assert_release_pdu(const struct nrf_modem_dect_phy_tx_params *tx)
{
	assert_release_pdu_cause(tx, DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION);
}

ZTEST(harq_ft, test_child_release_discards_only_its_application_traffic)
{
	uint8_t data[] = {1, 2};
	union nrf_modem_dect_phy_hdr header = {0};
	struct dect_phy_mac_ft_assoc_tx_info info;
	sys_dlist_t sdus;

	prepare(1, 0x11);
	prepare(2, 0x22);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 0, 0));
	zassert_equal(dect_phy_mac_ft_assoc_release_start(99, 0, 0), -ENOENT);
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	zassert_equal(dect_phy_mac_ft_assoc_release_start(1, 0, 0), -EALREADY);
	zassert_equal(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 0, 0),
		      -ESHUTDOWN);
	sys_dlist_init(&sdus);
	zassert_equal(dect_phy_mac_ft_assoc_tx_occasion(1, 4, 3, &info, &sdus), -ESHUTDOWN);
	zassert_equal(dect_phy_mac_ft_assoc_harq_tx_prepare(1, data, sizeof(data), &header),
		      -ESHUTDOWN);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(1, 101, 1));
	zassert_equal(dect_phy_mac_ft_assoc_tx_occasion(1, 4, 3, &info, &sdus), 0);
}

ZTEST(harq_ft, test_child_release_paging_exhaustion_cannot_be_reset_by_responses)
{
	uint16_t ids[16];

	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	for (int i = 0; i < CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_COUNT; i++) {
		dect_phy_mac_ft_assoc_paging_reset(1);
		zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 1);
		zassert_equal(ids[0], 101);
		zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	}
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 0);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
}

ZTEST(harq_ft, test_child_release_harq_response_has_control_priority_and_waits_for_completion)
{
	const struct dect_phy_header_type2_format1_t *header = (const void *)&submitted_header;
	uint8_t data[] = {1, 2};

	prepare(1, 0x11);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 0, 0));
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	receive_pcc(1, false);
	zassert_equal(submit_count, 1);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	assert_release_pdu(&submitted_tx);
	zassert_equal(header->feedback.format1.buffer_status, 0, "No polls during release");
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	uint16_t ids[16];

	for (int i = 0; i < 10; i++) {
		zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 0);
	}
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	release_complete(submitted_tx.handle, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
}

ZTEST(harq_ft, test_child_release_repeated_submission_rejection_removes_locally)
{
	prepare(2, 0x22);
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	submit_error = -EBUSY;
	for (int i = 0; i < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES; i++) {
		receive_pcc(1, false);
		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(1),
			      i + 1 < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES);
	}
	zassert_equal(submit_count, DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_child_release_failed_modem_completion_retries_with_new_identity)
{
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	receive_pcc(1, false);
	uint32_t old = submitted_tx.handle;

	release_complete(old, NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	receive_pcc(1, false);
	zassert_not_equal(old, submitted_tx.handle);
	release_complete(old, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	release_complete(submitted_tx.handle, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

ZTEST(harq_ft, test_child_release_repeated_modem_failures_remove_locally)
{
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	for (int i = 0; i < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES; i++) {
		receive_pcc(1, false);
		release_complete(submitted_tx.handle, NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(1),
			      i + 1 < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES);
	}
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
}

ZTEST(harq_ft, test_child_release_repeated_admission_failure_preserves_parent_radio_owner)
{
	owned_cluster();
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(300),
		.duration = MS_TO_MODEM_TICKS(10),
		.channel = 1665,
	};
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&parent, &token));
	radio_tokens[radio_token_count++] = token;
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	/* PCC time zero deliberately places the response outside the cluster envelope. */
	for (int i = 0; i < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES; i++) {
		receive_pcc(1, false);
	}
	zassert_equal(submit_count, 0);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	zassert_true(dect_phy_mac_cluster_beacon_is_running());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 2);
	zassert_equal(status.operations, 0);
}

ZTEST(harq_ft, test_child_release_late_completion_cannot_remove_reassociated_child)
{
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	uint32_t old = child_release_claim(1);

	zassert_ok(dect_phy_mac_ft_assoc_pt_add(1, 101, 1));
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	uint32_t current = child_release_claim(1);

	zassert_not_equal(old, current);
	release_complete(old, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_true(dect_phy_mac_ft_assoc_release_is_current(current));
	release_complete(current, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

static struct dect_phy_commmon_op_pdc_rcv_params keep_alive_rx(uint32_t pt, uint64_t time,
								uint32_t rx_handle)
{
	root_test_ownership();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = time,
		.rx_status.handle = rx_handle,
		.last_received_pcc_transmitter_short_rd_id = 300 + pt,
	};
	dect_phy_mac_type_header_t type = {.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST};
	dect_phy_mac_common_header_t header = {
		.transmitter_id = pt, .receiver_id = settings.common.transmitter_id,
	};

	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_keep_alive_handle(&pdc, &type, &header);
	return pdc;
}

static struct dect_phy_commmon_op_pdc_rcv_params keep_alive_at(uint32_t pt, uint64_t time)
{
	return keep_alive_rx(pt, time, DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
}

static struct dect_phy_commmon_op_pdc_rcv_params keep_alive_from(uint32_t pt)
{
	return keep_alive_at(pt, MS_TO_MODEM_TICKS(103));
}

static struct dect_phy_commmon_op_pdc_rcv_params release_keep_alive(void)
{
	return keep_alive_from(1);
}

static void not_associated_release_check(uint32_t pt, unsigned int tx_count)
{
	const struct nrf_modem_dect_phy_tx_params *tx = &ra_resp_tx.tx_op;
	const struct dect_phy_header_type2_format1_t *phy;
	dect_phy_mac_type_header_t type;
	dect_phy_mac_common_header_t common;

	keep_alive_from(pt);
	phy = (const void *)tx->phy_header;
	zassert_true(ra_resp_tx.pending);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, tx_count);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	assert_release_pdu_cause(tx, DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_ASOCIATED_PT);
	zassert_true(dect_phy_mac_pdu_type_header_decode(tx->data, tx->data_size, &type));
	zassert_equal(type.type, DECT_PHY_MAC_HEADER_TYPE_UNICAST);
	zassert_true(dect_phy_mac_pdu_common_header_decode(tx->data + 1, tx->data_size - 1,
							   &type, &common));
	zassert_equal(common.transmitter_id, settings.common.transmitter_id);
	zassert_equal(common.receiver_id, pt);
	zassert_equal((phy->receiver_identity_hi << 8) | phy->receiver_identity_lo, 300 + pt);
	zassert_equal(phy->df_mcs, 0, "The PHY capability of the PT is not known");
	release_complete(tx->handle, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(ra_resp_tx.pending);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(pt));
}

ZTEST(harq_ft, test_keep_alive_from_not_associated_pt_is_answered_with_release)
{
	not_associated_release_check(77, 1);
	/* Alternating unknown PTs must not bypass the rate limit. */
	keep_alive_from(77);
	keep_alive_from(78);
	keep_alive_from(77);
	zassert_false(ra_resp_tx.pending);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	not_assoc_rel_sent_ms = k_uptime_get() - DECT_PHY_MAC_CLUSTER_BEACON_NOT_ASSOC_REL_MS;
	not_associated_release_check(78, 2);
}

ZTEST(harq_ft, test_child_release_non_harq_keep_alive_waits_for_modem_tx_completion)
{
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	release_keep_alive();
	zassert_true(ra_resp_tx.pending);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	assert_release_pdu(&ra_resp_tx.tx_op);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	release_complete(ra_resp_tx.tx_op.handle, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(ra_resp_tx.pending);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

static void prepared_keep_alive_response(int submit_status, int completion_status, bool late,
					 bool retransmission)
{
	static const uint8_t payload[] = "TAPPARA!!!!!!!!!!!!!!!!!!!!!!!!!";
	uint8_t prepared[DECT_DATA_MAX_LEN];
	uint16_t prepared_length;
	union nrf_modem_dect_phy_hdr phy;

	test_cycle_get_32_fake.custom_fake = NULL;
	test_cycle_get_32_fake.return_val = 0;
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	/* A private peek preserves the prepared process while recording the exact wire PDU. */
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(1, false);

	prepared_length = peer->tx[0].pdu_len;
	memcpy(prepared, peer->tx[0].pdu, prepared_length);
	if (retransmission) {
		zassert_ok(dect_phy_mac_harq_tx_prepared_get(1, prepared, sizeof(prepared),
							  &prepared_length, &phy));
		zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, NULL),
			      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	}
	struct dect_phy_commmon_op_pdc_rcv_params request = {
		.time = MS_TO_MODEM_TICKS(103),
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	/* Overrides the request time that release_keep_alive() sets */
	uint64_t late_now[] = {dect_phy_mac_cluster_beacon_ra_resp_window_end(&request)};
	bool submitted = !submit_status && !late;

	nrf_modem_dect_phy_tx_fake.return_val = submit_status;
	if (late) {
		dect_app_modem_time_now_fake.return_val_seq = late_now;
		dect_app_modem_time_now_fake.return_val_seq_len = ARRAY_SIZE(late_now);
	}
	release_keep_alive();
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, !late);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(ra_resp_tx.pending, submitted);
	if (late) {
		/* No slot fits: the prepared data is not even fetched */
		zassert_equal(ra_resp_tx.harq_handle, 0);
	} else {
		zassert_not_equal(ra_resp_tx.harq_handle, 0);
		zassert_equal(ra_resp_tx.tx_op.data_size, prepared_length);
		zassert_mem_equal(ra_resp_tx.data, prepared, prepared_length);
	}
	if (submitted) {
		zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
		zassert_true(ra_resp_tx.submitted);
		struct dect_phy_common_op_completed_params complete = {
			.handle = ra_resp_tx.tx_op.handle,
			.time = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op),
			.status = completion_status,
		};

		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&complete);
	}
	zassert_false(ra_resp_tx.pending);
	if (submit_status || completion_status || late) {
		enum dect_phy_mac_harq_tx_state expected = retransmission ?
			DECT_PHY_MAC_HARQ_TX_STATE_RETX : DECT_PHY_MAC_HARQ_TX_STATE_PREPARED;

		zassert_equal(dect_phy_mac_harq_tx_state_get(1), expected);
		if (!retransmission) {
			zassert_ok(dect_phy_mac_harq_tx_prepared_get(1, prepared, sizeof(prepared),
								  &prepared_length, &phy));
		}
	} else {
		dect_phy_feedback_t ack = {0};

		ack.format1.format = 1;
		ack.format1.transmission_feedback0 = 1;
		zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &ack),
			      DECT_PHY_MAC_HARQ_TX_RESULT_ACK);
		zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	}
	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		zassert_equal(harq_data.responses[i].handle, 0, "Response reservation leaked");
	}
}

ZTEST(harq_ft, test_non_harq_keep_alive_fetches_prepared_downlink)
{
	prepared_keep_alive_response(0, 0, false, false);
}

ZTEST(harq_ft, test_prepared_keep_alive_submit_failure_preserves_data)
{
	prepared_keep_alive_response(-EIO, 0, false, false);
}

ZTEST(harq_ft, test_prepared_keep_alive_completion_failure_preserves_data)
{
	prepared_keep_alive_response(0, -EIO, false, false);
}

ZTEST(harq_ft, test_prepared_keep_alive_missed_deadline_preserves_data)
{
	prepared_keep_alive_response(0, 0, true, false);
}

ZTEST(harq_ft, test_non_harq_keep_alive_fetches_retransmission)
{
	prepared_keep_alive_response(0, 0, false, true);
}

ZTEST(harq_ft, test_non_harq_keep_alive_failed_retransmission_preserves_data)
{
	prepared_keep_alive_response(0, -EIO, false, true);
}

static uint8_t late_keep_alive_data[300];

/* Keep alive from PT 1, received before_ra_end ticks before the end of the RA window, with
 * more data queued than ft_ra_resp_max_slots() fit.
 * Returns the RA window end.
 */
static uint64_t late_keep_alive(uint64_t before_ra_end)
{
	uint64_t ra_end;

	for (int i = 0; i < sizeof(late_keep_alive_data); i++) {
		late_keep_alive_data[i] = i;
	}
	zassert_true(sizeof(late_keep_alive_data) > dect_common_utils_slots_in_bytes(
		ft_ra_resp_max_slots() - 1, 0));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, late_keep_alive_data,
						     sizeof(late_keep_alive_data), 0, 0));
	beacon_data.last_tx_frame_time = MS_TO_MODEM_TICKS(100);
	ra_end = dect_phy_mac_cluster_beacon_ra_end_get(beacon_data.last_tx_frame_time, NULL);
	dect_phy_common_rx_op_fake.custom_fake = restart_rx_capture;
	test_cycle_get_32_fake.custom_fake = NULL;
	keep_alive_at(1, ra_end - before_ra_end);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	return ra_end;
}

ZTEST(harq_ft, test_late_keep_alive_data_is_fitted_to_response_window)
{
	/* The response starts 5 subslots after the request, 2 slots before the response
	 * window end: one subslot after the RA window end.
	 */
	uint64_t ra_end = late_keep_alive(4 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	const struct nrf_modem_dect_phy_tx_params *tx = &ra_resp_tx.tx_op;
	const struct dect_phy_header_type2_format1_t *phy = (const void *)tx->phy_header;
	dect_phy_mac_type_header_t type;
	sys_dlist_t sdus = SYS_DLIST_STATIC_INIT(&sdus);
	uint16_t sent = 0;
	struct dect_phy_mac_ft_assoc_tx_info info;

	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_true(ra_resp_tx.submitted);
	zassert_equal(ra_resp_tx.window_end, ra_end + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	zassert_equal(phy->packet_length_type, DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS);
	zassert_equal(phy->packet_length, 1);
	zassert_true(dect_phy_mac_cluster_beacon_tx_end_get(tx) <= ra_resp_tx.window_end);

	zassert_true(dect_phy_mac_pdu_type_header_decode(tx->data, tx->data_size, &type));
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);

	zassert_true(dect_phy_mac_pdu_sdus_decode(tx->data + header_len,
						tx->data_size - header_len, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(sent, 0, "One segment of the single SDU");
			zassert_equal(sdu->message.data_sdu.seg_info,
				      DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
			zassert_equal(sdu->message.data_sdu.seg_offset, 0);
			sent = sdu->message.data_sdu.data_length;
			zassert_mem_equal(sdu->message.data_sdu.data, late_keep_alive_data, sent);
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_true(sent > 0);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1),
		      sizeof(late_keep_alive_data) - sent);

	ra_op_completed(tx->handle, dect_phy_mac_cluster_beacon_tx_end_get(tx),
			NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_false(ra_resp_tx.pending);
	/* The rest is sent from where the fitted segment ended */
	zassert_true(dect_phy_mac_ft_assoc_tx_occasion(
		1, ft_ra_resp_max_slots(), DECT_PHY_MAC_PDU_HEADER_SIZE,
		&info, &sdus) > 0);
	dect_phy_mac_ft_assoc_tx_occasion_complete(1);
	dect_phy_mac_sdu_t *next = CONTAINER_OF(sys_dlist_peek_head(&sdus), dect_phy_mac_sdu_t,
						dnode);

	zassert_equal(next->message.data_sdu.seg_offset, sent);
	zassert_mem_equal(next->message.data_sdu.data, late_keep_alive_data + sent,
			  next->message.data_sdu.data_length);
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_mem_free(
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode));
	}
}

ZTEST(harq_ft, test_late_keep_alive_without_room_keeps_data_queued)
{
	/* The response would end one tick after its window */
	uint64_t ra_end = late_keep_alive(3 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS - 1);
	uint64_t request_end = ra_end - 3 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS + 1 +
			       DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), sizeof(late_keep_alive_data));
	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		zassert_equal(harq_data.responses[i].handle, 0, "Response reservation leaked");
	}

	/* The modem stopped the RA RX at the request: its completion resumes the RA RX */
	ra_op_completed(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START, request_end,
			NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_equal(dect_phy_common_rx_op_fake.call_count, 1);
	zassert_equal(restart_rx.start_time,
		      request_end + US_TO_MODEM_TICKS(DECT_PHY_MAC_RA_RX_SUBMISSION_GUARD_US));
	zassert_equal(restart_rx.start_time + restart_rx.duration, ra_end);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

ZTEST(harq_ft, test_late_keep_alive_keeps_prepared_data_that_does_not_fit)
{
	uint64_t ra_end;
	uint32_t queued;

	for (int i = 0; i < sizeof(late_keep_alive_data); i++) {
		late_keep_alive_data[i] = i;
	}
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, late_keep_alive_data,
						     sizeof(late_keep_alive_data), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_true(dect_phy_mac_cluster_beacon_tx_duration_get(
			     &dect_phy_mac_harq_peer_get(1, false)->tx[0].phy_header) >
		     2 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	queued = dect_phy_mac_ft_assoc_tx_queue_bytes_get(1);
	beacon_data.last_tx_frame_time = MS_TO_MODEM_TICKS(100);
	ra_end = dect_phy_mac_cluster_beacon_ra_end_get(beacon_data.last_tx_frame_time, NULL);
	test_cycle_get_32_fake.custom_fake = NULL;
	/* Two slots fit, as in test_late_keep_alive_data_is_fitted_to_response_window */
	keep_alive_at(1, ra_end - 4 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);

	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	zassert_equal(ra_resp_tx.harq_handle, 0);
	zassert_equal(k_msgq_num_used_get(&beacon_ra_response_timing_msgq), 0,
		      "No missed deadline is reported");
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_equal(dect_phy_mac_harq_tx_count_get(1), 0);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), queued);
	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		zassert_equal(harq_data.responses[i].handle, 0, "Response reservation leaked");
	}
}

ZTEST(harq_ft, test_keep_alive_outside_ra_rx_is_ignored)
{
	static const uint8_t payload[] = "outside RA RX";

	/* A PT-FT's client RX can also receive its child's Keep Alive */
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	keep_alive_rx(1, MS_TO_MODEM_TICKS(103), DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), sizeof(payload),
		      "Queued data is not dequeued");

	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	for (int i = 0; i < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES; i++) {
		keep_alive_rx(1, MS_TO_MODEM_TICKS(103), DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN);
	}
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1), "No release attempt is spent");
	zassert_equal(k_msgq_num_used_get(&beacon_ra_response_timing_msgq), 0);

	release_keep_alive();
	zassert_true(ra_resp_tx.pending);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	assert_release_pdu(&ra_resp_tx.tx_op);
}

ZTEST(harq_ft, test_association_request_outside_ra_rx_is_ignored)
{
	owned_cluster();
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = 104,
		.rx_status.handle = DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN,
	};
	dect_phy_mac_common_header_t common = {.transmitter_id = 4};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = 1,
		.flow_id = DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1,
	};
	uint32_t requests, failures, requests_after, failures_after;

	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_association_stats_get(&requests, &failures);
	dect_phy_mac_cluster_beacon_association_req_handle(&pdc, &common, &request,
							   &peer_capability);
	dect_phy_mac_cluster_beacon_association_stats_get(&requests_after, &failures_after);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 0);
	zassert_false(ra_resp_tx.pending);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(4));
	zassert_equal(requests_after, requests);
	zassert_equal(failures_after, failures);
}

ZTEST(harq_ft, test_child_release_submission_failures_are_bounded)
{
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	nrf_modem_dect_phy_tx_fake.return_val = -EIO;
	for (int i = 0; i < DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES; i++) {
		zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
		release_keep_alive();
		zassert_false(ra_resp_tx.pending);
	}
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
}

ZTEST(harq_ft, test_child_release_accepted_owned_tx_stays_pinned_across_stop_and_reassociation)
{
	owned_cluster();
	uint64_t rx_start = MS_TO_MODEM_TICKS(102) +
		DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS * 2;
	dect_phy_mac_radio_token_t rx = owned_rx(DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
						 rx_start);

	pcc_handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START;
	pcc_time = rx_start + US_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = pcc_time;
	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	receive_pcc(1, false);
	zassert_equal(submit_count, 1);
	zassert_true(DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(submitted_tx.handle));
	zassert_ok(dect_phy_mac_radio_complete(rx));
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.cancel_pending, 2);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(1, 101, 1));
	release_complete(submitted_tx.handle, NRF_MODEM_DECT_PHY_SUCCESS);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.cancel_pending, 1);
	release_complete(ra_rx_restart.handle, NRF_MODEM_DECT_PHY_ERR_OP_CANCELED);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

ZTEST(harq_ft, test_lms_busy_symbol_matches_announced_resources)
{
	const int beacon_slot_count = 2;
	const int ra_subslot_end = DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT +
		DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS *
		DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
	int8_t measurements[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE,
		.meas_start_time = MS_TO_MODEM_TICKS(1000),
		.carrier = 1665,
		.meas = measurements,
		.meas_len = ARRAY_SIZE(measurements),
	};
	uint64_t tx_time = event.meas_start_time + 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	settings.rssi_scan.busy_threshold = -71;
	settings.rssi_scan.free_threshold = -85;
	dect_phy_mac_ctrl_lms_rssi_scan_data_init(beacon_slot_count);
	cluster_migration_start(event.carrier);
	memset(measurements, -90, sizeof(measurements));
	dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
	zassert_true(migration.lms_pending);
	zassert_false(migration.lms_busy);
	zassert_equal(migration.lms_tx_time, tx_time);
	zassert_equal(migration.skip_tx_time, 0);

	for (int i = 0; i < ARRAY_SIZE(measurements); i++) {
		int subslot = i / DECT_RADIO_SUBSLOT_SYMBOL_COUNT;
		bool beacon = subslot < beacon_slot_count * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;
		bool ra = subslot >= DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT &&
			  subslot < ra_subslot_end;

		migration.lms_pending = false;
		migration.skip_tx_time = 0;
		measurements[i] = -70;
		dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
		zassert_true(migration.lms_pending);
		zassert_equal(migration.lms_busy, beacon || ra, "Wrong verdict at symbol %d", i);
		zassert_equal(migration.skip_tx_time, beacon || ra ? tx_time : 0,
			      "Wrong skip at symbol %d", i);
		measurements[i] = -90;
	}
	/* A busy LMS skips one occurrence instead of stopping the cluster. */
	zassert_equal(dect_phy_mac_ctrl_cluster_beacon_stop_fake.call_count, 0);
	zassert_equal(
		dect_phy_api_scheduler_th_list_item_remove_dealloc_by_phy_op_handle_fake.call_count,
		0);

	memset(measurements, -70, sizeof(measurements));
	migration.lms_pending = false;
	event.carrier = 1667;
	dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
	zassert_false(migration.lms_pending, "LMS of another channel is stale");
	event.carrier = 1665;
	event.handle = DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE + 1;
	dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
	zassert_false(migration.lms_pending);
	event.handle = DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE;
	cluster_migration_stop();
	dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
	zassert_false(migration.lms_pending, "LMS after the stop is stale");
}

static struct dect_phy_api_scheduler_list_item survey_item;
FAKE_VALUE_FUNC(int8_t, dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel, uint16_t);
static int survey_result;
static uint16_t survey_selected;

static void survey_finished(int status, uint16_t channel)
{
	survey_result = status;
	survey_selected = channel;
}

static struct dect_phy_api_scheduler_list_item *survey_allocate(
	struct dect_phy_api_scheduler_list_item_config **conf)
{
	memset(&survey_item, 0, sizeof(survey_item));
	survey_item.priority = DECT_PRIORITY1_RX_RSSI;
	*conf = &survey_item.sched_config;
	return &survey_item;
}

static struct dect_phy_api_scheduler_list_item *survey_enqueue(
	struct dect_phy_api_scheduler_list_item *item)
{
	return item;
}

static void survey_begin_dwell(uint16_t band, uint16_t parent, uint32_t min_dwell_ms)
{
	settings.rssi_scan.busy_threshold = -71;
	settings.rssi_scan.free_threshold = -85;
	RESET_FAKE(dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel);
	dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel_fake.return_val = 19;
	survey_result = -EINPROGRESS;
	survey_selected = 0;
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.custom_fake = survey_allocate;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = survey_enqueue;
	zassert_ok(dect_phy_mac_channel_start(band, parent ? &parent : NULL, parent ? 1 : 0,
					    min_dwell_ms, survey_finished));
	channel_worker(&channel_work);
	zassert_true(survey.pending);
}

static void survey_begin(uint16_t band, uint16_t parent)
{
	survey_begin_dwell(band, parent, 0);
}

static void survey_measure(int8_t value, uint16_t length)
{
	int8_t symbols[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = survey.handle,
		.meas_start_time = survey.window_start +
			(uint64_t)(survey.symbols - survey.window_first_symbol) *
			NRF_MODEM_DECT_SYMBOL_DURATION,
		.carrier = survey.channel,
		.meas = symbols,
		.meas_len = length,
	};

	memset(symbols, value, sizeof(symbols));
	zassert_true(dect_phy_mac_channel_rssi(&event));
}

static void survey_done(int status)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = survey.handle, .status = status,
	};

	dect_phy_mac_radio_release(survey_item.sched_config.radio_reservation);
	channel_complete(&completed, survey.start);
	channel_worker(&channel_work);
}

static void survey_stop(void)
{
	dect_phy_mac_channel_stop();
	survey_done(0);
	zassert_false(dect_phy_mac_channel_active());
	zassert_equal(survey_result, -ECANCELED);
}

static void survey_reject_remaining(void)
{
	int count = 0;

	while (dect_phy_mac_channel_active()) {
		zassert_true(++count < 512);
		survey_measure(-30, DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
}

ZTEST(harq_ft, test_channel_selection_band1_odd_only_and_skips_parent)
{
	survey_begin(1, dect_common_utils_channel_min_on_band(1));
	uint16_t first = dect_common_utils_channel_min_on_band(1) + 2;

	zassert_equal(survey.channel, first);
	zassert_equal(survey.channel % 2, 1);
	zassert_equal(survey_item.sched_config.rssi.rssi_op_params.duration, 48);
	survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	zassert_equal(survey_result, -EINPROGRESS);
	survey_reject_remaining();
	zassert_equal(survey_result, 0);
	zassert_equal(survey_selected, first);
}

ZTEST(harq_ft, test_channel_selection_accepts_possible_at_busy_boundary)
{
	survey_begin(1, 0);
	survey_measure(-71, DECT_RADIO_FRAME_SYMBOL_COUNT);
	uint16_t measured = survey.channel;

	survey_done(0);
	survey_reject_remaining();
	zassert_equal(survey_result, 0);
	zassert_equal(survey_selected, measured);
}

ZTEST(harq_ft, test_channel_selection_rejects_busy_and_tries_next_channel)
{
	survey_begin(1, dect_common_utils_channel_min_on_band(1));
	uint16_t first = survey.channel;

	survey_measure(-70, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	zassert_equal(survey_result, -EINPROGRESS);
	zassert_equal(survey.channel, first + 2);
	survey_measure(-85, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	survey_reject_remaining();
	zassert_equal(survey_result, 0);
	zassert_equal(survey_selected, first + 2);
}

ZTEST(harq_ft, test_channel_selection_rejects_missing_and_saturated_measurements)
{
	survey_begin(1, 0);
	uint16_t first = survey.channel;

	survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT - 1);
	survey_done(0);
	zassert_not_equal(survey.channel, first);
	survey_measure(NRF_MODEM_DECT_PHY_RSSI_NOT_MEASURED, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	survey_measure(1, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	zassert_equal(survey_result, -EINPROGRESS);
	survey_stop();
}

ZTEST(harq_ft, test_channel_selection_cancel_keeps_measurement_until_completion)
{
	survey_begin(1, 0);
	dect_phy_mac_channel_stop();
	channel_worker(&channel_work);
	zassert_true(dect_phy_mac_channel_active());
	zassert_equal(survey_result, -EINPROGRESS);
	survey_done(0);
	zassert_equal(survey_result, -ECANCELED);
	zassert_false(dect_phy_mac_channel_active());
}

ZTEST(harq_ft, test_channel_selection_late_rssi_cannot_change_new_candidate)
{
	survey_begin(1, 0);
	uint32_t old_handle = survey.handle;

	survey_done(0);
	int8_t values[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event old = {
		.handle = old_handle, .meas = values, .meas_len = ARRAY_SIZE(values),
	};

	memset(values, -90, sizeof(values));
	zassert_true(dect_phy_mac_channel_rssi(&old));
	zassert_equal(survey.symbols, 0);
	survey_stop();
}

ZTEST(harq_ft, test_channel_selection_reserves_gap_without_moving_parent)
{
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val =
		MS_TO_MODEM_TICKS(1);
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 1, .generation = 1},
		.start = 0, .duration = MS_TO_MODEM_TICKS(30),
		.period = MS_TO_MODEM_TICKS(100),
		.channel = DECT_PHY_SUPPORTED_CHANNEL_BAND1_MIN,
	};
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&parent, &token));
	survey_begin(1, DECT_PHY_SUPPORTED_CHANNEL_BAND1_MIN);
	zassert_true(survey.start % parent.period >= MS_TO_MODEM_TICKS(31));
	zassert_true(survey.start % parent.period + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS <=
		     parent.period - MS_TO_MODEM_TICKS(1));
	zassert_false(dect_phy_mac_radio_available(&parent));
	survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	survey_stop();
	zassert_ok(dect_phy_mac_radio_cancel(token));
}

ZTEST(harq_ft, test_channel_selection_error_and_no_memory_are_explicit)
{
	survey_begin(1, 0);
	survey_done(NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE);
	zassert_equal(survey_result, -EIO);
	zassert_false(dect_phy_mac_channel_active());
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.custom_fake = NULL;
	zassert_ok(dect_phy_mac_channel_start(1, NULL, 0, 0, survey_finished));
	channel_worker(&channel_work);
	zassert_equal(survey_result, -ENOMEM);
	zassert_false(dect_phy_mac_channel_active());
}

ZTEST(harq_ft, test_channel_selection_busy_band_exhaustion_and_parent_exclusion)
{
	uint16_t parent = dect_common_utils_channel_min_on_band(1);
	int measured = 0;

	survey_begin(1, parent);
	while (dect_phy_mac_channel_active()) {
		zassert_not_equal(survey.channel, parent);
		zassert_equal(survey.channel % 2, 1);
		zassert_true(++measured < 256);
		survey_measure(-30, DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
	zassert_equal(measured, dect_common_utils_channel_count_on_band(1, true) - 1);
	zassert_equal(survey_result, -ENODATA);
	zassert_equal(survey_selected, 0);
}

ZTEST(harq_ft, test_channel_selection_watchdog_retains_pending_owner_until_completion)
{
	survey_begin(1, 0);
	unsigned int cancelled = nrf_modem_dect_phy_cancel_fake.call_count;

	channel_watchdog(&channel_watchdog_work.work);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, cancelled + 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, survey.handle);
	zassert_true(dect_phy_mac_channel_active());
	zassert_equal(dect_phy_mac_channel_start(1, NULL, 0, 0, survey_finished), -EBUSY);
	survey_done(NRF_MODEM_DECT_PHY_ERR_OP_CANCELED);
	zassert_equal(survey_result, -ETIMEDOUT);
	zassert_false(dect_phy_mac_channel_active());
}

ZTEST(harq_ft, test_channel_selection_rejects_malformed_rssi_and_stale_completion)
{
	survey_begin(1, 0);
	int8_t value = -90;
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = survey.handle,
		.carrier = survey.channel,
		.meas_start_time = survey.start + 1,
		.meas = &value, .meas_len = 1,
	};
	struct dect_phy_common_op_completed_params stale = {.handle = survey.handle - 1};

	channel_complete(&stale, survey.start);
	zassert_false(survey.completed);
	zassert_true(dect_phy_mac_channel_rssi(&event));
	zassert_true(survey.invalid);
	survey_done(0);
	event.handle = survey.handle;
	event.carrier = survey.channel;
	event.meas_start_time = survey.start;
	event.meas_len = DECT_RADIO_FRAME_SYMBOL_COUNT + 1;
	zassert_true(dect_phy_mac_channel_rssi(&event));
	zassert_true(survey.invalid);
	survey_done(0);
	event.handle = survey.handle;
	event.carrier = survey.channel + 1;
	event.meas_start_time = survey.start;
	event.meas_len = 1;
	zassert_true(dect_phy_mac_channel_rssi(&event));
	zassert_true(survey.invalid);
	survey_stop();
}

ZTEST(harq_ft, test_channel_selection_protected_threshold_cannot_be_relaxed)
{
	survey_begin(1, 0);
	survey_measure(-30, DECT_RADIO_FRAME_SYMBOL_COUNT);
	settings.rssi_scan.busy_threshold = -40;
	survey_done(0);
	zassert_equal(survey.busy_threshold, -71);
	survey_measure(-70, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	zassert_equal(survey_result, -EINPROGRESS);
	survey_measure(-71, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	survey_reject_remaining();
	zassert_ok(survey_result);
}

ZTEST(harq_ft, test_channel_selection_invalid_start_and_handle_wrap)
{
	zassert_equal(dect_phy_mac_channel_start(0, NULL, 0, 0, survey_finished), -EINVAL);
	zassert_equal(dect_phy_mac_channel_start(1, NULL, 1, 0, survey_finished), -EINVAL);
	zassert_equal(dect_phy_mac_channel_start(1, NULL, 0, 0, NULL), -EINVAL);
	uint32_t saved = next_channel_handle;

	next_channel_handle = DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END;
	survey_begin(1, 0);
	zassert_equal(survey.handle, DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END);
	zassert_equal(next_channel_handle, DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START);
	survey_stop();
	next_channel_handle = saved;
}

ZTEST(harq_ft, test_handle_next_wraps_within_range)
{
	uint32_t next = 10;

	zassert_equal(dect_phy_ops_handle_next(&next, 10, 12), 10);
	zassert_equal(dect_phy_ops_handle_next(&next, 10, 12), 11);
	zassert_equal(dect_phy_ops_handle_next(&next, 10, 12), 12);
	zassert_equal(next, 10);
	zassert_equal(dect_phy_ops_handle_next(&next, 10, 12), 10);
	next = 13;
	zassert_equal(dect_phy_ops_handle_next(&next, 10, 12), 10);
	next = 9;
	zassert_equal(dect_phy_ops_handle_next(&next, 10, 12), 10);
	next = UINT32_MAX;
	zassert_equal(dect_phy_ops_handle_next(&next, 1, UINT32_MAX), UINT32_MAX);
	zassert_equal(next, 1);
}

ZTEST(harq_ft, test_channel_selection_subslot_maximum_rejects_one_busy_symbol)
{
	survey_begin(1, 0);
	int8_t values[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = survey.handle,
		.carrier = survey.channel,
		.meas_start_time = survey.start,
		.meas = values, .meas_len = ARRAY_SIZE(values) / 2,
	};
	uint16_t first = survey.channel;

	memset(values, -90, sizeof(values));
	values[ARRAY_SIZE(values) - 1] = -70;
	zassert_true(dect_phy_mac_channel_rssi(&event));
	event.meas += event.meas_len;
	event.meas_start_time += event.meas_len * NRF_MODEM_DECT_SYMBOL_DURATION;
	zassert_true(dect_phy_mac_channel_rssi(&event));
	zassert_equal(survey.symbols, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	zassert_not_equal(survey.channel, first);
	zassert_equal(survey_result, -EINPROGRESS);
	survey_stop();
}

ZTEST(harq_ft, test_channel_selection_quieter_channel_beats_parent_separation)
{
	survey_begin(1, dect_common_utils_channel_max_on_band(1));
	uint16_t farthest = survey.channel;

	survey_measure(-80, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	uint16_t quieter = survey.channel;

	zassert_equal(quieter, farthest + 2);
	survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	survey_measure(-80, DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	survey_reject_remaining();
	zassert_ok(survey_result);
	zassert_equal(survey_selected, quieter);
}

ZTEST(harq_ft, test_channel_selection_fewer_possible_subslots_win)
{
	survey_begin(1, 0);
	uint16_t quiet = 0;
	int possible_counts[] = {20, 10, 15};

	for (int i = 0; i < ARRAY_SIZE(possible_counts); i++) {
		int8_t values[DECT_RADIO_FRAME_SYMBOL_COUNT];
		struct nrf_modem_dect_phy_rssi_event event = {
			.handle = survey.handle, .carrier = survey.channel,
			.meas_start_time = survey.start, .meas = values,
			.meas_len = ARRAY_SIZE(values),
		};

		memset(values, -90, sizeof(values));
		memset(values, -80, possible_counts[i] * DECT_RADIO_SUBSLOT_SYMBOL_COUNT);
		if (i == 1) {
			quiet = survey.channel;
		}
		zassert_true(dect_phy_mac_channel_rssi(&event));
		survey_done(0);
	}
	survey_reject_remaining();
	zassert_ok(survey_result);
	zassert_equal(survey_selected, quiet);
	zassert_equal(survey.best_possible, 10);
}

ZTEST(harq_ft, test_channel_selection_all_channels_measured_then_distance_and_scan_order_break_tie)
{
	/* With no excluded channels, equal-RSSI channels keep scan order. */
	survey_begin(1, 0);
	uint16_t first = survey.channel;
	int measured = 0;

	while (dect_phy_mac_channel_active()) {
		zassert_equal(survey.channel % 2, 1);
		zassert_true(++measured < 256);
		survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
	zassert_equal(measured, dect_common_utils_channel_count_on_band(1, true));
	zassert_ok(survey_result);
	zassert_equal(survey_selected, first);

	/* With a parent excluded, equal-RSSI channels prefer the farthest channel. */
	uint16_t parent = dect_common_utils_channel_min_on_band(1);

	survey_begin(1, parent);
	measured = 0;
	while (dect_phy_mac_channel_active()) {
		zassert_not_equal(survey.channel, parent);
		zassert_equal(survey.channel % 2, 1);
		zassert_true(++measured < 256);
		survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
	zassert_equal(measured, dect_common_utils_channel_count_on_band(1, true) - 1);
	zassert_ok(survey_result);
	zassert_equal(survey_selected, dect_common_utils_channel_max_on_band(1));
}

static uint16_t survey_run_excluded(uint16_t band, const uint16_t *excluded, int excluded_count,
				    int8_t (*rssi_for_ch)(uint16_t channel))
{
	settings.rssi_scan.busy_threshold = -71;
	settings.rssi_scan.free_threshold = -85;
	RESET_FAKE(dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel);
	dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel_fake.return_val = 19;
	survey_result = -EINPROGRESS;
	survey_selected = 0;
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.custom_fake = survey_allocate;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = survey_enqueue;
	zassert_ok(dect_phy_mac_channel_start(band, excluded, excluded_count, 0,
					      survey_finished));
	channel_worker(&channel_work);
	while (dect_phy_mac_channel_active()) {
		survey_measure(rssi_for_ch(survey.channel), DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
	zassert_ok(survey_result);
	return survey_selected;
}

static int8_t band2_noisy_floor(uint16_t channel)
{
	/* Realistic +/- 2 dB noise-floor variation across band 2 (within the 4 dB margin). */
	static const int8_t jitter[] = {-100, -98, -99, -97};

	return jitter[channel % ARRAY_SIZE(jitter)];
}

ZTEST(harq_ft, test_band2_multi_relay_channel_selection_spreads_across_band)
{
	uint16_t excluded[DECT_PHY_MAC_CHANNEL_EXCLUDED_MAX];
	uint16_t centres[4];
	int count;

	/* FT on band 2 with fixed Network Beacon on 1680: spreads away to 1700. */
	centres[0] = 1680;
	excluded[0] = 1680;
	count = dect_common_utils_channel_guards_add(2, centres, 1, excluded, 1,
						     ARRAY_SIZE(excluded));
	uint16_t ft_ch = survey_run_excluded(2, excluded, count, band2_noisy_floor);

	zassert_equal(ft_ch, 1700);

	/* relay1 knows NWB 1680 and parent FT 1700: picks midpoint 1690. */
	centres[1] = ft_ch;
	excluded[0] = 1680;
	excluded[1] = ft_ch;
	count = dect_common_utils_channel_guards_add(2, centres, 2, excluded, 2,
						     ARRAY_SIZE(excluded));
	uint16_t r1_ch = survey_run_excluded(2, excluded, count, band2_noisy_floor);

	zassert_equal(r1_ch, 1690);

	/* relay2 knows NWB 1680, FT 1700, and parent relay1 1690: picks midpoint 1685 or 1695. */
	centres[2] = r1_ch;
	excluded[0] = 1680;
	excluded[1] = ft_ch;
	excluded[2] = r1_ch;
	count = dect_common_utils_channel_guards_add(2, centres, 3, excluded, 3,
						     ARRAY_SIZE(excluded));
	uint16_t r2_ch = survey_run_excluded(2, excluded, count, band2_noisy_floor);

	zassert_true(r2_ch == 1685 || r2_ch == 1695,
		     "relay2 picked %u instead of midpoint 1685 or 1695", r2_ch);
}

static int8_t band2_quieter_1684(uint16_t channel)
{
	/* 5 dB quieter (> 4 dB margin) on 1684 beats distance even when scanned early. */
	return channel == 1684 ? -100 : -95;
}

static int8_t band2_quieter_1697(uint16_t channel)
{
	/* 5 dB quieter (> 4 dB margin) on 1697 beats distance even when scanned late. */
	return channel == 1697 ? -100 : -95;
}

ZTEST(harq_ft, test_channel_selection_rssi_beyond_margin_beats_distance)
{
	const uint16_t excluded[] = {1680, 1681, 1682, 1698, 1699, 1700};

	zassert_equal(survey_run_excluded(2, excluded, ARRAY_SIZE(excluded), band2_quieter_1684),
		      1684);
	zassert_equal(survey_run_excluded(2, excluded, ARRAY_SIZE(excluded), band2_quieter_1697),
		      1697);
}

ZTEST(harq_ft, test_channel_reselect_prefers_distant_channel_within_rssi_margin)
{
	const uint16_t excluded[] = {1683, 1680, 1681, 1682, 1698, 1699, 1700};

	settings.rssi_scan.busy_threshold = -71;
	settings.rssi_scan.free_threshold = -85;
	RESET_FAKE(dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel);
	dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel_fake.return_val = 19;
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.custom_fake = survey_allocate;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = survey_enqueue;
	zassert_ok(dect_phy_mac_channel_reselect_start(2, 1683, excluded, ARRAY_SIZE(excluded)));
	channel_worker(&channel_work);

	/* Sample every candidate once with +/- 2 dB noise-floor variation -> picks 1690
	 * (tied with 1691 at distance 7 from {1683, 1698}, lower peak RSSI -99 vs -97 dBm).
	 */
	for (int i = 0; i < survey.candidate_count; i++) {
		survey_measure(band2_noisy_floor(survey.channel), DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
	zassert_equal(dect_phy_mac_channel_reselect_best(), 1690);
	dect_phy_mac_channel_stop();
	survey_done(0);
	zassert_false(dect_phy_mac_channel_active());
}

ZTEST(harq_ft, test_channel_selection_ft_observes_full_configured_beacon_period)
{
	settings.rssi_scan.time_per_channel_ms = 2010;
	survey_begin(1, 0);
	zassert_equal(survey.dwell_ms, 2010);
	zassert_equal(survey_item.sched_config.rssi.rssi_op_params.duration, 201 * 48);
	zassert_equal(survey_item.sched_config.duration, MS_TO_MODEM_TICKS(2010));
	uint16_t first = survey.channel;

	for (int i = 0; i < 201; i++) {
		survey_measure(i == 200 ? -70 : -90, DECT_RADIO_FRAME_SYMBOL_COUNT);
	}
	zassert_equal(survey.symbols, 201 * DECT_RADIO_FRAME_SYMBOL_COUNT);
	survey_done(0);
	zassert_not_equal(survey.channel, first);
	zassert_equal(survey.best_channel, 0);
	uint16_t quiet = survey.channel;

	for (int i = 0; i < 201; i++) {
		survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
	}
	survey_done(0);
	zassert_equal(survey.best_channel, quiet);
	survey_reject_remaining();
	zassert_ok(survey_result);
	zassert_equal(survey_selected, quiet);
}

ZTEST(harq_ft, test_channel_selection_pt_ft_uses_configured_dwell)
{
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	settings.rssi_scan.time_per_channel_ms = 200;
	survey_begin(1, 0);
	zassert_equal(survey.dwell_ms, 200);
	zassert_equal(survey.windows, 1);
	zassert_equal(survey_item.sched_config.rssi.rssi_op_params.duration, 20 * 48);
	zassert_equal(survey_item.sched_config.duration, MS_TO_MODEM_TICKS(200));
	survey_stop();
}

ZTEST(harq_ft, test_channel_selection_splits_dwell_around_parent_tracking)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 1, .generation = 1},
		.start = 0, .duration = MS_TO_MODEM_TICKS(30),
		.period = MS_TO_MODEM_TICKS(100),
		.channel = DECT_PHY_SUPPORTED_CHANNEL_BAND1_MIN,
	};
	dect_phy_mac_radio_token_t token;
	uint16_t windows = 0;

	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = MS_TO_MODEM_TICKS(1);
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	settings.rssi_scan.time_per_channel_ms = 200;
	settings.rssi_scan.type_subslots_params.scan_suitable_percent = 75;
	zassert_ok(dect_phy_mac_radio_reserve(&parent, &token));
	capture_scan_output = true;
	survey_begin(1, DECT_PHY_SUPPORTED_CHANNEL_BAND1_MIN);
	uint16_t first = survey.channel;
	uint64_t first_start = survey.start;

	while (survey.channel == first) {
		const struct dect_phy_api_scheduler_list_item_config *conf =
			&survey_item.sched_config;
		uint32_t frames = conf->duration / frame;
		uint64_t offset = conf->frame_time % parent.period;
		uint32_t old_handle = survey.handle;

		windows++;
		zassert_true(windows <= 20);
		zassert_equal(survey.windows, windows);
		zassert_equal(survey.start, first_start);
		zassert_equal(conf->frame_time, survey.window_start);
		zassert_equal((conf->frame_time - first_start) % frame, 0);
		zassert_equal(conf->duration % frame, 0);
		zassert_true(frames > 0 && frames < 20);
		zassert_equal(conf->rssi.rssi_op_params.duration, frames * 48);
		zassert_true(offset >= MS_TO_MODEM_TICKS(31));
		zassert_true(offset + conf->duration <= parent.period - MS_TO_MODEM_TICKS(1));
		zassert_is_null(strstr(scan_output, "RSSI scanning results"));
		for (uint32_t i = 0; i < frames; i++) {
			survey_measure(-90, DECT_RADIO_FRAME_SYMBOL_COUNT);
		}
		dect_app_modem_time_now_fake.return_val = conf->frame_time + conf->duration;
		survey_done(0);
		zassert_true(dect_phy_mac_channel_active());
		if (survey.channel == first) {
			int8_t values[DECT_RADIO_FRAME_SYMBOL_COUNT];
			struct nrf_modem_dect_phy_rssi_event late = {
				.handle = old_handle, .carrier = first,
				.meas_start_time = survey.window_start,
				.meas = values, .meas_len = ARRAY_SIZE(values),
			};
			uint32_t symbols = survey.symbols;

			zassert_not_equal(survey.handle, old_handle);
			zassert_true(survey.window_start >=
				     dect_app_modem_time_now_fake.return_val);
			memset(values, -30, sizeof(values));
			zassert_true(dect_phy_mac_channel_rssi(&late));
			zassert_equal(survey.symbols, symbols);
		}
	}
	zassert_true(windows > 1);
	zassert_equal(survey.best_channel, first);
	zassert_not_null(strstr(scan_output, "  total scanning count                  20"));
	char windows_line[80];

	snprintf(windows_line, sizeof(windows_line),
		 "    measurement windows                 %u", windows);
	zassert_not_null(strstr(scan_output, windows_line));
	zassert_not_null(strstr(scan_output, "total subslots: 960"));
	zassert_not_null(strstr(scan_output, "free subslots: 960, possible subslots: 0"));
	zassert_equal(survey.windows, 1);
	capture_scan_output = false;
	survey_stop();
	zassert_ok(dect_phy_mac_radio_cancel(token));
}

ZTEST(harq_ft, test_channel_selection_dwell_rounds_up_and_rejects_modem_limit_overflow)
{
	settings.rssi_scan.time_per_channel_ms = 2011;
	survey_begin(1, 0);
	zassert_equal(survey.dwell_ms, 2020);
	survey_stop();
	settings.rssi_scan.time_per_channel_ms = 200;
	survey_begin_dwell(1, 0, 510);
	zassert_equal(survey.dwell_ms, 510);
	survey_stop();
	survey_begin_dwell(1, 0, 100);
	zassert_equal(survey.dwell_ms, 200);
	survey_stop();
	settings.rssi_scan.time_per_channel_ms = UINT32_MAX;
	zassert_equal(dect_phy_mac_channel_start(1, NULL, 0, 0, survey_finished), -ERANGE);
	zassert_false(dect_phy_mac_channel_active());
}

ZTEST(harq_ft, test_channel_selection_restores_detailed_rssi_scan_prints)
{
	settings.rssi_scan.time_per_channel_ms = 2010;
	settings.rssi_scan.type_subslots_params.scan_suitable_percent = 75;
	capture_scan_output = true;
	survey_begin(1, 0);
	char channel_line[80];

	snprintf(channel_line, sizeof(channel_line), "  channel                               %u",
		 survey.channel);
	zassert_not_null(strstr(scan_output,
		"RSSI scan duration: scan_time_ms 2010 (subslots 9648)"));
	for (int i = 0; i < 201; i++) {
		survey_measure(i == 200 ? -80 : -90, DECT_RADIO_FRAME_SYMBOL_COUNT);
	}
	survey_done(0);
	zassert_not_null(strstr(scan_output, "RSSI scanning results (meas #1 mdm time "));
	zassert_not_null(strstr(scan_output, channel_line));
	zassert_not_null(strstr(scan_output, "  total scanning count                  201"));
	zassert_not_null(strstr(scan_output, "highest RSSI                          -80"));
	zassert_not_null(strstr(scan_output, "lowest RSSI                           -90"));
	zassert_not_null(strstr(scan_output, "Subslot count based results:"));
	zassert_not_null(strstr(scan_output, "total subslots: 9648"));
	zassert_not_null(strstr(scan_output,
		"free subslots: 9600, possible subslots: 48, busy subslots: 0"));
	zassert_not_null(strstr(scan_output,
		"not measured subslots: 0, saturated subslots: 0"));
	zassert_not_null(strstr(scan_output, "based on SCAN_SUITABLE 75%"));
	zassert_not_null(strstr(scan_output, "free: 99.50%, possible: 100.00%"));
	zassert_is_null(strstr(scan_output, "Cluster channel "));
	capture_scan_output = false;
	survey_stop();
}

ZTEST(harq_ft, test_channel_selection_diagnostics_report_missing_and_saturated_subslots)
{
	survey_begin(1, 0);
	settings.rssi_scan.type_subslots_params.scan_suitable_percent = 75;
	capture_scan_output = true;
	int8_t values[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = survey.handle, .carrier = survey.channel,
		.meas_start_time = survey.start, .meas = values, .meas_len = ARRAY_SIZE(values),
	};

	memset(values, -90, sizeof(values));
	values[0] = NRF_MODEM_DECT_PHY_RSSI_NOT_MEASURED;
	values[DECT_RADIO_SUBSLOT_SYMBOL_COUNT] = 1;
	zassert_true(dect_phy_mac_channel_rssi(&event));
	survey_done(0);
	zassert_not_null(strstr(scan_output, "saturations                         1"));
	zassert_not_null(strstr(scan_output, "not measured                        1"));
	zassert_not_null(strstr(scan_output,
		"free subslots: 46, possible subslots: 0, busy subslots: 1"));
	zassert_not_null(strstr(scan_output,
		"not measured subslots: 1, saturated subslots: 1"));
	capture_scan_output = false;
	survey_stop();
}

ZTEST(harq_ft, test_mode_request_codec_without_flows_round_trips_ft_and_pt)
{
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
		.harq_tx_process_count = 1,
		.max_harq_tx_retransmission_delay = 4,
		.harq_rx_process_count = 1,
		.max_harq_rx_retransmission_delay = 4,
		.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS,
		.next_cluster_channel = 1667,
		.time_to_next = 1234567,
	};
	uint8_t bytes[16];
	dect_phy_mac_association_req_t decoded = {0};

	for (int ft = 0; ft <= 1; ft++) {
		request.ft_mode_bit = ft;
		uint8_t *end = dect_phy_mac_pdu_sdu_association_req_encode(&request, bytes);
		size_t length = end - bytes;

		zassert_equal(length, 4 + 7 * ft);
		zassert_true(dect_phy_mac_pdu_sdu_association_req_decode(bytes, length, &decoded));
		zassert_equal(decoded.flow_count, 0);
		zassert_equal(decoded.ft_mode_bit, ft);
		zassert_equal(decoded.setup_cause,
			      DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE);
		zassert_equal(decoded.harq_rx_process_count, 1);
		if (ft) {
			zassert_equal(decoded.next_cluster_channel, request.next_cluster_channel);
			zassert_equal(decoded.time_to_next, request.time_to_next);
		}
		for (size_t truncated = 0; truncated < length; truncated++) {
			zassert_false(dect_phy_mac_pdu_sdu_association_req_decode(
				bytes, truncated, &decoded));
		}
	}
}

ZTEST(harq_ft, test_cluster_association_timing_uses_admitted_phase_before_first_tx)
{
	dect_phy_mac_association_req_t request = {0};

	beacon_data.first_tx_frame_time = MS_TO_MODEM_TICKS(1230);
	beacon_data.start_params.beacon_channel = 1667;
	beacon_data.last_cluster_beacon_msg.cluster_beacon_period =
		DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS;
	dect_phy_mac_cluster_beacon_association_fields_get(MS_TO_MODEM_TICKS(1000), &request);
	zassert_true(request.ft_mode_bit);
	zassert_equal(request.next_cluster_channel, 1667);
	zassert_equal(request.time_to_next, 230000);
	zassert_false(request.current_cluster_channel_bit);
	dect_phy_mac_cluster_beacon_association_fields_get(MS_TO_MODEM_TICKS(1230), &request);
	zassert_equal(request.time_to_next, 2000000);
	dect_phy_mac_cluster_beacon_association_fields_get(MS_TO_MODEM_TICKS(4229), &request);
	zassert_equal(request.time_to_next, 1001000);
	dect_phy_mac_cluster_beacon_direct_stop();
	dect_phy_mac_cluster_beacon_association_fields_get(MS_TO_MODEM_TICKS(4230), &request);
	zassert_false(request.ft_mode_bit);
}

static struct dect_phy_api_scheduler_list_item beacon_test_items[128];
static size_t beacon_test_item_count;
/* The first TX item is the Cluster Beacon, the second one is the Network Beacon */
static uint8_t beacon_test_payloads[2][DECT_DATA_MAX_LEN];
static size_t beacon_test_tx_count;
#define beacon_test_payload beacon_test_payloads[0]

static struct dect_phy_api_scheduler_list_item *beacon_test_allocate(
	struct dect_phy_api_scheduler_list_item_config **conf)
{
	zassert_true(beacon_test_item_count < ARRAY_SIZE(beacon_test_items));
	struct dect_phy_api_scheduler_list_item *item =
		&beacon_test_items[beacon_test_item_count++];

	memset(item, 0, sizeof(*item));
	*conf = &item->sched_config;
	return item;
}

static struct dect_phy_api_scheduler_list_item *beacon_test_add(
	struct dect_phy_api_scheduler_list_item *item)
{
	return item;
}

static struct dect_phy_api_scheduler_list_item *beacon_test_allocate_tx(
	struct dect_phy_api_scheduler_list_item_config **conf)
{
	struct dect_phy_api_scheduler_list_item *item = beacon_test_allocate(conf);

	item->sched_config.tx.encoded_payload_pdu =
		beacon_test_payloads[beacon_test_tx_count];
	if (beacon_test_tx_count < ARRAY_SIZE(beacon_test_payloads) - 1) {
		beacon_test_tx_count++;
	}
	return item;
}

static void beacon_test_enable_schedule(void)
{
	beacon_test_item_count = 0;
	beacon_test_tx_count = 0;
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.custom_fake =
		beacon_test_allocate;
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake =
		beacon_test_allocate_tx;
	dect_phy_api_scheduler_list_item_alloc_rx_element_fake.custom_fake = beacon_test_allocate;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = beacon_test_add;
}

ZTEST(harq_ft, test_network_beacon_start_and_stop_requests_keep_the_cluster_phase)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint64_t period = MS_TO_MODEM_TICKS(2000);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	beacon_data.running = false;
	zassert_equal(dect_phy_mac_cluster_beacon_nw_start(0), -EINVAL, "No cluster");
	zassert_equal(dect_phy_mac_cluster_beacon_nw_stop(), -EALREADY);
	zassert_false(dect_phy_mac_cluster_beacon_nw_running());

	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_true(dect_phy_mac_cluster_beacon_nw_running(), "Kconfig default is sending");
	zassert_equal(dect_phy_mac_cluster_beacon_nw_start(0), -EALREADY);

	RESET_FAKE(dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle);
	zassert_ok(dect_phy_mac_cluster_beacon_nw_stop());
	zassert_equal(
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_fake.arg0_val,
		DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	zassert_false(dect_phy_mac_cluster_beacon_nw_running());
	zassert_equal(dect_phy_mac_cluster_beacon_nw_stop(), -EALREADY);
	zassert_equal(nw_beacon_period_advertised(0), DECT_PHY_MAC_NW_BEACON_PERIOD_50MS,
		      "A stopped Network Beacon is not advertised");

	/* The first Network Beacon is in the frame before a Cluster Beacon of the cluster phase */
	beacon_data.last_tx_frame_time = beacon_data.first_tx_frame_time + 3 * period;
	uint64_t now = beacon_data.first_tx_frame_time + 7 * period + 12345;
	size_t first_new = beacon_test_item_count;

	dect_app_modem_time_now_fake.return_val = now;
	cluster_paused = true;
	zassert_equal(dect_phy_mac_cluster_beacon_nw_start(0), -EBUSY);
	cluster_paused = false;
	zassert_ok(dect_phy_mac_cluster_beacon_nw_start(0));
	zassert_true(dect_phy_mac_cluster_beacon_nw_running());
	zassert_equal(beacon_test_item_count, first_new + 1);

	struct dect_phy_api_scheduler_list_item *item = &beacon_test_items[first_new];
	uint64_t cluster_beacon = item->sched_config.frame_time + frame;

	zassert_equal(item->phy_op_handle, DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	zassert_equal(item->sched_config.channel, 1665);
	zassert_equal(item->sched_config.interval_mdm_ticks, period);
	zassert_equal((cluster_beacon - beacon_data.first_tx_frame_time) % period, 0);
	zassert_true(cluster_beacon >= now + SECONDS_TO_MODEM_TICKS(1) + frame);
	zassert_true(cluster_beacon < now + SECONDS_TO_MODEM_TICKS(1) + frame + period);
	zassert_equal(beacon_data.nw_first_tx_time, item->sched_config.frame_time +
		      NW_BEACON_START_SLOT * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
	zassert_equal(nw_beacon_period_advertised(0), DECT_PHY_MAC_NW_BEACON_PERIOD_2000MS);

	/* The requested period is read at each start */
	zassert_ok(dect_phy_mac_cluster_beacon_nw_stop());
	dect_phy_mac_cluster_beacon_nw_period_set(4000);
	zassert_ok(dect_phy_mac_cluster_beacon_nw_start(0));
	item = &beacon_test_items[beacon_test_item_count - 1];
	zassert_equal(item->sched_config.interval_mdm_ticks, 2 * period);
	zassert_equal(nw_beacon_period_advertised(0), DECT_PHY_MAC_NW_BEACON_PERIOD_4000MS);

	/* A cluster start applies the Kconfig default again */
	zassert_ok(dect_phy_mac_cluster_beacon_nw_stop());
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_equal(dect_phy_mac_cluster_beacon_nw_running(),
		      IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON));
	dect_phy_mac_cluster_beacon_tx_stop();
}

/* Returns Time to next and, when channel is not NULL, the Next Cluster Channel. Otherwise the
 * Next Cluster Channel must be the cluster channel.
 */
static uint32_t nw_beacon_decode(uint8_t *pdu, size_t length, uint16_t *channel)
{
	dect_phy_mac_type_header_t type = {.type = DECT_PHY_MAC_HEADER_TYPE_BEACON};
	int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);
	sys_dlist_t sdus;
	uint32_t time_to_next = 0;

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + header_len, length - header_len, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(
			sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_NETWORK_BEACON) {
			time_to_next = sdu->message.network_beacon.time_to_next;
			if (channel) {
				*channel = sdu->message.network_beacon.next_channel;
			} else {
				zassert_equal(sdu->message.network_beacon.next_channel, 1665);
			}
		}
		dect_phy_mac_mem_free(sdu);
	}
	return time_to_next;
}

ZTEST(harq_ft, test_network_beacon_on_a_fixed_channel_has_own_reservation_and_lbt)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t period = MS_TO_MODEM_TICKS(2000);
	uint8_t late[DECT_DATA_MAX_LEN];
	size_t length = 0;

	/* The first channel of band 1, away from the cluster channel */
	dect_common_settings_ref_get()->common.band_nbr = 1;
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
	zassert_equal(dect_phy_mac_nwb_channel_get(), 0, "The test build default is the cluster");
	dect_phy_mac_nwb_channel_set(1657);
	zassert_equal(dect_phy_mac_nwb_channel_get(), 1657);
	dect_phy_mac_nwb_channel_set(0);
	zassert_equal(dect_phy_mac_nwb_channel_get(), 0);
	zassert_true(dect_phy_mac_nwb_channel_setting_valid(1, UINT16_MAX));
	zassert_true(dect_phy_mac_nwb_channel_setting_valid(1, 0));
	zassert_true(dect_phy_mac_nwb_channel_setting_valid(1, 1657));
	zassert_false(dect_phy_mac_nwb_channel_setting_valid(1, 1));
	dect_phy_mac_nwb_channel_set(1657);

	beacon_test_enable_schedule();
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_true(dect_phy_mac_cluster_beacon_nw_running());
	zassert_equal(beacon_test_item_count, 4);

	struct dect_phy_api_scheduler_list_item *nw_item = &beacon_test_items[3];
	struct dect_phy_api_scheduler_list_item_config *conf = &nw_item->sched_config;

	zassert_equal(nw_item->phy_op_handle, DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	zassert_equal(conf->channel, 1657, "The Network Beacon channel is fixed");
	zassert_equal(conf->start_slot, 0);
	zassert_equal(conf->interval_mdm_ticks, period);
	zassert_equal(conf->tx.phy_lbt_period, NRF_MODEM_DECT_LBT_PERIOD_MIN, "LBT");
	zassert_not_equal(beacon_data.nw_reservation, 0);
	zassert_not_equal(beacon_data.nw_reservation, beacon_data.reservation);
	zassert_equal(conf->radio_reservation, beacon_data.nw_reservation,
		      "Its own reservation, not the cluster one");
	zassert_equal(beacon_data.nw_first_tx_time, conf->frame_time);
	zassert_equal(conf->frame_time % frame, beacon_data.first_tx_frame_time % frame,
		      "On the frame grid");
	zassert_true(conf->frame_time > beacon_data.first_tx_frame_time);

	/* The Network Beacon goes to the next Cluster Beacon, whenever it is sent */
	uint64_t tx = beacon_data.nw_first_tx_time;
	uint64_t next = beacon_data.first_tx_frame_time + (
		(tx - beacon_data.first_tx_frame_time) / period + 1) * period;

	zassert_ok(cluster_nw_beacon_payload_prepare(late, sizeof(late), tx, &length, NULL));
	zassert_equal(nw_beacon_decode(late, length, NULL),
		      (next - tx) * 1000 / NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ);
	tx += period - 3 * frame;
	next = beacon_data.first_tx_frame_time + (
		(tx - beacon_data.first_tx_frame_time) / period + 1) * period;
	zassert_ok(cluster_nw_beacon_payload_prepare(late, sizeof(late), tx, &length, NULL));
	zassert_equal(nw_beacon_decode(late, length, NULL),
		      (next - tx) * 1000 / NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ);
	zassert_true(next - tx <= period);

	/* A skipped Cluster Beacon does not cancel a Network Beacon on another channel */
	migration.skip_tx_time = beacon_data.nw_first_tx_time + NW_BEACON_TO_CLUSTER_TICKS;
	zassert_ok(cluster_nw_beacon_payload_prepare(late, sizeof(late),
						     beacon_data.nw_first_tx_time, &length, NULL));
	migration.skip_tx_time = 0;

	/* Stopping the Network Beacon frees its reservation, and the L2 request channel wins */
	zassert_ok(dect_phy_mac_cluster_beacon_nw_stop());
	zassert_equal(beacon_data.nw_reservation, 0);
	zassert_ok(dect_phy_mac_cluster_beacon_nw_start(1659));
	zassert_equal(beacon_test_items[beacon_test_item_count - 1].sched_config.channel, 1659);
	zassert_not_equal(beacon_data.nw_reservation, 0);
	zassert_ok(dect_phy_mac_cluster_beacon_nw_stop());
	dect_phy_mac_nwb_channel_set(0);
	zassert_ok(dect_phy_mac_cluster_beacon_nw_start(0));
	zassert_equal(beacon_data.nw_reservation, 0, "The cluster channel has no own reservation");
	zassert_equal(beacon_test_items[beacon_test_item_count - 1].sched_config.channel, 1665);
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_equal(beacon_data.nw_reservation, 0);
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_ft, test_full_rach_is_limited_only_when_the_fixed_network_beacon_needs_room)
{
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1665,
		.beacon_interval_ms = 500,
	};
	uint8_t saved_fill = settings.rach.fill_percentage;
	uint8_t saved_length = settings.rach.length_slots;
	uint64_t period = MS_TO_MODEM_TICKS(500);

	dect_common_settings_ref_get()->common.band_nbr = 1;
	dect_phy_mac_nwb_channel_set(1657);
	beacon_test_enable_schedule();

	/* A RACH that leaves room is not limited */
	settings.rach.fill_percentage = 20;
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_equal(beacon_data.nw_fill_percent, 0);
	zassert_not_equal(beacon_data.nw_reservation, 0);
	dect_phy_mac_cluster_beacon_tx_stop();

	/* A full RACH leaves no free frame, so the fill is limited and the Network Beacon fits */
	settings.rach.fill_percentage = 100;
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_true(beacon_data.nw_fill_percent > 0 && beacon_data.nw_fill_percent < 100,
		     "Limited to %u", beacon_data.nw_fill_percent);
	zassert_true(dect_phy_mac_cluster_beacon_nw_running());
	zassert_not_equal(beacon_data.nw_reservation, 0);
	zassert_true(beacon_data.reservation_window.duration < period);
	dect_phy_mac_cluster_beacon_tx_stop();

	/* Without a fixed Network Beacon channel the full RACH stays */
	dect_phy_mac_nwb_channel_set(0);
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_equal(beacon_data.nw_fill_percent, 0);
	dect_phy_mac_cluster_beacon_tx_stop();

	settings.rach.fill_percentage = saved_fill;
	settings.rach.length_slots = saved_length;
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_ft, test_network_beacon_on_a_fixed_channel_announces_the_migration)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint64_t period = MS_TO_MODEM_TICKS(2000);
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint16_t channel;
	size_t length = 0;

	dect_common_settings_ref_get()->common.band_nbr = 1;
	dect_phy_mac_nwb_channel_set(1657);
	beacon_test_enable_schedule();
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));

	uint64_t tx = beacon_data.nw_first_tx_time;
	uint64_t announce = beacon_data.first_tx_frame_time + (
		(tx - beacon_data.first_tx_frame_time) / period + 1) * period;

	/* A decided migration, whose announcing Cluster Beacon is not prepared yet */
	migration.running = true;
	migration.next_channel = 1671;
	migration.decision_tx_time = beacon_data.first_tx_frame_time;
	migration.announce_frame = 0;
	zassert_ok(cluster_nw_beacon_payload_prepare(pdu, sizeof(pdu), tx, &length, NULL));
	(void)nw_beacon_decode(pdu, length, &channel);
	zassert_equal(channel, 1665, "Not announced yet");

	/* The Cluster Beacon that follows is the announcing one, and is still on the old channel */
	migration.announce_frame = announce;
	zassert_ok(cluster_nw_beacon_payload_prepare(pdu, sizeof(pdu), tx, &length, NULL));
	(void)nw_beacon_decode(pdu, length, &channel);
	zassert_equal(channel, 1665, "The announcing Cluster Beacon is on the old channel");

	/* The Cluster Beacon after that one is on the new channel */
	zassert_ok(cluster_nw_beacon_payload_prepare(pdu, sizeof(pdu), tx + period, &length,
						     NULL));
	(void)nw_beacon_decode(pdu, length, &channel);
	zassert_equal(channel, 1671, "The Cluster Beacon after the announcing one moved");

	/* An announce frame of an earlier migration is not used */
	migration.decision_tx_time = announce + period;
	zassert_ok(cluster_nw_beacon_payload_prepare(pdu, sizeof(pdu), tx + 2 * period, &length,
						     NULL));
	(void)nw_beacon_decode(pdu, length, &channel);
	zassert_equal(channel, 1665);

	/* A cancelled migration */
	migration.decision_tx_time = beacon_data.first_tx_frame_time;
	migration.next_channel = 0;
	zassert_ok(cluster_nw_beacon_payload_prepare(pdu, sizeof(pdu), tx + period, &length,
						     NULL));
	(void)nw_beacon_decode(pdu, length, &channel);
	zassert_equal(channel, 1665);

	migration.running = false;
	migration.announce_frame = 0;
	migration.decision_tx_time = 0;
	dect_phy_mac_cluster_beacon_tx_stop();
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_ft, test_received_network_beacons_give_the_next_cluster_beacon)
{
	struct dect_phy_mac_nwb_beacon beacon = {
		.long_rd_id = 7,
		.network_id = 0x12345678,
		.channel = 1657,
		.next_channel = 1665,
		.current_channel = 1669,
		.rx_time = 1000,
		.time_to_next_us = 500000,
		.cluster_period_ms = 1000,
	};
	uint16_t channels[DECT_PHY_MAC_NWB_CHANNELS_MAX];
	uint16_t channel;
	uint64_t time;
	uint32_t peer;
	uint64_t first = 1000 + US_TO_MODEM_TICKS(500000ULL);
	uint64_t period = MS_TO_MODEM_TICKS(1000);

	dect_phy_mac_nwb_clear();
	zassert_false(dect_phy_mac_nwb_target_get(0, 0, 0, &channel, &time, &peer));
	dect_phy_mac_nwb_observe(&beacon, 100);
	zassert_equal(dect_phy_mac_nwb_cluster_channels_get(channels, ARRAY_SIZE(channels), 100),
		      2, "The next and the current channel");
	zassert_equal(channels[0], 1665);
	zassert_equal(channels[1], 1669);

	/* The next one is the first announced Cluster Beacon that is not before the limit */
	zassert_true(dect_phy_mac_nwb_target_get(0, 100, 0, &channel, &time, &peer));
	zassert_equal(channel, 1665);
	zassert_equal(peer, 7);
	zassert_equal(time, first);
	zassert_true(dect_phy_mac_nwb_target_get(first + 1, 100, 0, &channel, &time, &peer));
	zassert_equal(time, first + period, "The Cluster Beacons repeat with the cluster period");
	zassert_true(dect_phy_mac_nwb_target_get(first + 5 * period, 100, 0, &channel, &time,
						 &peer));
	zassert_equal(time, first + 5 * period);

	/* The earliest of several, and one entry per RD */
	beacon.long_rd_id = 8;
	beacon.next_channel = 1673;
	beacon.time_to_next_us = 100000;
	dect_phy_mac_nwb_observe(&beacon, 200);
	zassert_true(dect_phy_mac_nwb_target_get(0, 200, 0, &channel, &time, &peer));
	zassert_equal(peer, 8);
	zassert_equal(channel, 1673);
	beacon.time_to_next_us = 200000;
	dect_phy_mac_nwb_observe(&beacon, 300);
	zassert_equal(dect_phy_mac_nwb_cluster_channels_get(channels, ARRAY_SIZE(channels), 300),
		      3, "1665, 1669 and 1673 once");

	/* A target that was not found is dropped after two tries, and old ones expire */
	dect_phy_mac_nwb_target_failed(8);
	zassert_true(dect_phy_mac_nwb_target_get(0, 300, 0, &channel, &time, &peer));
	zassert_equal(peer, 8);
	dect_phy_mac_nwb_target_failed(8);
	zassert_true(dect_phy_mac_nwb_target_get(0, 300, 0, &channel, &time, &peer));
	zassert_equal(peer, 7);
	zassert_equal(dect_phy_mac_nwb_cluster_channels_get(channels, ARRAY_SIZE(channels),
							    300 + 20000), 0);
	zassert_false(dect_phy_mac_nwb_target_get(0, 300 + 20000, 0, &channel, &time, &peer));
	dect_phy_mac_nwb_clear();
	zassert_equal(dect_phy_mac_nwb_received_count(), 0);
}

ZTEST(harq_ft, test_configured_beacon_encoding_matches_installed_schedule_and_rach)
{
	static const uint32_t periods[] = {0, 500, 1000, 1500, 2000, 4000};
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};

	beacon_data.running = false;
	for (int i = 0; i < ARRAY_SIZE(periods); i++) {
		params.beacon_interval_ms = periods[i];
		uint32_t interval_ms = periods[i] ? periods[i] : 2000;
		uint64_t period = MS_TO_MODEM_TICKS(interval_ms);
		uint8_t validity = dect_phy_mac_cluster_beacon_ra_validity(
			interval_ms, settings.rach.fill_percentage, settings.rach.start_subslot,
			settings.rach.length_slots, settings.rach.response_window_length,
			beacon_data.ra_dect_delay);
		sys_dlist_t sdus;
		bool found_beacon = false;
		bool found_rach = false;

		beacon_test_enable_schedule();
		zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
		for (int n = 0; n < 2; n++) {
			zassert_equal(beacon_test_items[n].sched_config.interval_mdm_ticks, period);
		}
		int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
			DECT_PHY_MAC_HEADER_TYPE_BEACON);

		sys_dlist_init(&sdus);
		zassert_true(dect_phy_mac_pdu_sdus_decode(
			beacon_test_payload + header_len,
			beacon_data.encoded_cluster_beacon_pdu_len - header_len, &sdus));
		while (!sys_dlist_is_empty(&sdus)) {
			dect_phy_mac_sdu_t *sdu = CONTAINER_OF(
				sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

			if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON) {
				zassert_equal(dect_phy_mac_pdu_cluster_beacon_period_in_ms(
					sdu->message.cluster_beacon.cluster_beacon_period),
					interval_ms);
				found_beacon = true;
			} else if (sdu->message_type ==
				   DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE) {
				zassert_equal(sdu->message.rach_ie.validity, validity);
				zassert_equal(sdu->message.rach_ie.system_frame_number, 1);
				zassert_equal(sdu->message.rach_ie.repetition,
					      settings.rach.repetition);
				found_rach = true;
			}
			dect_phy_mac_mem_free(sdu);
		}
		zassert_true(found_beacon);
		zassert_true(found_rach);
		zassert_equal(beacon_test_item_count, 4,
			      "Cluster TX, LMS, one RA RX item for all occasions, Network Beacon");
		struct dect_phy_api_scheduler_list_item *nw_item = &beacon_test_items[3];
		/* The Network Beacon period is a multiple of the cluster period (2000 ms) */
		uint32_t nw_period_ms = interval_ms == 1500 ? 1500 : MAX(interval_ms, 2000);
		dect_phy_mac_nw_beacon_period_t nw_code =
			nw_period_ms == 1500 ? DECT_PHY_MAC_NW_BEACON_PERIOD_1500MS :
			nw_period_ms == 2000 ? DECT_PHY_MAC_NW_BEACON_PERIOD_2000MS :
					       DECT_PHY_MAC_NW_BEACON_PERIOD_4000MS;

		zassert_equal(nw_item->phy_op_handle, DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
		zassert_equal(nw_item->priority, DECT_PRIORITY1_TX);
		zassert_equal(nw_item->sched_config.interval_mdm_ticks,
			      MS_TO_MODEM_TICKS(nw_period_ms));
		zassert_equal(nw_item->sched_config.frame_time, beacon_data.first_tx_frame_time -
			      DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
			      "The Network Beacon is in the frame before the Cluster Beacon");
		zassert_equal(nw_item->sched_config.start_slot, NW_BEACON_START_SLOT);
		zassert_equal(nw_item->sched_config.channel, 1665);
		zassert_equal(nw_item->sched_config.length_slots, beacon_data.nw_scheduled_slots);
		zassert_equal(nw_item->sched_config.radio_reservation, beacon_data.reservation);
		zassert_not_null(nw_item->sched_config.tx.cb_payload_prepare);
		zassert_true(NW_BEACON_START_SLOT + beacon_data.nw_scheduled_slots +
			     NW_BEACON_GUARD_SLOTS <= DECT_RADIO_FRAME_SLOT_COUNT);
		sys_dlist_init(&sdus);
		zassert_true(dect_phy_mac_pdu_sdus_decode(
			beacon_test_payloads[1] + header_len,
			nw_item->sched_config.tx.encoded_payload_pdu_size - header_len, &sdus));
		bool found_nw = false;

		while (!sys_dlist_is_empty(&sdus)) {
			dect_phy_mac_sdu_t *sdu = CONTAINER_OF(
				sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

			if (sdu->message_type == DECT_PHY_MAC_MESSAGE_NETWORK_BEACON) {
				const dect_phy_mac_network_beacon_t *nw =
					&sdu->message.network_beacon;

				zassert_equal(nw->network_period, nw_code);
				zassert_equal(dect_phy_mac_pdu_cluster_beacon_period_in_ms(
					nw->cluster_period), interval_ms);
				zassert_equal(nw->next_channel, 1665);
				zassert_false(nw->current_channel_present);
				zassert_equal(nw->channel_count, 0);
				zassert_equal(nw->time_to_next, 8333);
				found_nw = true;
			}
			dect_phy_mac_mem_free(sdu);
		}
		zassert_true(found_nw);
		/* The payload of an occurrence is built when it goes to the modem */
		uint8_t late[DECT_DATA_MAX_LEN];
		size_t late_length = 0;
		uint64_t nw_start = beacon_data.nw_first_tx_time;

		zassert_equal(cluster_nw_beacon_payload_prepare(late, sizeof(late), nw_start,
								 &late_length, NULL), 0);
		zassert_equal(late_length, nw_item->sched_config.tx.encoded_payload_pdu_size);
		zassert_equal(cluster_nw_beacon_payload_prepare(late, sizeof(late), nw_start - 1,
								 &late_length, NULL), -ESHUTDOWN);
		migration.skip_tx_time = nw_start + NW_BEACON_TO_CLUSTER_TICKS;
		zassert_equal(cluster_nw_beacon_payload_prepare(late, sizeof(late), nw_start,
								 &late_length, NULL), -ENODATA,
			      "No Network Beacon before a skipped Cluster Beacon");
		migration.skip_tx_time = 0;
		struct dect_phy_api_scheduler_list_item *rach = &beacon_test_items[2];
		struct dect_phy_api_scheduler_list_item_config *last = &rach->sched_config;
		uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

		zassert_equal(rach->priority, DECT_PRIORITY2_RX);
		zassert_equal(rach->phy_op_handle, DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
		zassert_true(last->phy_op_handle_range_used);
		zassert_equal(last->phy_op_handle_range_start,
			      DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
		zassert_equal(last->phy_op_handle_range_end,
			      CLUSTER_RA_RX_HANDLE_LAST);
		zassert_equal(last->frame_time,
			      beacon_data.first_tx_frame_time + frame - DECT_PHY_MAC_RA_RX_LEAD_IN);
		zassert_not_null(last->cb_rx_duration_get);
		{
			uint32_t rx_duration = last->cb_rx_duration_get(rach->phy_op_handle,
									 last->frame_time);

			zassert_equal(last->frame_time + last->start_slot *
				      DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS + rx_duration,
				      dect_phy_mac_cluster_beacon_ra_end_get(
					      beacon_data.first_tx_frame_time + frame, NULL),
				      "RX lead-in keeps the RA end");
		}
		zassert_equal(last->interval_mdm_ticks, 2 * frame);
		zassert_equal(last->interval_period_start, last->frame_time);
		zassert_equal(last->interval_period_mdm_ticks, period);
		zassert_equal(last->interval_window_mdm_ticks, validity * frame);
		zassert_equal(last->radio_reservation, beacon_data.reservation);
		zassert_true(last->frame_time + last->interval_window_mdm_ticks + frame <
			     beacon_data.first_tx_frame_time + period);
		dect_phy_mac_association_req_t request = {0};

		dect_phy_mac_cluster_beacon_association_fields_get(
			beacon_data.first_tx_frame_time - MS_TO_MODEM_TICKS(10), &request);
		zassert_equal(request.time_to_next, 10000);
		dect_phy_mac_cluster_beacon_association_fields_get(
			beacon_data.first_tx_frame_time, &request);
		zassert_equal(request.time_to_next, interval_ms * 1000);
		dect_phy_mac_cluster_beacon_association_fields_get(
			beacon_data.first_tx_frame_time + MS_TO_MODEM_TICKS(123), &request);
		zassert_true(request.ft_mode_bit);
		zassert_equal(dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			request.cluster_beacon_period), interval_ms);
		zassert_equal(request.time_to_next, (interval_ms - 123) * 1000);
		zassert_equal(request.nw_beacon_period, nw_code, "The Network Beacon period");
		dect_phy_mac_cluster_beacon_update();
		zassert_equal(beacon_data.next_sfn,
			      (uint8_t)(interval_ms / DECT_RADIO_FRAME_DURATION_MS));
		dect_phy_mac_cluster_beacon_tx_stop();
	}
}

ZTEST(harq_ft, test_beacon_and_cluster_power_are_encoded_separately)
{
	static const struct {
		int8_t beacon_dbm;
		int8_t cluster_dbm;
		bool power_field;
	} cases[] = {
		{10, 13, true},
		{-12, -12, true},
		{-20, -20, false},
	};

	for (int i = 0; i < ARRAY_SIZE(cases); i++) {
		struct dect_phy_mac_beacon_start_params params = {
			.beacon_channel = 1665,
			.tx_power_dbm = cases[i].beacon_dbm,
			.cluster_max_tx_power_dbm = cases[i].cluster_dbm,
		};
		uint8_t data[DECT_DATA_MAX_LEN];
		uint8_t *end = data;
		union nrf_modem_dect_phy_hdr phy;
		const struct dect_phy_header_type1_format0_t *header = (const void *)&phy.type_1;
		sys_dlist_t sdus;
		bool found = false;
		int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
			DECT_PHY_MAC_HEADER_TYPE_BEACON);

		zassert_true(dect_phy_mac_cluster_beacon_encode(&params, true, &end, &phy) >= 0);
		zassert_equal(header->transmit_power,
			      dect_common_utils_dbm_to_phy_tx_power(cases[i].beacon_dbm));
		sys_dlist_init(&sdus);
		zassert_true(dect_phy_mac_pdu_sdus_decode(data + header_len,
							  end - data - header_len, &sdus));
		while (!sys_dlist_is_empty(&sdus)) {
			dect_phy_mac_sdu_t *sdu = CONTAINER_OF(
				sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

			if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON) {
				found = true;
				zassert_equal(sdu->message.cluster_beacon.tx_pwr_bit,
					      cases[i].power_field);
				if (cases[i].power_field) {
					zassert_equal(sdu->message.cluster_beacon.max_phy_tx_power,
						dect_common_utils_dbm_to_phy_tx_power(
							cases[i].cluster_dbm));
				}
			}
			dect_phy_mac_mem_free(sdu);
		}
		zassert_true(found);
	}
}

ZTEST(harq_ft, test_beacon_invalid_period_is_rejected_without_state_changes)
{
	static const uint32_t invalid[] = {1, 100, 501, 8000, 16000, 32000, UINT32_MAX};
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};

	beacon_test_enable_schedule();
	beacon_data.first_tx_frame_time = 123;
	for (int i = 0; i < ARRAY_SIZE(invalid); i++) {
		params.beacon_interval_ms = invalid[i];
		zassert_equal(dect_phy_mac_cluster_beacon_tx_start(&params), -EINVAL);
		zassert_true(beacon_data.running);
		zassert_equal(beacon_data.first_tx_frame_time, 123);
		zassert_equal(beacon_test_item_count, 0);
	}
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start(NULL), -EINVAL);
}

ZTEST(harq_ft, test_root_ft_schedule_binds_every_periodic_operation_and_pins_stop_drain)
{
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1665, .beacon_interval_ms = 500,
	};
	dect_phy_mac_radio_token_t accepted;

	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_not_equal(beacon_data.reservation, 0);
	for (int i = 0; i < beacon_test_item_count; i++) {
		struct dect_phy_api_scheduler_list_item_config *conf =
			&beacon_test_items[i].sched_config;

		zassert_equal(conf->radio_reservation, beacon_data.reservation);
		if (beacon_test_items[i].phy_op_handle ==
		    DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START) {
			zassert_not_null(conf->cb_radio_prepare);
			zassert_not_null(conf->cb_radio_retire);
			zassert_not_equal(conf->cb_radio_prepare, dect_phy_mac_radio_prepare);
			zassert_not_equal(conf->cb_radio_retire, dect_phy_mac_radio_retire);
		} else {
			zassert_equal(conf->cb_radio_prepare, dect_phy_mac_radio_prepare);
			zassert_equal(conf->cb_radio_retire, dect_phy_mac_radio_retire);
		}
	}
	struct dect_phy_api_scheduler_list_item_config *rach =
		&beacon_test_items[2].sched_config;

	zassert_ok(rach->cb_radio_prepare(beacon_data.reservation,
		beacon_test_items[2].phy_op_handle, rach->frame_time,
		DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, params.beacon_channel, &accepted));
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start(&params), -EINVAL);
	rach->cb_radio_retire(accepted);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	/* tx_stop releases the reservation cookie; complete it if cancel is still pending */
	{
		int ret = dect_phy_mac_radio_complete(accepted);

		zassert_true(ret == 0 || ret == -ENOENT);
	}
}

ZTEST(harq_ft, test_root_ft_ra_response_submits_at_request_and_retires_unique_token)
{
	root_test_ownership();
	uint64_t rx_start = MS_TO_MODEM_TICKS(109);
	dect_phy_mac_radio_token_t accepted = owned_rx(
		DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START, rx_start);
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = rx_start, .rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	struct nrf_modem_dect_phy_tx_params tx = direct_response();

	tx.start_time = rx_start + MS_TO_MODEM_TICKS(1);
	dect_app_modem_time_now_fake.return_val = rx_start + US_TO_MODEM_TICKS(100);
	zassert_equal(dect_common_settings_mac_device_type_get(),
		      DECT_PHY_MAC_DEVICE_TYPE_FT);
	zassert_ok(dect_phy_mac_cluster_beacon_ra_resp_tx(&pdc, &tx));
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, 1);
	zassert_true(DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(ra_resp_tx.tx_op.handle));
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	struct dect_phy_common_op_completed_params completed = {
		.handle = ra_resp_tx.tx_op.handle, .status = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED,
		.time = tx.start_time,
	};

	dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
	dect_phy_mac_radio_retire(accepted);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
}

ZTEST(harq_ft, test_cluster_pause_pins_accepted_work_and_resume_preserves_children)
{
	struct dect_phy_mac_beacon_start_params saved;

	owned_cluster();
	beacon_data.start_params.beacon_interval_ms = 1000;
	beacon_data.next_sfn = 42;
	beacon_data.tx_seq_nbr = 13;
	dect_phy_mac_radio_token_t accepted = owned_rx(
		DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START, MS_TO_MODEM_TICKS(110));

	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	zassert_false(beacon_data.running);
	zassert_equal(saved.beacon_interval_ms, 1000);
	zassert_equal(saved.beacon_channel, 1334);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	zassert_true(dect_phy_mac_cluster_beacon_direct_active());
	zassert_equal(dect_phy_mac_cluster_beacon_resume(), -EAGAIN);
	zassert_equal(dect_phy_mac_cluster_beacon_pause(&saved), -EALREADY);
	dect_phy_mac_radio_retire(accepted);
	zassert_false(dect_phy_mac_cluster_beacon_direct_active());
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_resume());
	zassert_true(beacon_data.running);
	zassert_equal(beacon_data.start_params.beacon_interval_ms, 1000);
	zassert_equal(beacon_data.next_sfn, 42);
	zassert_equal(beacon_data.tx_seq_nbr, 13);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	zassert_equal(dect_phy_mac_cluster_beacon_resume(), -EALREADY);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_pt_ft_shorter_cluster_period_admits_around_longer_parent_period)
{
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(1000),
		.duration = MS_TO_MODEM_TICKS(10),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1665,
	};
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1673,
		.beacon_interval_ms = 500,
	};

	zassert_ok(dect_phy_mac_radio_reserve(&parent, &token));
	radio_tokens[radio_token_count++] = token;
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_not_equal(beacon_data.first_tx_frame_time, MS_TO_MODEM_TICKS(1000));
	zassert_equal(beacon_test_items[1].sched_config.interval_mdm_ticks,
		      MS_TO_MODEM_TICKS(500));
	zassert_not_equal(beacon_data.reservation, 0);
	dect_phy_mac_cluster_beacon_tx_stop();
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
}

static struct dect_phy_mac_radio_window tracking_window;

static bool tracking_window_get(struct dect_phy_mac_radio_window *window)
{
	*window = tracking_window;
	return true;
}

ZTEST(harq_ft, test_pt_ft_cluster_is_centered_between_parent_tracking_windows)
{
	uint64_t period = MS_TO_MODEM_TICKS(2000);
	uint64_t margin = US_TO_MODEM_TICKS(485);
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1673,
		.beacon_interval_ms = 2000,
	};
	struct dect_phy_mac_beacon_start_params saved;
	dect_phy_mac_radio_token_t token;

	tracking_window = (struct dect_phy_mac_radio_window){
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(3000),
		.duration = MS_TO_MODEM_TICKS(6),
		.period = period,
		.before = US_TO_MODEM_TICKS(300),
		.after = US_TO_MODEM_TICKS(300),
		.channel = 1665,
	};
	zassert_ok(dect_phy_mac_radio_reserve(&tracking_window, &token));
	radio_tokens[radio_token_count++] = token;
	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = margin;
	dect_phy_mac_nbr_bg_scan_tracking_window_get_fake.custom_fake = tracking_window_get;
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(1234);
	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));

	uint64_t own_start = (beacon_data.reservation_window.start - margin) % period;
	uint64_t own_length = beacon_data.reservation_window.duration + 2 * margin;

	/* The relay limits its RACH fill to a share of the free time between parent windows */
	zassert_true(beacon_data.relay_fill_percent > 0 &&
		     beacon_data.relay_fill_percent < settings.rach.fill_percentage);
	zassert_equal(beacon_data.reservation_window.duration,
		      dect_phy_mac_cluster_beacon_radio_duration(
			      2000, settings.rach.start_subslot, settings.rach.length_slots,
			      settings.rach.response_window_length, false,
			      beacon_data.relay_fill_percent));
	uint64_t parent_start = (tracking_window.start - tracking_window.before) % period;
	uint64_t parent_end = parent_start + tracking_window.duration + tracking_window.before +
			      tracking_window.after;
	uint64_t gap_after_parent = (own_start + period - parent_end) % period;
	uint64_t gap_before_parent = (parent_start + 2 * period - own_start - own_length) %
				     period;

	zassert_true(gap_after_parent > MS_TO_MODEM_TICKS(400));
	zassert_true(gap_before_parent > MS_TO_MODEM_TICKS(400));
	zassert_true(gap_before_parent - gap_after_parent <= 1,
		     "Gaps %llu and %llu are not centered", gap_after_parent, gap_before_parent);
	zassert_equal(beacon_data.first_tx_frame_time,
		      beacon_data.reservation_window.start +
			      2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);
	zassert_true(beacon_data.first_tx_frame_time >= MS_TO_MODEM_TICKS(2234));

	/* Resume keeps the phase of the children even when the parent has drifted. */
	uint64_t phase = beacon_data.first_tx_frame_time % period;

	tracking_window.start += MS_TO_MODEM_TICKS(10);
	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_resume());
	zassert_equal(beacon_data.first_tx_frame_time % period, phase);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_pt_ft_relay_fits_cluster_under_parent_with_same_period)
{
	uint64_t period = MS_TO_MODEM_TICKS(500);
	uint64_t margin = US_TO_MODEM_TICKS(485);
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1673,
		.beacon_interval_ms = 500,
	};
	dect_phy_mac_radio_token_t token;

	tracking_window = (struct dect_phy_mac_radio_window){
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(3000),
		.duration = MS_TO_MODEM_TICKS(6),
		.period = period,
		.before = US_TO_MODEM_TICKS(300),
		.after = US_TO_MODEM_TICKS(300),
		.channel = 1665,
	};
	zassert_ok(dect_phy_mac_radio_reserve(&tracking_window, &token));
	radio_tokens[radio_token_count++] = token;
	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = margin;
	dect_phy_mac_nbr_bg_scan_tracking_window_get_fake.custom_fake = tracking_window_get;
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(1234);
	beacon_data.running = false;
	beacon_test_enable_schedule();

	/* The throughput profile fill of the whole period does not fit next to the parent */
	uint8_t saved_fill = settings.rach.fill_percentage;

	settings.rach.fill_percentage = 100;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	settings.rach.fill_percentage = saved_fill;
	zassert_true(beacon_data.relay_fill_percent > 0 &&
		     beacon_data.relay_fill_percent < 100);
	zassert_equal(beacon_data.last_rach_ie.validity,
		      dect_phy_mac_cluster_beacon_ra_validity(
			      500, beacon_data.relay_fill_percent, settings.rach.start_subslot,
			      settings.rach.length_slots, settings.rach.response_window_length,
			      false));
	dect_phy_mac_cluster_beacon_tx_stop();
}

static uint64_t parent_ra_start;
static uint64_t parent_ra_length;

static bool parent_ra_block_get(uint64_t *start, uint64_t *length)
{
	*start = parent_ra_start;
	*length = parent_ra_length;
	return true;
}

/* Whether the own cluster reservation of the relay overlaps the parent resource in the period */
static bool relay_cluster_overlaps_parent_ra(uint64_t period, uint64_t margin)
{
	uint64_t own_start = (beacon_data.reservation_window.start - margin) % period;
	uint64_t own_length = beacon_data.reservation_window.duration + 2 * margin;
	uint64_t ra_start = parent_ra_start % period;

	/* Offset of the parent resource from the start of the own cluster, both ways around */
	uint64_t ra_after_own = (ra_start + period - own_start) % period;
	uint64_t own_after_ra = (own_start + period - ra_start) % period;

	return ra_after_own < own_length || own_after_ra < parent_ra_length;
}

static void relay_under_relay_parent_start(bool parent_ra_known)
{
	uint64_t period = MS_TO_MODEM_TICKS(500);
	uint64_t margin = US_TO_MODEM_TICKS(485);
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1673,
		.beacon_interval_ms = 500,
	};
	dect_phy_mac_radio_token_t token;

	tracking_window = (struct dect_phy_mac_radio_window){
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(3000),
		.duration = MS_TO_MODEM_TICKS(6),
		.period = period,
		.before = US_TO_MODEM_TICKS(300),
		.after = US_TO_MODEM_TICKS(300),
		.channel = 1665,
	};
	/* The parent RA resource starts one frame after its beacon and lasts 21 frames of 50 */
	parent_ra_start = tracking_window.start + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	parent_ra_length = 21 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	zassert_ok(dect_phy_mac_radio_reserve(&tracking_window, &token));
	radio_tokens[radio_token_count++] = token;
	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = US_TO_MODEM_TICKS(200);
	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = margin;
	dect_phy_mac_nbr_bg_scan_tracking_window_get_fake.custom_fake = tracking_window_get;
	if (parent_ra_known) {
		dect_phy_mac_nbr_bg_scan_parent_ra_block_get_fake.custom_fake =
			parent_ra_block_get;
	}
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(1234);
	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
}

static bool relay_under_relay_parent(bool parent_ra_known)
{
	bool overlaps;

	relay_under_relay_parent_start(parent_ra_known);
	overlaps = relay_cluster_overlaps_parent_ra(MS_TO_MODEM_TICKS(500), US_TO_MODEM_TICKS(485));
	dect_phy_mac_cluster_beacon_tx_stop();
	return overlaps;
}

ZTEST(harq_ft, test_pt_ft_cluster_stays_clear_of_the_parent_ra_resource)
{
	/* Without the parent resource the cluster is placed only by the tracking window and
	 * lands on the resource, where the relay needs its own upstream exchanges.
	 */
	zassert_true(relay_under_relay_parent(false));
}

ZTEST(harq_ft, test_pt_ft_cluster_is_placed_outside_the_parent_ra_resource)
{
	zassert_false(relay_under_relay_parent(true));
	zassert_true(beacon_data.relay_fill_percent > 0);
}

#define SHIFT_FAKE dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range_fake

/* The items of a cluster that follows its parent: the LMS, the beacon, the RA windows and the
 * Network Beacon (whether on the cluster channel or a fixed channel).
 */
static int follow_item_groups(void)
{
	return beacon_data.nw_scheduled_slots ? 4 : 3;
}

ZTEST(harq_ft, test_pt_ft_cluster_follows_the_parent_drift_in_bounded_steps)
{
	uint64_t window_start;
	uint64_t first;

	relay_under_relay_parent_start(true);
	window_start = beacon_data.reservation_window.start;
	first = beacon_data.first_tx_frame_time;

	/* A drift below the threshold only accumulates. */
	dect_phy_mac_cluster_beacon_relay_follow(US_TO_MODEM_TICKS(5));
	dect_phy_mac_cluster_beacon_relay_follow(US_TO_MODEM_TICKS(5));
	zassert_equal(cluster_follow.pending, 2 * US_TO_MODEM_TICKS(5));
	cluster_relay_follow_worker(NULL);
	zassert_equal(SHIFT_FAKE.call_count, 0);
	zassert_equal(beacon_data.reservation_window.start, window_start);

	/* A larger drift moves the cluster by one bounded step. */
	cluster_follow.pending = US_TO_MODEM_TICKS(80);
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start,
		      window_start + US_TO_MODEM_TICKS(25));
	zassert_equal(beacon_data.first_tx_frame_time, first + US_TO_MODEM_TICKS(25));
	zassert_equal(cluster_follow.pending, US_TO_MODEM_TICKS(55));
	zassert_equal(cluster_follow.steps, 1);
	zassert_equal(cluster_follow.total, US_TO_MODEM_TICKS(25));
	/* The check and then the move of each group of items */
	zassert_equal(SHIFT_FAKE.call_count, 2 * follow_item_groups());
	zassert_equal(SHIFT_FAKE.arg0_history[0], DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE);
	zassert_equal(SHIFT_FAKE.arg0_history[1], DECT_PHY_MAC_BEACON_TX_HANDLE);
	zassert_equal(SHIFT_FAKE.arg0_history[2], DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
	zassert_false(SHIFT_FAKE.arg4_history[2]);
	zassert_equal(SHIFT_FAKE.arg2_history[2 * follow_item_groups() - 1],
		      US_TO_MODEM_TICKS(25));
	zassert_true(SHIFT_FAKE.arg4_history[2 * follow_item_groups() - 1]);
	zassert_true(SHIFT_FAKE.arg3_history[2 * follow_item_groups() - 1] >
		     dect_app_modem_time_now_fake.return_val);

	/* A drift in the other direction moves the cluster earlier. */
	cluster_follow.pending = -US_TO_MODEM_TICKS(20);
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start,
		      window_start + US_TO_MODEM_TICKS(25) - US_TO_MODEM_TICKS(20));
	zassert_equal(cluster_follow.pending, 0);
	zassert_equal(cluster_follow.steps, 2);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_pt_ft_cluster_waits_with_the_follow_when_an_item_is_near_the_modem)
{
	uint64_t window_start;

	relay_under_relay_parent_start(true);
	window_start = beacon_data.reservation_window.start;
	SHIFT_FAKE.return_val = -EBUSY;
	cluster_follow.pending = US_TO_MODEM_TICKS(25);
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start, window_start);
	zassert_equal(cluster_follow.pending, US_TO_MODEM_TICKS(25), "The drift is kept");
	zassert_equal(cluster_follow.blocked, 1);
	zassert_equal(cluster_follow.steps, 0);

	SHIFT_FAKE.return_val = 0;
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start,
		      window_start + US_TO_MODEM_TICKS(25));
	zassert_equal(cluster_follow.pending, 0);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_pt_ft_cluster_does_not_follow_over_a_parent_tracking_conflict)
{
	uint64_t window_start;
	struct dect_phy_mac_radio_window blocker;
	dect_phy_mac_radio_token_t token;

	relay_under_relay_parent_start(true);
	window_start = beacon_data.reservation_window.start;
	/* Another owner right after the own envelope: a move later would overlap it. */
	blocker = (struct dect_phy_mac_radio_window){
		.owner = {.role = DECT_PHY_MAC_RADIO_DISCOVERY, .link_id = 7, .generation = 1},
		.start = window_start + beacon_data.reservation_window.duration +
			 beacon_data.reservation_window.after + US_TO_MODEM_TICKS(10),
		.duration = MS_TO_MODEM_TICKS(1),
		.period = beacon_data.reservation_window.period,
		.channel = beacon_data.reservation_window.channel,
	};
	zassert_ok(dect_phy_mac_radio_reserve(&blocker, &token));
	radio_tokens[radio_token_count++] = token;
	cluster_follow.pending = US_TO_MODEM_TICKS(25);
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start, window_start);
	zassert_equal(cluster_follow.blocked, 1);
	zassert_equal(cluster_follow.pending, US_TO_MODEM_TICKS(25));
	/* The check passed but the reservation did not move: no item was shifted. */
	zassert_equal(SHIFT_FAKE.call_count, follow_item_groups());
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_pt_ft_fixed_nw_beacon_follows_parent_drift)
{
	uint64_t cluster_start;
	uint64_t nw_start;
	uint64_t nw_first;
	struct dect_phy_mac_radio_window blocker;
	dect_phy_mac_radio_token_t token;

	dect_common_settings_ref_get()->common.band_nbr = 1;
	dect_phy_mac_nwb_channel_set(1657);
	relay_under_relay_parent_start(true);
	zassert_not_equal(beacon_data.nw_reservation, 0);
	zassert_equal(beacon_data.nw_channel, 1657);
	cluster_start = beacon_data.reservation_window.start;
	nw_start = beacon_data.nw_window.start;
	nw_first = beacon_data.nw_first_tx_time;

	/* Negative drift moves cluster and fixed-channel Network Beacon together. */
	cluster_follow.pending = -US_TO_MODEM_TICKS(25);
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start,
		      cluster_start - US_TO_MODEM_TICKS(25));
	zassert_equal(beacon_data.nw_window.start, nw_start - US_TO_MODEM_TICKS(25));
	zassert_equal(beacon_data.nw_first_tx_time, nw_first - US_TO_MODEM_TICKS(25));
	zassert_equal(cluster_follow.steps, 1);
	zassert_equal(SHIFT_FAKE.call_count, 2 * follow_item_groups());
	zassert_equal(SHIFT_FAKE.arg0_history[3], DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	zassert_equal(SHIFT_FAKE.arg0_history[7], DECT_PHY_MAC_BEACON_NW_TX_HANDLE);
	zassert_true(SHIFT_FAKE.arg4_history[7]);

	/* A conflict on the Network Beacon reservation rolls back the cluster replan too. */
	cluster_start = beacon_data.reservation_window.start;
	nw_start = beacon_data.nw_window.start;
	nw_first = beacon_data.nw_first_tx_time;
	blocker = (struct dect_phy_mac_radio_window){
		.owner = {.role = DECT_PHY_MAC_RADIO_DISCOVERY, .link_id = 8, .generation = 1},
		.start = nw_start + beacon_data.nw_window.duration +
			 beacon_data.nw_window.after + US_TO_MODEM_TICKS(10),
		.duration = MS_TO_MODEM_TICKS(1),
		.period = beacon_data.nw_window.period,
		.channel = beacon_data.nw_window.channel,
	};
	zassert_ok(dect_phy_mac_radio_reserve(&blocker, &token));
	radio_tokens[radio_token_count++] = token;
	cluster_follow.pending = US_TO_MODEM_TICKS(25);
	cluster_relay_follow_worker(NULL);
	zassert_equal(beacon_data.reservation_window.start, cluster_start);
	zassert_equal(beacon_data.nw_window.start, nw_start);
	zassert_equal(beacon_data.nw_first_tx_time, nw_first);
	zassert_equal(cluster_follow.blocked, 1);
	zassert_equal(cluster_follow.pending, US_TO_MODEM_TICKS(25));

	dect_phy_mac_cluster_beacon_tx_stop();
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_ft, test_all_matched_periods_encode_real_rach_and_admit_root_and_relay_schedules)
{
	static const uint32_t periods[] = {500, 1000, 1500, 2000, 4000};
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};

	beacon_data.running = false;
	for (int i = 0; i < ARRAY_SIZE(periods); i++) {
		params.beacon_interval_ms = periods[i];
		dect_common_settings_mac_device_type_get_fake.return_val =
			DECT_PHY_MAC_DEVICE_TYPE_FT;
		beacon_test_enable_schedule();
		zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
		uint64_t root_start = beacon_data.first_tx_frame_time;
		uint8_t validity = beacon_data.last_rach_ie.validity;

		zassert_equal(validity, periods[i] / 20);
		zassert_equal(beacon_data.last_rach_ie.start_subslot, 12);
		zassert_equal(beacon_data.last_rach_ie.length,
			      DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS);
		zassert_equal(beacon_data.last_rach_ie.repetition, 2);
		dect_phy_mac_cluster_beacon_tx_stop();
		struct dect_phy_mac_radio_window tracking = {
			.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42,
				  .generation = i + 1},
			.start = root_start - MS_TO_MODEM_TICKS(20),
			.duration = MS_TO_MODEM_TICKS(30),
			.period = MS_TO_MODEM_TICKS(periods[i]),
			.channel = 1665,
		};
		dect_phy_mac_radio_token_t token;

		zassert_ok(dect_phy_mac_radio_reserve(&tracking, &token));
		dect_common_settings_mac_device_type_get_fake.return_val =
			DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
		beacon_test_enable_schedule();
		params.beacon_channel = 1673;
		zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
		zassert_equal(beacon_data.last_rach_ie.validity, validity);
		zassert_true(dect_phy_mac_client_parent_service_check_fake.call_count > 0);
		printk("Matched %u ms root/relay schedules admitted: root %llu, relay %llu, "
		       "RACH %u frames, envelope %llu ticks\n",
		       periods[i], root_start, beacon_data.first_tx_frame_time, validity,
		       dect_phy_mac_cluster_beacon_radio_duration(
			       periods[i], settings.rach.start_subslot, settings.rach.length_slots,
			       settings.rach.response_window_length, false,
			       settings.rach.fill_percentage));
		dect_phy_mac_cluster_beacon_tx_stop();
		zassert_ok(dect_phy_mac_radio_cancel(token));
		params.beacon_channel = 1665;
	}
}

/* nRF9151 modem latency info: RX stop_to_rf_off, and TX idle_to_active plus the
 * scheduled_operation_startup of low latency and low latency with standby radio modes.
 */
#define TEST_MDM_RX_STOP_TICKS		     14169
#define TEST_MDM_LL_TX_STARTUP_TICKS	     29030
#define TEST_MDM_LL_STANDBY_TX_STARTUP_TICKS (87782 + 29030)

ZTEST(harq_ft, test_radio_mode_latency_selects_delayed_ra_response)
{
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1665,
		.beacon_interval_ms = 2000,
	};
	uint64_t normal_duration;

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_FT;
	dect_phy_ctrl_modem_latency_rx_stop_get_fake.return_val = TEST_MDM_RX_STOP_TICKS;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val =
		TEST_MDM_LL_TX_STARTUP_TICKS;
	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_false(beacon_data.last_rach_ie.dect_delay);
	normal_duration = beacon_data.reservation_window.duration;
	dect_phy_mac_cluster_beacon_tx_stop();

	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val =
		TEST_MDM_LL_STANDBY_TX_STARTUP_TICKS;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_true(beacon_data.last_rach_ie.dect_delay);
	zassert_equal(beacon_data.reservation_window.duration - normal_duration,
		      DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAYED_WIN_START -
			      DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN_START_SUBSLOTS *
				      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	dect_phy_mac_cluster_beacon_tx_stop();

	/* Low latency does not fit a short normal response window either */
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val =
		TEST_MDM_LL_TX_STARTUP_TICKS;
	settings.rach.response_window_length = 7;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	zassert_true(beacon_data.last_rach_ie.dect_delay);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_pause_rejects_untracked_ft_schedule)
{
	struct dect_phy_mac_beacon_start_params saved;

	zassert_equal(dect_phy_mac_cluster_beacon_pause(NULL), -EINVAL);
	zassert_equal(dect_phy_mac_cluster_beacon_pause(&saved), -ENOTSUP);
	zassert_true(beacon_data.running);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

ZTEST(harq_ft, test_cluster_resume_rephases_around_conflicting_restarted_parent)
{
	struct dect_phy_mac_beacon_start_params saved;
	uint64_t old_first = 34668479ULL;
	struct dect_phy_mac_radio_window parent = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = old_first + MS_TO_MODEM_TICKS(100),
		.duration = MS_TO_MODEM_TICKS(10),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1665,
	};
	dect_phy_mac_radio_token_t token;

	owned_cluster();
	beacon_data.start_params.beacon_interval_ms = 2000;
	beacon_data.first_tx_frame_time = old_first;
	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	zassert_ok(dect_phy_mac_radio_reserve(&parent, &token));
	radio_tokens[radio_token_count++] = token;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_resume());
	zassert_not_equal(beacon_data.first_tx_frame_time % parent.period,
			  old_first % parent.period);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	dect_phy_mac_radio_token_t accepted;

	zassert_ok(dect_phy_mac_radio_prepare(token, 99, parent.start, parent.duration,
					      parent.channel, &accepted));
	dect_phy_mac_radio_retire(accepted);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_resume_keeps_old_phase_when_parent_does_not_conflict)
{
	struct dect_phy_mac_beacon_start_params saved;
	uint64_t old_first = MS_TO_MODEM_TICKS(1230);

	owned_cluster();
	beacon_data.first_tx_frame_time = old_first;
	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_resume());
	zassert_equal(beacon_data.first_tx_frame_time % MS_TO_MODEM_TICKS(2000),
		      old_first % MS_TO_MODEM_TICKS(2000));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_failed_resume_keeps_children_and_explicit_stop_abandons_pause)
{
	struct dect_phy_mac_beacon_start_params saved;

	owned_cluster();
	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.return_val = NULL;
	zassert_equal(dect_phy_mac_cluster_beacon_resume(), -ENOMEM);
	zassert_true(cluster_paused);
	zassert_false(beacon_data.running);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(2));
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_equal(dect_phy_mac_cluster_beacon_resume(), -EALREADY);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

ZTEST(harq_ft, test_ft_phase_cache_requires_same_period_and_monotonic_start_time)
{
	uint64_t start;

	ft_beacon_phase.valid = true;
	ft_beacon_phase.network = settings.common.network_id;
	ft_beacon_phase.local = settings.common.transmitter_id;
	ft_beacon_phase.channel = 1665;
	ft_beacon_phase.interval_ms = 2000;
	ft_beacon_phase.phase = MS_TO_MODEM_TICKS(123);
	beacon_data.start_params.beacon_interval_ms = 500;
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(
		MS_TO_MODEM_TICKS(500), 1665, &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(1500));
	beacon_data.start_params.beacon_interval_ms = 2000;
	ft_beacon_phase.start_time = MS_TO_MODEM_TICKS(1000);
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(
		MS_TO_MODEM_TICKS(500), 1665, &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(1500));
}

ZTEST(harq_ft, test_ft_beacon_stop_restart_preserves_schedule_phase_and_rach_alignment)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint64_t period = MS_TO_MODEM_TICKS(2000);

	beacon_data.running = false;
	beacon_test_enable_schedule();
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(67193ULL);
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	uint64_t first = beacon_data.first_tx_frame_time;

	zassert_equal(first, MS_TO_MODEM_TICKS(68193ULL));
	zassert_true(ft_beacon_phase.valid);
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_false(beacon_data.running);
	beacon_test_enable_schedule();
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(249758ULL);
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	uint64_t restarted = beacon_data.first_tx_frame_time;

	zassert_equal(restarted, MS_TO_MODEM_TICKS(252193ULL));
	zassert_equal((restarted - first) % period, 0);
	zassert_equal(beacon_test_items[0].sched_config.frame_time,
		restarted - 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS);
	zassert_equal(beacon_test_items[1].sched_config.frame_time, restarted);
	zassert_equal(beacon_test_items[2].sched_config.frame_time,
		restarted + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS -
		DECT_PHY_MAC_RA_RX_LEAD_IN);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_ft_beacon_phase_requires_matching_identity_channel_and_role)
{
	uint64_t start;

	ft_beacon_phase.valid = true;
	ft_beacon_phase.network = settings.common.network_id;
	ft_beacon_phase.local = settings.common.transmitter_id;
	ft_beacon_phase.channel = 1665;
	ft_beacon_phase.interval_ms = 2000;
	ft_beacon_phase.phase = MS_TO_MODEM_TICKS(123);
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(MS_TO_MODEM_TICKS(500), 1665,
							    &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(2123));
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(MS_TO_MODEM_TICKS(500), 1673,
							    &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(1500));
	ft_beacon_phase.network++;
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(MS_TO_MODEM_TICKS(500), 1665,
							    &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(1500));
	ft_beacon_phase.network = settings.common.network_id;
	ft_beacon_phase.local++;
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(MS_TO_MODEM_TICKS(500), 1665,
							    &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(1500));
	ft_beacon_phase.local = settings.common.transmitter_id;
	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(MS_TO_MODEM_TICKS(500), 1665,
							    &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(1500));
}

ZTEST(harq_ft, test_ft_beacon_failed_start_does_not_replace_saved_phase)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};

	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	uint64_t phase = ft_beacon_phase.phase;

	dect_phy_mac_cluster_beacon_tx_stop();
	params.beacon_channel = 1673;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = NULL;
	dect_phy_api_scheduler_list_item_add_fake.return_val = NULL;
	beacon_test_item_count = 0;
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start(&params), -EBUSY);
	zassert_false(beacon_data.running);
	zassert_equal(ft_beacon_phase.phase, phase);
	zassert_equal(ft_beacon_phase.channel, 1665);
}

ZTEST(harq_ft, test_ft_beacon_phase_boundary_and_overflow)
{
	uint64_t start;

	ft_beacon_phase.valid = true;
	ft_beacon_phase.network = settings.common.network_id;
	ft_beacon_phase.local = settings.common.transmitter_id;
	ft_beacon_phase.channel = 1665;
	ft_beacon_phase.interval_ms = 2000;
	ft_beacon_phase.phase = MS_TO_MODEM_TICKS(123);
	zassert_ok(dect_phy_mac_cluster_beacon_start_time_get(MS_TO_MODEM_TICKS(1123), 1665,
							    &start));
	zassert_equal(start, MS_TO_MODEM_TICKS(2123));
	zassert_equal(dect_phy_mac_cluster_beacon_start_time_get(UINT64_MAX, 1665, &start),
		-ERANGE);
	ft_beacon_phase.phase = (UINT64_MAX % MS_TO_MODEM_TICKS(2000) + 1) %
		MS_TO_MODEM_TICKS(2000);
	zassert_equal(dect_phy_mac_cluster_beacon_start_time_get(
		UINT64_MAX - SECONDS_TO_MODEM_TICKS(1), 1665, &start), -ERANGE);
}

ZTEST(harq_ft, test_child_mode_update_preserves_current_harq_response_and_data)
{
	uint32_t current = start(1, 0x11);
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
		.ft_mode_bit = 1,
		.next_cluster_channel = 1667,
		.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS,
	};

	zassert_ok(dect_phy_mac_ft_assoc_mode_update(1, 101, &request));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_harq_tx_count_get(1), 1);
	dect_phy_mac_harq_resp_complete(current, false);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	request.ft_mode_bit = 0;
	zassert_ok(dect_phy_mac_ft_assoc_mode_update(1, 101, &request));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_unknown_or_wrong_short_id_mode_update_does_not_create_child)
{
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
	};

	zassert_equal(dect_phy_mac_ft_assoc_mode_update(99, 199, &request), -ENOENT);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(99));
	zassert_equal(dect_phy_mac_ft_assoc_mode_update(1, 999, &request), -ENOENT);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

ZTEST(harq_ft, test_mode_update_cannot_revive_releasing_child)
{
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
	};

	zassert_ok(dect_phy_mac_ft_assoc_release_start(1, 0, 0));
	zassert_equal(dect_phy_mac_ft_assoc_mode_update(1, 101, &request), -ENOENT);
	struct dect_phy_mac_ft_assoc_tx_info info;
	uint32_t handle;

	zassert_ok(dect_phy_mac_ft_assoc_release_claim(1, &info, &handle));
	zassert_true(dect_phy_mac_ft_assoc_release_is_current(handle));
	dect_phy_mac_ft_assoc_release_complete(handle, true);
}

static void check_mode_response_pdu(bool accepted, uint8_t request_mcs, uint8_t peer_max_mcs)
{
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.last_received_pcc_transmitter_short_rd_id = 101,
		.rx_mcs = request_mcs,
	};
	dect_phy_mac_common_header_t header = {.transmitter_id = 1, .seq_nbr = 14};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE,
	};
	uint8_t bytes[DECT_DATA_MAX_LEN];
	uint8_t *end = bytes;
	union nrf_modem_dect_phy_hdr phy;
	dect_phy_mac_type_header_t type;
	dect_phy_mac_common_header_t response_header;
	sys_dlist_t sdus;
	unsigned int found = 0;
	unsigned int capabilities_found = 0;

	beacon_data.tx_seq_nbr = 5;
	zassert_true(dect_phy_mac_cluster_beacon_association_resp_pdu_encode(
		&pdc, &header, &request, header.transmitter_id, &end, &phy, accepted,
		peer_max_mcs,
		DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_OTHER, 1, 1, false) >= 0);
	const uint8_t *phy_bytes = (const uint8_t *)&phy;
	uint8_t expected_mcs = request_mcs < peer_max_mcs ? request_mcs : peer_max_mcs;

	zassert_equal(phy_bytes[4] & 0x0f, expected_mcs);
	zassert_equal(phy_bytes[0] & 0x0f, expected_mcs == 0 ? 1 : 0);
	zassert_true(dect_phy_mac_pdu_type_header_decode(bytes, end - bytes, &type));
	zassert_true(dect_phy_mac_pdu_common_header_decode(bytes + 1, end - bytes - 1,
							 &type, &response_header));
	zassert_false(response_header.reset);
	zassert_equal(response_header.seq_nbr, 5, "The FT numbers the response itself");
	zassert_equal(beacon_data.tx_seq_nbr, 6, "The next PDU does not repeat the number");
	uint8_t header_length = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes + header_length,
						 end - bytes - header_length, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP) {
			zassert_equal(sdu->message.association_resp.ack_bit, accepted);
			zassert_equal(sdu->mux_header.payload_length, accepted ? 1 : 2);
			found++;
		} else if (sdu->mux_header.ie_type == DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE) {
			const uint8_t *capability = sdu->mux_header.payload_ptr;

			zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE);
			zassert_equal(sdu->mux_header.payload_length, 7);
			zassert_equal(capability[0], 0x02, "Release 2");
			zassert_equal(capability[1], 0x16, "FT-only with paging and Mesh");
			zassert_equal(capability[2], 0x04, "Only DLC service 1 is supported");
			capabilities_found++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 1);
	zassert_equal(capabilities_found, 1);
}

static dect_phy_mac_route_info_t advertised_route;

static bool mesh_route_advertise(dect_phy_mac_route_info_t *info)
{
	*info = advertised_route;
	return true;
}

ZTEST(harq_ft, test_late_beacon_payload_refreshes_route_pages_and_sfn_with_fixed_capacity)
{
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1665, .beacon_interval_ms = 500,
	};
	uint8_t bytes[DECT_DATA_MAX_LEN];
	size_t length = 0;
	sys_dlist_t sdus;

	beacon_data.running = false;
	beacon_test_enable_schedule();
	advertised_route = (dect_phy_mac_route_info_t) {
		.sink = 0x1234, .cost = 1, .application_sequence = 18,
	};
	dect_phy_mac_mesh_route_get_fake.custom_fake = mesh_route_advertise;
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	struct dect_phy_api_scheduler_list_item_config_tx *tx =
		&beacon_test_items[1].sched_config.tx;
	size_t installed_length = tx->encoded_payload_pdu_size;
	struct dect_phy_header_type1_format0_t *phy = (void *)&tx->phy_header;
	uint8_t installed_packet_length = phy->packet_length;

	zassert_equal(tx->cb_payload_prepare, cluster_beacon_payload_prepare);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		1, 101, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	prepare(1, 0x42);
	advertised_route = (dect_phy_mac_route_info_t) {
		.sink = 0x1234, .cost = UINT8_MAX, .application_sequence = 19,
	};
	dect_phy_mac_mesh_route_get_fake.custom_fake = mesh_route_advertise;
	memset(bytes, 0xa5, sizeof(bytes));
	uint8_t sfn_before = beacon_data.next_sfn;

	zassert_equal(tx->cb_payload_prepare(bytes, 1,
		beacon_data.first_tx_frame_time + MS_TO_MODEM_TICKS(500), &length, NULL),
		-EMSGSIZE);
	zassert_equal(bytes[0], 0xa5);
	zassert_equal(beacon_data.next_sfn, sfn_before);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_ok(tx->cb_payload_prepare(bytes, installed_length,
		beacon_data.first_tx_frame_time + MS_TO_MODEM_TICKS(500), &length, NULL));
	zassert_equal(length, installed_length);
	zassert_equal(phy->packet_length, installed_packet_length);
	int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
		DECT_PHY_MAC_HEADER_TYPE_BEACON);
	bool route_found = false;
	bool page_found = false;
	bool beacon_found = false;

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes + header_len, length - header_len,
						 &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus),
						     dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_ROUTE_INFO) {
			route_found = true;
			zassert_equal(sdu->message.route_info.cost, UINT8_MAX);
			zassert_equal(sdu->message.route_info.application_sequence, 19);
		} else if (sdu->message_type == DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE) {
			page_found |= sdu->message.broadcast_ind.rd_id == 101;
		} else if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON) {
			beacon_found = true;
			zassert_equal(sdu->message.cluster_beacon.system_frame_number, 50);
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_true(route_found);
	zassert_true(page_found);
	zassert_true(beacon_found);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_equal(tx->cb_payload_prepare(bytes, sizeof(bytes), 0, &length, NULL),
		      -ESHUTDOWN);
}

ZTEST(harq_ft, test_mesh_beacon_route_info_and_poison_preserve_maximum_paging_capacity)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint8_t bytes[DECT_DATA_MAX_LEN];
	int expected_slots = -1;

	dect_phy_mac_ft_assoc_clear_all();
	for (int i = 0; i < CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_PER_BEACON; i++) {
		uint32_t peer = 10 + i;

		zassert_ok(dect_phy_mac_ft_assoc_pt_add(
			peer, peer + 100, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
		prepare(peer, i);
	}
	advertised_route = (dect_phy_mac_route_info_t) {
		.sink = 0x12345678, .cost = 2, .application_sequence = 17,
	};
	dect_phy_mac_mesh_route_get_fake.custom_fake = mesh_route_advertise;
	for (int round = 0; round < 2; round++) {
		union nrf_modem_dect_phy_hdr phy;
		uint8_t *end = bytes;
		sys_dlist_t sdus;
		unsigned int routes = 0;
		unsigned int paging = 0;
		int slots = dect_phy_mac_cluster_beacon_encode(&params, true, &end, &phy);

		zassert_true(slots >= 0);
		if (!round) {
			expected_slots = slots;
		}
		zassert_equal(slots, expected_slots);
		sys_dlist_init(&sdus);
		int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
			DECT_PHY_MAC_HEADER_TYPE_BEACON);

		zassert_true(dect_phy_mac_pdu_sdus_decode(
			bytes + header_len, end - bytes - header_len, &sdus));
		while (!sys_dlist_is_empty(&sdus)) {
			sys_dnode_t *node = sys_dlist_get(&sdus);
			dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

			if (sdu->message_type == DECT_PHY_MAC_MESSAGE_ROUTE_INFO) {
				zassert_equal(sdu->mux_header.payload_length, 6);
				zassert_equal(sdu->message.route_info.sink, advertised_route.sink);
				zassert_equal(sdu->message.route_info.cost, advertised_route.cost);
				zassert_equal(sdu->message.route_info.application_sequence, 17);
				routes++;
			} else if (sdu->message_type == DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE) {
				paging++;
			}
			dect_phy_mac_mem_free(sdu);
		}
		zassert_equal(routes, 1);
		zassert_equal(paging, CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_PER_BEACON);
		advertised_route.cost = UINT8_MAX;
	}
}

ZTEST(harq_ft, test_beacon_paging_precedes_source_routing_ie)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
		DECT_PHY_MAC_HEADER_TYPE_BEACON);
	uint8_t bytes[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy;
	uint8_t *end = bytes;
	sys_dlist_t sdus;
	bool source_routing = false;
	unsigned int paging = 0;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		10, 110, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	prepare(10, 0x10);
	dect_common_settings_mac_backend_get_fake.return_val = true;
	zassert_true(dect_phy_mac_cluster_beacon_encode(&params, true, &end, &phy) >= 0);
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(
		bytes + header_len, end - bytes - header_len, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING) {
			source_routing = true;
		} else if (sdu->message_type == DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE) {
			zassert_false(source_routing, "Paging IE after the Source Routing IE");
			paging++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_true(source_routing);
	zassert_equal(paging, 1);
}

static unsigned int beacon_paging_count(uint16_t short_rd_id)
{
	int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
		DECT_PHY_MAC_HEADER_TYPE_BEACON);
	unsigned int paging = 0;
	sys_dlist_t sdus;

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(
		beacon_data.encoded_cluster_beacon_pdu + header_len,
		beacon_data.encoded_cluster_beacon_pdu_len - header_len, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t,
						       dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE &&
		    sdu->message.broadcast_ind.rd_id == short_rd_id) {
			paging++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	return paging;
}

ZTEST(harq_ft, test_new_pt_data_pages_in_already_encoded_beacon)
{
	uint8_t data[8] = {0};
	unsigned int paged;
	int first;
	int second;

	beacon_data.start_params.beacon_channel = 1665;
	dect_phy_mac_cluster_beacon_reencode(true);
	zassert_equal(beacon_paging_count(102), 0);
	k_work_queue_start(&dect_phy_ctrl_work_q, release_report_stack,
			   K_THREAD_STACK_SIZEOF(release_report_stack), 0, NULL);

	first = dect_phy_mac_ft_assoc_tx_data_add(2, data, sizeof(data), 0, 0);
	k_work_queue_drain(&dect_phy_ctrl_work_q, false);
	paged = beacon_paging_count(102);
	RESET_FAKE(dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle);
	second = dect_phy_mac_ft_assoc_tx_data_add(2, data, sizeof(data), 0, 0);
	k_work_queue_drain(&dect_phy_ctrl_work_q, true);
	zassert_ok(k_work_queue_stop(&dect_phy_ctrl_work_q, K_SECONDS(1)));

	zassert_ok(first);
	zassert_ok(second);
	zassert_equal(paged, 1, "New data is paged in the next beacon");
	zassert_equal(dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle_fake
		      .call_count, 0, "A PT with pending data is already paged");
}

static int route_parent_one(uint32_t *ids)
{
	ids[0] = 1;
	return 1;
}

static void route_ft_child_add(uint32_t id, uint16_t short_id)
{
	dect_phy_mac_association_req_t mode = {.ft_mode_bit = 1};

	zassert_ok(dect_phy_mac_ft_assoc_pt_add(id, short_id, 0));
	zassert_ok(dect_phy_mac_ft_assoc_mode_update(id, short_id, &mode));
}

static void route_packet(uint8_t *pdu, uint32_t source, uint32_t destination,
			  uint8_t hops, uint8_t limit, uint8_t sequence)
{
	struct dect_phy_mac_route_header header = {
		.source = source, .destination = destination, .hops = hops,
		.limit = limit, .sequence = sequence,
		.routing_type = DECT_PHY_MAC_ROUTE_RD_TO_RD,
		.hop_count_present = true,
		.hop_limit_present = true,
	};

	zassert_equal(dect_phy_mac_route_header_encode(pdu, DECT_PHY_MAC_ROUTE_HEADER_LEN, &header),
		      DECT_PHY_MAC_ROUTE_HEADER_LEN);
	pdu[13] = 0x03;
	pdu[14] = 'x';
}

static uint16_t route_pdu_build(uint8_t *pdu, const struct dect_phy_mac_route_header *header)
{
	int length = dect_phy_mac_route_header_encode(pdu, DECT_PHY_MAC_ROUTE_HEADER_MAX_LEN,
						      header);

	zassert_true(length > 0);
	pdu[length] = 0x03;
	pdu[length + 1] = 'x';
	return length + 2;
}

static void route_child_idle(uint32_t id)
{
	struct dect_phy_mac_ft_assoc_tx_info info;
	sys_dlist_t sdus;

	sys_dlist_init(&sdus);
	zassert_equal(dect_phy_mac_ft_assoc_tx_occasion(
		id, ft_ra_resp_max_slots(), DECT_PHY_MAC_PDU_HEADER_SIZE,
		&info, &sdus), 0);
}

static uint16_t route_child_take_type(uint32_t id, uint8_t *pdu, uint8_t type)
{
	struct dect_phy_mac_ft_assoc_tx_info info;
	sys_dlist_t sdus;
	uint8_t bytes[DECT_DATA_MAX_LEN];
	uint8_t *end;
	uint16_t length = 0;

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_ft_assoc_tx_occasion(
		id, ft_ra_resp_max_slots(), DECT_PHY_MAC_PDU_HEADER_SIZE,
		&info, &sdus) > 0);
	end = dect_phy_mac_pdu_sdus_encode(bytes, &sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes, end - bytes, &sdus));
	dect_phy_mac_ft_assoc_tx_occasion_complete(id);
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU);
		zassert_equal(sdu->message.data_sdu.dlc_ie_type, type);
		zassert_equal(sdu->message.data_sdu.seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
		length = sdu->message.data_sdu.data_length;
		memcpy(pdu, sdu->message.data_sdu.data, length);
		dect_phy_mac_mem_free(sdu);
	}
	return length;
}

static uint16_t route_child_take(uint32_t id, uint8_t *pdu)
{
	return route_child_take_type(id, pdu, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING);
}

static int route_ordinary_pdu_receive(uint16_t short_id, uint8_t *data, uint16_t length)
{
	uint8_t bytes[DECT_PHY_MAC_PDU_HEADER_SIZE];
	dect_phy_mac_type_header_t type = {.type = DECT_PHY_MAC_HEADER_TYPE_PDU};
	dect_phy_mac_common_header_t common = {.type = DECT_PHY_MAC_HEADER_TYPE_PDU};
	uint8_t *end = dect_phy_mac_pdu_type_header_encode(&type, bytes);

	end = dect_phy_mac_pdu_common_header_encode(&common, end);
	zassert_equal(end - bytes, sizeof(bytes));
	zassert_true(dect_phy_mac_pdu_type_header_decode(bytes, sizeof(bytes), &type));
	common.transmitter_id = 0xdeadbeef;
	zassert_true(dect_phy_mac_pdu_common_header_decode(bytes + 1, sizeof(bytes) - 1,
							 &type, &common));
	zassert_equal(common.transmitter_id, 0xdeadbeef);
	return dect_phy_mac_route_pdu_rx(&type, &common, short_id, data, length);
}

ZTEST(harq_ft, test_routed_ordinary_pdu_resolves_child_without_long_mac_address)
{
	uint8_t pdu[15];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	route_packet(pdu, 3, 1, 1, 8, 0);
	zassert_ok(route_ordinary_pdu_receive(103, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	zassert_equal(pdu[10], 2);
}

ZTEST(harq_ft, test_routed_ordinary_pdu_resolves_parent_and_rejects_ambiguous_short_id)
{
	uint8_t pdu[15];
	uint8_t next[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	route_packet(pdu, 1, 3, 1, 8, 0);
	zassert_ok(route_ordinary_pdu_receive(101, pdu, sizeof(pdu)));
	zassert_equal(route_child_take(3, next), sizeof(pdu));
	zassert_equal(next[10], 2);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(4, 101, 0));
	route_packet(pdu, 1, 3, 1, 8, 1);
	zassert_equal(route_ordinary_pdu_receive(101, pdu, sizeof(pdu)), -EADDRINUSE);
	dect_phy_mac_client_parent_matches_fake.return_val = false;
	zassert_equal(route_ordinary_pdu_receive(999, pdu, sizeof(pdu)), -EACCES);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(5, 101, 0));
	zassert_equal(route_ordinary_pdu_receive(101, pdu, sizeof(pdu)), -EADDRINUSE);
}

ZTEST(harq_ft, test_routed_unicast_pdu_checks_long_receiver_and_short_sender)
{
	uint8_t pdu[15];
	dect_phy_mac_type_header_t type = {.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST};
	dect_phy_mac_common_header_t common = {.receiver_id = 2, .transmitter_id = 3};

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	route_packet(pdu, 3, 2, 1, 8, 0);
	zassert_equal(dect_phy_mac_route_pdu_rx(&type, &common, 104, pdu, sizeof(pdu)),
		      -EACCES);
	common.receiver_id = 4;
	zassert_equal(dect_phy_mac_route_pdu_rx(&type, &common, 103, pdu, sizeof(pdu)),
		      -EACCES);
	common.receiver_id = 2;
	zassert_ok(dect_phy_mac_route_pdu_rx(&type, &common, 103, pdu, sizeof(pdu)));
	type.type = DECT_PHY_MAC_HEADER_TYPE_BROADCAST;
	zassert_equal(dect_phy_mac_route_pdu_rx(&type, &common, 103, pdu, sizeof(pdu)),
		      -EACCES);
}

ZTEST(harq_ft, test_routing_header_wire_shape_and_rejected_variants)
{
	uint8_t pdu[15];
	const uint8_t expected[] = {
		0, 0x85, 0x12, 0x34, 0x56, 0x78, 0x23, 0x45, 0x67, 0x89, 1, 8, 255, 3, 'x',
	};
	struct dect_phy_mac_route_header decoded;

	route_packet(pdu, 0x12345678, 0x23456789, 1, 8, 255);
	zassert_mem_equal(pdu, expected, sizeof(expected));
	zassert_ok(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded));
	zassert_equal(decoded.source, 0x12345678);
	zassert_equal(decoded.destination, 0x23456789);
	for (int i = 0; i < DECT_PHY_MAC_ROUTE_HEADER_LEN; i++) {
		zassert_equal(dect_phy_mac_route_header_decode(pdu, i, &decoded), -EINVAL);
	}
	pdu[0] = 0x10; /* Reserved bit. */
	zassert_equal(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded), -ENOTSUP);
	pdu[0] = 0x04; /* Reserved QoS value 010. */
	zassert_equal(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded), -ENOTSUP);
	pdu[0] = 0;
	pdu[1] = 0xc5; /* Reserved hop fields value 11. */
	zassert_equal(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded), -ENOTSUP);
	pdu[1] = 0x05; /* Type 101 without hop fields. */
	zassert_equal(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded), -ENOTSUP);
	pdu[1] = 0x85;
	pdu[10] = 0;
	zassert_equal(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded), -EINVAL);
	pdu[10] = 9;
	zassert_equal(dect_phy_mac_route_header_decode(pdu, sizeof(pdu), &decoded), -EINVAL);
}

ZTEST(harq_ft, test_routed_root_to_child_through_dual_role_preserves_binary_wire_data)
{
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t next[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	route_ft_child_add(2, 102);
	const uint8_t upper_sdu[] = {0x03, 'h', 'e', 'l', 'l', 'o'};

	zassert_ok(dect_phy_mac_route_tx(3, upper_sdu, sizeof(upper_sdu), 8));
	uint16_t length = route_child_take(2, pdu);

	zassert_equal(length, 19);
	zassert_equal(pdu[10], 1);
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 0, "Transit SDU must not reach network L2 at the relay");
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	zassert_equal(route_child_take(3, next), length);
	zassert_equal(next[10], 2);
	zassert_equal(next[12], pdu[12]);
	zassert_mem_equal(next + 13, pdu + 13, length - 13);
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 3;
	zassert_ok(dect_phy_mac_route_rx(2, 102, next, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.source, 1);
	zassert_equal(delivered_header.destination, 3);
	zassert_equal(delivered_header.hops, 2);
	zassert_equal(delivered_length, sizeof(upper_sdu));
	zassert_mem_equal(delivered_sdu, upper_sdu, sizeof(upper_sdu));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
}

ZTEST(harq_ft, test_routed_data_to_child_without_mesh_has_no_routing_header)
{
	const uint8_t upper_sdu[] = {0x03, 'h', 'i'};
	uint8_t pdu[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(3, 103, 0, UINT8_MAX, false));
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(4, 104, 0));
	zassert_ok(dect_phy_mac_route_tx(3, upper_sdu, sizeof(upper_sdu), 8));
	zassert_equal(route_child_take_type(3, pdu,
					    DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING),
		      sizeof(upper_sdu));
	zassert_mem_equal(pdu, upper_sdu, sizeof(upper_sdu));
	route_child_idle(4);
	zassert_ok(dect_phy_mac_route_tx(4, upper_sdu, sizeof(upper_sdu), 8));
	zassert_equal(route_child_take(4, pdu), DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(upper_sdu));
	route_child_idle(3);
}

ZTEST(harq_ft, test_routed_flood_skips_ft_child_without_mesh_but_group_data_reaches_it)
{
	const uint8_t upper_sdu[] = {0x03, 'h', 'i'};
	dect_phy_mac_association_req_t mode = {.ft_mode_bit = 1};
	uint8_t pdu[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(2, 102, 0, UINT8_MAX, false));
	zassert_ok(dect_phy_mac_ft_assoc_mode_update(2, 102, &mode));
	zassert_equal(dect_phy_mac_route_tx(3, upper_sdu, sizeof(upper_sdu), 8), -ENETUNREACH);
	route_child_idle(2);
	zassert_ok(dect_phy_mac_route_tx(DECT_PHY_MAC_ROUTE_BROADCAST_ID, upper_sdu,
					 sizeof(upper_sdu), 8));
	zassert_equal(route_child_take_type(2, pdu,
					    DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING),
		      sizeof(upper_sdu));
	zassert_mem_equal(pdu, upper_sdu, sizeof(upper_sdu));
}

ZTEST(harq_ft, test_relay_for_child_without_mesh_uses_child_source_and_skips_child)
{
	const uint8_t payload[] = {0x03, 'r'};
	uint8_t buf[DECT_PHY_MAC_ROUTE_TX_HEADROOM + sizeof(payload)];
	uint8_t *data = buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM;
	uint8_t pdu[DECT_DATA_MAX_LEN];
	struct dect_phy_mac_route_header header;
	uint16_t length;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(3, 103, 0, UINT8_MAX, false));
	route_ft_child_add(4, 104);
	memcpy(data, payload, sizeof(payload));
	zassert_equal(dect_phy_mac_route_relay_tx_in_place(4, 5, data, sizeof(payload), 16),
		      -EPERM, "A Mesh child routes its own data");
	zassert_equal(dect_phy_mac_route_relay_tx_in_place(6, 5, data, sizeof(payload), 16),
		      -EPERM);
	zassert_equal(dect_phy_mac_route_relay_tx_in_place(3, 2, data, sizeof(payload), 16),
		      -EINVAL);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);

	/* An unknown unicast destination is flooded up and down, but not to the child. */
	zassert_ok(dect_phy_mac_route_relay_tx_in_place(3, 5, data, sizeof(payload), 16));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	length = dect_phy_mac_ctrl_routed_tx_fake.arg2_val;
	zassert_ok(dect_phy_mac_route_header_decode(dect_phy_mac_ctrl_routed_tx_fake.arg1_val,
						    length, &header));
	zassert_equal(header.routing_type, DECT_PHY_MAC_ROUTE_RD_TO_RD);
	zassert_equal(header.source, 3);
	zassert_equal(header.destination, 5);
	zassert_equal(header.hops, 1);
	zassert_equal(header.limit, 16);
	zassert_equal(route_child_take(4, pdu), length);
	zassert_mem_equal(pdu, dect_phy_mac_ctrl_routed_tx_fake.arg1_val, length);
	route_child_idle(3);
	/* The relay recorded the child's sequence number, so a copy coming back is dropped. */
	pdu[10] = 2;
	zassert_ok(dect_phy_mac_route_rx(4, 104, pdu, length));
	zassert_equal(delivered_count, 0);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	route_child_idle(3);

	memcpy(data, payload, sizeof(payload));
	zassert_ok(dect_phy_mac_route_relay_tx_in_place(3, DECT_PHY_MAC_ROUTE_BROADCAST_ID, data,
							sizeof(payload), 16));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 2);
	length = route_child_take(4, pdu);
	zassert_ok(dect_phy_mac_route_header_decode(pdu, length, &header));
	zassert_equal(header.source, 3);
	zassert_equal(header.destination, DECT_PHY_MAC_ROUTE_BROADCAST_ID);
	route_child_idle(3);
	zassert_equal(delivered_count, 0, "L2 delivers the original packet locally");

	memcpy(data, payload, sizeof(payload));
	zassert_ok(dect_phy_mac_route_relay_tx_in_place(3, DECT_PHY_MAC_ROUTE_BACKEND_ID, data,
							sizeof(payload), 16));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 3);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	zassert_ok(dect_phy_mac_route_header_decode(dect_phy_mac_ctrl_routed_tx_fake.arg1_val,
						    dect_phy_mac_ctrl_routed_tx_fake.arg2_val,
						    &header));
	zassert_equal(header.routing_type, DECT_PHY_MAC_ROUTE_TO_BACKEND);
	zassert_equal(header.source, 3);
	route_child_idle(4);

	/* A sink includes the child's address and keeps backend data for itself. */
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = NULL;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(3, 103, 0, UINT8_MAX, false));
	route_ft_child_add(2, 102);
	memcpy(data, payload, sizeof(payload));
	zassert_equal(dect_phy_mac_route_relay_tx_in_place(3, DECT_PHY_MAC_ROUTE_BACKEND_ID, data,
							   sizeof(payload), 16), -EINVAL);
	zassert_ok(dect_phy_mac_route_relay_tx_in_place(3, DECT_PHY_MAC_ROUTE_BROADCAST_ID, data,
							sizeof(payload), 16));
	length = route_child_take(2, pdu);
	zassert_ok(dect_phy_mac_route_header_decode(pdu, length, &header));
	zassert_equal(header.source, 3);
	zassert_equal(header.destination, DECT_PHY_MAC_ROUTE_BROADCAST_ID);
	zassert_mem_equal(pdu + header.length, payload, sizeof(payload));
	route_child_idle(3);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 3);
}

ZTEST(harq_ft, test_parent_without_mesh_gets_own_data_unrouted_and_no_relayed_data)
{
	const uint8_t payload[] = {0x03, 'p'};
	uint8_t buf[DECT_PHY_MAC_ROUTE_TX_HEADROOM + sizeof(payload)];
	uint8_t *data = buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_mesh_fake.return_val = false;
	memcpy(data, payload, sizeof(payload));
	zassert_ok(dect_phy_mac_route_tx_in_place(DECT_PHY_MAC_ROUTE_BACKEND_ID, data,
						  sizeof(payload), 16));
	zassert_equal(dect_phy_mac_ctrl_direct_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_direct_tx_fake.arg0_val, 1);
	zassert_equal_ptr(dect_phy_mac_ctrl_direct_tx_fake.arg1_val, data,
			  "The parent gets the SDU without the routing header");
	zassert_equal(dect_phy_mac_ctrl_direct_tx_fake.arg2_val, sizeof(payload));
	zassert_ok(dect_phy_mac_route_tx_in_place(DECT_PHY_MAC_ROUTE_BROADCAST_ID, data,
						  sizeof(payload), 16));
	zassert_equal(dect_phy_mac_ctrl_direct_tx_fake.call_count, 2);
	zassert_equal_ptr(dect_phy_mac_ctrl_direct_tx_fake.arg1_val, data);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);

	/* Without a routing header the parent would take relayed data as sent by this RD. */
	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(3, 103, 0, UINT8_MAX, false));
	zassert_equal(dect_phy_mac_route_relay_tx_in_place(3, DECT_PHY_MAC_ROUTE_BACKEND_ID, data,
							   sizeof(payload), 16), -ENETUNREACH);
	zassert_ok(dect_phy_mac_route_relay_tx_in_place(3, DECT_PHY_MAC_ROUTE_BROADCAST_ID, data,
							sizeof(payload), 16));
	zassert_equal(dect_phy_mac_ctrl_direct_tx_fake.call_count, 2);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
}

ZTEST(harq_ft, test_routed_child_to_root_skips_ingress_and_directs_only_to_parent)
{
	uint8_t pdu[15];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(4, 104, 0));
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	route_packet(pdu, 3, 1, 1, 8, 9);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(pdu[10], 2);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg2_val, sizeof(pdu));
	struct dect_phy_mac_ft_assoc_tx_info info;
	sys_dlist_t sdus;

	sys_dlist_init(&sdus);
	zassert_equal(dect_phy_mac_ft_assoc_tx_occasion(
		4, ft_ra_resp_max_slots(), DECT_PHY_MAC_PDU_HEADER_SIZE,
		&info, &sdus), 0);
	settings.common.transmitter_id = 1;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_ok(dect_phy_mac_route_rx(2, 102, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.source, 3);
	zassert_equal(delivered_header.destination, 1);
	zassert_equal(delivered_header.hops, 2);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
}

ZTEST(harq_ft, test_routing_duplicate_and_hop_limit_do_not_forward_or_deliver_twice)
{
	uint8_t pdu[15];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	route_packet(pdu, 3, 1, 1, 2, 9);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	route_packet(pdu, 3, 1, 1, 2, 9);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	route_packet(pdu, 3, 1, 2, 2, 10);
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -EHOSTUNREACH);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	route_packet(pdu, 3, 2, 2, 2, 11);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 1);

	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 1);
}

ZTEST(harq_ft, test_routing_rejects_unassociated_wrong_short_releasing_and_malformed_sources)
{
	uint8_t pdu[15];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	route_packet(pdu, 3, 2, 1, 8, 0);
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -EACCES);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_equal(dect_phy_mac_route_rx(3, 104, pdu, sizeof(pdu)), -EACCES);
	for (int i = 0; i <= DECT_PHY_MAC_ROUTE_HEADER_LEN; i++) {
		zassert_true(dect_phy_mac_route_rx(3, 103, pdu, i) < 0);
	}
	/* Routing accepts opaque upper-layer bytes, including an unknown CVG format. */
	pdu[13] = 0xff;
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(delivered_length, 2);
	zassert_mem_equal(delivered_sdu, pdu + DECT_PHY_MAC_ROUTE_HEADER_LEN, 2);
	zassert_ok(dect_phy_mac_ft_assoc_release_start(3, 0, 0));
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -EACCES);
}

ZTEST(harq_ft, test_routed_queue_backpressure_size_and_removed_next_hop_are_explicit)
{
	const uint8_t payload[] = "x";

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_equal(dect_phy_mac_route_tx(3, payload, 1, 8), -ENETUNREACH);
	route_ft_child_add(2, 102);
	for (int i = 0; i < CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS; i++) {
		zassert_ok(dect_phy_mac_route_tx(3, payload, 1, 8));
	}
	zassert_equal(dect_phy_mac_route_tx(3, payload, 1, 8), -ENOBUFS);
	zassert_equal(dect_phy_mac_route_tx(3, payload, DECT_PHY_MAC_DLC_MAX_SDU_LEN, 8),
		      -EMSGSIZE);
	zassert_equal(dect_phy_mac_route_tx(3, payload, 1, 0), -EINVAL);
	zassert_equal(dect_phy_mac_route_tx(0, payload, 1, 8), -EINVAL);
	dect_phy_mac_ft_assoc_pt_remove(2);
	zassert_equal(dect_phy_mac_route_tx(3, payload, 1, 8), -ENETUNREACH);
}

ZTEST(harq_ft, test_routed_copy_rejects_oversize_before_reading_payload)
{
	const uint8_t payload = 0;
	uint16_t maximum = DECT_PHY_MAC_DLC_MAX_SDU_LEN;

	settings.common.transmitter_id = 1;
	zassert_equal(dect_phy_mac_route_tx(3, &payload, maximum - 13 + 1, 8), -EMSGSIZE);
	zassert_equal(dect_phy_mac_route_tx(DECT_PHY_MAC_ROUTE_BACKEND_ID, &payload,
					    maximum - 6 + 1, 8), -EMSGSIZE);
	dect_common_settings_mac_backend_get_fake.return_val = true;
	zassert_equal(dect_phy_mac_route_tx(3, &payload, maximum - 9 + 1, 8), -EMSGSIZE);
	zassert_equal(dect_phy_mac_route_downlink_tx(3, &payload, maximum - 6 + 1),
		      -EMSGSIZE);
}

ZTEST(harq_ft, test_routing_reassociation_invalidates_old_duplicate_entry)
{
	uint8_t pdu[15];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	route_packet(pdu, 3, 2, 1, 8, 0);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	dect_phy_mac_ft_assoc_pt_remove(3);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 104, 0));
	zassert_ok(dect_phy_mac_route_rx(3, 104, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 2);
}

ZTEST(harq_ft, test_routing_sequence_wrap_and_forward_failure_are_not_hidden)
{
	const uint8_t payload[] = "x";

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 3;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	route_cache.sequence = 255;
	zassert_ok(dect_phy_mac_route_tx(1, payload, 1, 8));
	zassert_equal(route_cache.entries[0].sequence, 255);
	zassert_ok(dect_phy_mac_route_tx(1, payload, 1, 8));
	zassert_equal(route_cache.entries[1].sequence, 0);
	dect_phy_mac_ctrl_routed_tx_fake.return_val = -EAGAIN;
	zassert_equal(dect_phy_mac_route_tx(1, payload, 1, 8), -EAGAIN);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 3);
}

ZTEST(harq_ft, test_routing_forwards_inner_sdu_without_cvg_discrimination)
{
	const uint8_t payload[] = {0xff, 0, 0x85, 0x03, 0x80, 0x02, 0xaa};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t next[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	route_ft_child_add(2, 102);
	zassert_ok(dect_phy_mac_route_tx(3, payload, sizeof(payload), 2));
	uint16_t length = route_child_take(2, pdu);

	zassert_equal(length, DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(payload));
	zassert_mem_equal(pdu + DECT_PHY_MAC_ROUTE_HEADER_LEN, payload, sizeof(payload));
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_ok(route_ordinary_pdu_receive(101, pdu, length));
	zassert_equal(route_child_take(3, next), length);
	zassert_mem_equal(next + DECT_PHY_MAC_ROUTE_HEADER_LEN, payload, sizeof(payload));
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 3;
	zassert_ok(dect_phy_mac_route_rx(2, 102, next, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_length, sizeof(payload));
	zassert_mem_equal(delivered_sdu, payload, sizeof(payload));
}

static int route_two_parents(uint32_t *ids)
{
	ids[0] = 1;
	ids[1] = 4;
	return 2;
}

ZTEST(harq_ft, test_backend_routing_wire_formats_match_reference)
{
	struct dect_phy_mac_route_header header = {
		.source = 0x12345678, .destination = DECT_PHY_MAC_ROUTE_BACKEND_ID,
		.routing_type = DECT_PHY_MAC_ROUTE_TO_BACKEND,
	};
	struct dect_phy_mac_route_header decoded;
	uint8_t bytes[6];
	const uint8_t uplink[] = {0, 0x10, 0x12, 0x34, 0x56, 0x78};
	const uint8_t downlink[] = {0, 0x1b, 0x12, 0x34, 0x56, 0x78};

	zassert_equal(dect_phy_mac_route_header_encode(bytes, sizeof(bytes), &header),
		      sizeof(bytes));
	zassert_mem_equal(bytes, uplink, sizeof(bytes));
	zassert_ok(dect_phy_mac_route_header_decode(bytes, sizeof(bytes), &decoded));
	zassert_equal(decoded.source, 0x12345678);
	zassert_equal(decoded.destination, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(decoded.length, 6);
	zassert_equal(decoded.routing_type, DECT_PHY_MAC_ROUTE_TO_BACKEND);
	header.source = DECT_PHY_MAC_ROUTE_BACKEND_ID;
	header.destination = 0x12345678;
	header.routing_type = DECT_PHY_MAC_ROUTE_FROM_BACKEND;
	zassert_equal(dect_phy_mac_route_header_encode(bytes, sizeof(bytes), &header),
		      sizeof(bytes));
	zassert_mem_equal(bytes, downlink, sizeof(bytes));
	zassert_ok(dect_phy_mac_route_header_decode(bytes, sizeof(bytes), &decoded));
	zassert_equal(decoded.source, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(decoded.destination, 0x12345678);
	zassert_equal(decoded.length, 6);
	zassert_equal(decoded.routing_type, DECT_PHY_MAC_ROUTE_FROM_BACKEND);
	for (int i = 0; i < sizeof(bytes); i++) {
		zassert_equal(dect_phy_mac_route_header_decode(bytes, i, &decoded), -EINVAL);
	}
	bytes[1] = 0x13; /* Wrong address omission for type 011. */
	zassert_equal(dect_phy_mac_route_header_decode(bytes, sizeof(bytes), &decoded), -ENOTSUP);
	bytes[1] = 0x1b;
	sys_put_be32(DECT_PHY_MAC_ROUTE_BACKEND_ID, bytes + 2);
	zassert_equal(dect_phy_mac_route_header_decode(bytes, sizeof(bytes), &decoded), -EINVAL);
}

ZTEST(harq_ft, test_reference_floods_only_ft_children_but_direct_pt_is_reachable)
{
	const uint8_t payload[] = {0xff, 0};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	struct dect_phy_mac_ft_assoc_tx_info info;
	sys_dlist_t sdus;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(2, 102, 0));
	zassert_equal(dect_phy_mac_route_tx(99, payload, sizeof(payload), 8), -ENETUNREACH);
	route_ft_child_add(3, 103);
	zassert_ok(dect_phy_mac_route_tx(99, payload, sizeof(payload), 8));
	zassert_equal(route_child_take(3, pdu), DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(payload));
	sys_dlist_init(&sdus);
	zassert_equal(dect_phy_mac_ft_assoc_tx_occasion(
		2, 4, DECT_PHY_MAC_PDU_HEADER_SIZE, &info, &sdus), 0);
	zassert_ok(dect_phy_mac_route_tx(2, payload, sizeof(payload), 8));
	zassert_equal(route_child_take(2, pdu), DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(payload));
	dect_phy_mac_association_req_t pt_only = {0};

	zassert_ok(dect_phy_mac_ft_assoc_mode_update(3, 103, &pt_only));
	zassert_equal(dect_phy_mac_route_tx(99, payload, sizeof(payload), 8), -ENETUNREACH);
}

ZTEST(harq_ft, test_backend_uplink_uses_one_parent_and_terminates_only_at_sink)
{
	uint8_t pdu[] = {0, 0x10, 0, 0, 0, 3, 0xff, 0};
	const uint8_t payload[] = {0xff, 0};

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 3;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_two_parents;
	zassert_ok(dect_phy_mac_route_tx(DECT_PHY_MAC_ROUTE_BACKEND_ID,
					 payload, sizeof(payload), 8));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg2_val, sizeof(pdu));
	settings.common.transmitter_id = 2;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 2);
	zassert_equal(delivered_count, 0);
	dect_common_settings_mac_backend_get_fake.return_val = true;
	settings.common.transmitter_id = 1;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(2, 102, 0));
	zassert_ok(dect_phy_mac_route_rx(2, 102, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.source, 3);
	zassert_equal(delivered_header.destination, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(delivered_length, sizeof(payload));
	zassert_mem_equal(delivered_sdu, payload, sizeof(payload));
	/* No sequence field: distinct backend SDUs must not hit RD duplicate suppression. */
	zassert_ok(dect_phy_mac_route_rx(2, 102, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 2);
	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_equal(dect_phy_mac_route_rx(2, 102, pdu, sizeof(pdu)), -EACCES);
}

ZTEST(harq_ft, test_mesh_unreachable_parent_blocks_routing_but_keeps_local_child_delivery)
{
	uint8_t pdu[] = {0, 0x10, 0, 0, 0, 3, 0xff, 0};
	const uint8_t payload[] = {0xff, 0};
	uint8_t received[DECT_DATA_MAX_LEN];

	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_mesh_parent_route_usable_fake.return_val = false;
	zassert_equal(dect_phy_mac_route_tx(DECT_PHY_MAC_ROUTE_BACKEND_ID,
		payload, sizeof(payload), 8), -ENETUNREACH);
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -ENETUNREACH);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(3));
	zassert_ok(dect_phy_mac_route_tx(3, payload, sizeof(payload), 8));
	zassert_true(route_child_take(3, received) > 0);
	dect_phy_mac_mesh_parent_route_usable_fake.return_val = true;
	zassert_ok(dect_phy_mac_route_tx(DECT_PHY_MAC_ROUTE_BACKEND_ID,
		payload, sizeof(payload), 8));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
}

ZTEST(harq_ft, test_relayed_unicast_flood_dead_end_is_dropped_silently)
{
	uint8_t pdu[15];

	/* Root FT 1 with only the ingress child: no further hop for destination 4. */
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	route_ft_child_add(2, 35021);
	route_packet(pdu, 2, 4, 1, 8, 0);
	zassert_ok(route_ordinary_pdu_receive(35021, pdu, sizeof(pdu)));
	/* A duplicate is also consumed successfully, not returned as -EALREADY. */
	zassert_ok(route_ordinary_pdu_receive(35021, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	zassert_equal(delivered_count, 0);
	route_child_idle(2);

	/* A relay whose only parent is unusable keeps the error. */
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	route_ft_child_add(3, 103);
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_mesh_parent_route_usable_fake.return_val = false;
	route_packet(pdu, 3, 4, 1, 8, 2);
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -ENETUNREACH);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);

	/* The same relay floods to its usable parent. */
	dect_phy_mac_mesh_parent_route_usable_fake.return_val = true;
	route_packet(pdu, 3, 4, 1, 8, 3);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	route_child_idle(3);

	/* An actual next-hop submission error must not be hidden by the dead-end rule. */
	dect_phy_mac_ctrl_routed_tx_fake.return_val = -EALREADY;
	route_packet(pdu, 3, 4, 1, 8, 4);
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -EALREADY);
}

ZTEST(harq_ft, test_relay_local_reply_floods_descendant_but_not_direct_child)
{
	const uint8_t payload[] = {0xff, 0};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	struct dect_phy_mac_route_header header;
	uint16_t length;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	route_ft_child_add(3, 103);
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;

	/* Device 4 is not a direct neighbor: reply copies go both up and down. */
	zassert_ok(dect_phy_mac_route_tx(4, payload, sizeof(payload), 8));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	length = route_child_take(3, pdu);
	zassert_equal(length, DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(payload));
	zassert_ok(dect_phy_mac_route_header_decode(pdu, length, &header));
	zassert_equal(header.source, 2);
	zassert_equal(header.destination, 4);

	/* Device 3's request terminates locally; its reply must not reach root 1. */
	route_packet(pdu, 3, 2, 1, 8, 10);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, 15));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.destination, 2);
	zassert_ok(dect_phy_mac_route_tx(3, payload, sizeof(payload), 8));
	length = route_child_take(3, pdu);
	zassert_equal(length, DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(payload));
	zassert_ok(dect_phy_mac_route_header_decode(pdu, length, &header));
	zassert_equal(header.destination, 3);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
}

ZTEST(harq_ft, test_backend_downlink_uses_ft_relays_then_direct_child_and_delivers_opaque_sdu)
{
	const uint8_t payload[] = {0xff, 0, 0x85, 3};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t next[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	uint16_t length = route_child_take(2, pdu);

	zassert_equal(length, DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN + sizeof(payload));
	zassert_equal(pdu[1], 0x1b);
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_common_settings_mac_backend_get_fake.return_val = false;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	zassert_equal(route_child_take(3, next), length);
	zassert_mem_equal(next, pdu, length);
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 3;
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_route_rx(2, 102, next, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.source, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(delivered_length, sizeof(payload));
	zassert_mem_equal(delivered_sdu, payload, sizeof(payload));
}

static void route_headroom_prefix_check(const uint8_t *buf, size_t size, uint16_t used)
{
	for (size_t i = 0; i < size - used; i++) {
		zassert_equal(buf[i], 0xa5, "headroom byte %zu overwritten", i);
	}
}

ZTEST(harq_ft, test_routed_in_place_tx_matches_copy_and_keeps_headroom_prefix)
{
	const uint8_t payload[] = {0x03, 0xaa, 0x55};
	uint8_t buf[DECT_PHY_MAC_ROUTE_TX_HEADROOM + sizeof(payload)];
	uint8_t *data = buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM;
	uint8_t copied[DECT_DATA_MAX_LEN];
	uint8_t placed[DECT_DATA_MAX_LEN];
	struct dect_phy_mac_route_header expected;
	struct dect_phy_mac_route_header header;
	uint16_t length;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	route_ft_child_add(2, 102);
	zassert_ok(dect_phy_mac_route_tx(3, payload, sizeof(payload), 8));
	length = route_child_take(2, copied);
	memset(buf, 0xa5, sizeof(buf));
	memcpy(data, payload, sizeof(payload));
	zassert_ok(dect_phy_mac_route_tx_in_place(3, data, sizeof(payload), 8));
	zassert_equal(route_child_take(2, placed), length);
	zassert_ok(dect_phy_mac_route_header_decode(copied, length, &expected));
	zassert_ok(dect_phy_mac_route_header_decode(placed, length, &header));
	zassert_equal(header.length, expected.length);
	zassert_equal(header.routing_type, expected.routing_type);
	zassert_equal(header.source, expected.source);
	zassert_equal(header.destination, expected.destination);
	zassert_equal(header.limit, expected.limit);
	zassert_equal(header.sequence, (uint8_t)(expected.sequence + 1));
	zassert_mem_equal(placed + length - sizeof(payload), payload, sizeof(payload));
	route_headroom_prefix_check(buf, sizeof(buf), length);

	dect_common_settings_mac_backend_get_fake.return_val = true;
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	length = route_child_take(2, copied);
	memset(buf, 0xa5, sizeof(buf));
	memcpy(data, payload, sizeof(payload));
	zassert_ok(dect_phy_mac_route_downlink_tx_in_place(3, data, sizeof(payload)));
	zassert_equal(route_child_take(2, placed), length);
	zassert_mem_equal(placed, copied, length);
	zassert_mem_equal(buf + sizeof(buf) - length, copied, length);
	route_headroom_prefix_check(buf, sizeof(buf), length);
}

ZTEST(harq_ft, test_backend_downlink_never_reflects_to_parent_or_accepts_child_origin)
{
	uint8_t pdu[] = {0, 0x1b, 0, 0, 0, 99, 0xff};

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_two_parents;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	route_ft_child_add(3, 103);
	dect_phy_mac_client_parent_matches_fake.return_val = false;
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -EACCES);
}

ZTEST(harq_ft, test_backend_disabled_missing_parent_and_empty_sdu_are_explicit)
{
	uint8_t pdu[] = {0, 0x10, 0, 0, 0, 3, 0xff};

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, 6), -EMSGSIZE);
	zassert_equal(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)), -ENETUNREACH);
	zassert_equal(delivered_count, 0);
	dect_common_settings_mac_backend_get_fake.return_val = true;
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_length, 1);
	zassert_equal(delivered_sdu[0], 0xff);
}

ZTEST(harq_ft, test_routing_header_rel2_address_omission_and_optional_fields)
{
	static const struct {
		uint32_t source;
		uint32_t destination;
		enum dect_phy_mac_route_type type;
		bool hops;
		uint8_t byte1;
		uint8_t length;
	} vectors[] = {
		{1, 2, DECT_PHY_MAC_ROUTE_RD_TO_RD, true, 0x85, 13},
		{DECT_PHY_MAC_ROUTE_BACKEND_ID, 2, DECT_PHY_MAC_ROUTE_RD_TO_RD, true, 0x9d, 9},
		{1, DECT_PHY_MAC_ROUTE_BROADCAST_ID, DECT_PHY_MAC_ROUTE_RD_TO_RD, true, 0x8d, 9},
		{DECT_PHY_MAC_ROUTE_BACKEND_ID, DECT_PHY_MAC_ROUTE_BROADCAST_ID,
		 DECT_PHY_MAC_ROUTE_RD_TO_RD, true, 0xa5, 5},
		{DECT_PHY_MAC_ROUTE_BACKEND_ID, DECT_PHY_MAC_ROUTE_BROADCAST_ID,
		 DECT_PHY_MAC_ROUTE_FROM_BACKEND, false, 0x23, 2},
		{1, DECT_PHY_MAC_ROUTE_BROADCAST_ID, DECT_PHY_MAC_ROUTE_FROM_BACKEND, false, 0x0b,
		 6},
		{1, 2, DECT_PHY_MAC_ROUTE_FROM_BACKEND, false, 0x03, 10},
		{DECT_PHY_MAC_ROUTE_BACKEND_ID, 2, DECT_PHY_MAC_ROUTE_SOURCE_ROUTED, false, 0x1c,
		 6},
		{1, 2, DECT_PHY_MAC_ROUTE_SOURCE_ROUTED, false, 0x04, 10},
		{0xfffffffd, 0xfffffffd, DECT_PHY_MAC_ROUTE_RD_TO_RD, true, 0x85, 13},
	};
	uint8_t bytes[DECT_PHY_MAC_ROUTE_HEADER_MAX_LEN];
	struct dect_phy_mac_route_header decoded;
	struct dect_phy_mac_route_header header;

	for (int i = 0; i < ARRAY_SIZE(vectors); i++) {
		header = (struct dect_phy_mac_route_header) {
			.source = vectors[i].source,
			.destination = vectors[i].destination,
			.routing_type = vectors[i].type,
			.hops = 1,
			.limit = 4,
			.sequence = 7,
			.hop_count_present = vectors[i].hops,
			.hop_limit_present = vectors[i].hops,
		};
		zassert_equal(dect_phy_mac_route_header_len(&header), vectors[i].length, "entry %d",
			      i);
		zassert_equal(dect_phy_mac_route_header_encode(bytes, sizeof(bytes), &header),
			      vectors[i].length, "entry %d", i);
		zassert_equal(bytes[0], 0, "entry %d", i);
		zassert_equal(bytes[1], vectors[i].byte1, "entry %d", i);
		zassert_ok(dect_phy_mac_route_header_decode(bytes, vectors[i].length, &decoded),
			   "entry %d", i);
		zassert_equal(decoded.source, header.source, "entry %d", i);
		zassert_equal(decoded.destination, header.destination, "entry %d", i);
		zassert_equal(decoded.routing_type, header.routing_type, "entry %d", i);
		zassert_equal(decoded.length, vectors[i].length, "entry %d", i);
		zassert_equal(decoded.hops, vectors[i].hops ? 1 : 0, "entry %d", i);
		zassert_equal(decoded.limit, vectors[i].hops ? 4 : 0, "entry %d", i);
		zassert_equal(decoded.sequence,
			      header.routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD ? 7 : 0,
			      "entry %d", i);
		zassert_equal(dect_phy_mac_route_header_decode(bytes, vectors[i].length - 1,
							       &decoded), -EINVAL, "entry %d", i);
	}

	/* QoS, hop count without limit, and Delay are carried unchanged. */
	const uint8_t expected[] = {0x07, 0x50, 0, 0, 0, 1, 3, 1, 2, 3, 4};

	header = (struct dect_phy_mac_route_header) {
		.source = 1,
		.destination = DECT_PHY_MAC_ROUTE_BACKEND_ID,
		.delay = 0x01020304,
		.hops = 3,
		.qos = DECT_PHY_MAC_ROUTE_QOS_HIGH_DATA,
		.routing_type = DECT_PHY_MAC_ROUTE_TO_BACKEND,
		.hop_count_present = true,
		.delay_present = true,
	};
	zassert_equal(dect_phy_mac_route_header_encode(bytes, sizeof(bytes), &header),
		      sizeof(expected));
	zassert_mem_equal(bytes, expected, sizeof(expected));
	zassert_ok(dect_phy_mac_route_header_decode(bytes, sizeof(expected), &decoded));
	zassert_equal(decoded.qos, DECT_PHY_MAC_ROUTE_QOS_HIGH_DATA);
	zassert_true(decoded.delay_present);
	zassert_equal(decoded.delay, 0x01020304);
	zassert_true(decoded.hop_count_present);
	zassert_false(decoded.hop_limit_present);
	zassert_equal(decoded.hops, 3);

	/* Invalid address and field combinations are never encoded. */
	header = (struct dect_phy_mac_route_header) {
		.source = DECT_PHY_MAC_ROUTE_BACKEND_ID,
		.destination = DECT_PHY_MAC_ROUTE_BACKEND_ID,
		.routing_type = DECT_PHY_MAC_ROUTE_FROM_BACKEND,
	};
	zassert_equal(dect_phy_mac_route_header_len(&header), -EINVAL);
	header.destination = DECT_PHY_MAC_ROUTE_BROADCAST_ID;
	header.routing_type = DECT_PHY_MAC_ROUTE_SOURCE_ROUTED;
	zassert_equal(dect_phy_mac_route_header_len(&header), -ENOTSUP);
	header.source = 1;
	header.destination = 2;
	header.routing_type = DECT_PHY_MAC_ROUTE_TO_BACKEND;
	zassert_equal(dect_phy_mac_route_header_len(&header), -ENOTSUP);
	header.routing_type = DECT_PHY_MAC_ROUTE_FROM_BACKEND;
	header.qos = 2;
	zassert_equal(dect_phy_mac_route_header_len(&header), -ENOTSUP);
	header.qos = DECT_PHY_MAC_ROUTE_QOS_HIGH_SIGNALLING;
	header.hop_limit_present = true;
	zassert_equal(dect_phy_mac_route_header_len(&header), -ENOTSUP);
	header.hop_limit_present = false;
	header.source = 0;
	zassert_equal(dect_phy_mac_route_header_len(&header), -EINVAL);
	header.source = 1;
	zassert_equal(dect_phy_mac_route_header_len(&header), 10);
	zassert_equal(dect_phy_mac_route_header_encode(bytes, 9, &header), -EINVAL);
	zassert_equal(dect_phy_mac_route_header_encode(bytes, 10, &header), 10);
	zassert_equal(bytes[0], DECT_PHY_MAC_ROUTE_QOS_HIGH_SIGNALLING << 1);
}

ZTEST(harq_ft, test_sink_rd_to_rd_omits_own_address_and_relay_counts_hops)
{
	const uint8_t payload[] = {0x03, 'y'};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t next[DECT_DATA_MAX_LEN];
	struct dect_phy_mac_route_header decoded;
	uint16_t length;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	zassert_ok(dect_phy_mac_route_tx(3, payload, sizeof(payload), 8));
	length = route_child_take(2, pdu);
	zassert_equal(length, 9 + sizeof(payload));
	zassert_equal(pdu[1], 0x9d);
	zassert_ok(dect_phy_mac_route_header_decode(pdu, length, &decoded));
	zassert_equal(decoded.source, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(decoded.destination, 3);
	zassert_equal(decoded.hops, 1);
	zassert_equal(decoded.limit, 8);
	zassert_ok(dect_phy_mac_route_tx(DECT_PHY_MAC_ROUTE_BROADCAST_ID, payload,
					 sizeof(payload), 8));
	zassert_equal(route_child_take(2, next), 5 + sizeof(payload));
	zassert_equal(next[1], 0xa5);
	zassert_equal(delivered_count, 0);
	zassert_equal(dect_phy_mac_route_downlink_tx(0, payload, sizeof(payload)), -EINVAL);
	dect_common_settings_mac_backend_get_fake.return_val = false;
	zassert_equal(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)), -EACCES);

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 0));
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	zassert_equal(route_child_take(3, next), length);
	zassert_equal(next[6], 2);
	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 3;
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_route_rx(2, 102, next, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.source, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(delivered_header.hops, 2);
	zassert_equal(delivered_length, sizeof(payload));
	zassert_mem_equal(delivered_sdu, payload, sizeof(payload));
}

ZTEST(harq_ft, test_broadcast_delivers_and_refloods_to_all_neighbours_except_ingress)
{
	struct dect_phy_mac_route_header header = {
		.source = 1,
		.destination = DECT_PHY_MAC_ROUTE_BROADCAST_ID,
		.hops = 1,
		.limit = 8,
		.sequence = 5,
		.routing_type = DECT_PHY_MAC_ROUTE_RD_TO_RD,
		.hop_count_present = true,
		.hop_limit_present = true,
	};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t next[DECT_DATA_MAX_LEN];
	uint16_t length;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	route_ft_child_add(3, 103);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(4, 104, 0));
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.source, 1);
	zassert_equal(delivered_header.destination, DECT_PHY_MAC_ROUTE_BROADCAST_ID);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 0);
	zassert_equal(route_child_take(3, next), length);
	zassert_equal(next[6], 2);
	zassert_equal(route_child_take(4, next), length);
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 1);
	route_child_idle(3);

	dect_phy_mac_client_parent_matches_fake.return_val = false;
	header.source = 3;
	header.sequence = 6;
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, length));
	zassert_equal(delivered_count, 2);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.arg0_val, 1);
	zassert_equal(route_child_take(4, next), length);
	route_child_idle(3);

	/* Hop limit reached: delivered locally, not forwarded, not an error. */
	header.sequence = 7;
	header.hops = 8;
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, length));
	zassert_equal(delivered_count, 3);
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	route_child_idle(4);

	/* A relay without a further next hop has still handled the data. */
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = NULL;
	header.sequence = 8;
	header.hops = 1;
	length = route_pdu_build(pdu, &header);
	dect_phy_mac_ft_assoc_pt_remove(4);
	zassert_ok(dect_phy_mac_route_rx(3, 103, pdu, length));
	zassert_equal(delivered_count, 4);

	/* A PT outside a cluster delivers without forwarding. */
	dect_phy_mac_ft_assoc_clear_all();
	beacon_data.running = false;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	header.source = 1;
	header.sequence = 9;
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 5);
}

ZTEST(harq_ft, test_multicast_membership_controls_delivery_not_flooding)
{
	struct dect_phy_mac_route_header header = {
		.source = 1,
		.destination = 0x1000,
		.hops = 1,
		.limit = 8,
		.sequence = 1,
		.routing_type = DECT_PHY_MAC_ROUTE_RD_TO_RD,
		.hop_count_present = true,
		.hop_limit_present = true,
	};
	const uint8_t payload[] = {0xff, 2};
	uint32_t groups[4];
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t next[DECT_DATA_MAX_LEN];
	uint16_t length;

	zassert_false(dect_phy_mac_route_is_mcast(0xfff));
	zassert_true(dect_phy_mac_route_is_mcast(0x1000));
	zassert_true(dect_phy_mac_route_is_mcast(0x100f));
	zassert_false(dect_phy_mac_route_is_mcast(0x1010));
	zassert_equal(dect_phy_mac_route_mcast_join(0xfff), -EINVAL);
	zassert_ok(dect_phy_mac_route_mcast_join(0x1000));
	zassert_equal(dect_phy_mac_route_mcast_join(0x1000), -EALREADY);
	zassert_ok(dect_phy_mac_route_mcast_join(0x1001));
	zassert_equal(dect_phy_mac_route_mcast_join(0x1002), -ENOMEM);
	zassert_equal(dect_phy_mac_route_mcast_leave(0x1002), -ENOENT);
	zassert_equal(dect_phy_mac_route_mcast_leave(0), -EINVAL);
	zassert_equal(dect_phy_mac_route_mcast_groups_get(groups, ARRAY_SIZE(groups)), 2);
	zassert_equal(groups[0], 0x1000);
	zassert_equal(groups[1], 0x1001);
	zassert_true(dect_phy_mac_route_mcast_is_member(0x1001));
	zassert_false(dect_phy_mac_route_mcast_is_member(0x1002));

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(4, 104, 0));
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(delivered_header.destination, 0x1000);
	zassert_equal(route_child_take(4, next), length);
	header.destination = 0x1003;
	header.sequence = 2;
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(route_child_take(4, next), length);
	zassert_ok(dect_phy_mac_route_mcast_leave(0x1000));
	header.destination = 0x1000;
	header.sequence = 3;
	length = route_pdu_build(pdu, &header);
	zassert_ok(dect_phy_mac_route_rx(1, 101, pdu, length));
	zassert_equal(delivered_count, 1);
	zassert_equal(route_child_take(4, next), length);

	/* Locally originated group data goes to the parent and to PT children. */
	zassert_ok(dect_phy_mac_route_tx(0x1000, payload, sizeof(payload), 4));
	zassert_equal(dect_phy_mac_ctrl_routed_tx_fake.call_count, 1);
	zassert_equal(route_child_take(4, next), DECT_PHY_MAC_ROUTE_HEADER_LEN + sizeof(payload));
	zassert_equal(delivered_count, 1);
}

ZTEST(harq_ft, test_cached_downlink_uses_learned_child_until_reset_or_expiry)
{
	uint8_t uplink[] = {0, 0x10, 0, 0, 0, 3, 0xff};
	const uint8_t payload[] = {0xff, 1};
	const uint16_t length = DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN + sizeof(payload);
	uint8_t pdu[DECT_DATA_MAX_LEN];

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	route_ft_child_add(5, 105);
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	zassert_equal(route_child_take(2, pdu), length);
	zassert_equal(route_child_take(5, pdu), length);

	/* Uplink from the non-adjacent RD 3 through child 2 is learned. */
	zassert_ok(dect_phy_mac_route_rx(2, 102, uplink, sizeof(uplink)));
	zassert_equal(delivered_count, 1);
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	zassert_equal(route_child_take(2, pdu), length);
	route_child_idle(5);

	/* A direct child is never cached; a newer path replaces the old one. */
	uplink[5] = 5;
	zassert_ok(dect_phy_mac_route_rx(5, 105, uplink, sizeof(uplink)));
	uplink[5] = 3;
	zassert_ok(dect_phy_mac_route_rx(5, 105, uplink, sizeof(uplink)));
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	zassert_equal(route_child_take(5, pdu), length);
	route_child_idle(2);
	zassert_ok(dect_phy_mac_route_downlink_tx(5, payload, sizeof(payload)));
	zassert_equal(route_child_take(5, pdu), length);
	route_child_idle(2);

	/* Resetting the cached child floods again. */
	dect_phy_mac_route_peer_reset(5);
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	zassert_equal(route_child_take(2, pdu), length);
	zassert_equal(route_child_take(5, pdu), length);

	/* An expired entry floods. */
	zassert_ok(dect_phy_mac_route_rx(2, 102, uplink, sizeof(uplink)));
	for (int i = 0; i < ARRAY_SIZE(route_cache.downlink); i++) {
		route_cache.downlink[i].time -=
			CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL_LIFETIME_S * MSEC_PER_SEC;
	}
	zassert_ok(dect_phy_mac_route_downlink_tx(3, payload, sizeof(payload)));
	zassert_equal(route_child_take(2, pdu), length);
	zassert_equal(route_child_take(5, pdu), length);

	/* A full cache replaces the oldest entry. */
	memset(route_cache.downlink, 0, sizeof(route_cache.downlink));
	for (int i = 0; i < ARRAY_SIZE(route_cache.downlink); i++) {
		uplink[5] = 10 + i;
		zassert_ok(dect_phy_mac_route_rx(2, 102, uplink, sizeof(uplink)));
	}
	route_cache.downlink[1].time -= 1000;
	uplink[5] = 20;
	zassert_ok(dect_phy_mac_route_rx(2, 102, uplink, sizeof(uplink)));
	zassert_ok(dect_phy_mac_route_downlink_tx(11, payload, sizeof(payload)));
	zassert_equal(route_child_take(2, pdu), length);
	zassert_equal(route_child_take(5, pdu), length);
	zassert_ok(dect_phy_mac_route_downlink_tx(20, payload, sizeof(payload)));
	zassert_equal(route_child_take(2, pdu), length);
	route_child_idle(5);

	/* A cached child that no longer relays is not used. */
	dect_phy_mac_association_req_t pt_only = {0};

	zassert_ok(dect_phy_mac_ft_assoc_mode_update(2, 102, &pt_only));
	zassert_ok(dect_phy_mac_route_downlink_tx(20, payload, sizeof(payload)));
	zassert_equal(route_child_take(5, pdu), length);
	route_child_idle(2);
}

ZTEST(harq_ft, test_mode_response_ack_does_not_reset_or_claim_mesh)
{
	check_mode_response_pdu(true, 0, 4);
}

ZTEST(harq_ft, test_mode_response_nack_has_complete_reject_ie)
{
	check_mode_response_pdu(false, 0, 4);
}

ZTEST(harq_ft, test_association_response_mcs_never_exceeds_peer_capability)
{
	for (uint8_t mcs = 0; mcs <= 4; mcs++) {
		for (uint8_t max_mcs = 0; max_mcs <= 4; max_mcs++) {
			check_mode_response_pdu(true, mcs, max_mcs);
			check_mode_response_pdu(false, mcs, max_mcs);
		}
	}
}

ZTEST(harq_ft, test_ft_data_mcs_limit_and_lower_limit_reservation)
{
	const uint8_t data[] = {0x42};
	struct dect_phy_mac_ft_assoc_tx_info info;
	sys_dlist_t sdus;

	zassert_ok(dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(1, 101, 1, 4, true));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 4, 0));
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_ft_assoc_tx_occasion(1, 4, 3, &info, &sdus) > 0);
	zassert_equal(info.mcs, 4);
	zassert_equal(dect_phy_mac_ft_assoc_peer_mcs_update_begin(1, 0), -EBUSY);
	dect_phy_mac_ft_assoc_tx_occasion_complete(1);
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus),
						       dect_phy_mac_sdu_t, dnode);

		dect_phy_mac_mem_free(sdu);
	}

	zassert_equal(dect_phy_mac_ft_assoc_peer_mcs_update_begin(1, 0), 1);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 4, 0));
	sys_dlist_init(&sdus);
	zassert_equal(dect_phy_mac_ft_assoc_tx_occasion(1, 4, 3, &info, &sdus), -EBUSY);
	zassert_true(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1) > 0);
	dect_phy_mac_ft_assoc_peer_mcs_update_cancel(1);

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_ft_assoc_tx_occasion(1, 4, 3, &info, &sdus) > 0);
	zassert_equal(info.mcs, 4);
	dect_phy_mac_ft_assoc_tx_occasion_complete(1);
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus),
						       dect_phy_mac_sdu_t, dnode);

		dect_phy_mac_mem_free(sdu);
	}

	zassert_equal(dect_phy_mac_ft_assoc_peer_mcs_update_begin(1, 0), 1);
	dect_phy_mac_ft_assoc_peer_mcs_update_complete(1, 101, 0);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 4, 0));
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_ft_assoc_tx_occasion(1, 4, 3, &info, &sdus) > 0);
	zassert_equal(info.mcs, 0);
	dect_phy_mac_ft_assoc_tx_occasion_complete(1);
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus),
						       dect_phy_mac_sdu_t, dnode);

		dect_phy_mac_mem_free(sdu);
	}
}

ZTEST(harq_ft, test_lower_peer_mcs_update_rejected_with_active_harq)
{
	const uint8_t data[] = {0x42};
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = 101,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
		.rx_mcs = 4,
	};
	dect_phy_mac_common_header_t common = {.transmitter_id = 1};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = 1,
		.flow_id = DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1,
	};

	owned_cluster();
	prepare(1, 0x42);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, data, sizeof(data), 4, 0));
	uint32_t queued_bytes = dect_phy_mac_ft_assoc_tx_queue_bytes_get(1);

	capability.max_mcs = 0;
	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_association_req_handle(
		&pdc, &common, &request, &capability);
	zassert_true(ra_resp_tx.pending);
	zassert_false(ra_resp_tx.association);
	zassert_equal(ra_resp_tx.data[13] >> 7, 0);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), queued_bytes);
	dect_phy_mac_cluster_beacon_direct_state_reset();
}

ZTEST(harq_ft, test_rd_capability_soft_buffer_size_from_bits)
{
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(0), 0);
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(16000), 0);
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(25343), 0);
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(25344), 1);
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(32000), 2);
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(2048000), 8);
	zassert_equal(dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(UINT32_MAX), 8);
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
static const uint8_t security_test_integrity_key[16] = {1, 2, 3};
static const uint8_t security_test_cipher_key[16] = {4, 5, 6};

static void security_enable(void)
{
	settings.common.transmitter_id = 99;
	dect_phy_mac_security_configure(
		99, true, security_test_integrity_key, security_test_cipher_key);
}

static void secured_ft_unprotect(uint8_t *pdu, size_t length, uint32_t receiver)
{
	uint8_t iv[16];
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(pdu[0] & 0xf);
	uint16_t sequence = (pdu[0] & 0xf) == DECT_PHY_MAC_HEADER_TYPE_BEACON ?
		0 : sys_get_be16(pdu + 1) & 0xfff;

	zassert_equal((pdu[0] >> 4) & 3, 2);
	zassert_equal(pdu[header_len], 0x50);
	zassert_equal(pdu[header_len + 1], 5);
	zassert_ok(dect_phy_mac_sec_iv(
		iv, 99, receiver, sys_get_be32(pdu + header_len + 3), sequence));
	zassert_ok(dect_phy_mac_sec_unprotect(
		pdu, length, header_len + 7, security_test_integrity_key,
		security_test_cipher_key, iv));
}

ZTEST(harq_ft, test_secured_beacon_has_unique_hpc_and_exact_transport_size)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint32_t previous_hpc = 0;
	uint8_t pdu[DECT_DATA_MAX_LEN];

	security_enable();
	for (int i = 0; i < 2; i++) {
		union nrf_modem_dect_phy_hdr phy;
		uint8_t *end = pdu;
		int slots = dect_phy_mac_cluster_beacon_encode(&params, true, &end, &phy);

		zassert_true(slots >= 0);
		zassert_equal(end - pdu, dect_common_utils_slots_in_bytes(slots, 0));
		uint32_t hpc = sys_get_be32(pdu + 11);

		if (i) {
			zassert_equal(hpc, previous_hpc + 1);
		}
		previous_hpc = hpc;
		secured_ft_unprotect(pdu, end - pdu, UINT32_MAX);
		zassert_equal(pdu[15] & 0x3f, DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON);
	}
}

ZTEST(harq_ft, test_secured_network_beacon_is_ciphered_with_its_own_hpc)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	union nrf_modem_dect_phy_hdr phy;
	uint8_t cluster[DECT_DATA_MAX_LEN];
	uint8_t network[DECT_DATA_MAX_LEN];
	uint8_t *cluster_end = cluster;
	uint8_t *network_end = network;

	security_enable();
	/* TS 103 636-4 V2.2.1, clause 6.4.2.2: secured Network Beacon is ciphered. */
	int network_slots = cluster_nw_beacon_encode(&params, 0, &network_end, &phy);
	int cluster_slots = dect_phy_mac_cluster_beacon_encode(&params, true, &cluster_end, &phy);

	zassert_true(network_slots >= 0);
	zassert_true(cluster_slots >= 0);
	zassert_equal(network_end - network, dect_common_utils_slots_in_bytes(network_slots, 0));
	zassert_equal(sys_get_be32(cluster + 11), sys_get_be32(network + 11) + 1,
		      "Every beacon has its own HPC");
	secured_ft_unprotect(network, network_end - network, UINT32_MAX);
	zassert_equal(network[15] & 0x3f, DECT_PHY_MAC_IE_TYPE_NETWORK_BEACON);
	zassert_equal(network[16], 9, "Network Beacon IE with the Clusters Max TX Power");
	zassert_equal(sys_get_be16(network + 19), 1665, "Next Cluster Channel");
}

/* The Resource Allocation IEs of the association response, in the order of the response */
static uint8_t association_response_resource_allocs(uint32_t long_rd_id,
						    dect_phy_mac_resource_alloc_ie_t *ies,
						    uint8_t max_count)
{
	struct dect_phy_commmon_op_pdc_rcv_params rx = {
		.last_received_pcc_transmitter_short_rd_id = 101,
	};
	dect_phy_mac_common_header_t common = {.transmitter_id = long_rd_id};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
	};
	union nrf_modem_dect_phy_hdr phy;
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	dect_phy_mac_type_header_t type;
	sys_dlist_t sdus;
	uint8_t count = 0;

	zassert_true(dect_phy_mac_cluster_beacon_association_resp_pdu_encode(
			     &rx, &common, &request, long_rd_id, &end, &phy, true, 0,
			     DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_OTHER, 1, 1, false) >= 0);
	zassert_true(dect_phy_mac_pdu_type_header_decode(pdu, end - pdu, &type));
	uint8_t header_length = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + header_length, end - pdu - header_length,
						 &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t,
						       dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE &&
		    count < max_count) {
			ies[count++] = sdu->message.resource_alloc;
		}
		dect_phy_mac_mem_free(sdu);
	}

	return count;
}

static bool association_response_resource_alloc(uint32_t long_rd_id,
						dect_phy_mac_resource_alloc_ie_t *ie)
{
	return association_response_resource_allocs(long_rd_id, ie, 1) > 0;
}

ZTEST(harq_ft, test_association_response_carries_the_scheduled_access_allocation)
{
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 2, .ul_slots = 2, .period_frames = 10,
	};
	dect_phy_mac_resource_alloc_ie_t ie;

	settings.rach.start_subslot = 12;
	settings.rach.length_slots = 14;
	settings.rach.response_window_length = 15;
	settings.rach.repetition = 2;
	settings.rach.fill_percentage = 100;
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();

	/* A PT that is not in the table stays in the random access time */
	zassert_false(association_response_resource_alloc(1, &ie));

	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	/* The place is allocated ahead of the response, which only reads it */
	zassert_false(association_response_resource_alloc(1, &ie));
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_true(association_response_resource_alloc(1, &ie));
	/* The random access resource is in the odd frames from the slot 6, and the response
	 * window of a request in its end goes on to the slots 0 to 5 of the next frame, so the
	 * first free slots of the period are at the start of the frame 1, the uplink first.
	 */
	zassert_equal(ie.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL);
	zassert_true(ie.dl.length_in_slots);
	zassert_equal(ie.ul.start_subslot, 0);
	zassert_equal(ie.ul.length, 2);
	zassert_equal(ie.dl.start_subslot, 4);
	zassert_equal(ie.dl.length, 2);
	zassert_equal(ie.repeat, DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES);
	zassert_equal(ie.repetition, 10);
	zassert_true(ie.sfn_present);
	zassert_equal(ie.sfn_value, 1);

	/* The PT keeps its place when it associates again, and the next PT gets another one */
	zassert_true(association_response_resource_alloc(1, &ie));
	zassert_equal(ie.sfn_value, 1);
	zassert_equal(ie.ul.start_subslot, 0);
	zassert_ok(dect_phy_mac_sa_table_set(2, &service));
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_true(association_response_resource_alloc(2, &ie));
	/* The even frames have the slots 6 to 23 free */
	zassert_equal(ie.sfn_value, 2);
	zassert_equal(ie.ul.start_subslot, 12);
	/* The place is released with the cluster */
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_false(dect_phy_mac_sa_table_get(1)->allocated);
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

ZTEST(harq_ft, test_scheduled_access_rx_windows_cover_the_places_of_the_pts)
{
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 2, .ul_slots = 2, .period_frames = 10,
	};
	struct cluster_sa_rx_window window[CLUSTER_SA_RX_MAX];

	settings.rach.start_subslot = 12;
	settings.rach.length_slots = 14;
	settings.rach.response_window_length = 15;
	settings.rach.repetition = 2;
	settings.rach.fill_percentage = 100;
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();

	zassert_equal(cluster_sa_rx_windows_build(window, ARRAY_SIZE(window)), 0);
	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	zassert_ok(dect_phy_mac_sa_table_set(2, &service));
	dect_phy_mac_cluster_beacon_sa_allocate();
	/* The FT receives in the uplink part of each place, and the downlink part is free for the
	 * response.
	 */
	zassert_equal(cluster_sa_rx_windows_build(window, ARRAY_SIZE(window)), 2);
	zassert_equal(window[0].period_frames, 10);
	zassert_equal(window[0].first_frame, 1);
	zassert_equal(window[0].start_slot, 0);
	zassert_equal(window[0].end_slot, 2);
	zassert_equal(window[1].first_frame, 2);
	zassert_equal(window[1].start_slot, 6);
	zassert_equal(window[1].end_slot, 8);
	/* No more windows than the room that is given */
	zassert_equal(cluster_sa_rx_windows_build(window, 1), 1);

	dect_phy_mac_cluster_beacon_tx_stop();
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

ZTEST(harq_ft, test_scheduled_access_has_room_beside_the_throughput_random_access)
{
	const struct dect_phy_mac_sa_service every_other = {
		.dl_slots = 1, .ul_slots = 1, .period_frames = 2,
	};
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 1, .ul_slots = 1, .period_frames = 8,
	};
	const struct dect_phy_mac_sa_service every_frame = {
		.dl_slots = 1, .ul_slots = 0, .period_frames = 1,
	};
	dect_phy_mac_resource_alloc_ie_t ie;

	/* The throughput profile of an FT with the default scheduled access options: 22 slots
	 * from the subslot 2, the response window 8, and the random access resource every 2
	 * frames.
	 */
	settings.rach.start_subslot = 2;
	settings.rach.length_slots = 22;
	settings.rach.response_window_length = 8;
	settings.rach.repetition = 2;
	settings.rach.fill_percentage = 100;
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();

	/* The random access resource and its response window leave nothing in its frames */
	zassert_ok(dect_phy_mac_sa_table_set(1, &every_frame));
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_false(dect_phy_mac_sa_table_get(1)->allocated);
	dect_phy_mac_sa_table_clear();

	/* A period of 2 frames meets the beacon frame in its even frames and the random access
	 * resource in its odd frames
	 */
	zassert_ok(dect_phy_mac_sa_table_set(2, &every_other));
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_false(dect_phy_mac_sa_table_get(2)->allocated);
	dect_phy_mac_sa_table_clear();

	/* A period of 8 frames takes the even frames that avoid the beacon, RA, and LMS */
	zassert_ok(dect_phy_mac_sa_table_set(2, &service));
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_true(association_response_resource_alloc(2, &ie));
	zassert_equal(ie.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL);
	zassert_equal(ie.repetition, 8);
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

static void throughput_ra_every_2_frames_set(void)
{
	settings.rach.start_subslot = 2;
	settings.rach.length_slots = 22;
	settings.rach.response_window_length = 8;
	settings.rach.repetition = 2;
	settings.rach.fill_percentage = 100;
}

/* Slots of the cycle that the Resource Allocation IEs have */
static uint32_t resource_alloc_cycle_slots(const dect_phy_mac_resource_alloc_ie_t *ies,
					   uint8_t count)
{
	uint32_t slots = 0;

	for (uint8_t i = 0; i < count; i++) {
		slots += (ies[i].dl.length + ies[i].ul.length) * (100 / ies[i].repetition);
	}

	return slots;
}

ZTEST(harq_ft, test_association_response_gives_a_new_pt_a_part_of_the_share)
{
	const struct dect_phy_mac_sa_entry *entry;
	dect_phy_mac_resource_alloc_ie_t ies[4];
	uint32_t first_slots;
	uint8_t count;

	throughput_ra_every_2_frames_set();
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();

	/* The share is found ahead for the cluster, with no PT in the table */
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_equal(dect_phy_mac_sa_table_count(), 0);

	/* The first PT that associates gets all of it: the biggest pattern is in the first IE
	 * and the response carries the first 4 IEs at most
	 */
	count = association_response_resource_allocs(5, ies, ARRAY_SIZE(ies));
	zassert_true(count >= 1);
	zassert_equal(ies[0].repetition, 8);
	zassert_false(ies[0].add, "The first IE replaces the allocation");
	for (uint8_t i = 1; i < count; i++) {
		zassert_true(ies[i].add, "The next IEs are additional");
	}
	entry = dect_phy_mac_sa_table_get(5);
	zassert_not_null(entry);
	zassert_true(entry->automatic);
	zassert_true(entry->place_count >= count);
	zassert_equal(entry->places[0].service.dl_slots + entry->places[0].service.ul_slots, 19);
	first_slots = dect_phy_mac_sa_entry_cycle_slots(entry);

	/* The second one gets some of it, and the first PT has less than before */
	zassert_true(association_response_resource_alloc(6, &ies[0]));
	zassert_true(dect_phy_mac_sa_table_get(6)->allocated);
	zassert_true(dect_phy_mac_sa_entry_cycle_slots(dect_phy_mac_sa_table_get(6)) > 0);
	zassert_true(dect_phy_mac_sa_entry_cycle_slots(dect_phy_mac_sa_table_get(5)) < first_slots);

	/* A release gives the share to the other one again, as the work queue does */
	dect_phy_mac_sa_table_release(5);
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_equal(dect_phy_mac_sa_entry_cycle_slots(dect_phy_mac_sa_table_get(6)),
		      first_slots);
	dect_phy_mac_cluster_beacon_tx_stop();
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

ZTEST(harq_ft, test_random_access_in_some_frames_leaves_most_of_the_cycle_to_scheduled_access)
{
	dect_phy_mac_resource_alloc_ie_t ies[DECT_PHY_MAC_SA_MAX_PLACES];
	const struct dect_phy_mac_sa_entry *entry;
	uint8_t count;

	/* The throughput profile of an FT with the default scheduled access options: 22 slots
	 * from the subslot 2 every 10 frames, the response window 8
	 */
	throughput_ra_every_2_frames_set();
	settings.rach.repetition = 10;
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_cluster_beacon_sa_allocate();

	count = association_response_resource_allocs(5, ies, 4);
	entry = dect_phy_mac_sa_table_get(5);
	zassert_not_null(entry);
	zassert_true(count >= 1);
	zassert_true(entry->place_count >= count);
	/* More than half of the 2400 slots of the cycle, where the random access in every second
	 * frame left a fifth of them
	 */
	zassert_true(dect_phy_mac_sa_entry_cycle_slots(entry) > 1200,
		     "%u slots", dect_phy_mac_sa_entry_cycle_slots(entry));
	zassert_true(resource_alloc_cycle_slots(ies, count) > 0);
	/* Re-associating (e.g. relay operating-mode update) when the response carries fewer than
	 * all places clears announced so the follow-up announcement delivers every place again.
	 */
	if (entry->place_count > count) {
		dect_phy_mac_sa_table_announced_set(5);
		zassert_false(dect_phy_mac_sa_entry_announce_needed(entry));
		zassert_equal(association_response_resource_allocs(5, ies, 4), count);
		zassert_true(dect_phy_mac_sa_entry_announce_needed(entry));
	}
	dect_phy_mac_cluster_beacon_tx_stop();
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

ZTEST(harq_ft, test_changed_scheduled_access_places_are_sent_to_the_associated_pt)
{
	struct dect_phy_mac_ft_assoc_tx_info info;
	dect_phy_mac_resource_alloc_ie_t ies[DECT_PHY_MAC_SA_MAX_PLACES];
	dect_phy_mac_resource_alloc_ie_t ie;
	const struct dect_phy_mac_sa_entry *entry;
	uint8_t found = 0;
	sys_dlist_t sdus;

	throughput_ra_every_2_frames_set();
	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		5, 105, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(
		6, 106, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1));
	dect_phy_mac_cluster_beacon_sa_allocate();

	/* The first PT gets its places in the association response, and the second PT takes
	 * some of them
	 */
	zassert_true(association_response_resource_alloc(5, &ie));
	zassert_true(association_response_resource_alloc(6, &ie));
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(5), 0);

	/* The work queue tells the first PT its new places, and the second PT knows them */
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_true(dect_phy_mac_ft_assoc_tx_queue_bytes_get(5) > 0);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(6), 0);
	entry = dect_phy_mac_sa_table_get(5);
	sys_dlist_init(&sdus);
	/* One IE for each place, in as many TX occasions as it takes */
	for (int occasion = 0; occasion < 8 && found < entry->place_count; occasion++) {
		if (dect_phy_mac_ft_assoc_tx_occasion(5, ft_ra_resp_max_slots(),
						      DECT_PHY_MAC_PDU_HEADER_SIZE, &info,
						      &sdus) <= 0) {
			break;
		}
		while (!sys_dlist_is_empty(&sdus)) {
			dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus),
							       dect_phy_mac_sdu_t, dnode);

			if (sdu->message_type == DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE &&
			    found < ARRAY_SIZE(ies)) {
				ies[found++] = sdu->message.resource_alloc;
			}
			dect_phy_mac_mem_free(sdu);
		}
		dect_phy_mac_ft_assoc_tx_occasion_complete(5);
	}
	zassert_equal(found, entry->place_count);
	zassert_false(ies[0].add, "The first IE replaces the allocation");
	for (uint8_t i = 1; i < found; i++) {
		zassert_true(ies[i].add);
	}
	zassert_equal(ies[0].dl.length + ies[0].ul.length,
		      entry->places[0].service.dl_slots + entry->places[0].service.ul_slots);
	zassert_equal(ies[0].dl.start_subslot, entry->places[0].alloc.dl_start_slot * 2);
	zassert_equal(ies[0].repetition, entry->places[0].service.period_frames);

	/* Places that were told are not sent again */
	dect_phy_mac_cluster_beacon_sa_allocate();
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(5), 0);
	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

ZTEST(harq_ft, test_secured_association_response_and_capability)
{
	struct dect_phy_commmon_op_pdc_rcv_params rx = {
		.last_received_pcc_transmitter_short_rd_id = 101,
	};
	dect_phy_mac_common_header_t common = {.transmitter_id = 1};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
	};
	union nrf_modem_dect_phy_hdr phy;
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	sys_dlist_t sdus;
	bool capability = false;

	security_enable();
	dect_phy_ctrl_modem_harq_soft_buf_size_get_fake.return_val = 25344;
	int slots = dect_phy_mac_cluster_beacon_association_resp_pdu_encode(
		&rx, &common, &request, common.transmitter_id, &end, &phy, true,
		peer_capability.max_mcs,
		DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_OTHER, 1, 1, false);

	zassert_true(slots >= 0);
	zassert_equal(end - pdu, dect_common_utils_slots_in_bytes(slots, 0));
	secured_ft_unprotect(pdu, end - pdu, 1);
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + 18, end - pdu - 18 - 5, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->mux_header.ie_type == DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE) {
			zassert_equal(sdu->mux_header.payload_length,
				      DECT_PHY_MAC_RD_CAPABILITY_IE_LEN);
			zassert_equal(sdu->mux_header.payload_ptr[2] >> 5, 1);
			/* Soft buffer 25344 bits (1), 2 HARQ processes (1) as in the modem */
			zassert_equal(sdu->mux_header.payload_ptr[5], (1 << 4) | (1 << 2));
			capability = true;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_true(capability);
}

static void secured_association_retry(int first_tx_status)
{
	const uint32_t child = 0x27b6dbd3;
	const uint16_t short_id = 47358;
	const uint32_t request_hpc = 0x44556677;
	uint8_t request[] = {
		0x22, 0x10, 0, 0, 0, 0, 99, 0x27, 0xb6, 0xdb, 0xd3,
		0x50, 5, DECT_PHY_MAC_SEC_RESYNC_HPC, 0x44, 0x55, 0x66, 0x77,
		0x4a, 5, 0x04, 0, 0x24, 0x24, 1,
		0x54, 7, 0, 0, 0, 0, 0, 0, 0,
		0x7e, 2, 0, 0,
		0x40, 5, 0, 0, 0, 0, 0,
		0, 0, 0, 0, 0,
	};
	uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE];
	uint32_t epoch = 0;
	static const uint8_t queued[] = {1, 2, 3, 4};

	security_enable();
	owned_cluster();
	/* TS 103 636-4 V2.2.1, clause 5.8.5: the PT copies the Beacon Nonce, the HPC of a recent
	 * ciphered beacon of this FT, into its request, and the FT rejects any other nonce.
	 */
	uint8_t beacon[64] = {1, 0x12, 0x34, 0x56, 0, 0, 0, 1, 0xc2, 0xe0, 0};
	uint8_t *beacon_end = beacon + 11;

	dect_phy_mac_security_beacon_nonce_age_set(DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS);
	zassert_ok(dect_phy_mac_security_tx(UINT32_MAX, beacon, &beacon_end, false, false));
	uint32_t beacon_nonce = sys_get_be32(beacon + 11);

	/* Inspect crypto without consuming radio time; separate tests cover timing budgets. */
	test_cycle_get_32_fake.custom_fake = NULL;
	test_cycle_get_32_fake.return_val = 0;
	zassert_ok(dect_phy_mac_sec_iv(iv, child, 99, request_hpc, 0));
	zassert_ok(dect_phy_mac_sec_protect(request, sizeof(request), 18,
		security_test_integrity_key, security_test_cipher_key, iv));
	for (int attempt = 0; attempt < 2; attempt++) {
		struct dect_phy_commmon_op_pdc_rcv_params rx = {
			.time = MS_TO_MODEM_TICKS(109) + attempt * MS_TO_MODEM_TICKS(20),
			.data_length = sizeof(request),
			.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
			.last_received_pcc_phy_len = 3,
			.last_received_pcc_transmitter_short_rd_id = short_id,
			.rx_status.handle = attempt ? ra_rx_restart.handle :
				DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
		};
		dect_phy_mac_type_header_t type;
		dect_phy_mac_common_header_t common = {0};
		dect_phy_mac_association_req_t decoded;
		uint8_t response[DECT_DATA_MAX_LEN];

		memcpy(rx.data, request, sizeof(request));
		zassert_equal(dect_phy_mac_security_rx(&rx), attempt);
		if (!attempt) {
			epoch = dect_phy_mac_security_epoch_get(child);
		} else {
			zassert_equal(dect_phy_mac_security_epoch_get(child), epoch,
				      "Duplicate request must not resynchronize again");
		}
		zassert_true(dect_phy_mac_pdu_type_header_decode(rx.data, rx.data_length, &type));
		zassert_true(dect_phy_mac_pdu_common_header_decode(
			rx.data + 1, rx.data_length - 1, &type, &common));
		zassert_true(dect_phy_mac_pdu_sdu_association_req_decode(
			rx.data + 13, 5, &decoded));
		decoded.token_present = true;
		decoded.token_nonce = beacon_nonce;
		dect_app_modem_time_now_fake.return_val = rx.time;
		dect_phy_mac_cluster_beacon_association_req_handle(
			&rx, &common, &decoded, &peer_capability);
		zassert_true(ra_resp_tx.pending);
		zassert_true(ra_resp_tx.association);
		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(child),
			      attempt && !first_tx_status);
		size_t length = ra_resp_tx.tx_op.data_size;

		memcpy(response, ra_resp_tx.data, length);
		zassert_equal(response[0], 0x22);
		zassert_equal(sys_get_be16(response + 1), 0x1000);
		zassert_equal(sys_get_be32(response + 3), child);
		zassert_equal(sys_get_be32(response + 7), 99);
		zassert_equal(sys_get_be32(response + 14), request_hpc + attempt + 1);
		secured_ft_unprotect(response, length, child);
		zassert_equal(response[18], 0x4b);
		zassert_equal(response[19], 1);
		zassert_equal(response[20], 0x9c);
		zassert_equal(nrf_modem_dect_phy_tx_fake.call_count, attempt + 1);
		zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
		zassert_true(ra_resp_tx.submitted, "Attempt %d: status %d, RX %u",
			     attempt, ra_response_timing.status, ra_resp_tx.rx_handle);
		struct dect_phy_common_op_completed_params completed = {
			.handle = ra_resp_tx.tx_op.handle,
			.time = dect_phy_mac_cluster_beacon_tx_end_get(&ra_resp_tx.tx_op),
			.status = attempt ? NRF_MODEM_DECT_PHY_SUCCESS : first_tx_status,
		};

		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb(&completed);
		zassert_equal(dect_phy_mac_ft_assoc_pt_is_associated(child),
			      attempt || !first_tx_status);
		if (!attempt && !first_tx_status) {
			zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(
				child, queued, sizeof(queued), 0, 0));
		}
	}
	uint32_t ids[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	int count = dect_phy_mac_ft_assoc_long_rd_ids_get(ids, ARRAY_SIZE(ids));
	int matches = 0;

	for (int i = 0; i < count; i++) {
		matches += ids[i] == child;
	}
	zassert_equal(matches, 1);
	if (!first_tx_status) {
		zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(child), sizeof(queued));
	}
}

ZTEST(harq_ft, test_secured_reference_association_retry_after_failed_response)
{
	secured_association_retry(-EIO);
}

ZTEST(harq_ft, test_secured_reference_association_retry_preserves_child_queue)
{
	secured_association_retry(NRF_MODEM_DECT_PHY_SUCCESS);
}

ZTEST(harq_ft, test_secured_prepared_data_and_harq_retry_are_identical)
{
	static const uint8_t payload[600] = {1, 2, 3, 4};
	uint8_t first[DECT_DATA_MAX_LEN];
	uint8_t retry[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy;
	uint16_t first_len, retry_len;
	dect_phy_feedback_t nack = {0};

	security_enable();
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_ok(dect_phy_mac_harq_tx_prepared_get(1, first, sizeof(first), &first_len, &phy));
	const struct dect_phy_header_type2_format0_t *header = (const void *)&phy;

	zassert_equal(first_len, dect_common_utils_slots_in_bytes(header->packet_length, 0));
	zassert_true(header->packet_length <
		     ft_ra_resp_max_slots());
	nack.format1.format = 1;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &nack),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	zassert_ok(dect_phy_mac_harq_tx_retx_get(1, retry, sizeof(retry), &retry_len, &phy));
	zassert_equal(retry_len, first_len);
	zassert_mem_equal(retry, first, first_len);
	secured_ft_unprotect(retry, retry_len, 1);
	zassert_equal(retry[10] & 0x3f, DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1);
}

ZTEST(harq_ft, test_secured_pipeline_keeps_second_ciphertext_after_first_ack)
{
	static const uint8_t payload[600] = {0x42};
	uint8_t first[DECT_DATA_MAX_LEN];
	uint8_t second[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr header;
	uint16_t first_len, second_len;
	uint32_t response;

	security_enable();
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &response));
	zassert_ok(dect_phy_mac_harq_resp_data_get(
		response, first, sizeof(first), &first_len, &header));
	dect_phy_mac_harq_resp_complete(response, true);
	zassert_ok(dect_phy_mac_harq_resp_reserve(1, &response));
	zassert_ok(dect_phy_mac_harq_resp_data_get(
		response, second, sizeof(second), &second_len, &header));
	dect_phy_mac_harq_resp_complete(response, true);
	zassert_not_equal(sys_get_be16(first + 1) & 0xfff, sys_get_be16(second + 1) & 0xfff);
	ack(1);
	zassert_equal(dect_phy_mac_harq_tx_process_feedback_handle(1, 1, NULL),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	zassert_ok(dect_phy_mac_harq_tx_process_retx_get(
		1, 1, first, sizeof(first), &first_len, &header));
	zassert_equal(first_len, second_len);
	zassert_mem_equal(first, second, second_len);
	secured_ft_unprotect(first, first_len, 1);
}

ZTEST(harq_ft, test_secured_pipeline_drains_before_local_counter_rollover)
{
	static const uint8_t payload[] = {0x42};
	uint8_t pdu[64];
	uint8_t *end;
	union nrf_modem_dect_phy_hdr header = {0};
	uint32_t epoch;

	security_enable();
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	for (int seq = 0; seq <= 0xfff; seq++) {
		memset(pdu, 0, sizeof(pdu));
		pdu[0] = DECT_PHY_MAC_HEADER_TYPE_UNICAST;
		sys_put_be32(1, pdu + 3);
		sys_put_be32(99, pdu + 7);
		pdu[11] = 0xc2;
		end = pdu + 12;
		zassert_ok(dect_phy_mac_security_tx_epoch(1, pdu, &end, false, false, &epoch));
	}
	zassert_equal(sys_get_be16(pdu + 1) & 0xfff, 0xfff);
	zassert_ok(dect_phy_mac_harq_tx_new_process(1, 0, pdu, end - pdu, &header, epoch));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	uint32_t queued = dect_phy_mac_ft_assoc_tx_queue_bytes_get(1);

	zassert_true(queued > 0);
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), queued);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	ack(1);
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1), 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_PREPARED);
}

ZTEST(harq_ft, test_secured_old_epoch_cannot_be_installed_after_resync)
{
	static const uint8_t payload[] = {1, 2, 3, 4};
	uint8_t old_pdu[DECT_DATA_MAX_LEN];
	uint8_t resync[64] = {DECT_PHY_MAC_HEADER_TYPE_UNICAST};
	uint8_t *end = resync + 12;
	union nrf_modem_dect_phy_hdr phy;
	uint16_t length;

	security_enable();
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	uint32_t old_epoch = dect_phy_mac_security_epoch_get(1);

	zassert_not_equal(old_epoch, 0);
	zassert_ok(dect_phy_mac_harq_tx_prepared_get(
		1, old_pdu, sizeof(old_pdu), &length, &phy));
	zassert_equal(dect_phy_mac_harq_tx_new(1, old_pdu, length, &phy), -ESTALE);
	zassert_equal(dect_phy_mac_harq_tx_prepare(1, old_pdu, length, &phy), -ESTALE);
	sys_put_be32(1, resync + 3);
	sys_put_be32(99, resync + 7);
	resync[11] = 0xc2;
	zassert_ok(dect_phy_mac_security_tx(1, resync, &end, true, false));
	zassert_not_equal(dect_phy_mac_security_epoch_get(1), old_epoch);
	zassert_equal(dect_phy_mac_harq_tx_prepare_epoch(1, old_pdu, length, &phy, old_epoch),
		      -ESTALE);
	zassert_equal(dect_phy_mac_ft_assoc_harq_tx_prepare_epoch(
		1, old_pdu, length, &phy, old_epoch), -ESTALE);
	zassert_equal(dect_phy_mac_harq_tx_new_epoch(1, old_pdu, length, &phy, old_epoch),
		      -ESTALE);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_ok(dect_phy_mac_harq_tx_prepared_get(
		1, old_pdu, sizeof(old_pdu), &length, &phy));
}

ZTEST(harq_ft, test_secured_cached_data_cannot_survive_peer_retirement)
{
	static const uint8_t payload[] = {1, 2, 3, 4};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy;
	uint16_t length;
	dect_phy_feedback_t nack = {0};

	security_enable();
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	dect_phy_mac_security_peer_retire(1);
	zassert_equal(dect_phy_mac_harq_tx_prepared_get(1, pdu, sizeof(pdu), &length, &phy),
		      -ESTALE);
	dect_phy_mac_harq_tx_flush(1);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 0, 0));
	dect_phy_mac_cluster_beacon_harq_prepare_worker(NULL);
	zassert_ok(dect_phy_mac_harq_tx_prepared_get(1, pdu, sizeof(pdu), &length, &phy));
	nack.format1.format = 1;
	zassert_equal(dect_phy_mac_harq_tx_feedback_handle(1, &nack),
		      DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
	dect_phy_mac_security_peer_retire(1);
	zassert_equal(dect_phy_mac_harq_tx_retx_get(1, pdu, sizeof(pdu), &length, &phy), -ESTALE);
}
#endif

static uint8_t modem_mcs_max;

static int modem_mcs_max_get(uint8_t *mcs_max)
{
	*mcs_max = modem_mcs_max;
	return 0;
}

static uint8_t own_capability_max_mcs_get(void)
{
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu;
	uint8_t max_mcs;

	sys_dlist_init(&sdus);
	zassert_ok(dect_phy_mac_capability_sdu_append(&sdus));
	sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
	zassert_true(sys_dlist_is_empty(&sdus));
	max_mcs = sdu->message.rd_capability.max_mcs;
	dect_phy_mac_mem_free(sdu);
	return max_mcs;
}

static uint8_t modem_power_class;
static int8_t modem_rx_gain_db;

static int modem_band_capability_get(uint8_t *power_class, int8_t *rx_gain_db)
{
	*power_class = modem_power_class;
	*rx_gain_db = modem_rx_gain_db;
	return 0;
}

static void own_capability_power_get(uint8_t *power_class, uint8_t *rx_gain)
{
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu;

	sys_dlist_init(&sdus);
	zassert_ok(dect_phy_mac_capability_sdu_append(&sdus));
	sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
	*power_class = sdu->message.rd_capability.power_class;
	*rx_gain = sdu->message.rd_capability.rx_gain;
	dect_phy_mac_mem_free(sdu);
}

/* TS 103 636-4 V2.2.1, Table 6.4.3.5-1: RD Power Class codes power class I to VIII from 0, and
 * RX Gain codes -10 dB to 6 dB in 2 dB steps from 0. The modem reports power classes from 1.
 */
ZTEST(harq_ft, test_rd_capability_power_class_and_rx_gain_from_modem)
{
	static const struct {
		uint8_t modem_class;
		int8_t modem_rx_gain_db;
		uint8_t power_class;
		uint8_t rx_gain;
	} cases[] = {
		{1, -10, 0, 0}, {2, -8, 1, 1}, {3, 0, 2, 5}, {4, 2, 3, 6}, {8, 6, 7, 8},
		/* Odd values round down, and values out of range are limited */
		{3, 3, 2, 6}, {3, -3, 2, 3}, {3, -20, 2, 0}, {3, 20, 2, 8},
		/* An unknown power class gets the lowest maximum power */
		{0, 0, DECT_PHY_MAC_RD_CAPA_POWER_CLASS_DEFAULT, 5},
		{9, 0, DECT_PHY_MAC_RD_CAPA_POWER_CLASS_DEFAULT, 5},
	};
	uint8_t power_class;
	uint8_t rx_gain;

	own_capability_power_get(&power_class, &rx_gain);
	zassert_equal(power_class, DECT_PHY_MAC_RD_CAPA_POWER_CLASS_DEFAULT,
		      "Without the modem band info, power class IV");
	zassert_equal(rx_gain, DECT_PHY_MAC_RD_CAPA_RX_GAIN_DEFAULT, "and 0 dB");
	dect_phy_ctrl_modem_band_capability_get_fake.custom_fake = modem_band_capability_get;
	for (int i = 0; i < ARRAY_SIZE(cases); i++) {
		modem_power_class = cases[i].modem_class;
		modem_rx_gain_db = cases[i].modem_rx_gain_db;
		own_capability_power_get(&power_class, &rx_gain);
		zassert_equal(power_class, cases[i].power_class, "Case %d: power class", i);
		zassert_equal(rx_gain, cases[i].rx_gain, "Case %d: RX gain", i);
	}
}

ZTEST(harq_ft, test_rd_capability_max_mcs_from_modem)
{
	static const uint8_t supported[] = {0, 1, 4, 6, DECT_PHY_MAC_RD_CAPA_MAX_MCS_MAX};

	zassert_equal(own_capability_max_mcs_get(), DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT,
		      "Without the modem capability, the nRF91x1 value");
	dect_phy_ctrl_modem_mcs_max_get_fake.custom_fake = modem_mcs_max_get;
	settings.tx.mcs = 1;
	for (int i = 0; i < ARRAY_SIZE(supported); i++) {
		modem_mcs_max = supported[i];
		zassert_equal(own_capability_max_mcs_get(), supported[i],
			      "Local TX MCS must not change the RX capability");
	}
	modem_mcs_max = DECT_PHY_MAC_RD_CAPA_MAX_MCS_MAX + 1;
	zassert_equal(own_capability_max_mcs_get(), DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT,
		      "A value outside Table 6.4.3.5-1 must not be advertised");
}

ZTEST(harq_ft, test_authentication_failure_and_unrelated_replay_are_not_acked)
{
	struct dect_phy_header_type2_format0_t header = {0};
	dect_phy_feedback_t feedback;

	dect_phy_mac_harq_rx_pcc_handle(100, 1, &header);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle_authenticated(100, -1, false));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.transmission_feedback0, 0);
	dect_phy_mac_harq_rx_pcc_handle(101, 1, &header);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle_authenticated(101, 10, false));
	dect_phy_mac_harq_rx_pcc_handle(102, 1, &header);
	zassert_true(dect_phy_mac_harq_rx_pdc_handle_authenticated(102, 10, true));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.transmission_feedback0, 1);
	dect_phy_mac_harq_rx_pcc_handle(103, 1, &header);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle_authenticated(103, 9, true));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.transmission_feedback0, 0);
}

static void ssr_register_receive(uint32_t source, uint32_t parent)
{
	uint8_t pdu[] = {0x40, 6, 0x0c, 0x10, 0, 0, 0, 0, 3, 0, 0, 0, 0};

	sys_put_be32(source, pdu + 4);
	sys_put_be32(parent, pdu + 9);
	zassert_ok(dect_phy_mac_ssr_rx(2, 102, pdu, sizeof(pdu)));
}

ZTEST(harq_ft, test_ssr_source_information_codec)
{
	const uint8_t wire[] = {0, 0, 0, 2, 0x40, 1, 7};
	dect_phy_mac_source_routing_t info;

	zassert_true(dect_phy_mac_pdu_source_routing_decode(wire, sizeof(wire), &info));
	zassert_equal(info.id, 2);
	zassert_equal(info.hop_limit, 4);
	zassert_equal(info.hop_count, 1);
	zassert_equal(info.validity, 7);
	zassert_equal(ssr_validity_ms(info.validity), 300000);
	uint8_t bad[sizeof(wire)];

	memcpy(bad, wire, sizeof(bad));
	bad[4] |= 1;
	zassert_false(dect_phy_mac_pdu_source_routing_decode(bad, sizeof(bad), &info));
	bad[4] = wire[4];
	bad[6] = 20;
	zassert_false(dect_phy_mac_pdu_source_routing_decode(bad, sizeof(bad), &info));
	for (int i = 0; i < sizeof(wire); i++) {
		zassert_false(dect_phy_mac_pdu_source_routing_decode(wire, i, &info));
	}
}

ZTEST(harq_ft, test_ssr_registration_and_multihop_downlink)
{
	uint8_t payload[] = {0x03, 0, 'p'};
	uint8_t pdu[128];
	uint8_t forwarded[128];
	struct ssr_pdu decoded;

	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	ssr_register_receive(2, 1);
	ssr_register_receive(3, 2);
	ssr_register_receive(4, 3);
	zassert_ok(dect_phy_mac_route_downlink_tx(4, payload, sizeof(payload)));
	int length = route_child_take_type(2, pdu, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION);

	zassert_ok(ssr_decode(pdu, length, &decoded));
	zassert_equal(decoded.next, 3);
	zassert_equal(decoded.route.routing_type, DECT_PHY_MAC_ROUTE_SOURCE_ROUTED);
	zassert_equal(decoded.route.source, DECT_PHY_MAC_ROUTE_BACKEND_ID);
	zassert_equal(decoded.route.destination, 4);
	zassert_mem_equal(pdu + decoded.payload_offset, payload, sizeof(payload));
	dect_common_settings_mac_backend_get_fake.return_val = false;
	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	route_ft_child_add(3, 103);
	zassert_ok(dect_phy_mac_ssr_rx(1, 101, pdu, length));
	length = route_child_take_type(3, forwarded, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION);
	zassert_ok(ssr_decode(forwarded, length, &decoded));
	zassert_equal(decoded.next, 4);
	settings.common.transmitter_id = 3;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(4, 104, 1));
	zassert_ok(dect_phy_mac_ssr_rx(2, 102, forwarded, length));
	length = route_child_take_type(4, pdu, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION);
	zassert_ok(ssr_decode(pdu, length, &decoded));
	zassert_equal(decoded.next, 0);
	settings.common.transmitter_id = 4;
	beacon_data.running = false;
	zassert_ok(dect_phy_mac_ssr_rx(3, 103, pdu, length));
	zassert_equal(delivered_count, 1);
	zassert_mem_equal(delivered_sdu, payload, sizeof(payload));
}

ZTEST(harq_ft, test_ssr_in_place_downlink_fills_headroom_and_matches_copy)
{
	const uint8_t payload[] = {0x03, 0, 'p'};
	uint8_t buf[DECT_PHY_MAC_ROUTE_TX_HEADROOM + sizeof(payload)];
	uint8_t copied[128];
	uint8_t placed[128];
	int length;

	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	ssr_register_receive(2, 1);
	ssr_register_receive(3, 2);
	ssr_register_receive(4, 3);
	ssr_register_receive(5, 4);
	zassert_ok(dect_phy_mac_route_downlink_tx(5, payload, sizeof(payload)));
	length = route_child_take_type(2, copied, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION);
	/* The longest configured source route uses the whole headroom. */
	zassert_equal(length, sizeof(buf));
	memset(buf, 0xa5, sizeof(buf));
	memcpy(buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM, payload, sizeof(payload));
	zassert_ok(dect_phy_mac_route_downlink_tx_in_place(
		5, buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM, sizeof(payload)));
	zassert_equal(route_child_take_type(2, placed, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION),
		      length);
	zassert_mem_equal(placed, copied, length);
	zassert_mem_equal(buf, copied, length);
}

static void route_full_mtu_budget_check(uint16_t length, bool source_routed)
{
	uint8_t expected[2][DECT_PHY_MAC_ROUTE_TX_HEADROOM + 1505];
	struct dect_phy_mac_mem_stats before, after;
	uint16_t prefix = source_routed ? DECT_PHY_MAC_ROUTE_SSR_PREFIX_MAX_LEN :
					  DECT_PHY_MAC_ROUTE_HEADER_LEN;
	uint16_t total = prefix + length;
	uint8_t type = source_routed ? DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION :
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = source_routed;
	route_ft_child_add(2, 102);
	if (source_routed) {
		ssr_register_receive(2, 1);
		ssr_register_receive(3, 2);
		ssr_register_receive(4, 3);
		ssr_register_receive(5, 4);
	}
	dect_phy_mac_mem_stats_get(&before);
	zassert_true(before.usage_valid);
	/* Leave room for one staging buffer and two queued SDUs, not another route copy. */
	size_t budget = 3 * (length + DECT_PHY_MAC_ROUTE_TX_HEADROOM) + 256;

	zassert_true(before.size > before.allocated + budget);
	void *reserved = dect_phy_mac_mem_alloc(before.size - before.allocated - budget);

	zassert_not_null(reserved);
	for (int round = 0; round < 20; round++) {
		uint8_t *buf = dect_phy_mac_mem_alloc(DECT_PHY_MAC_ROUTE_TX_HEADROOM + length);

		zassert_not_null(buf);
		uint8_t *data = buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM;

		for (int packet = 0; packet < 2; packet++) {
			for (int i = 0; i < length; i++) {
				data[i] = (uint8_t)(i * 37 + packet + round);
			}
			int ret = source_routed ?
				dect_phy_mac_route_downlink_tx_in_place(5, data, length) :
				dect_phy_mac_route_tx_in_place(5, data, length, 8);

			zassert_ok(ret);
			memcpy(expected[packet], data - prefix, total);
		}
		zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(2), 2 * total);
		memset(buf, 0xee, DECT_PHY_MAC_ROUTE_TX_HEADROOM + length);
		dect_phy_mac_mem_free(buf);
		int packet = 0;
		uint16_t offset = 0;

		while (packet < 2) {
			struct dect_phy_mac_ft_assoc_tx_info info;
			sys_dlist_t sdus = SYS_DLIST_STATIC_INIT(&sdus);

			zassert_true(dect_phy_mac_ft_assoc_tx_occasion(
				2, 4, DECT_PHY_MAC_PDU_HEADER_SIZE, &info, &sdus) > 0);
			while (!sys_dlist_is_empty(&sdus)) {
				sys_dnode_t *node = sys_dlist_get(&sdus);
				dect_phy_mac_sdu_t *sdu =
					CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);
				const dect_phy_mac_data_sdu_t *segment = &sdu->message.data_sdu;

				zassert_true(packet < 2);
				zassert_equal(segment->dlc_ie_type, type);
				zassert_equal(segment->seg_offset, offset);
				zassert_true(segment->data_length > 0);
				zassert_true(offset + segment->data_length <= total);
				zassert_mem_equal(segment->data, expected[packet] + offset,
						  segment->data_length);
				offset += segment->data_length;
				dect_phy_mac_mem_free(sdu);
				if (offset == total) {
					packet++;
					offset = 0;
				}
			}
			dect_phy_mac_ft_assoc_tx_occasion_complete(2);
		}
		zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(2), 0);
	}
	dect_phy_mac_mem_free(reserved);
	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_mem_stats_get(&after);
	zassert_equal(after.alloc_failures, before.alloc_failures);
	zassert_equal(after.allocated, before.allocated, "Routed TX leaked MAC heap memory");
}

ZTEST(harq_ft, test_routed_full_mtu_pair_fits_three_sdu_budget)
{
	route_full_mtu_budget_check(1285, false);
	route_full_mtu_budget_check(1505, false);
}

ZTEST(harq_ft, test_ssr_full_mtu_pair_fits_three_sdu_budget)
{
	route_full_mtu_budget_check(1285, true);
	route_full_mtu_budget_check(1505, true);
}

ZTEST(harq_ft, test_ssr_bounds_path_overhead_without_reducing_payload)
{
	static const uint8_t payload[1530] = {0x03};
	static const struct {
		uint16_t length;
		uint16_t overhead;
		uint8_t type;
	} cases[] = {
		{1505, 24, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION},
		{1520, 14, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION},
		{1527, 9, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION},
		{1530, 6, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING},
	};

	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	ssr_register_receive(2, 1);
	ssr_register_receive(3, 2);
	ssr_register_receive(4, 3);
	ssr_register_receive(5, 4);
	for (int i = 0; i < ARRAY_SIZE(cases); i++) {
		struct dect_phy_mac_ft_assoc_tx_info info;
		sys_dlist_t sdus = SYS_DLIST_STATIC_INIT(&sdus);

		zassert_ok(dect_phy_mac_route_downlink_tx(5, payload, cases[i].length));
		zassert_equal(dect_phy_mac_ft_assoc_tx_queue_bytes_get(2),
			      cases[i].length + cases[i].overhead);
		zassert_true(dect_phy_mac_ft_assoc_tx_occasion(
			2, 4, DECT_PHY_MAC_PDU_HEADER_SIZE, &info, &sdus) > 0);
		dect_phy_mac_ft_assoc_tx_occasion_complete(2);
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_peek_head(&sdus), dect_phy_mac_sdu_t, dnode);
		const dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;

		zassert_equal(data->dlc_ie_type, cases[i].type);
		zassert_equal(data->seg_info, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
		zassert_mem_equal(data->data + cases[i].overhead, payload,
				  data->data_length - cases[i].overhead);
		uint8_t wire[DECT_DATA_MAX_LEN];

		dect_phy_mac_pdu_sdus_encode(wire, &sdus);
		dect_phy_mac_ft_assoc_clear_all();
		route_ft_child_add(2, 102);
		ssr_register_receive(2, 1);
		ssr_register_receive(3, 2);
		ssr_register_receive(4, 3);
		ssr_register_receive(5, 4);
	}
}

ZTEST(harq_ft, test_ssr_missing_next_hop_falls_back_and_reports_error)
{
	uint8_t pdu[] = {
		2, 0, 0, 0, 9, 0x40, 6, 0, 0x1c, 0, 0, 0, 4, 1, 0x03, 'p',
	};
	uint8_t forwarded[128];

	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	route_ft_child_add(3, 103);
	zassert_ok(dect_phy_mac_ssr_rx(1, 101, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_extension_tx_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ctrl_extension_tx_fake.arg0_val, 1);
	zassert_equal(route_child_take(3, forwarded), 8);
	zassert_equal(forwarded[1], 0x1c);
	zassert_mem_equal(forwarded + 6, pdu + 13, 2);
	uint8_t error[] = {0x40, 6, 0x0c, 0x10, 0, 0, 0, 2, 4, 0, 0, 0, 0, 9};
	uint32_t path[16];

	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	ssr_register_receive(9, 1);
	ssr_register_receive(4, 9);
	zassert_equal(ssr_path(4, path), 2);
	zassert_ok(dect_phy_mac_ssr_rx(2, 102, error, sizeof(error)));
	zassert_equal(ssr_path(4, path), -ENOENT);
}

ZTEST(harq_ft, test_ssr_expiry_cycles_eviction_and_network_change)
{
	uint32_t path[16];

	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	ssr_register_receive(2, 1);
	ssr_register_receive(3, 2);
	zassert_equal(ssr_path(3, path), 2);
	ssr.entries[0].updated -= 600000;
	zassert_equal(ssr_path(3, path), -ENOENT);
	ssr_register_receive(2, 3);
	zassert_equal(ssr_path(3, path), -ENOENT);
	ssr_register_receive(2, 1);
	ssr_register_receive(4, 2);
	ssr_register_receive(5, 2);
	ssr.entries[1].updated--;
	ssr_register_receive(6, 2);
	zassert_equal(ssr_path(3, path), -ENOENT);
	zassert_equal(ssr_path(6, path), 2);
	dect_phy_mac_ssr_peer_reset(2);
	zassert_equal(ssr_path(6, path), -ENOENT);
	ssr_register_receive(2, 1);
	settings.common.network_id++;
	zassert_equal(ssr_path(2, path), -ENOENT);
}

ZTEST(harq_ft, test_ssr_extension_rejects_malformed_and_wrong_direction)
{
	uint8_t pdu[] = {2, 0, 0, 0, 3, 0x40, 6, 0, 0x1c, 0, 0, 0, 4, 1, 0};
	struct ssr_pdu decoded;

	for (int i = 0; i < sizeof(pdu); i++) {
		zassert_true(ssr_decode(pdu, i, &decoded) < 0);
	}
	zassert_equal(dect_phy_mac_ssr_rx(2, 102, pdu, sizeof(pdu)), -EACCES);
	pdu[0] = 0xc2;
	zassert_equal(ssr_decode(pdu, sizeof(pdu), &decoded), -EBADMSG);
	pdu[0] = 2;
	pdu[8] = 0x1b;
	zassert_equal(ssr_decode(pdu, sizeof(pdu), &decoded), -EBADMSG);
	pdu[8] = 0x1c;
	pdu[6] = 7;
	zassert_equal(ssr_decode(pdu, sizeof(pdu), &decoded), -EBADMSG);
	pdu[6] = 6;
	pdu[13] = 3;
	zassert_equal(ssr_decode(pdu, sizeof(pdu), &decoded), -EBADMSG);
}

ZTEST(harq_ft, test_ssr_service_zero_registration_and_control_hop_limit)
{
	uint8_t pdu[] = {0x40, 8, 0x0c, 0x90, 0, 0, 0, 3, 1, 2, 3, 0, 0, 0, 2};
	dect_phy_mac_type_header_t type = {.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST};
	dect_phy_mac_common_header_t common = {.transmitter_id = 2, .receiver_id = 1};
	uint32_t path[16];

	settings.common.transmitter_id = 1;
	dect_common_settings_mac_backend_get_fake.return_val = true;
	route_ft_child_add(2, 102);
	ssr_register_receive(2, 1);
	zassert_ok(dect_phy_mac_route_extension_pdu_rx(&type, &common, 102, pdu, sizeof(pdu)));
	zassert_equal(ssr_path(3, path), 2);
	zassert_equal(path[0], 2);
	zassert_equal(path[1], 3);

	settings.common.transmitter_id = 2;
	dect_common_settings_mac_backend_get_fake.return_val = false;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(3, 103, 1));
	zassert_ok(dect_phy_mac_ssr_rx(3, 103, pdu, sizeof(pdu)));
	zassert_equal(dect_phy_mac_ctrl_extension_tx_fake.call_count, 1);
	zassert_equal(pdu[8], 2);
	zassert_equal(dect_phy_mac_ssr_rx(3, 103, pdu, sizeof(pdu)), -EHOSTUNREACH);
	zassert_equal(dect_phy_mac_ctrl_extension_tx_fake.call_count, 1);
}

ZTEST(harq_ft, test_ssr_parent_registration_refresh_and_advertisement)
{
	dect_phy_mac_source_routing_t info = {.id = 1, .hop_limit = 4, .validity = 7};
	dect_phy_mac_source_routing_t advertised;
	dect_phy_mac_route_info_t route = {.sink = 1};
	struct k_work_sync sync;

	settings.common.transmitter_id = 2;
	dect_phy_mac_client_parent_matches_fake.return_val = true;
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = route_parent_one;
	k_work_queue_start(&dect_phy_ctrl_work_q, release_report_stack,
			   K_THREAD_STACK_SIZEOF(release_report_stack), 0, NULL);
	dect_phy_mac_ssr_observe(42, 1, 101, &route, &info);
	k_work_queue_drain(&dect_phy_ctrl_work_q, false);
	zassert_equal(dect_phy_mac_ctrl_extension_tx_fake.call_count, 1);
	zassert_true(ssr.registered);
	zassert_true(dect_phy_mac_ssr_info_get(&advertised));
	zassert_equal(advertised.id, 2);
	zassert_equal(advertised.hop_count, 1);
	k_work_cancel_delayable_sync(&ssr_work, &sync);
	ssr.register_at = k_uptime_get() - 1;
	ssr_register_work(&ssr_work.work);
	zassert_equal(dect_phy_mac_ctrl_extension_tx_fake.call_count, 2);
	k_work_cancel_delayable_sync(&ssr_work, &sync);
	info.hop_count = 4;
	dect_phy_mac_ssr_observe(42, 1, 101, &route, &info);
	zassert_true(dect_phy_mac_ssr_info_get(&advertised));
	zassert_equal(advertised.id, 1);
	zassert_equal(advertised.hop_count, 5);
	dect_phy_mac_ssr_peer_reset(1);
	zassert_false(dect_phy_mac_ssr_info_get(&advertised));
	k_work_queue_drain(&dect_phy_ctrl_work_q, true);
	zassert_ok(k_work_queue_stop(&dect_phy_ctrl_work_q, K_SECONDS(1)));
}

#define MIGRATION_PERIOD MS_TO_MODEM_TICKS(500)

static struct dect_phy_api_scheduler_list_item_config *migration_tx;
static uint64_t migration_tx_queued;
static uint16_t migration_parent;

static int migration_parent_channels(uint16_t *channels)
{
	channels[0] = migration_parent;
	return migration_parent ? 1 : 0;
}

static int migration_channel_update(uint32_t handle, uint16_t channel, uint64_t *frame_time)
{
	*frame_time = handle == DECT_PHY_MAC_BEACON_TX_HANDLE ? migration_tx_queued : UINT64_MAX;
	return 1;
}

static void migration_cluster_start(void)
{
	struct dect_phy_mac_beacon_start_params params = {
		.beacon_channel = 1665, .beacon_interval_ms = 500,
	};

	settings.common.band_nbr = 1;
	settings.rssi_scan.busy_threshold = -71;
	settings.rssi_scan.free_threshold = -85;
	RESET_FAKE(dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel);
	dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel_fake.return_val = 19;
	dect_phy_mac_client_parent_channels_get_fake.custom_fake = migration_parent_channels;
	dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake.custom_fake =
		migration_channel_update;
	migration_parent = 0;
	migration_tx_queued = UINT64_MAX;
	beacon_data.running = false;
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_tx_start(&params));
	migration_tx = &beacon_test_items[1].sched_config;
	zassert_equal(beacon_test_items[1].phy_op_handle, DECT_PHY_MAC_BEACON_TX_HANDLE);
	zassert_equal(migration_tx->cb_op_completed, dect_phy_mac_cluster_beacon_tx_completed);
	zassert_true(migration.running);
	zassert_equal(migration.channel, 1665);
	dect_phy_api_scheduler_list_item_alloc_rssi_element_fake.custom_fake = survey_allocate;
}

/* LMS of the beacon at tx_time, handled one frame before the beacon. */
static void migration_lms(uint64_t tx_time, bool busy)
{
	int8_t measurements[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE,
		.meas_start_time = tx_time - 2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
		.carrier = migration.channel,
		.meas = measurements,
		.meas_len = ARRAY_SIZE(measurements),
	};

	memset(measurements, -90, sizeof(measurements));
	measurements[0] = busy ? -60 : -90;
	dect_app_modem_time_now_fake.return_val =
		tx_time - DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
	zassert_true(migration.lms_pending);
	cluster_migration_lms_worker(NULL);
	zassert_false(migration.lms_pending);
}

static int8_t migration_rssi_best_1671(uint16_t channel)
{
	return channel == 1667 ? -60 : channel == 1671 ? -95 : -90;
}

static int8_t migration_rssi_all_busy(uint16_t channel)
{
	return -60;
}

static void migration_survey_round(int8_t (*rssi)(uint16_t channel))
{
	if (!survey.pending) {
		channel_worker(&channel_work);
	}
	for (int i = 0; i < survey.candidate_count; i++) {
		zassert_true(survey.pending);
		survey_measure(rssi(survey.channel), DECT_RADIO_FRAME_SYMBOL_COUNT);
		survey_done(0);
	}
}

/* Complete the sample in flight after the survey stop. */
static void migration_survey_drain(void)
{
	if (survey.pending) {
		survey_done(0);
	} else {
		channel_worker(&channel_work);
	}
	zassert_false(dect_phy_mac_channel_active());
}

/* Busy LMS for the whole streak while the survey samples each candidate once, from the beacon
 * at tx. Returns the beacon of the last busy result.
 */
static uint64_t migration_decide_from(int8_t (*rssi)(uint16_t channel), uint64_t tx)
{
	migration_lms(tx, true);
	zassert_true(migration.survey_started);
	zassert_equal(migration.survey_tx_time, tx);
	migration_survey_round(rssi);
	for (int i = 1; i < CLUSTER_MIGRATION_BUSY_LIMIT; i++) {
		zassert_equal(migration.next_channel, 0);
		zassert_equal(migration.busy_streak, i);
		migration_lms(tx + i * MIGRATION_PERIOD, true);
	}
	zassert_false(migration.survey_started);
	zassert_equal(migration.busy_streak, 0);
	migration_survey_drain();
	return tx + (CLUSTER_MIGRATION_BUSY_LIMIT - 1) * MIGRATION_PERIOD;
}

static uint64_t migration_decide(int8_t (*rssi)(uint16_t channel))
{
	return migration_decide_from(rssi, beacon_data.first_tx_frame_time);
}

static void migration_payload_check(uint64_t tx_time, uint16_t next_channel)
{
	uint8_t bytes[DECT_DATA_MAX_LEN];
	size_t capacity = migration_tx->tx.encoded_payload_pdu_size;
	size_t length = 0;
	int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
		DECT_PHY_MAC_HEADER_TYPE_BEACON);
	bool found = false;
	sys_dlist_t sdus;

	zassert_ok(migration_tx->tx.cb_payload_prepare(bytes, capacity, tx_time, &length, NULL));
	zassert_equal(length, capacity, "Next Channel keeps the installed beacon length");
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes + header_len, length - header_len,
						  &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON) {
			zassert_equal(sdu->message.cluster_beacon.next_channel_bit,
				      next_channel != 0);
			if (next_channel) {
				zassert_equal(sdu->message.cluster_beacon.next_cluster_channel,
					      next_channel);
			}
			found = true;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_true(found);
}

static void migration_tx_complete(uint64_t frame_time)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_BEACON_TX_HANDLE, .status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	migration_tx->cb_op_completed(&completed, frame_time);
}

static bool migration_failed_has(uint16_t channel)
{
	for (int i = 0; i < CLUSTER_MIGRATION_FAILED_COUNT; i++) {
		if (migration.failed[i] == channel) {
			return true;
		}
	}
	return false;
}

static bool migration_candidate_has(uint16_t channel)
{
	for (int i = 0; i < survey.candidate_count; i++) {
		/* The current channel is sampled as the reference only */
		if (survey.candidates[i].channel == channel && !survey.candidates[i].current) {
			return true;
		}
	}
	return false;
}

ZTEST(harq_ft, test_cluster_migration_busy_lms_skips_only_that_occurrence)
{
	uint8_t bytes[DECT_DATA_MAX_LEN];
	size_t length;
	uint64_t tx;

	migration_cluster_start();
	tx = beacon_data.first_tx_frame_time;
	migration_lms(tx, true);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, DECT_PHY_MAC_BEACON_TX_HANDLE);
	zassert_equal(migration.skipped, 1);
	zassert_equal(migration.busy_streak, 1);
	zassert_true(migration.survey_started);
	zassert_true(dect_phy_mac_channel_active());
	zassert_true(survey.reselect);
	zassert_false(migration_candidate_has(1665));
	zassert_equal(migration_tx->tx.cb_payload_prepare(bytes,
		migration_tx->tx.encoded_payload_pdu_size, tx, &length, NULL), -ENODATA,
		"Busy occurrence submitted after the cancel is skipped");
	migration_payload_check(tx + MIGRATION_PERIOD, 0);

	/* Too close to the beacon: a cancel could hit the next occurrence. */
	dect_app_modem_time_now_fake.return_val = tx + MIGRATION_PERIOD - MS_TO_MODEM_TICKS(1);
	migration.lms_tx_time = tx + MIGRATION_PERIOD;
	migration.lms_busy = true;
	migration.lms_pending = true;
	cluster_migration_lms_worker(NULL);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 1);
	zassert_equal(migration.busy_streak, 2);

	migration_lms(tx + 2 * MIGRATION_PERIOD, false);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 1);
	zassert_equal(migration.busy_streak, 0);
	zassert_false(migration.survey_started);
	zassert_equal(migration.skipped, 2);
	zassert_equal(migration.next_channel, 0);
	migration_survey_drain();
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_false(migration.running);
}

/* LBT result of a cluster TX at the given modem time, counted by the control queue. */
static void migration_tx_lbt(uint32_t handle, int status, uint64_t now)
{
	dect_app_modem_time_now_fake.return_val = now;
	cluster_migration_tx_lbt_result(handle, status);
	cluster_migration_lbt_worker(NULL);
}

ZTEST(harq_ft, test_cluster_migration_lbt_busy_counts_without_skipping_beacon)
{
	uint64_t tx;

	migration_cluster_start();
	tx = beacon_data.first_tx_frame_time;
	/* The first LMS provides the beacon timing */
	migration_lms(tx, false);
	zassert_equal(migration.busy_streak, 0);

	/* A successful TX without a busy streak changes nothing */
	migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE, NRF_MODEM_DECT_PHY_SUCCESS, tx);
	zassert_false(migration.survey_started);

	migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE,
			 NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY, tx);
	zassert_equal(migration.busy_streak, 1);
	zassert_true(migration.survey_started);
	zassert_false(migration.streak_has_lms);
	zassert_equal(migration.skipped, 0);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(migration.survey_tx_time, tx + MIGRATION_PERIOD);

	/* Other errors and handles outside the cluster TXs are not counted */
	migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE,
			 NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE, tx);
	migration_tx_lbt(DECT_PHY_MAC_CLIENT_RA_TX_HANDLE,
			 NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY, tx);
	zassert_equal(migration.busy_streak, 1);

	/* A TX that passed LBT ends an LBT-only streak */
	migration_tx_lbt(DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE, NRF_MODEM_DECT_PHY_SUCCESS, tx);
	zassert_equal(migration.busy_streak, 0);
	zassert_false(migration.survey_started);
	migration_survey_drain();
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_false(migration.running);
}

ZTEST(harq_ft, test_cluster_migration_successful_tx_does_not_reset_streak_with_busy_lms)
{
	uint64_t tx;

	migration_cluster_start();
	tx = beacon_data.first_tx_frame_time;
	migration_lms(tx, true);
	migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE,
			 NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY, tx);
	zassert_equal(migration.busy_streak, 2);
	zassert_true(migration.streak_has_lms);
	migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE, NRF_MODEM_DECT_PHY_SUCCESS, tx);
	zassert_equal(migration.busy_streak, 2);
	migration_lms(tx + MIGRATION_PERIOD, false);
	zassert_equal(migration.busy_streak, 0);
	zassert_false(migration.streak_has_lms);
	migration_survey_drain();
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_migration_lbt_busy_streak_moves_cluster)
{
	uint64_t tx;

	migration_cluster_start();
	tx = beacon_data.first_tx_frame_time;
	migration_lms(tx, false);
	migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE,
			 NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY, tx);
	zassert_true(migration.survey_started);
	migration_survey_round(migration_rssi_best_1671);
	for (int i = 1; i < CLUSTER_MIGRATION_BUSY_LIMIT; i++) {
		zassert_equal(migration.next_channel, 0);
		zassert_equal(migration.busy_streak, i);
		migration_tx_lbt(DECT_PHY_MAC_BEACON_TX_DATA_HANDLE,
				 NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY,
				 tx + i * MIGRATION_PERIOD);
	}
	zassert_equal(migration.next_channel, 1671, "Busy 1667 is not used");
	zassert_equal(migration.skipped, 0);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
	zassert_equal(migration.switch_tx_time,
		      tx + (CLUSTER_MIGRATION_BUSY_LIMIT + CLUSTER_MIGRATION_ANNOUNCE_PERIODS) *
				MIGRATION_PERIOD);
	zassert_equal(migration.busy_streak, 0);
	migration_survey_drain();
	dect_phy_mac_cluster_beacon_tx_stop();
	zassert_false(migration.running);
}

ZTEST(harq_ft, test_cluster_migration_announces_best_channel_and_moves_after_announcement)
{
	uint64_t decision;
	uint64_t announce;

	migration_cluster_start();
	migration_parent = 1675;
	decision = migration_decide(migration_rssi_best_1671);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, CLUSTER_MIGRATION_BUSY_LIMIT);
	zassert_equal(migration.skipped, CLUSTER_MIGRATION_BUSY_LIMIT);
	zassert_equal(migration.next_channel, 1671, "Busy 1667 and parent 1675 are not used");
	zassert_equal(migration.decision_tx_time, decision);
	zassert_equal(migration.switch_tx_time,
		      decision + CLUSTER_MIGRATION_ANNOUNCE_PERIODS * MIGRATION_PERIOD);
	zassert_true(dect_phy_api_scheduler_list_item_pdu_payload_update_by_phy_handle_fake
		     .call_count > 0);

	announce = decision + 2 * MIGRATION_PERIOD;
	/* A busy LMS while moving skips that occurrence but does not restart the decision. */
	migration_lms(decision + MIGRATION_PERIOD, true);
	zassert_equal(migration.next_channel, 1671);
	zassert_equal(migration.skipped, CLUSTER_MIGRATION_BUSY_LIMIT + 1);
	zassert_false(migration.survey_started);
	zassert_false(dect_phy_mac_channel_active());
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count,
		      CLUSTER_MIGRATION_BUSY_LIMIT + 1);
	migration_payload_check(announce, 1671);
	zassert_equal(migration.announce_frame, announce);

	/* A rejected late payload completes without a TX of this occurrence. */
	beacon_data.last_tx_frame_time = decision;
	migration_tx_complete(announce);
	zassert_false(migration.announced);
	beacon_data.last_tx_frame_time = announce;
	migration_tx_complete(announce);
	zassert_true(migration.announced);
	zassert_equal(migration.switch_tx_time, announce);

	migration_tx_queued = announce + MIGRATION_PERIOD;
	dect_app_modem_time_now_fake.return_val = cluster_migration_window_end(announce);
	int cancels = nrf_modem_dect_phy_cancel_fake.call_count;

	cluster_migration_switch_worker(NULL);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, cancels,
		      "The next occurrence is still in the scheduler");
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .call_count, 3);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .arg0_history[0], DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .arg1_history[0], 1671);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .arg0_history[1], DECT_PHY_MAC_BEACON_TX_HANDLE);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .arg1_history[1], 1671);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .arg0_history[2], DECT_PHY_MAC_BEACON_NW_TX_HANDLE,
		      "The Network Beacon follows the cluster");
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .arg1_history[2], 1671);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range_fake
		      .call_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range_fake
		      .arg0_val, DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range_fake
		      .arg1_val, DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_range_fake
		      .arg2_val, 1671);
	zassert_equal(beacon_data.reservation_window.channel, 1671);
	zassert_equal(dect_phy_mac_cluster_beacon_channel_get(), 1671);
	zassert_equal(migration.channel, 1671);
	zassert_equal(migration.next_channel, 0);
	zassert_equal(migration.switches, 1);
	zassert_equal(migration.unannounced, 0);
	zassert_true(migration_failed_has(1665));
	migration_payload_check(announce + 2 * MIGRATION_PERIOD, 0);

	/* LMS still on the left channel is stale. */
	int8_t measurements[DECT_RADIO_FRAME_SYMBOL_COUNT];
	struct nrf_modem_dect_phy_rssi_event event = {
		.handle = DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE,
		.carrier = 1665,
		.meas = measurements,
		.meas_len = ARRAY_SIZE(measurements),
	};

	memset(measurements, -60, sizeof(measurements));
	dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb(&event);
	zassert_false(migration.lms_pending);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_migration_moves_unannounced_and_cancels_old_channel_beacon)
{
	uint64_t decision;
	uint64_t switch_tx;

	migration_cluster_start();
	decision = migration_decide(migration_rssi_best_1671);
	switch_tx = migration.switch_tx_time;
	zassert_equal(switch_tx, decision + CLUSTER_MIGRATION_ANNOUNCE_PERIODS * MIGRATION_PERIOD);
	/* No announcing beacon got out, and the next one already went to the modem. */
	migration_tx_queued = switch_tx + 2 * MIGRATION_PERIOD;
	dect_app_modem_time_now_fake.return_val = cluster_migration_window_end(switch_tx);
	int cancels = nrf_modem_dect_phy_cancel_fake.call_count;

	cluster_migration_switch_worker(NULL);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, cancels + 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, DECT_PHY_MAC_BEACON_TX_HANDLE);
	zassert_equal(migration.channel, 1671);
	zassert_equal(migration.switches, 1);
	zassert_equal(migration.unannounced, 1);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_migration_without_usable_channel_keeps_cluster_and_resurveys)
{
	migration_cluster_start();
	migration_decide(migration_rssi_all_busy);
	zassert_equal(migration.next_channel, 0);
	zassert_equal(migration.channel, 1665);
	zassert_equal(migration.skipped, CLUSTER_MIGRATION_BUSY_LIMIT);

	uint64_t tx = beacon_data.first_tx_frame_time +
		CLUSTER_MIGRATION_BUSY_LIMIT * MIGRATION_PERIOD;

	migration_lms(tx, true);
	zassert_equal(migration.busy_streak, 1);
	zassert_true(migration.survey_started);
	zassert_equal(migration.survey_tx_time, tx);
	migration_lms(tx + MIGRATION_PERIOD, false);
	zassert_false(migration.survey_started);
	migration_survey_drain();
	dect_phy_mac_cluster_beacon_tx_stop();
}

/* All busy: the cluster channel is the busiest one, and 1671 is the least busy candidate. */
static int8_t migration_rssi_least_busy_1671(uint16_t channel)
{
	return channel == 1665 ? -40 : channel == 1671 ? -65 : -60;
}

ZTEST(harq_ft, test_cluster_migration_takes_least_busy_channel_after_surveys_without_usable)
{
	uint64_t tx;

	zassert_true(CLUSTER_MIGRATION_FALLBACK_SURVEYS > 1, "The test needs the default");
	migration_cluster_start();
	tx = migration_decide(migration_rssi_least_busy_1671);
	for (int i = 1; i < CLUSTER_MIGRATION_FALLBACK_SURVEYS; i++) {
		zassert_equal(migration.next_channel, 0, "No move before the surveys are done");
		zassert_equal(migration.no_usable, i);
		tx = migration_decide_from(migration_rssi_least_busy_1671, tx + MIGRATION_PERIOD);
	}
	zassert_equal(migration.next_channel, 1671, "Less busy than the cluster channel");
	zassert_equal(migration.no_usable, 0);
	migration_payload_check(tx + MIGRATION_PERIOD, 1671);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_cluster_migration_stays_when_no_channel_is_less_busy_than_the_current)
{
	uint64_t tx;

	migration_cluster_start();
	tx = migration_decide(migration_rssi_all_busy);
	for (int i = 1; i < CLUSTER_MIGRATION_FALLBACK_SURVEYS + 1; i++) {
		tx = migration_decide_from(migration_rssi_all_busy, tx + MIGRATION_PERIOD);
	}
	zassert_equal(migration.next_channel, 0, "The cluster channel is as busy as the others");
	zassert_equal(migration.no_usable, CLUSTER_MIGRATION_FALLBACK_SURVEYS + 1);
	zassert_equal(migration.channel, 1665);

	/* A free channel starts the count again */
	migration_lms(tx + MIGRATION_PERIOD, true);
	migration_lms(tx + 2 * MIGRATION_PERIOD, false);
	zassert_equal(migration.no_usable, 0);
	dect_phy_mac_cluster_beacon_tx_stop();
	migration_survey_drain();
}

ZTEST(harq_ft, test_cluster_migration_failed_replan_keeps_channel_and_excludes_target)
{
	uint64_t decision;

	migration_cluster_start();
	decision = migration_decide(migration_rssi_best_1671);
	zassert_equal(migration.next_channel, 1671);
	zassert_ok(dect_phy_mac_radio_cancel(beacon_data.reservation));
	cluster_migration_switch_worker(NULL);
	zassert_equal(migration.channel, 1665);
	zassert_equal(migration.next_channel, 0);
	zassert_equal(migration.switches, 0);
	zassert_true(migration_failed_has(1671));
	zassert_equal(dect_phy_mac_cluster_beacon_channel_get(), 1665);
	zassert_equal(dect_phy_api_scheduler_list_item_channel_update_by_phy_op_handle_fake
		      .call_count, 0);

	migration_lms(decision + MIGRATION_PERIOD, true);
	zassert_true(migration.survey_started);
	zassert_false(migration_candidate_has(1671));
	zassert_true(migration_candidate_has(1667));
	dect_phy_mac_cluster_beacon_tx_stop();
	migration_survey_drain();
}

ZTEST(harq_ft, test_cluster_migration_survey_leaves_out_the_channels_next_to_others)
{
	uint64_t tx;

	dect_phy_mac_nwb_clear();
	dect_phy_mac_nwb_channel_set(1657);
	migration_cluster_start();
	migration_parent = 1669;
	tx = beacon_data.first_tx_frame_time;
	migration_lms(tx, true);
	zassert_true(survey.reselect);
	/* The cluster channel 1665 is the current one. One carrier is two channel numbers. */
	zassert_false(migration_candidate_has(1669), "Parent");
	zassert_false(migration_candidate_has(1667), "Next to the parent");
	zassert_false(migration_candidate_has(1671), "Next to the parent");
	zassert_false(migration_candidate_has(1657), "Network Beacon channel");
	zassert_false(migration_candidate_has(1659), "Next to the Network Beacon channel");
	zassert_true(migration_candidate_has(1661));
	zassert_true(migration_candidate_has(1663));
	zassert_true(migration_candidate_has(1673));
	zassert_true(migration_candidate_has(1675));
	zassert_true(migration_candidate_has(1677));
	dect_phy_mac_cluster_beacon_tx_stop();
	migration_survey_drain();
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_ft, test_cluster_migration_survey_takes_the_channels_next_to_others_when_none_is_left)
{
	uint64_t tx;

	dect_phy_mac_nwb_clear();
	dect_phy_mac_nwb_channel_set(1675);
	migration_cluster_start();
	/* Left after the guards: 1657, 1667, 1669 and 1671, which all were left recently */
	migration_parent = 1661;
	migration.failed[0] = 1657;
	migration.failed[1] = 1667;
	migration.failed[2] = 1669;
	migration.failed[3] = 1671;
	tx = beacon_data.first_tx_frame_time;
	migration_lms(tx, true);
	zassert_true(survey.reselect, "The survey starts with the guard channels");
	zassert_true(migration_failed_has(1657), "The recently left channels are still kept");
	zassert_true(migration_candidate_has(1659));
	zassert_true(migration_candidate_has(1663));
	zassert_true(migration_candidate_has(1673));
	zassert_true(migration_candidate_has(1677));
	zassert_false(migration_candidate_has(1657), "Recently left");
	zassert_false(migration_candidate_has(1661), "Parent");
	zassert_false(migration_candidate_has(1675), "Network Beacon channel");
	dect_phy_mac_cluster_beacon_tx_stop();
	migration_survey_drain();
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_ft, test_cluster_pause_resumes_on_announced_next_channel)
{
	struct dect_phy_mac_beacon_start_params saved;

	owned_cluster();
	cluster_migration_start(1334);
	migration.next_channel = 1336;
	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	zassert_equal(saved.beacon_channel, 1334, "An unannounced move is dropped");
	zassert_false(migration.running);
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_resume());
	zassert_equal(migration.channel, 1334);

	migration.next_channel = 1336;
	migration.announced = true;
	zassert_ok(dect_phy_mac_cluster_beacon_pause(&saved));
	zassert_equal(saved.beacon_channel, 1336, "Children already follow the announcement");
	zassert_equal(migration.next_channel, 0);
	beacon_test_enable_schedule();
	zassert_ok(dect_phy_mac_cluster_beacon_resume());
	zassert_true(migration.running);
	zassert_equal(migration.channel, 1336);
	zassert_equal(dect_phy_mac_cluster_beacon_channel_get(), 1336);
	dect_phy_mac_cluster_beacon_tx_stop();
}

ZTEST(harq_ft, test_association_control_ie_codec)
{
	dect_phy_mac_association_control_ie_t ie = {
		.cb_m = true,
		.dl_data_reception = 2,
		.ul_period = 5,
	};
	dect_phy_mac_association_control_ie_t decoded = {0};
	uint8_t byte[2] = {0};

	/* TS 103 636-4 V2.2.1, Figure 6.4.3.18-1: CB_M, DLdataReception, ULPeriod */
	zassert_equal(dect_phy_mac_pdu_association_control_ie_encode(&ie, byte), byte + 1);
	zassert_equal(byte[0], 0xa5);
	zassert_true(dect_phy_mac_pdu_association_control_ie_decode(byte, 1, &decoded));
	zassert_true(decoded.cb_m);
	zassert_equal(decoded.dl_data_reception, 2);
	zassert_equal(decoded.ul_period, 5);

	byte[0] = 0x0b;
	zassert_true(dect_phy_mac_pdu_association_control_ie_decode(byte, 1, &decoded));
	zassert_false(decoded.cb_m);
	zassert_equal(decoded.ul_period, 11);

	/* Reserved values: ULPeriod above 11, DLdataReception above 5 */
	byte[0] = 0x0c;
	zassert_false(dect_phy_mac_pdu_association_control_ie_decode(byte, 1, &decoded));
	byte[0] = 0x60;
	zassert_false(dect_phy_mac_pdu_association_control_ie_decode(byte, 1, &decoded));
	zassert_false(dect_phy_mac_pdu_association_control_ie_decode(byte, 0, &decoded));
}

ZTEST(harq_ft, test_association_control_ie_sdu_roundtrip)
{
	const dect_phy_mac_association_control_ie_t ie = {.ul_period = 3};
	uint8_t bytes[8] = {0};
	sys_dlist_t sdus;
	uint8_t *end;

	sys_dlist_init(&sdus);
	zassert_ok(dect_phy_mac_association_control_sdu_append(&sdus, &ie));
	end = dect_phy_mac_pdu_sdus_encode(bytes, &sdus);

	/* Short IE with a one byte payload (type 3), then the payload */
	zassert_equal(end - bytes, 2);
	zassert_equal(bytes[0], 0xe3);
	zassert_equal(bytes[1], 0x03);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes, end - bytes, &sdus));
	zassert_false(sys_dlist_is_empty(&sdus));

	sys_dnode_t *node = sys_dlist_get(&sdus);
	dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_ASSOCIATION_CONTROL_IE);
	zassert_false(sdu->message.association_control.cb_m);
	zassert_equal(sdu->message.association_control.ul_period, 3);
	dect_phy_mac_mem_free(sdu);
	zassert_true(sys_dlist_is_empty(&sdus));
}

ZTEST(harq_ft, test_access_token_ie_codec)
{
	static const uint8_t expected[] = {0x5d, 4, 0x12, 0x34, 0x56, 0x78};
	dect_phy_mac_access_token_t token = {0};
	uint8_t bytes[8] = {0};
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	zassert_not_null(sdu);
	sdu->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE,
		.payload_length = DECT_PHY_MAC_ACCESS_TOKEN_LEN,
	};
	sdu->message_type = DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN;
	sdu->message.access_token.nonce = 0x12345678;
	sys_dlist_init(&sdus);
	sys_dlist_append(&sdus, &sdu->dnode);

	/* TS 103 636-4 V2.2.1, Table 6.3.4-2: type 0b011101, then the 32 bit nonce */
	uint8_t *end = dect_phy_mac_pdu_sdus_encode(bytes, &sdus);

	zassert_equal(end - bytes, sizeof(expected));
	zassert_mem_equal(bytes, expected, sizeof(expected));
	zassert_true(dect_phy_mac_pdu_access_token_decode(bytes + 2, 4, &token));
	zassert_equal(token.nonce, 0x12345678);
	zassert_false(dect_phy_mac_pdu_access_token_decode(bytes + 2, 3, &token));
	zassert_false(dect_phy_mac_pdu_access_token_decode(bytes + 2, 5, &token));

	/* The decoder accepts the IE with the 8 bit length of the encoder */
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes, end - bytes, &sdus));
	sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN);
	zassert_equal(sdu->message.access_token.nonce, 0x12345678);
	dect_phy_mac_mem_free(sdu);
	zassert_true(sys_dlist_is_empty(&sdus));
}

/* Decodes the IEs of the last encoded beacon. Returns the Beacon Nonce or -1 when there is no
 * Access Token IE and reports the indices of the Access Token and RACH IEs plus the count of
 * non-padding SDUs.
 */
static int64_t beacon_access_token_get(uint8_t *bytes, uint8_t *end, int *token_index,
				       int *rach_index, int *non_padding_count)
{
	int header_len = dect_phy_mac_pdy_type_n_common_header_len_get(
		DECT_PHY_MAC_HEADER_TYPE_BEACON);
	int64_t nonce = -1;
	int index = 0;
	sys_dlist_t sdus;

	*token_index = -1;
	*rach_index = -1;
	*non_padding_count = 0;
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes + header_len, end - bytes - header_len,
						 &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t,
						       dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE) {
			*rach_index = index;
		} else if (sdu->message_type == DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN) {
			nonce = sdu->message.access_token.nonce;
			*token_index = index;
		}
		if (sdu->message_type != DECT_PHY_MAC_MESSAGE_PADDING) {
			(*non_padding_count)++;
		}
		dect_phy_mac_mem_free(sdu);
		index++;
	}
	return nonce;
}

ZTEST(harq_ft, test_plain_text_beacon_carries_access_token_after_cluster_beacon)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};
	uint8_t first[DECT_DATA_MAX_LEN];
	uint8_t second[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy;
	uint8_t *first_end = first;
	uint8_t *second_end = second;
	int first_index = -1;
	int second_index = -1;
	int first_rach = -1;
	int second_rach = -1;
	int first_count = 0;
	int second_count = 0;

	dect_phy_mac_ft_assoc_clear_all();
	settings.common.transmitter_id = 1;
	zassert_true(dect_phy_mac_cluster_beacon_encode(&params, true, &first_end, &phy) >= 0);
	zassert_true(dect_phy_mac_cluster_beacon_encode(&params, true, &second_end, &phy) >= 0);

	int64_t first_nonce = beacon_access_token_get(first, first_end, &first_index,
						      &first_rach, &first_count);
	int64_t second_nonce = beacon_access_token_get(second, second_end, &second_index,
						       &second_rach, &second_count);

	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN)) {
		zassert_equal(first_nonce, -1);
		zassert_equal(second_nonce, -1);
		return;
	}
	/* TS 103 636-4 V2.2.1, clauses 5.6 and 5.8.2: placed after Release 1 IEs so a Release 1
	 * receiver that stops at an unknown IE type still decodes the RACH IE.
	 */
	zassert_true(first_rach > 0 && first_index > first_rach);
	zassert_equal(first_index, first_count - 1);
	zassert_true(second_rach > 0 && second_index > second_rach);
	zassert_equal(second_index, second_count - 1);
	zassert_true(first_nonce >= 0);
	zassert_equal(second_nonce, (first_nonce + 1) & UINT32_MAX,
		      "The nonce increases for every beacon");
	zassert_equal(first_end - first, second_end - second, "The beacon length stays fixed");
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.8.7: the FT may consider the association lost after not
 * hearing the PT for the ULPeriod plus the time for retransmissions. Table 6.4.2.6-1 has the
 * long inactivity cause.
 */
ZTEST(harq_ft, test_silent_child_is_released_with_long_inactivity_cause)
{
	uint16_t ids[16];
	struct dect_phy_mac_ft_assoc_tx_info info;
	uint32_t handle;

	dect_common_settings_mac_neighbor_inactivity_get_fake.return_val = 1000;
	k_msleep(1100);
	/* None of the three children is heard, so all are released */
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 3);
	zassert_ok(dect_phy_mac_ft_assoc_release_claim(1, &info, &handle));
	zassert_equal(info.release_cause, DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY);
	dect_phy_mac_ft_assoc_release_complete(handle, true);
	zassert_false(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

ZTEST(harq_ft, test_heard_child_is_not_released)
{
	uint16_t ids[16];

	dect_common_settings_mac_neighbor_inactivity_get_fake.return_val = 1000;
	k_msleep(700);
	dect_phy_mac_ft_assoc_pt_heard(1);
	dect_phy_mac_ft_assoc_pt_heard(2);
	dect_phy_mac_ft_assoc_pt_heard(3);
	k_msleep(700);
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 0);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
	k_msleep(400);
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 3);
}

ZTEST(harq_ft, test_child_ul_period_extends_inactivity_time)
{
	uint16_t ids[16];

	dect_common_settings_mac_neighbor_inactivity_get_fake.return_val = 1000;
	dect_common_settings_dlc_release_window_ms_get_fake.return_val = 500;
	dect_phy_mac_ft_assoc_pt_ul_period_set(1, 2000);
	dect_phy_mac_ft_assoc_pt_ul_period_set(2, 0);
	dect_phy_mac_ft_assoc_pt_ul_period_set(3, 2000);
	k_msleep(1100);
	/* Only PT 2 is silent for longer than its time of 1000 ms */
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 1);
	zassert_equal(ids[0], 102);
	/* PT 1 and 3 reach their time of 2000 + 500 ms; PT 2 is still being released */
	k_msleep(1500);
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 3);
}

ZTEST(harq_ft, test_inactivity_timer_disabled)
{
	uint16_t ids[16];

	k_msleep(1100);
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(ids, 16, true), 0);
	zassert_true(dect_phy_mac_ft_assoc_pt_is_associated(1));
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN) || \
	defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
/* TS 103 636-4 V2.2.1, clause 5.8.5: the FT rejects a request without a Beacon Nonce. The nonce
 * is a Release 2 procedure, so a Release 1 peer is accepted when the option allows it.
 */
static bool request_without_nonce_is_accepted(uint8_t release)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
	security_enable();
#endif
	owned_cluster();
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;
	struct dect_phy_commmon_op_pdc_rcv_params pdc = {
		.time = MS_TO_MODEM_TICKS(109),
		.last_received_pcc_phy_len_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.last_received_pcc_phy_len = 3,
		.last_received_pcc_transmitter_short_rd_id = 105,
		.rx_status.handle = DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START,
	};
	dect_phy_mac_common_header_t header = {.transmitter_id = 5};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.token_present = false,
	};

	capability.release = release;
	dect_app_modem_time_now_fake.return_val = pdc.time;
	dect_phy_mac_cluster_beacon_association_req_handle(&pdc, &header, &request, &capability);
	zassert_true(ra_resp_tx.pending);
	return ra_resp_tx.association;
}

ZTEST(harq_ft, test_release_1_request_without_nonce_follows_the_compatibility_option)
{
	zassert_equal(request_without_nonce_is_accepted(1),
		      IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ACCEPT_RELEASE1_WITHOUT_NONCE));
}

ZTEST(harq_ft, test_release_2_request_without_nonce_is_rejected)
{
	zassert_false(request_without_nonce_is_accepted(2));
}
#endif

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
static struct dect_phy_api_scheduler_list_item sa_dl_test_items[4];
static uint8_t sa_dl_test_payloads[4][DECT_DATA_MAX_LEN];
static size_t sa_dl_test_alloc_count;
static size_t sa_dl_test_added_count;
static struct dect_phy_api_scheduler_list_item *sa_dl_test_added[4];

static struct dect_phy_api_scheduler_list_item *sa_dl_test_allocate_tx(
	struct dect_phy_api_scheduler_list_item_config **conf)
{
	zassert_true(sa_dl_test_alloc_count < ARRAY_SIZE(sa_dl_test_items));
	struct dect_phy_api_scheduler_list_item *item =
		&sa_dl_test_items[sa_dl_test_alloc_count];

	memset(item, 0, sizeof(*item));
	item->sched_config.tx.encoded_payload_pdu = sa_dl_test_payloads[sa_dl_test_alloc_count];
	item->sched_config.tx.payload_buffer_capacity = DECT_DATA_MAX_LEN;
	sa_dl_test_alloc_count++;
	*conf = &item->sched_config;
	return item;
}

static struct dect_phy_api_scheduler_list_item *sa_dl_test_add(
	struct dect_phy_api_scheduler_list_item *item)
{
	zassert_true(sa_dl_test_added_count < ARRAY_SIZE(sa_dl_test_added));
	sa_dl_test_added[sa_dl_test_added_count++] = item;
	return item;
}

ZTEST(harq_ft, test_secured_sa_dl_burst_order_overhead_and_drain)
{
	struct dect_phy_mac_sa_share share = {
		.valid = true,
		.count = 2,
		.cycle_frames = 100,
		.pattern = {
			{
				.first_frame = 4,
				.period_frames = 10,
				.start_slot = 0,
				.slots = 10,
			},
			{
				.first_frame = 2,
				.period_frames = 10,
				.start_slot = 0,
				.slots = 10,
			},
		},
	};
	static const uint8_t payload[400] = {0x3c};
	uint64_t base = MS_TO_MODEM_TICKS(100);
	uint16_t page_ids[8];

	sa_dl_test_alloc_count = 0;
	sa_dl_test_added_count = 0;
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake =
		sa_dl_test_allocate_tx;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = sa_dl_test_add;

	security_enable();
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_share_set(&share);
	zassert_ok(dect_phy_mac_sa_table_enrol(1));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	dect_phy_mac_sa_table_announced_set(1);

	beacon_data.running = true;
	beacon_data.start_params.beacon_interval_ms = 1000;
	beacon_data.start_params.beacon_channel = 1665;
	beacon_data.last_tx_frame_time = base;
	memset(&cluster_sa_dl, 0, sizeof(cluster_sa_dl));

	/* Mode 1 allows SA burst DL without paging the PT */
	zassert_true(cluster_sa_dl_burst_pt(1));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 4, 0));
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 4, 0));
	zassert_equal(dect_phy_mac_ft_assoc_paging_rd_ids_get(page_ids, ARRAY_SIZE(page_ids), true),
		      0, "Secured burst DL PT must not be paged for queued data");

	/* Place 1 (frame 2) must be scheduled before Place 0 (frame 5) with monotonic seq */
	dect_app_modem_time_now_fake.return_val = base + DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	cluster_sa_dl_work_handler(&cluster_sa_dl_work.work);
	zassert_true(sa_dl_test_added_count >= 2);
	zassert_true(sa_dl_test_added[0]->sched_config.frame_time <
		     sa_dl_test_added[1]->sched_config.frame_time,
		     "Burst DL occurrences must be scheduled chronologically across places");
	uint16_t seq0 = sys_get_be16(sa_dl_test_added[0]->sched_config.tx.encoded_payload_pdu + 1) &
			0xfff;
	uint16_t seq1 = sys_get_be16(sa_dl_test_added[1]->sched_config.tx.encoded_payload_pdu + 1) &
			0xfff;

	zassert_equal(seq1, (seq0 + 1) & 0xfff);
	for (size_t i = 0; i < 2; i++) {
		secured_ft_unprotect(
			sa_dl_test_added[i]->sched_config.tx.encoded_payload_pdu,
			sa_dl_test_added[i]->sched_config.tx.encoded_payload_pdu_size, 1);
	}

	/* Verify FT burst DL accounts for 12-byte security overhead and preserves SDUs on drain */
	zassert_equal(dect_phy_mac_security_overhead(), 12);
	zassert_ok(dect_phy_mac_ft_assoc_tx_data_add(1, payload, sizeof(payload), 4, 0));
	/* Force draining by registering an in-flight HARQ TX with a mismatched HPC */
	uint8_t harq_pdu[32] = {0x20, 0x00, 0x00, 0x50, 0x05, 0x00, 0xde, 0xad, 0xbe, 0xef};
	union nrf_modem_dect_phy_hdr hdr = {0};

	dect_phy_mac_harq_peer_limits_set(1, 2, 2);
	zassert_ok(dect_phy_mac_harq_tx_prepare_epoch(1, harq_pdu, sizeof(harq_pdu), &hdr,
						      dect_phy_mac_security_epoch_get(1)));
	zassert_true(dect_phy_mac_security_tx_draining(1));
	bool fc_sent = false;
	const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_get(1);

	zassert_equal(cluster_sa_dl_pdu_send(1, &entry->places[0],
					     base + 8 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
					     0, &fc_sent),
		      -EAGAIN);
	/* SDU must still be queued after -EAGAIN drain */
	zassert_true(dect_phy_mac_ft_assoc_tx_queue_bytes_get(1) >= sizeof(payload));

	dect_phy_mac_harq_tx_flush(1);
	dect_phy_mac_sa_burst_set(false);
	dect_phy_mac_sa_share_set(NULL);
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
	k_work_cancel_delayable(&cluster_sa_dl_work);
	beacon_data.running = false;
}
#endif

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS)
static void sa_table_totals_get(uint16_t cycle_frames, uint32_t *total_out, uint32_t *ul_out,
				uint32_t *dl_out)
{
	uint32_t total = 0;
	uint32_t ul = 0;
	uint32_t dl = 0;

	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		const struct dect_phy_mac_sa_entry *entry = dect_phy_mac_sa_table_at(i);

		if (!entry) {
			break;
		}
		for (uint8_t p = 0; entry->allocated && p < entry->place_count; p++) {
			const struct dect_phy_mac_sa_service *svc = &entry->places[p].service;
			uint32_t occ = cycle_frames / svc->period_frames;

			ul += (uint32_t)svc->ul_slots * occ;
			dl += (uint32_t)svc->dl_slots * occ;
			total += (uint32_t)(svc->ul_slots + svc->dl_slots) * occ;
		}
	}
	*total_out = total;
	*ul_out = ul;
	*dl_out = dl;
}

ZTEST(harq_ft, test_sa_share_apply_respects_relay_upstream_cap)
{
	struct dect_phy_mac_sa_share share = {
		.valid = true,
		.cycle_frames = 100,
		.count = 3,
		.pattern = {
			{.first_frame = 2, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 6, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 10, .period_frames = 20, .start_slot = 0, .slots = 24},
		},
	};
	struct dect_phy_mac_sa_cap cap;
	uint32_t total;
	uint32_t ul;
	uint32_t dl;

	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_sa_share_set(&share);
	zassert_ok(dect_phy_mac_sa_table_enrol(10));

	/* Uncapped (root FT): receives all 3 patterns = 360 total (315 UL, 45 DL) */
	dect_phy_mac_sa_cap_set(NULL);
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	sa_table_totals_get(100, &total, &ul, &dl);
	zassert_equal(total, 360U);
	zassert_equal(ul, 315U);
	zassert_equal(dl, 45U);

	/* Active relay cap trims partial patterns and never exceeds total, UL, or DL */
	cap = (struct dect_phy_mac_sa_cap){
		.active = true,
		.total_slots = 200,
		.ul_slots = 170,
		.dl_slots = 30,
	};
	dect_phy_mac_sa_cap_set(&cap);
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	sa_table_totals_get(100, &total, &ul, &dl);
	zassert_true(total <= cap.total_slots, "total=%u", total);
	zassert_true(ul <= cap.ul_slots, "ul=%u", ul);
	zassert_true(dl <= cap.dl_slots, "dl=%u", dl);
	zassert_equal(total, 200U);
	zassert_equal(ul, 170U);
	zassert_equal(dl, 30U);

	/* Multiple children share the aggregate cap without exceeding it */
	zassert_ok(dect_phy_mac_sa_table_enrol(11));
	zassert_ok(dect_phy_mac_sa_table_enrol(12));
	zassert_ok(dect_phy_mac_sa_table_enrol(13));
	(void)dect_phy_mac_sa_table_share_apply();
	sa_table_totals_get(100, &total, &ul, &dl);
	zassert_true(total <= cap.total_slots, "split total=%u", total);
	zassert_true(ul <= cap.ul_slots, "split ul=%u", ul);
	zassert_true(dl <= cap.dl_slots, "split dl=%u", dl);

	/* Burst cap skips unusable tiny UL leftovers (<6 slots at slot 0) */
	dect_phy_mac_sa_table_clear();
	zassert_ok(dect_phy_mac_sa_table_enrol(10));
	cap = (struct dect_phy_mac_sa_cap){
		.active = true,
		.total_slots = 135,
		.ul_slots = 110,
		.dl_slots = 25,
	};
	dect_phy_mac_sa_cap_set(&cap);
	(void)dect_phy_mac_sa_table_share_apply();
	sa_table_totals_get(100, &total, &ul, &dl);
	/* Pattern 0 takes 105 UL / 15 DL; remaining 5 UL (1 slot/occ < 6) is skipped */
	zassert_equal(dect_phy_mac_sa_table_get(10)->place_count, 1U);
	zassert_equal(ul, 105U);
	zassert_equal(dl, 15U);

	/* Parent holds 0 SA slots: children receive 0 SA places */
	cap = (struct dect_phy_mac_sa_cap){.active = true};
	dect_phy_mac_sa_cap_set(&cap);
	(void)dect_phy_mac_sa_table_share_apply();
	sa_table_totals_get(100, &total, &ul, &dl);
	zassert_equal(total, 0U);
	zassert_equal(ul, 0U);
	zassert_equal(dl, 0U);

	dect_phy_mac_sa_burst_set(false);
	dect_phy_mac_sa_share_set(NULL);
	dect_phy_mac_sa_table_clear();
	dect_phy_mac_sa_profile_set(false);
}

ZTEST(harq_ft, test_sa_time_clear_allows_sub_eighth_slot_drift)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	const uint64_t beacon = MS_TO_MODEM_TICKS(1000);
	const uint64_t drift = slot / 10; /* < slot / 8 (~42 us) */
	const uint64_t dl_start = beacon + 99 * frame + 20 * slot;
	const uint64_t dl_end = beacon + 99 * frame + 23 * slot;

	dect_phy_mac_sa_table_clear();
	beacon_data.running = true;
	beacon_data.start_params.beacon_interval_ms = 1000;
	beacon_data.last_tx_frame_time = beacon;

	/* Zero drift: slots 20..22 of frame 99 leave slot 23 before frame 0 */
	zassert_true(dect_phy_mac_cluster_beacon_sa_time_clear(dl_start, dl_end));

	/* Small positive clock drift (< slot / 8) must still stay clear of frame 0 */
	zassert_true(dect_phy_mac_cluster_beacon_sa_time_clear(dl_start + drift, dl_end + drift));

	/* Real encroachment (>= slot / 8 into slot 23) must be rejected against frame 0 */
	zassert_false(dect_phy_mac_cluster_beacon_sa_time_clear(dl_start, dl_end + slot / 4));

	beacon_data.running = false;
}

ZTEST(harq_ft, test_sa_time_clear_rejects_lms_overlap)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	const uint64_t beacon = MS_TO_MODEM_TICKS(1000);
	const uint64_t lms_start = beacon - 2 * frame;
	uint64_t lms_end;

	dect_phy_mac_sa_table_clear();
	beacon_data.running = true;
	beacon_data.scheduled_slots = 1;
	beacon_data.start_params.beacon_interval_ms = 1000;
	beacon_data.last_tx_frame_time = beacon;
	lms_end = lms_start +
		(uint64_t)cluster_sa_lms_subslots_get() *
			DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	/* Reject a parent SA receive overlapping the admitted LMS. */
	uint64_t overlapping_start = lms_start + US_TO_MODEM_TICKS(7000);
	uint64_t overlapping_end = overlapping_start + US_TO_MODEM_TICKS(1330);

	zassert_false(
		dect_phy_mac_cluster_beacon_sa_time_clear(overlapping_start,
							  overlapping_end));

	/* Service resumes after the LMS and guard. */
	uint64_t free_start = lms_end + 2 * slot;

	zassert_true(dect_phy_mac_cluster_beacon_sa_time_clear(
		free_start, free_start + slot));

	beacon_data.running = false;
	beacon_data.scheduled_slots = 0;
}

static struct dect_phy_mac_radio_window test_tracking_window;

static bool test_tracking_window_get(struct dect_phy_mac_radio_window *window)
{
	*window = test_tracking_window;
	return true;
}

ZTEST(harq_ft, test_sa_map_busy_tracking_covers_radio_margin)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	const uint64_t cycle = 100U * frame;
	const uint64_t margin = 52530U; /* 760 us (> 1 slot, < 2 slots) */
	struct dect_phy_mac_sa_map map;

	dect_phy_ctrl_modem_latency_rx_to_rx_idle_get_fake.return_val = margin;
	dect_phy_ctrl_modem_latency_tx_to_rx_idle_get_fake.return_val = margin;
	test_tracking_window = (struct dect_phy_mac_radio_window){
		.start = cycle + 50U * frame + 10U * slot,
		.duration = 4U * slot,
		.period = cycle,
		.before = margin,
		.after = margin,
	};
	dect_phy_mac_nbr_bg_scan_tracking_window_get_fake.custom_fake = test_tracking_window_get;

	zassert_ok(dect_phy_mac_sa_map_init(&map, 100U));
	cluster_sa_map_busy_tracking(&map, cycle);

	/* Both the 1-slot and 2-slot margins before/after window.before/after must be busy so
	 * SA DL TX/UL RX operations charging cluster_radio_margin() never fail admission (-16).
	 */
	zassert_true((map.busy[50] & BIT(6)) != 0);
	zassert_true((map.busy[50] & BIT(7)) != 0);
	zassert_true((map.busy[50] & BIT(16)) != 0);
	zassert_true((map.busy[50] & BIT(17)) != 0);
}

static int busy_parent_frames_0_1(struct dect_phy_mac_sa_map *map, uint64_t own_beacon_time)
{
	ARG_UNUSED(own_beacon_time);

	for (uint16_t f = 0; f < map->frames; f++) {
		if ((f % 4U) < 2U) {
			map->busy[f] = BIT_MASK(DECT_PHY_MAC_SA_FRAME_SLOTS);
		}
	}

	return 0;
}

ZTEST(harq_ft, test_channel_reselect_avoids_parent_sa_places)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	const uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	const uint64_t base = MS_TO_MODEM_TICKS(2000);
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = base,
		.before = slot,
		.after = slot,
		.channel = 1683,
	};
	dect_phy_mac_radio_token_t token = 0;

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_client_sa_map_busy_parents_fake.custom_fake = busy_parent_frames_0_1;

	zassert_ok(channel_window_reserve(&window, 1, base + 10 * frame, true, &token));
	zassert_not_equal(token, 0U);
	/* Frames 0 and 1 are busy with parent SA places (plus margin/guard), so the
	 * reselection window must land inside the clear frames 2..3 gap.
	 */
	zassert_true(window.start >= base + 2 * frame + 2 * slot);
	zassert_true(window.start + window.duration + window.after + slot <= base + 4 * frame);

	dect_phy_mac_radio_release(token);
}

static uint64_t plan_zero_overlap_beacon;
static uint32_t plan_zero_overlap_checks;

static int busy_except_target_beacon(struct dect_phy_mac_sa_map *map, uint64_t own_beacon_time)
{
	if (own_beacon_time != plan_zero_overlap_beacon) {
		map->busy[0] = BIT_MASK(DECT_PHY_MAC_SA_FRAME_SLOTS);
	}

	return 0;
}

static int service_ok_once_at_target(uint64_t not_before)
{
	ARG_UNUSED(not_before);

	/* Return 0 while searching, then -EBUSY if a cancel/re-reserve probes again */
	if (plan_zero_overlap_checks > 0U) {
		return -EBUSY;
	}
	if (beacon_data.reservation != 0U &&
	    dect_phy_mac_client_sa_map_busy_parents_fake.call_count > 0U &&
	    dect_phy_mac_client_sa_map_busy_parents_fake.arg1_val == plan_zero_overlap_beacon) {
		plan_zero_overlap_checks++;
		return -EBUSY;
	}

	return 0;
}

ZTEST(harq_ft, test_sa_relay_radio_plan_keeps_zero_overlap_reservation)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t start = MS_TO_MODEM_TICKS(1000);

	beacon_data.start_params.beacon_interval_ms = 1000;
	beacon_data.relay_fill_percent = 2;
	plan_zero_overlap_beacon = start + 5 * frame;
	plan_zero_overlap_checks = 0;

	dect_common_settings_mac_device_type_get_fake.return_val = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_client_sa_map_busy_parents_fake.custom_fake = busy_except_target_beacon;
	dect_phy_mac_client_parent_service_check_fake.custom_fake = service_ok_once_at_target;

	zassert_ok(dect_phy_mac_cluster_beacon_radio_plan(&start, 1690));
	zassert_equal(start, plan_zero_overlap_beacon,
		      "Zero-overlap phase must be kept without cancel/re-reserve stepping");
	zassert_not_equal(beacon_data.reservation, 0U);
	zassert_equal(dect_phy_mac_client_parent_service_check_fake.call_count, 6U,
		      "Should return immediately on the zero-overlap phase (offset 5)");

	zassert_ok(dect_phy_mac_radio_cancel(beacon_data.reservation));
	beacon_data.reservation = 0;
}
#endif

ZTEST_SUITE(harq_ft, NULL, NULL, before, after, NULL);
