/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>
#include <zephyr/random/random.h>
#include <zephyr/shell/shell.h>
#include <stdarg.h>
#include <stdio.h>
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
#include "dect_phy_mac_sec.h"
#endif

/* Include the client to exercise its delayed work and private association lifecycle. */
FAKE_VALUE_FUNC(uint32_t, test_rand32_get);
FAKE_VALUE_FUNC(int, test_work_reschedule_for_queue, struct k_work_q *, struct k_work_delayable *,
		k_timeout_t);
#define sys_rand32_get test_rand32_get
#define k_work_reschedule_for_queue test_work_reschedule_for_queue
#include "dect_phy_mac_client.c"
#undef k_work_reschedule_for_queue
#undef sys_rand32_get
#include "dect_phy_mac_nbr.c"
#include "dect_phy_mac_ctrl.c"
FAKE_VALUE_FUNC(uint16_t, test_rand16_get);
#define sys_rand16_get test_rand16_get
#define phy_settings_data settings
#include "dect_common_settings.c"
#undef phy_settings_data
#include "dect_phy_mac_rd_id.c"
#undef sys_rand16_get
#define sys_rand32_get test_rand32_get
#include "dect_phy_mac_mesh.c"
#undef sys_rand32_get
#include "dect_phy_mac_dlc_rx.h"
#include "dect_phy_mac_route.h"
#include "../dect_phy_mac_l2_tx_stats.h"

DEFINE_FFF_GLOBALS;
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_long_rd_id_get, uint16_t, uint32_t *);
FAKE_VOID_FUNC(dect_phy_mac_route_peer_reset, uint32_t);
/* Dependencies of dect_phy_mac_handle() outside the client. */
FAKE_VALUE_FUNC(int64_t, dect_phy_mac_cluster_beacon_rcv_time_shift_calculate,
		dect_phy_mac_cluster_beacon_period_t, uint64_t, uint64_t);
FAKE_VOID_FUNC(dect_phy_mac_nbr_bg_scan_rcv_time_shift_update, uint32_t, uint64_t, int64_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_dlc_rx_receive, const dect_phy_mac_type_header_t *,
		const dect_phy_mac_common_header_t *, uint16_t, uint8_t, uint8_t,
		const dect_phy_mac_data_sdu_t *, struct dect_phy_mac_dlc_rx_result *);
FAKE_VALUE_FUNC(int, dect_phy_mac_dlc_rx_receive_alloc, const dect_phy_mac_type_header_t *,
		const dect_phy_mac_common_header_t *, uint16_t, uint8_t, uint8_t,
		const dect_phy_mac_data_sdu_t *, struct dect_phy_mac_dlc_rx_result **);
FAKE_VALUE_FUNC(bool, dect_phy_mac_route_upstream_congested);
FAKE_VALUE_FUNC(int, dect_phy_mac_route_pdu_rx, const dect_phy_mac_type_header_t *,
		const dect_phy_mac_common_header_t *, uint16_t, uint8_t *, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_route_extension_pdu_rx, const dect_phy_mac_type_header_t *,
		const dect_phy_mac_common_header_t *, uint16_t, uint8_t *, uint16_t);

struct k_work_q dect_phy_ctrl_work_q;
K_SEM_DEFINE(rssi_scan_sema, 0, 1);
#define neighbors nbrs
static struct dect_phy_api_scheduler_list_item tx_item;
static struct dect_phy_api_scheduler_list_item rx_item;
static uint8_t tx_payload[DECT_DATA_MAX_LEN];
static unsigned int timing_print_count;
static unsigned int parent_beacon_wait_print_count;
static unsigned int lbt_busy_print_count;
static unsigned int harq_rx_failure_print_count;
static unsigned int associated_yes_count;
static unsigned int associated_no_count;
static unsigned int empty_status_count;
static char parent_status_line[160];
static char capability_status_lines[2][160];
static int capability_status_count;
static char ra_status_lines[2][200];
static int ra_status_count;
static char neighbor_status_line[200];
static const dect_phy_mac_rd_capability_ie_t peer_capability = {
	.release = 1,
	.operating_mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_FT_ONLY,
	.dlc_service_type = 4,
	.max_mcs = 4,
};

static void periodic_start(uint32_t peer);
int dect_test_mac_rach_tx_cmd(size_t argc, char **argv);
int dect_test_mac_mesh_cmd(size_t argc, char **argv);
void dect_test_mac_status_cmd(void);

static struct dect_phy_api_scheduler_list_item *add_association_rejected(
	struct dect_phy_api_scheduler_list_item *item)
{
	return item->phy_op_handle == DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE ? NULL : item;
}

FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_cancel, uint32_t);
FAKE_VOID_FUNC(dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle, uint32_t);
FAKE_VOID_FUNC(dect_phy_api_scheduler_th_stale_tx_cancel, uint32_t);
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
FAKE_VALUE_FUNC(bool, dect_phy_mac_cluster_beacon_is_running);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_ra_pdc_timing_set, uint64_t, uint64_t);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_association_req_handle,
	       struct dect_phy_commmon_op_pdc_rcv_params *, dect_phy_mac_common_header_t *,
	       dect_phy_mac_association_req_t *, const dect_phy_mac_rd_capability_ie_t *);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_keep_alive_handle,
	       struct dect_phy_commmon_op_pdc_rcv_params *, dect_phy_mac_type_header_t *,
	       dect_phy_mac_common_header_t *);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_association_fields_get, uint64_t,
	       dect_phy_mac_association_req_t *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_cluster_beacon_direct_active);

/* The RA resource of a cluster of an FT starts in the frame after the beacon */
uint8_t dect_phy_mac_cluster_beacon_ra_sfn(void)
{
	return 1;
}
FAKE_VALUE_FUNC(bool, dect_phy_mac_channel_active);
FAKE_VOID_FUNC(dect_phy_mac_channel_stop);
FAKE_VALUE_FUNC(bool, dect_phy_mac_channel_rssi, const struct nrf_modem_dect_phy_rssi_event *);
typedef void (*channel_callback_t)(int, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_channel_start, uint16_t, const uint16_t *, int, uint32_t,
		channel_callback_t);
FAKE_VOID_FUNC(dect_phy_ctrl_ext_command_stop);
FAKE_VALUE_FUNC(bool, dect_phy_ctrl_ext_command_is_running);
FAKE_VALUE_FUNC(bool, dect_phy_ctrl_rx_is_ongoing);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_ext_command_start, struct dect_phy_ctrl_ext_callbacks);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_current_radio_mode_get,
		enum nrf_modem_dect_phy_radio_mode *);
FAKE_VALUE_FUNC(bool, dect_phy_ctrl_mdm_phy_api_initialized);
FAKE_VALUE_FUNC(bool, dect_phy_ctrl_is_msgq_thread);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_rssi_scan_start, struct dect_phy_rssi_scan_params *,
		dect_phy_ctrl_rssi_scan_completed_callback_t);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_rssi_scan_results_print_and_best_channel_get, bool);
FAKE_VALUE_FUNC(int, dect_phy_mac_cluster_beacon_tx_start,
		struct dect_phy_mac_beacon_start_params *);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_tx_stop);
FAKE_VALUE_FUNC(int, dect_phy_mac_cluster_beacon_pause,
		struct dect_phy_mac_beacon_start_params *);
FAKE_VALUE_FUNC(int, dect_phy_mac_cluster_beacon_resume);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_update);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_sa_allocate_request);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_sa_announce_request);
FAKE_VALUE_FUNC(bool, dect_phy_mac_cluster_beacon_sa_time_clear, uint64_t, uint64_t);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_sa_dl_wake);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_harq_tx_prepare);
FAKE_VALUE_FUNC(bool, dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb,
		const struct nrf_modem_dect_phy_rssi_event *);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb,
		struct dect_phy_common_op_pcc_rcv_params *);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb,
		struct dect_phy_common_op_completed_params *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_direct_pdc_handle,
		struct dect_phy_commmon_op_pdc_rcv_params *);
FAKE_VALUE_FUNC(bool, dect_phy_mac_ft_assoc_pt_is_associated, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_pt_heard, uint32_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_long_rd_ids_get, uint32_t *, int);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_release_start, uint32_t, uint8_t, int8_t);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_pt_remove_reason, uint32_t, uint8_t, bool);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_max_sdu_len_get, uint8_t, uint16_t, uint8_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_ft_assoc_tx_data_add, uint32_t, const uint8_t *, uint16_t,
		uint8_t, int8_t);
FAKE_VALUE_FUNC(int, settings_save_one, const char *, const void *, size_t);
FAKE_VALUE_FUNC(int, settings_subsys_init);
FAKE_VALUE_FUNC(int, settings_register, struct settings_handler *);
FAKE_VALUE_FUNC(int, settings_load_subtree, const char *);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_modem_temperature_get);
FAKE_VALUE_FUNC(uint32_t, dect_phy_ctrl_modem_harq_soft_buf_size_get);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_modem_mcs_max_get, uint8_t *);
FAKE_VALUE_FUNC(int, dect_phy_ctrl_modem_band_capability_get, uint8_t *, int8_t *);
FAKE_VALUE_FUNC(uint64_t, dect_app_modem_time_now);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_for_next_op_get, bool);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_min_margin_between_ops_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_rx_to_rx_idle_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_ctrl_modem_latency_tx_to_rx_idle_get);
FAKE_VALUE_FUNC(uint64_t, dect_phy_mac_cluster_beacon_last_tx_frame_time_get);
FAKE_VALUE_FUNC(int, dect_phy_mac_nbr_bg_scan_stop, uint32_t);
FAKE_VALUE_FUNC(bool, dect_phy_mac_nbr_bg_scan_loss_is_current, uint32_t, uint32_t);
FAKE_VALUE_FUNC(bool, dect_phy_mac_nbr_bg_scan_parent_missed, uint32_t);
FAKE_VOID_FUNC(dect_phy_mac_nbr_bg_scan_parent_channel_set, uint32_t, uint16_t);
FAKE_VALUE_FUNC(int, dect_phy_mac_nbr_bg_scan_start,
		struct dect_phy_mac_nbr_bg_scan_params *);
FAKE_VOID_FUNC(dect_phy_mac_nbr_bg_scan_status_print_for_target_long_rd_id, uint32_t,
	       dect_phy_mac_print_fn, const void *);
FAKE_VOID_FUNC(dect_phy_mac_cluster_beacon_status_print, dect_phy_mac_print_fn, const void *);
FAKE_VOID_FUNC(dect_phy_mac_ft_assoc_status_print, dect_phy_mac_print_fn, const void *);
FAKE_VOID_FUNC(dect_phy_mac_dlc_rx_status_print, dect_phy_mac_print_fn, const void *);
FAKE_VOID_FUNC(dect_phy_mac_sample_l2_tx_stats_get, struct dect_phy_mac_sample_l2_tx_stats *);
FAKE_VOID_FUNC(dect_phy_mac_route_stats_get, struct dect_phy_mac_route_stats *);
FAKE_VALUE_FUNC(uint8_t, dect_phy_mac_ft_assoc_tx_queue_fill_percent);
FAKE_VOID_FUNC(dect_phy_mac_dlc_rx_release, uint32_t, uint8_t, uint16_t, uint8_t);
FAKE_VALUE_FUNC(bool, dect_phy_mac_nbr_bg_scan_timing_get, uint32_t, uint64_t,
		struct dect_phy_mac_nbr_bg_scan_timing *);

static bool capture_mesh_status;
static char mesh_status_output[2048];
static unsigned int log_calls;
static char client_data_failure_line[160];
static unsigned int suppressed_failure_line_count;

static void output_record(const char *fmt, va_list input)
{
	/* The client status is printed from a captured copy: each line arrives as "%s" */
	const char *match = fmt;

	if (strcmp(fmt, "%s") == 0) {
		va_list args;

		va_copy(args, input);
		match = va_arg(args, const char *);
		va_end(args);
	}
	if (capture_mesh_status) {
		va_list args;
		size_t used = strlen(mesh_status_output);

		va_copy(args, input);
		vsnprintf(mesh_status_output + used, sizeof(mesh_status_output) - used, fmt, args);
		va_end(args);
	}
	if (strstr(match, "cannot TX client data")) {
		va_list args;

		va_copy(args, input);
		vsnprintf(client_data_failure_line, sizeof(client_data_failure_line), fmt, args);
		va_end(args);
	}
	if (strstr(match, "similar failures were not logged")) {
		suppressed_failure_line_count++;
	}
	if (strncmp(match, "HARQ timing FT", strlen("HARQ timing FT")) == 0) {
		timing_print_count++;
	} else if (strstr(match, "RACH resources unavailable")) {
		parent_beacon_wait_print_count++;
	} else if (strstr(match, "cannot TX client data due to LBT")) {
		lbt_busy_print_count++;
	} else if (strstr(match, "cannot RX HARQ response")) {
		harq_rx_failure_print_count++;
	} else if (strstr(match, "RD capability:") || strstr(match, "power class ")) {
		va_list args;
		int line = strstr(match, "RD capability:") ? 0 : 1;

		va_copy(args, input);
		vsnprintf(capability_status_lines[line], sizeof(capability_status_lines[line]), fmt,
			  args);
		va_end(args);
		capability_status_count++;
	} else if (strstr(match, "Random access of the parent") || strstr(match, "Every ") ||
		   strstr(match, "Repeat type ")) {
		va_list args;

		va_copy(args, input);
		vsnprintf(ra_status_lines[ra_status_count % 2],
			  sizeof(ra_status_lines[0]), fmt, args);
		va_end(args);
		ra_status_count++;
	} else if (strncmp(match, "  Parent long RD ID ", strlen("  Parent long RD ID ")) == 0) {
		va_list args;

		va_copy(args, input);
		vsnprintf(parent_status_line, sizeof(parent_status_line), fmt, args);
		va_end(args);
		associated_yes_count++;
	} else if (strncmp(match, "  Neighbor long RD ID ",
			   strlen("  Neighbor long RD ID ")) == 0) {
		va_list args;

		va_copy(args, input);
		vsnprintf(neighbor_status_line, sizeof(neighbor_status_line), fmt, args);
		va_end(args);
		associated_no_count++;
	} else if (strcmp(match, "  none") == 0) {
		empty_status_count++;
	}
}

void dect_phy_mac_sample_log(enum dect_phy_mac_sample_log_level level, const char *fmt, ...)
{
	va_list args;

	log_calls++;
	va_start(args, fmt);
	output_record(fmt, args);
	va_end(args);
}

void test_status_print(const void *context, const char *fmt, ...)
{
	va_list args;

	zassert_is_null(context);
	va_start(args, fmt);
	output_record(fmt, args);
	va_end(args);
}

void test_shell_vfprintf(const struct shell *shell, enum shell_vt100_color color,
			 const char *fmt, va_list args)
{
	zassert_is_null(shell);
	output_record(fmt, args);
}

static struct dect_phy_mac_client_association_data *start_attempt(int index)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[index];
	union nrf_modem_dect_phy_hdr header = {0};
	uint8_t pdu[] = {index, 0x42};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = index + 1;
	association->target_nbr = &neighbors[index];
	zassert_ok(dect_phy_mac_harq_tx_new(index + 1, pdu, sizeof(pdu), &header));
	association->harq[0].harq_tx_phy_handle = dect_phy_mac_client_harq_phy_op_handle_alloc();
	association->harq[0].harq_rx_phy_handle = dect_phy_mac_client_harq_phy_op_handle_alloc();
	association->harq[0].harq_watchdog_deadline_ms = k_uptime_get() + 1000;
	return association;
}

static void expire(struct dect_phy_mac_client_association_data *association)
{
	association->harq[0].harq_watchdog_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_harq_watchdog_worker(&association->harq[0].harq_watchdog_work.work);
}

bool test_output_direct_pdc_handle(struct dect_phy_commmon_op_pdc_rcv_params *rcv);

static void association_wire_frame(struct dect_phy_commmon_op_pdc_rcv_params *rcv,
				   bool request, unsigned int capabilities, bool cap_first)
{
	static const uint8_t req[] = {0x4a, 5, 0x04, 0, 0, 0, 1};
	static const uint8_t resp[] = {0x4b, 1, 0x9c};
	static const uint8_t cap[] = {0x54, 7, 1, 0x14, 0x10, 0x10, 0x34, 0x14, 0x20};
	const uint8_t *message = request ? req : resp;
	size_t length = request ? sizeof(req) : sizeof(resp);

	memset(rcv, 0, sizeof(*rcv));
	rcv->data[0] = 2;
	sys_put_be32(settings.common.transmitter_id, rcv->data + 3);
	sys_put_be32(1, rcv->data + 7);
	rcv->last_received_pcc_transmitter_short_rd_id = 10;
	uint8_t *end = rcv->data + 11;

	if (!cap_first) {
		memcpy(end, message, length);
		end += length;
	}
	for (unsigned int i = 0; i < capabilities; i++) {
		memcpy(end, cap, sizeof(cap));
		end += sizeof(cap);
	}
	if (cap_first) {
		memcpy(end, message, length);
		end += length;
	}
	rcv->data_length = end - rcv->data;
}

ZTEST(harq_client, test_ft_requires_one_valid_capability_before_dispatch)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	for (unsigned int count = 0; count <= 2; count++) {
		association_wire_frame(&rcv, true, count, false);
		if (count == 1) {
			rcv.data[24] = 0x3c; /* Reserved Max MCS value. */
		}
		zassert_false(test_output_direct_pdc_handle(&rcv));
		zassert_equal(dect_phy_mac_cluster_beacon_association_req_handle_fake.call_count,
			      0);
	}
	for (unsigned int first = 0; first <= 1; first++) {
		association_wire_frame(&rcv, true, 1, first);
		zassert_true(test_output_direct_pdc_handle(&rcv));
		zassert_equal(dect_phy_mac_cluster_beacon_association_req_handle_fake.call_count,
			      first + 1);
	}
}

ZTEST(harq_client, test_pt_requires_one_valid_capability_before_accepting)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association->association_resp_deadline_ms = 12345;
	for (unsigned int count = 0; count <= 2; count++) {
		association_wire_frame(&rcv, false, count, false);
		if (count == 1) {
			rcv.data_length--;
		}
		zassert_false(dect_phy_mac_handle(&rcv));
		zassert_equal(association->state,
			      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
		zassert_equal(association->association_resp_deadline_ms, 12345);
	}
	for (unsigned int first = 0; first <= 1; first++) {
		association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
		association_wire_frame(&rcv, false, 1, first);
		zassert_true(dect_phy_mac_handle(&rcv));
		zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	}
}

ZTEST(harq_client, test_pt_requires_capability_in_rejected_response)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	for (unsigned int count = 0; count <= 1; count++) {
		association_wire_frame(&rcv, false, count, false);
		memmove(rcv.data + 15, rcv.data + 14, rcv.data_length - 14);
		rcv.data_length++;
		rcv.data[12] = 2;
		rcv.data[13] = 0;
		rcv.data[14] = 0x13;
		zassert_equal(dect_phy_mac_handle(&rcv), count == 1);
		zassert_equal(association->state, count ?
			DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED :
			DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
	}
}

static void rd_id_settings(void)
{
	settings.common.network_id = 0x12345678;
	settings.common.transmitter_id = 2;
	settings.common.short_rd_id = 200;
}

static void rd_id_frame(struct dect_phy_commmon_op_pdc_rcv_params *rcv, uint8_t type,
			uint32_t long_rd_id, uint16_t short_rd_id)
{
	memset(rcv, 0, sizeof(*rcv));
	rcv->last_received_pcc_transmitter_short_rd_id = short_rd_id;
	rcv->last_received_pcc_short_nw_id = settings.common.network_id & 0xff;
	rcv->rx_channel = 1665;
	rcv->data[0] = type;
	if (type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		sys_put_be24(settings.common.network_id >> 8, rcv->data + 1);
		sys_put_be32(long_rd_id, rcv->data + 4);
		rcv->data_length = 8;
	} else if (type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
		sys_put_be32(settings.common.transmitter_id, rcv->data + 3);
		sys_put_be32(long_rd_id, rcv->data + 7);
		rcv->data_length = 11;
	} else {
		rcv->data_length = 3;
	}
}

static struct dect_phy_mac_rd_id_stats rd_id_stats_snapshot(void)
{
	struct dect_phy_mac_rd_id_stats snapshot;

	dect_phy_mac_rd_id_stats_get(&snapshot);
	return snapshot;
}

ZTEST(harq_client, test_rd_id_local_long_rd_id_dropped_and_reported_once)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	struct dect_phy_mac_rd_id_stats stats;
	unsigned int logs;

	rd_id_settings();
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 2, 300);
	logs = log_calls;
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_equal(log_calls, logs + 1);
	stats = rd_id_stats_snapshot();
	zassert_equal(stats.long_conflicts, 1);
	zassert_equal(stats.last_conflict, DECT_PHY_MAC_RD_ID_CONFLICT_LOCAL);
	zassert_equal(stats.last_long_rd_id, 2);
	zassert_equal(stats.last_short_rd_id, 300);
	zassert_equal(stats.last_channel, 1665);

	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_UNICAST, 2, 300);
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_equal(log_calls, logs + 1, "A conflict is logged once");
	zassert_equal(rd_id_stats_snapshot().long_conflicts, 2);

	/* The Long RD ID is unique only in one network. */
	rcv.last_received_pcc_short_nw_id++;
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 2, 300);
	sys_put_be24((settings.common.network_id >> 8) + 1, rcv.data + 1);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().long_conflicts, 2);
	zassert_equal(rd_id_stats_snapshot().short_conflicts, 0);
}

ZTEST(harq_client, test_rd_id_short_conflict_regenerates_when_idle)
{
	static uint16_t values[] = {0, 0xFFFF, 200, 0x1234};
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	struct dect_phy_mac_rd_id_stats stats;

	rd_id_settings();
	SET_RETURN_SEQ(test_rand16_get, values, ARRAY_SIZE(values));
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 5, 200);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(test_rand16_get_fake.call_count, ARRAY_SIZE(values));
	zassert_equal(settings.common.short_rd_id, 0x1234);
	stats = rd_id_stats_snapshot();
	zassert_equal(stats.short_conflicts, 1);
	zassert_equal(stats.short_regenerations, 1);
	zassert_false(stats.short_invalid);
	zassert_equal(stats.long_conflicts, 0);
}

ZTEST(harq_client, test_rd_id_short_conflict_ignores_other_networks)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	rd_id_settings();
	test_rand16_get_fake.return_val = 0x1234;

	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 5, 200);
	sys_put_be24((settings.common.network_id >> 8) + 1, rcv.data + 1);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));

	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_PDU, 0, 200);
	rcv.last_received_pcc_short_nw_id++;
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().short_conflicts, 0);
	zassert_equal(settings.common.short_rd_id, 200);

	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 5, 200);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().short_conflicts, 1);
	zassert_equal(settings.common.short_rd_id, 0x1234);
}

ZTEST(harq_client, test_rd_id_short_kept_while_in_use)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	rd_id_settings();
	test_rand16_get_fake.return_val = 0x1234;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_PDU, 0, 200);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(settings.common.short_rd_id, 200);
	zassert_true(rd_id_stats_snapshot().short_invalid);

	dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
	dect_phy_mac_ft_assoc_long_rd_ids_get_fake.return_val = 1;
	dect_phy_mac_rd_id_short_refresh();
	zassert_equal(settings.common.short_rd_id, 200);

	dect_phy_mac_ft_assoc_long_rd_ids_get_fake.return_val = 0;
	client_data.associations[0].state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	dect_phy_mac_rd_id_short_refresh();
	zassert_equal(settings.common.short_rd_id, 200);

	client_data.associations[0].state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED;
	dect_phy_mac_rd_id_short_refresh();
	zassert_equal(settings.common.short_rd_id, 0x1234);
	zassert_equal(rd_id_stats_snapshot().short_regenerations, 1);
	zassert_equal(rd_id_stats_snapshot().short_conflicts, 1);
}

ZTEST(harq_client, test_rd_id_retired_short_reported_without_drop)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	struct dect_phy_mac_rd_id_stats stats;

	rd_id_settings();
	dect_phy_mac_rd_id_retire(5, 50);
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 5, 50);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	stats = rd_id_stats_snapshot();
	zassert_equal(stats.long_conflicts, 1);
	zassert_equal(stats.last_conflict, DECT_PHY_MAC_RD_ID_CONFLICT_RETIRED);
	zassert_equal(stats.last_long_rd_id, 5);
	zassert_equal(stats.last_short_rd_id, 50);
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_PDU, 0, 50);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().long_conflicts, 2);

	/* Another RD now uses the Short RD ID. */
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_UNICAST, 6, 50);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_PDU, 0, 50);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().long_conflicts, 2);

	/* The new association of the peer uses the Short RD ID again. */
	dect_phy_mac_rd_id_retire(5, 51);
	dect_phy_mac_rd_id_in_use(51);
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 5, 51);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().long_conflicts, 2);

	/* A MAC PDU without a Long RD ID from a Short RD ID that another RD is known to use. */
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_UNICAST, 8, 70);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	dect_phy_mac_rd_id_retire(7, 70);
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_PDU, 0, 70);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));
	zassert_equal(rd_id_stats_snapshot().long_conflicts, 2);
}

static int rd_id_child_get(uint16_t short_rd_id, uint32_t *long_rd_id)
{
	if (short_rd_id != 90) {
		return -ENOENT;
	}
	*long_rd_id = 9;
	return 0;
}

ZTEST(harq_client, test_rd_id_association_check)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	rd_id_settings();
	RESET_FAKE(dect_phy_mac_ft_assoc_long_rd_id_get);
	dect_phy_mac_ft_assoc_long_rd_id_get_fake.custom_fake = rd_id_child_get;
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_UNICAST, 8, 80);
	zassert_false(dect_phy_mac_rd_id_rx_check(&rcv));

	zassert_equal(dect_phy_mac_rd_id_association_check(2, 300), -EEXIST);
	zassert_equal(dect_phy_mac_rd_id_association_check(5, 200), -EADDRINUSE);
	zassert_equal(dect_phy_mac_rd_id_association_check(5, 90), -EADDRINUSE);
	zassert_equal(dect_phy_mac_rd_id_association_check(5, 80), -EADDRINUSE);
	zassert_ok(dect_phy_mac_rd_id_association_check(9, 90));
	zassert_ok(dect_phy_mac_rd_id_association_check(8, 80));
	zassert_ok(dect_phy_mac_rd_id_association_check(5, 55));
	zassert_equal(rd_id_stats_snapshot().short_rejects, 3);
	RESET_FAKE(dect_phy_mac_ft_assoc_long_rd_id_get);
}

ZTEST(harq_client, test_rd_id_conflicted_short_reject_regenerates_short)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	test_rand16_get_fake.return_val = 0x1234;
	settings.common.short_rd_id = 200;
	association_wire_frame(&rcv, false, 1, false);
	memmove(rcv.data + 15, rcv.data + 14, rcv.data_length - 14);
	rcv.data_length++;
	rcv.data[12] = 2;
	rcv.data[13] = 0;
	rcv.data[14] = DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_CONFLICTED_SHORT_ID << 4;
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(settings.common.short_rd_id, 0x1234);
	zassert_equal(rd_id_stats_snapshot().short_regenerations, 1);
	zassert_false(rd_id_stats_snapshot().short_invalid);
	zassert_equal(rd_id_stats_snapshot().short_conflicts, 0);
}

ZTEST(harq_client, test_rd_id_status_print)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	rd_id_settings();
	rd_id_frame(&rcv, DECT_PHY_MAC_HEADER_TYPE_BEACON, 2, 300);
	zassert_true(dect_phy_mac_rd_id_rx_check(&rcv));
	mesh_status_output[0] = '\0';
	capture_mesh_status = true;
	dect_phy_mac_rd_id_status_print(test_status_print, NULL);
	capture_mesh_status = false;
	zassert_not_null(strstr(mesh_status_output, "Long RD ID conflict detections: 1"));
	zassert_not_null(strstr(mesh_status_output,
				"Last: local long RD ID used by another RD, long RD ID 2 "
				"(0x00000002), short RD ID 300, channel 1665"));
	zassert_not_null(strstr(mesh_status_output, "Short RD ID conflict detections: 0"));
	zassert_not_null(strstr(mesh_status_output,
				"Short RD ID regenerations: 0 (local short RD ID valid)"));
}

ZTEST(harq_client, test_pt_request_includes_capability_in_both_roles)
{
	static const uint8_t expected[] = {0x54, 7, 2, 0x10, 0x04, 0x30, 0x54, 0x14, 0x20};
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = 1,
		.flow_id = 1,
	};
	uint8_t bytes[DECT_DATA_MAX_LEN];
	union nrf_modem_dect_phy_hdr phy;

	dect_phy_ctrl_modem_harq_soft_buf_size_get_fake.return_val = 25344;
	for (int relay = 0; relay <= 1; relay++) {
		uint8_t *end = bytes;

		mac_device_type = relay ? DECT_PHY_MAC_DEVICE_TYPE_PT_FT :
					 DECT_PHY_MAC_DEVICE_TYPE_PT;
		zassert_true(dect_phy_mac_client_association_req_pdu_encode(
			&params, 0, 0, 10, &end, &phy, &request, 0) >= 0);
		zassert_mem_equal(bytes + 18, expected, 3);
		zassert_equal(bytes[21], relay ? 0x1a : 0x12);
		zassert_mem_equal(bytes + 22, expected + 4, sizeof(expected) - 4);
	}
}

ZTEST(harq_client, test_paging_during_reassociation_does_not_schedule_keep_alive)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_ok(dect_phy_mac_client_paging_handle(1));
	zassert_equal(association->paged_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
	zassert_equal(dect_phy_mac_client_paging_handle(2), -ENOENT);
}

static struct dect_phy_api_scheduler_list_item *alloc_tx(
	struct dect_phy_api_scheduler_list_item_config **config)
{
	memset(&tx_item, 0, sizeof(tx_item));
	tx_item.sched_config.tx.encoded_payload_pdu = tx_payload;
	*config = &tx_item.sched_config;
	return &tx_item;
}

static struct dect_phy_api_scheduler_list_item *alloc_rx(
	struct dect_phy_api_scheduler_list_item_config **config)
{
	memset(&rx_item, 0, sizeof(rx_item));
	*config = &rx_item.sched_config;
	return &rx_item;
}

static struct dect_phy_api_scheduler_list_item *add_item(
	struct dect_phy_api_scheduler_list_item *item)
{
	return item;
}

static void release_item(struct dect_phy_api_scheduler_list_item *item)
{
	if (item && item->sched_config.cb_radio_release) {
		item->sched_config.cb_radio_release(item->sched_config.radio_reservation);
		item->sched_config.cb_radio_release = NULL;
		item->sched_config.radio_reservation = 0;
	}
}

static void remove_item(uint32_t handle)
{
	if (tx_item.phy_op_handle == handle) {
		release_item(&tx_item);
	}
	if (rx_item.phy_op_handle == handle) {
		release_item(&rx_item);
	}
}

static void enable_scheduling(void)
{
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake = alloc_tx;
	dect_phy_api_scheduler_list_item_alloc_rx_element_fake.custom_fake = alloc_rx;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = add_item;
}

static void own_cluster_fields(uint64_t tx_time, dect_phy_mac_association_req_t *request)
{
	request->ft_mode_bit = dect_phy_mac_cluster_beacon_is_running_fake.return_val;
	if (request->ft_mode_bit) {
		request->nw_beacon_period = DECT_PHY_MAC_NW_BEACON_PERIOD_50MS;
		request->cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS;
		request->next_cluster_channel = 1667;
		request->time_to_next = 2000000 -
			(tx_time % MS_TO_MODEM_TICKS(2000)) * 1000 /
				NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ;
	}
}

static int reschedule_work(struct k_work_q *queue, struct k_work_delayable *work, k_timeout_t delay)
{
	return k_work_reschedule_for_queue(queue, work, delay);
}

static void before(void *fixture)
{
	dect_phy_mac_stats_reset();
	RESET_FAKE(dect_phy_mac_ft_assoc_tx_queue_fill_percent);
	RESET_FAKE(test_work_reschedule_for_queue);
	test_work_reschedule_for_queue_fake.custom_fake = reschedule_work;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
	static const uint8_t zero_key[16];

	dect_phy_mac_security_configure(7, false, zero_key, zero_key);
#endif
	k_work_cancel_delayable(&mesh_work);
	memset(&mesh, 0, sizeof(mesh));
	mesh.config_enabled = true;
	mesh.feasible.cost = UINT8_MAX;
	mesh_feasible = (struct dect_phy_mac_mesh_feasible) {.cost = UINT8_MAX};
	mesh_feasible_corrupt = false;
	RESET_FAKE(dect_phy_mac_ft_assoc_long_rd_ids_get);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	RESET_FAKE(dect_phy_ctrl_modem_harq_soft_buf_size_get);
	dect_phy_ctrl_modem_harq_soft_buf_size_get_fake.return_val = 0;
	RESET_FAKE(dect_phy_ctrl_modem_mcs_max_get);
	dect_phy_ctrl_modem_mcs_max_get_fake.return_val = -ENODATA;
	RESET_FAKE(dect_phy_ctrl_modem_band_capability_get);
	dect_phy_ctrl_modem_band_capability_get_fake.return_val = -ENODATA;
	RESET_FAKE(dect_phy_mac_cluster_beacon_ra_pdc_timing_set);
	RESET_FAKE(dect_phy_mac_cluster_beacon_association_req_handle);
	RESET_FAKE(dect_phy_mac_cluster_beacon_keep_alive_handle);
	dect_phy_mac_nwb_clear();
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
	atomic_set(&nwb_listen_handle, 0);
	mac_backend = DECT_PHY_MAC_BACKEND_AUTO;
	mac_cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS;
	mac_nw_join_target = 0;
	mac_beacon_rx_failures = CONFIG_DECT_PHY_MAC_SAMPLE_PT_MAX_BEACON_RX_FAILURES;
	mac_min_sensitivity_dbm = -100;
	mac_data.beacon_tx_on_going = false;
	k_work_cancel(&beacon_starter_work_data.work);
	k_work_cancel(&beacon_stopper_work_data.work);
	k_work_cancel_delayable(&beacon_drain_work);
	k_work_cancel_delayable(&ul_tx_work);
	ul_tx_work_active = false;
	RESET_FAKE(settings_save_one);
	RESET_FAKE(dect_phy_mac_ft_assoc_pt_is_associated);
	RESET_FAKE(dect_phy_mac_ft_assoc_release_start);
	RESET_FAKE(dect_phy_mac_ft_assoc_pt_remove_reason);
	RESET_FAKE(dect_phy_mac_ft_assoc_max_sdu_len_get);
	RESET_FAKE(dect_phy_mac_ft_assoc_tx_data_add);
	client_rach_tx_work_data.active = false;
	k_work_cancel_delayable(&client_rach_tx_work_data.work);
	k_work_init_delayable(&client_rach_tx_work_data.work, dect_phy_mac_client_rach_tx_worker);
	/* Leave the work queue unstarted so tests explicitly control callback ordering. */
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		struct dect_phy_mac_client_association_data *association =
			&client_data.associations[i];

		k_work_cancel_delayable(&association->association_resp_wait_work);
		k_work_cancel_delayable(&association->dlc_work);
		k_work_cancel_delayable(&association->harq_occasion_work);
		k_work_cancel_delayable(&association->liveness_work);
		for (int p = 0; p < DECT_PHY_MAC_HARQ_PROCESS_COUNT; p++) {
			k_work_cancel_delayable(&association->harq[p].harq_watchdog_work);
		}
		dect_phy_mac_client_harq_association_reset(&client_data.associations[i]);
		client_dlc_flush(&client_data.associations[i]);
	}
	dect_phy_mac_client_association_data_init();
	client_data.last_tx_time_mdm_ticks = 0;
	client_data.release_tx_end_mdm_ticks = 0;
	RESET_FAKE(test_rand32_get);
	test_rand32_get_fake.return_val = UINT32_MAX;
	RESET_FAKE(test_rand16_get);
	memset(rd_id_retired, 0, sizeof(rd_id_retired));
	memset(rd_id_reported, 0, sizeof(rd_id_reported));
	memset(rd_id_known, 0, sizeof(rd_id_known));
	memset(&rd_id_stats, 0, sizeof(rd_id_stats));
	rd_id_retired_next = 0;
	rd_id_reported_next = 0;
	rd_id_known_next = 0;
	rd_id_short_conflict_logged = 0;
	memset(&settings, 0, sizeof(settings));
	memset(neighbors, 0, sizeof(neighbors));
	for (int i = 0; i < 2; i++) {
		neighbors[i].reserved = true;
		neighbors[i].long_rd_id = i + 1;
		neighbors[i].short_rd_id = 10 + i;
		neighbors[i].channel = 1665;
		neighbors[i].ra_ie.length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
		neighbors[i].ra_ie.length = 10;
		neighbors[i].ra_ie.max_rach_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
		neighbors[i].ra_ie.max_rach_length = 4;
		neighbors[i].ra_ie.response_win = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN;
		neighbors[i].beacon_msg.cluster_beacon_period =
			DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS;
	}
	RESET_FAKE(nrf_modem_dect_phy_cancel);
	RESET_FAKE(dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle);
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_fake.custom_fake =
		remove_item;
	RESET_FAKE(dect_phy_api_scheduler_list_item_alloc_tx_element);
	RESET_FAKE(dect_phy_api_scheduler_list_item_alloc_rx_element);
	RESET_FAKE(dect_phy_api_scheduler_list_item_add);
	RESET_FAKE(dect_phy_api_scheduler_list_item_dealloc);
	dect_phy_api_scheduler_list_item_dealloc_fake.custom_fake = release_item;
	RESET_FAKE(dect_phy_mac_cluster_beacon_is_running);
	RESET_FAKE(dect_phy_mac_cluster_beacon_association_fields_get);
	dect_phy_mac_cluster_beacon_association_fields_get_fake.custom_fake = own_cluster_fields;
	RESET_FAKE(dect_phy_mac_cluster_beacon_direct_active);
	RESET_FAKE(dect_phy_mac_channel_active);
	RESET_FAKE(dect_phy_mac_channel_start);
	RESET_FAKE(dect_phy_mac_channel_stop);
	RESET_FAKE(dect_phy_mac_channel_rssi);
	mac_data.beacon_start_pending = false;
	RESET_FAKE(dect_phy_mac_cluster_beacon_tx_stop);
	RESET_FAKE(dect_phy_mac_cluster_beacon_pause);
	RESET_FAKE(dect_phy_mac_cluster_beacon_resume);
	RESET_FAKE(dect_phy_ctrl_mdm_phy_api_initialized);
	RESET_FAKE(dect_phy_ctrl_rssi_scan_start);
	RESET_FAKE(dect_phy_mac_cluster_beacon_tx_start);
	RESET_FAKE(dect_phy_ctrl_ext_command_stop);
	RESET_FAKE(dect_phy_ctrl_ext_command_is_running);
	RESET_FAKE(dect_phy_ctrl_rx_is_ongoing);
	RESET_FAKE(dect_phy_ctrl_ext_command_start);
	RESET_FAKE(dect_phy_ctrl_current_radio_mode_get);
	RESET_FAKE(dect_app_modem_time_now);
	RESET_FAKE(dect_phy_ctrl_modem_latency_for_next_op_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_min_margin_between_ops_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get);
	RESET_FAKE(dect_phy_ctrl_modem_latency_tx_to_rx_idle_get);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_timing_get);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_stop);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_loss_is_current);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_parent_missed);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_parent_channel_set);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_rcv_time_shift_update);
	RESET_FAKE(dect_phy_mac_cluster_beacon_rcv_time_shift_calculate);
	RESET_FAKE(dect_phy_mac_nbr_bg_scan_start);
	timing_print_count = 0;
	parent_beacon_wait_print_count = 0;
	lbt_busy_print_count = 0;
	harq_rx_failure_print_count = 0;
	associated_yes_count = 0;
	associated_no_count = 0;
	empty_status_count = 0;
	parent_status_line[0] = '\0';
	capability_status_count = 0;
	neighbor_status_line[0] = '\0';
}

void dect_test_client_reset(void)
{
	before(NULL);
}

static uint8_t saved_device_type;

static int save_device_type(const char *key, const void *value, size_t len)
{
	zassert_str_equal(key, DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY);
	zassert_equal(len, sizeof(saved_device_type));
	memcpy(&saved_device_type, value, len);
	return 0;
}

static ssize_t read_device_type(void *arg, void *data, size_t len)
{
	memcpy(data, arg, len);
	return len;
}

static ssize_t read_failure(void *arg, void *data, size_t len)
{
	return -EIO;
}

static ssize_t read_short(void *arg, void *data, size_t len)
{
	return 0;
}

static uint8_t saved_cluster_period[4];

static int save_cluster_period(const char *key, const void *value, size_t len)
{
	zassert_str_equal(key,
		DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY);
	zassert_equal(len, sizeof(saved_cluster_period));
	memcpy(saved_cluster_period, value, len);
	return 0;
}

ZTEST(harq_client, test_cluster_period_persistent_round_trip)
{
	static const uint32_t periods[] = {500, 1000, 1500, 2000, 4000};

	zassert_equal(dect_common_settings_mac_cluster_beacon_period_get(), 2000);
	settings_save_one_fake.custom_fake = save_cluster_period;
	for (int i = 0; i < ARRAY_SIZE(periods); i++) {
		zassert_ok(dect_common_settings_mac_cluster_beacon_period_set(periods[i]));
		zassert_equal(sys_get_be32(saved_cluster_period), periods[i]);
		mac_cluster_beacon_period = 2000;
		zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY,
			sizeof(saved_cluster_period), read_device_type, saved_cluster_period));
		zassert_equal(dect_common_settings_mac_cluster_beacon_period_get(), periods[i]);
	}
}

ZTEST(harq_client, test_nw_join_target_storage_and_validation)
{
	uint8_t encoded[4];

	zassert_equal(dect_common_settings_mac_nw_join_target_get(), 0);
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	zassert_equal(settings_save_one_fake.arg2_history[0], 4);
	sys_put_be32(2, encoded);
	mac_nw_join_target = 0;
	zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_MAC_NW_JOIN_TARGET_KEY,
		sizeof(encoded), read_device_type, encoded));
	zassert_equal(dect_common_settings_mac_nw_join_target_get(), 2);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_NW_JOIN_TARGET_KEY,
		3, read_device_type, encoded), -EINVAL);
	sys_put_be32(UINT32_MAX, encoded);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_NW_JOIN_TARGET_KEY,
		sizeof(encoded), read_device_type, encoded), -EINVAL);
	zassert_equal(dect_common_settings_mac_nw_join_target_set(UINT32_MAX), -EINVAL);
	settings_save_one_fake.return_val = -EIO;
	zassert_equal(dect_common_settings_mac_nw_join_target_set(1), -EIO);
	zassert_equal(dect_common_settings_mac_nw_join_target_get(), 2);
	settings_save_one_fake.return_val = 0;
	zassert_ok(dect_common_settings_mac_nw_join_target_set(0));
}

ZTEST(harq_client, test_low_power_profile_proposes_longer_ul_period)
{
	/* The test build uses ULPeriod code 0 (10 s) by default */
	dect_common_settings_mac_pt_ul_period_apply(false);
	zassert_equal(dect_common_settings_mac_pt_ul_period_get(), 0);
	/* Code 4 is 5 minutes */
	dect_common_settings_mac_pt_ul_period_apply(true);
	zassert_equal(dect_common_settings_mac_pt_ul_period_get(), 4);
	dect_common_settings_mac_pt_ul_period_apply(false);
	zassert_equal(dect_common_settings_mac_pt_ul_period_get(), 0);
}

ZTEST(harq_client, test_cluster_period_rejects_bad_storage_and_save_failure)
{
	uint8_t stored[4] = {0};

	zassert_equal(dect_common_settings_mac_cluster_beacon_period_set(0), -EINVAL);
	zassert_equal(dect_common_settings_mac_cluster_beacon_period_set(8000), -EINVAL);
	settings_save_one_fake.return_val = -EIO;
	zassert_equal(dect_common_settings_mac_cluster_beacon_period_set(1000), -EIO);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY,
		1, read_device_type, stored), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY,
		sizeof(stored), read_device_type, stored), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY,
		sizeof(stored), read_failure, stored), -EIO);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY,
		sizeof(stored), read_short, stored), -EIO);
	zassert_equal(dect_common_settings_mac_cluster_beacon_period_get(), 2000);
}

ZTEST(harq_client, test_cluster_start_uses_persistent_period_unless_overridden)
{
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1665};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_ok(dect_common_settings_mac_cluster_beacon_period_set(1000));
	zassert_ok(dect_phy_mac_ctrl_cluster_beacon_start(&params));
	zassert_equal(beacon_starter_work_data.cmd_params.beacon_interval_ms, 1000);
	k_work_cancel(&beacon_starter_work_data.work);
	mac_data.beacon_start_pending = false;
	params.beacon_interval_ms = 500;
	zassert_ok(dect_phy_mac_ctrl_cluster_beacon_start(&params));
	zassert_equal(beacon_starter_work_data.cmd_params.beacon_interval_ms, 500);
	zassert_equal(dect_common_settings_mac_cluster_beacon_period_get(), 1000);
}

static int save_beacon_threshold(const char *key, const void *value, size_t len)
{
	zassert_str_equal(key, DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY);
	zassert_equal(len, sizeof(saved_device_type));
	memcpy(&saved_device_type, value, len);
	return 0;
}

ZTEST(harq_client, test_beacon_threshold_default_and_persistent_round_trip)
{
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), 20);
	settings_save_one_fake.custom_fake = save_beacon_threshold;
	const uint8_t values[] = {0, 1, 20, 255};

	for (int i = 0; i < ARRAY_SIZE(values); i++) {
		zassert_ok(dect_common_settings_mac_beacon_rx_failures_set(values[i]));
		zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), values[i]);
		mac_beacon_rx_failures = 20;
		zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY,
			1, read_device_type, &saved_device_type));
		zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), values[i]);
	}
}

ZTEST(harq_client, test_beacon_threshold_invalid_input_or_storage_failure_preserves_value)
{
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_set(256), -EINVAL);
	zassert_equal(settings_save_one_fake.call_count, 0);
	settings_save_one_fake.return_val = -EIO;
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_set(1), -EIO);
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), 20);
	uint8_t value = 5;

	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY,
		2, read_device_type, &value), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY,
		1, read_failure, &value), -EIO);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY,
		1, read_short, &value), -EIO);
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), 20);
}

ZTEST(harq_client, test_device_type_defaults_to_pt_and_round_trips_all_types)
{
	const enum dect_phy_mac_device_type types[] = {
		DECT_PHY_MAC_DEVICE_TYPE_PT, DECT_PHY_MAC_DEVICE_TYPE_FT,
		DECT_PHY_MAC_DEVICE_TYPE_PT_FT,
	};

	zassert_equal(dect_common_settings_mac_device_type_get(), DECT_PHY_MAC_DEVICE_TYPE_PT);
	settings_save_one_fake.custom_fake = save_device_type;
	for (int i = 0; i < ARRAY_SIZE(types); i++) {
		zassert_ok(dect_common_settings_mac_device_type_set(types[i]));
		zassert_equal(dect_common_settings_mac_device_type_get(), types[i]);
		mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
		zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY, 1,
							read_device_type, &saved_device_type));
		zassert_equal(dect_common_settings_mac_device_type_get(), types[i]);
	}
}

ZTEST(harq_client, test_invalid_device_type_and_failed_save_preserve_setting)
{
	zassert_equal(dect_common_settings_mac_device_type_set(0), -EINVAL);
	zassert_equal(dect_common_settings_mac_device_type_set(4), -EINVAL);
	if (sizeof(enum dect_phy_mac_device_type) > 1) {
		zassert_equal(dect_common_settings_mac_device_type_set(
			(enum dect_phy_mac_device_type)258), -EINVAL);
	}
	zassert_equal(settings_save_one_fake.call_count, 0);
	settings_save_one_fake.return_val = -EIO;
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EIO);
	zassert_equal(dect_common_settings_mac_device_type_get(), DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), 20);
}

ZTEST(harq_client, test_device_type_load_rejects_bad_length_value_and_read)
{
	uint8_t value = 0;

	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY, 2,
						   read_device_type, &value), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY, 1,
						   read_device_type, &value), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY, 1,
						   read_failure, &value), -EIO);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY, 1,
						   read_short, &value), -EIO);
	zassert_equal(dect_common_settings_mac_device_type_get(), DECT_PHY_MAC_DEVICE_TYPE_PT);
}

ZTEST(harq_client, test_legacy_settings_load_keeps_pt_and_common_values)
{
	struct dect_phy_settings legacy = {
		.common.network_id = 1234,
		.common.transmitter_id = 42,
		.common.band_nbr = 22,
	};

	zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_COMMON_CONFIG_KEY, sizeof(legacy),
						read_device_type, &legacy));
	zassert_equal(settings.common.network_id, 1234);
	zassert_equal(settings.common.transmitter_id, 42);
	zassert_equal(settings.common.band_nbr, 22);
	zassert_equal(dect_common_settings_mac_device_type_get(), DECT_PHY_MAC_DEVICE_TYPE_PT);
}

ZTEST(harq_client, test_device_type_change_blocked_by_idle_association_and_pending_exchange)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	dect_phy_mac_client_harq_association_reset(association);
	zassert_true(dect_phy_mac_ctrl_is_active());
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	zassert_equal(settings_save_one_fake.call_count, 0);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED;
	zassert_ok(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT));
}

ZTEST(harq_client, test_device_type_change_blocked_by_beacon_scans_and_periodic_work)
{
	mac_data.beacon_tx_on_going = true;
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	mac_data.beacon_tx_on_going = false;
	dect_phy_ctrl_ext_command_is_running_fake.return_val = true;
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	dect_phy_ctrl_ext_command_is_running_fake.return_val = false;
	dect_phy_ctrl_rx_is_ongoing_fake.return_val = true;
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	dect_phy_ctrl_rx_is_ongoing_fake.return_val = false;
	k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &ul_tx_work, K_SECONDS(5));
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	k_work_cancel_delayable(&ul_tx_work);
	periodic_start(1);
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	zassert_equal(settings_save_one_fake.call_count, 0);
}

ZTEST(harq_client, test_settings_reset_restores_pt_but_cannot_change_active_type)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	mac_data.beacon_tx_on_going = true;
	zassert_equal(dect_common_settings_defaults_set(), -EBUSY);
	zassert_equal(settings_save_one_fake.call_count, 0);
	mac_data.beacon_tx_on_going = false;
	mac_beacon_rx_failures = 5;
	mac_cluster_beacon_period = 1000;
	zassert_ok(dect_common_settings_defaults_set());
	zassert_equal(dect_common_settings_mac_device_type_get(), DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_equal(dect_common_settings_mac_beacon_rx_failures_get(), 20);
	zassert_equal(dect_common_settings_mac_cluster_beacon_period_get(), 2000);
}

ZTEST(harq_client, test_role_capabilities_for_pt_ft_and_pt_ft)
{
	zassert_ok(dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT));
	zassert_equal(dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_FT), -EACCES);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_ok(dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_FT));
	zassert_equal(dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT), -EACCES);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT));
	zassert_ok(dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_FT));
	zassert_str_equal(dect_common_settings_mac_device_type_str(mac_device_type), "PT-FT");
}

ZTEST(harq_client, test_ft_rejects_parent_commands_without_submissions)
{
	struct dect_phy_mac_associate_params association = {.target_long_rd_id = 1};
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1};
	struct dect_phy_mac_tx_raw_params raw = {.target_long_rd_id = 1};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_equal(dect_phy_mac_ctrl_associate(&association), -EACCES);
	zassert_equal(dect_phy_mac_ctrl_rach_tx_start(&data), -EACCES);
	zassert_equal(dect_phy_mac_ctrl_tx_raw(&raw), -EACCES);
	dect_phy_mac_ctrl_paging_handle(1);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_pt_rejects_beacon_and_child_data)
{
	struct dect_phy_mac_beacon_start_params beacon = {0};
	struct dect_phy_mac_ul_tx_params data = {.target_long_rd_id = 1};

	zassert_equal(dect_phy_mac_ctrl_cluster_beacon_start(&beacon), -EACCES);
	zassert_equal(dect_phy_mac_ctrl_ul_tx(&data), -EACCES);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_ft_assoc_tx_data_add_fake.call_count, 0);
}

ZTEST(harq_client, test_ft_and_pt_ft_allow_beacon_start)
{
	struct dect_phy_mac_beacon_start_params beacon = {0};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_ok(dect_phy_mac_ctrl_cluster_beacon_start(&beacon));
	k_work_cancel(&beacon_starter_work_data.work);
	mac_data.beacon_start_pending = false;
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_ctrl_cluster_beacon_start(&beacon));
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 2);
}

ZTEST(harq_client, test_pt_ft_allows_parent_association_and_ft_types_allow_child_data)
{
	struct dect_phy_mac_associate_params association = {.target_long_rd_id = 1};
	struct dect_phy_mac_ul_tx_params data = {.target_long_rd_id = 2};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	enable_scheduling();
	zassert_ok(dect_phy_mac_ctrl_associate(&association));
	zassert_true(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_phy_mac_ft_assoc_pt_is_associated_fake.return_val = true;
	dect_phy_mac_ft_assoc_max_sdu_len_get_fake.return_val = 100;
	zassert_ok(dect_phy_mac_ctrl_ul_tx(&data));
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_ok(dect_phy_mac_ctrl_ul_tx(&data));
	zassert_equal(dect_phy_mac_ft_assoc_tx_data_add_fake.call_count, 2);
}

static struct dect_phy_api_scheduler_list_item *alloc_tx_after_delay(
	struct dect_phy_api_scheduler_list_item_config **config)
{
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(50);
	return alloc_tx(config);
}

static void enable_delayed_allocation(void)
{
	enable_scheduling();
	settings.scheduler.scheduling_delay_us = 5000;
	dect_phy_ctrl_modem_latency_for_next_op_get_fake.return_val = US_TO_MODEM_TICKS(1000);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(10);
	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.validity = 100;
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake = alloc_tx_after_delay;
}

static void assert_tx_after_preparation(void)
{
	zassert_equal(tx_item.sched_config.frame_time,
		      MS_TO_MODEM_TICKS(60) + 2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	zassert_equal(client_data.last_tx_time_mdm_ticks, tx_item.sched_config.frame_time);
	zassert_true(rx_item.sched_config.frame_time > tx_item.sched_config.frame_time);
}

ZTEST(harq_client, test_retransmission_selects_occasion_after_allocation)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	enable_delayed_allocation();
	expire(association);
	assert_tx_after_preparation();
}

ZTEST(harq_client, test_keep_alive_selects_occasion_after_allocation)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	enable_delayed_allocation();
	zassert_ok(dect_phy_mac_client_keep_alive_tx(association, "Test"));
	assert_tx_after_preparation();
}

ZTEST(harq_client, test_data_selects_occasion_after_allocation)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	enable_delayed_allocation();
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], &params));
	assert_tx_after_preparation();
}

ZTEST(harq_client, test_timeout_retires_handles_when_retry_scheduling_fails)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint32_t tx = association->harq[0].harq_tx_phy_handle;
	uint32_t rx = association->harq[0].harq_rx_phy_handle;

	expire(association);
	zassert_equal(association->harq[0].harq_tx_phy_handle, 0);
	zassert_equal(association->harq[0].harq_rx_phy_handle, 0);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 2);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_history[0], tx);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_history[1], rx);
	zassert_equal(association->harq[0].harq_retx_sched_fail_count, 1);
	zassert_false(dect_phy_mac_client_harq_rx_completed(rx));
	dect_phy_mac_client_harq_tx_op_failed(tx);
	zassert_equal(association->harq[0].harq_retx_sched_fail_count, 1);
	zassert_equal(association->harq[0].harq_not_sent_count, 0);
}

ZTEST(harq_client, test_completion_wins_against_queued_watchdog)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_feedback_t feedback = {0};

	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	dect_phy_mac_client_harq_watchdog_worker(&association->harq[0].harq_watchdog_work.work);
	zassert_equal(association->harq[0].harq_watchdog_deadline_ms, 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

static void parent_missing_feedback_check(bool watchdog)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_client_association_data *other = start_attempt(1);
	uint32_t other_rx = other->harq[0].harq_rx_phy_handle;

	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.repetition = 2;
	neighbors[0].ra_ie.validity = 100;
	mesh.enabled = true;
	mesh.parent = 1;
	mesh.reachable = true;
	mesh.route = (dect_phy_mac_route_info_t){.sink = 1, .cost = 1};
	mesh.feasible = (struct dect_phy_mac_mesh_feasible){
		.network = settings.common.network_id, .local = settings.common.transmitter_id,
		.sink = 1, .cost = 1,
	};
	enable_scheduling();
	for (int i = 0; i <= CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX; i++) {
		association->harq[0].harq_timing.tx_observed = true;
		association->harq[0].harq_timing.tx_status = NRF_MODEM_DECT_PHY_SUCCESS;
		if (watchdog) {
			expire(association);
		} else {
			zassert_true(dect_phy_mac_client_harq_rx_completed(
				association->harq[0].harq_rx_phy_handle));
		}
		if (i < CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX) {
			zassert_equal(association->state,
				DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
			zassert_equal(mesh.parent, 1);
			zassert_not_equal(association->harq[0].harq_rx_phy_handle, 0);
		}
	}
	/* The data was discarded. The parent stays until it has been silent for the release
	 * window, as for a Keep Alive.
	 */
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_true(association->liveness.failing);
	zassert_equal(mesh.parent, 1);
	zassert_not_equal(dect_common_settings_dlc_release_window_ms_get(), 0);
	association->liveness.failure_start_ms -=
		dect_common_settings_dlc_release_window_ms_get() + 1;
	client_liveness_worker(&association->liveness_work.work);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->harq[0].harq_rx_phy_handle, 0);
	zassert_equal(association->harq[0].harq_watchdog_deadline_ms, 0);
	zassert_false(association->bg_scan_ongoing);
	zassert_is_null(association->target_nbr);
	zassert_equal(mesh.parent, 0);
	zassert_false(mesh.reachable);
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	zassert_equal(other->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(other->harq[0].harq_rx_phy_handle, other_rx);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_exhausted_missing_feedback_releases_stale_parent)
{
	parent_missing_feedback_check(false);
}

ZTEST(harq_client, test_exhausted_watchdog_releases_stale_parent)
{
	parent_missing_feedback_check(true);
}

ZTEST(harq_client, test_unsent_or_unexhausted_harq_does_not_invalidate_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	zassert_false(dect_phy_mac_client_harq_parent_failed(
		association, DECT_PHY_MAC_HARQ_TX_RESULT_FAILED, 0));
	association->harq[0].harq_timing.tx_observed = true;
	association->harq[0].harq_timing.tx_status = NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT;
	zassert_false(dect_phy_mac_client_harq_parent_failed(
		association, DECT_PHY_MAC_HARQ_TX_RESULT_FAILED, 0));
	association->harq[0].harq_timing.tx_status = NRF_MODEM_DECT_PHY_SUCCESS;
	zassert_false(dect_phy_mac_client_harq_parent_failed(association,
							     DECT_PHY_MAC_HARQ_TX_RESULT_RETX, 0));
	zassert_false(dect_phy_mac_client_harq_parent_failed(association,
							     DECT_PHY_MAC_HARQ_TX_RESULT_ACK, 0));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_exhausted_nacks_do_not_invalidate_known_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_feedback_t nack = {0};

	nack.format1.format = 1;
	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.repetition = 2;
	neighbors[0].ra_ie.validity = 100;
	enable_scheduling();
	for (int i = 0; i <= CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX; i++) {
		association->harq[0].harq_timing.tx_observed = true;
		association->harq[0].harq_timing.tx_status = NRF_MODEM_DECT_PHY_SUCCESS;
		enum dect_phy_mac_harq_tx_result result =
			dect_phy_mac_harq_tx_feedback_handle(1, &nack);

		zassert_equal(result, i == CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX ?
			DECT_PHY_MAC_HARQ_TX_RESULT_FAILED : DECT_PHY_MAC_HARQ_TX_RESULT_RETX);
		zassert_true(dect_phy_mac_client_harq_rx_completed(
			association->harq[0].harq_rx_phy_handle));
		zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	}
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
}

ZTEST(harq_client, test_old_completion_does_not_touch_new_attempt_or_other_peer)
{
	struct dect_phy_mac_client_association_data *first = start_attempt(0);
	struct dect_phy_mac_client_association_data *second = start_attempt(1);
	uint32_t old_rx = first->harq[0].harq_rx_phy_handle;
	uint32_t second_rx = second->harq[0].harq_rx_phy_handle;

	enable_scheduling();
	expire(first);
	uint32_t new_rx = first->harq[0].harq_rx_phy_handle;

	zassert_not_equal(new_rx, 0);
	zassert_not_equal(new_rx, old_rx);
	zassert_equal(tx_item.sched_config.address_info.receiver_long_rd_id, 1);
	zassert_equal(tx_item.sched_config.tx.encoded_payload_pdu_size, 2);
	zassert_equal(tx_payload[0], 0);
	zassert_equal(tx_payload[1], 0x42);
	zassert_false(dect_phy_mac_client_harq_rx_completed(old_rx));
	zassert_equal(first->harq[0].harq_rx_phy_handle, new_rx);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(second->harq[0].harq_rx_phy_handle, second_rx);
}

ZTEST(harq_client, test_reused_slot_rejects_old_events_and_work)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint32_t old_rx = association->harq[0].harq_rx_phy_handle;
	uint32_t old_tx = association->harq[0].harq_tx_phy_handle;
	dect_phy_mac_association_rel_t release = {0};
	union nrf_modem_dect_phy_hdr header = {0};
	uint8_t pdu[] = {0x24, 0x42};

	dect_phy_mac_client_association_rel_handle(neighbors[0].short_rd_id, &release);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	association->target_long_rd_id = 2;
	association->target_nbr = &neighbors[1];
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	zassert_ok(dect_phy_mac_harq_tx_new(2, pdu, sizeof(pdu), &header));
	association->harq[0].harq_tx_phy_handle = dect_phy_mac_client_harq_phy_op_handle_alloc();
	association->harq[0].harq_rx_phy_handle = dect_phy_mac_client_harq_phy_op_handle_alloc();
	association->harq[0].harq_watchdog_deadline_ms = k_uptime_get() + 1000;
	zassert_false(dect_phy_mac_client_harq_rx_completed(old_rx));
	dect_phy_mac_client_harq_tx_op_failed(old_tx);
	dect_phy_mac_client_harq_watchdog_worker(&association->harq[0].harq_watchdog_work.work);
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(association->harq[0].harq_not_sent_count, 0);
	zassert_equal(association->target_long_rd_id, 2);
}

ZTEST(harq_client, test_old_watchdog_cannot_expire_new_deadline)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint32_t rx = association->harq[0].harq_rx_phy_handle;

	dect_phy_mac_client_harq_watchdog_worker(&association->harq[0].harq_watchdog_work.work);
	zassert_equal(association->harq[0].harq_rx_phy_handle, rx);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 0);
}

ZTEST(harq_client, test_ack_keeps_association_busy_until_rx_completes)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_feedback_t feedback = {0};
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};

	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	zassert_true(dect_phy_mac_client_harq_tx_busy(1));
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &params));
	zassert_equal(association->tx_queue_count, 1);
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	zassert_false(dect_phy_mac_client_harq_tx_busy(1));
}

ZTEST(harq_client, test_late_pcc_cannot_ack_new_attempt)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	pcc.pcc_status.handle = association->harq[0].harq_rx_phy_handle;
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	header->feedback.format1.format = 1;
	header->feedback.format1.transmission_feedback0 = 1;
	enable_scheduling();
	expire(association);
	dect_phy_mac_client_harq_pcc_handle(&pcc);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_false(dect_phy_mac_harq_rx_feedback_pending(1));
}

ZTEST(harq_client, test_reset_clears_old_pcc_before_peer_reuse)
{
	struct dect_phy_header_type2_format0_t header = {0};

	start_attempt(0);
	dect_phy_mac_harq_rx_pcc_handle(123, 1, &header);
	dect_phy_mac_harq_peer_reset(1);
	start_attempt(0);
	zassert_false(dect_phy_mac_harq_rx_is_harq(123));
	zassert_false(dect_phy_mac_harq_rx_pdc_handle(123, 42));
	zassert_false(dect_phy_mac_harq_rx_feedback_pending(1));
}

ZTEST(harq_client, test_release_flushes_only_its_association_queue)
{
	struct dect_phy_mac_client_association_data *first = start_attempt(0);
	struct dect_phy_mac_client_association_data *second = start_attempt(1);
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};
	dect_phy_mac_association_rel_t release = {0};

	zassert_equal(dect_phy_mac_client_tx_queue_add(first, &params, false), 1);
	params.target_long_rd_id = 2;
	zassert_equal(dect_phy_mac_client_tx_queue_add(second, &params, false), 1);
	dect_phy_mac_client_association_rel_handle(neighbors[0].short_rd_id, &release);
	zassert_true(dect_phy_mac_client_tx_queue_is_empty(first));
	zassert_false(dect_phy_mac_client_tx_queue_is_empty(second));
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_associating_data_is_queued_until_response)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1};
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	dect_phy_mac_common_header_t response = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t accepted = {.ack_bit = 1};

	enable_scheduling();
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	unsigned int allocations =
		dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;

	zassert_equal(association->state,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &data));
	zassert_equal(association->tx_queue_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
		      allocations);
	dect_phy_mac_client_associate_resp_handle(&response, &accepted,
		dect_phy_mac_client_association_data_get(1)->association_rx_phy_handle,
		&peer_capability);
	zassert_true(association->harq_occasion_pending);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(association->parent_short_rd_id, neighbors[0].short_rd_id);
	/* The association exchange has completed: the next allocation reuses the test items. */
	release_item(&tx_item);
	release_item(&rx_item);
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(association->tx_queue_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
		      allocations + 1);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

static void ft_harq_response_receive(struct dect_phy_mac_client_association_data *association,
				     uint8_t format, uint8_t buffer_status)
{
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	pcc.pcc_status.handle = association->harq[0].harq_rx_phy_handle;
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	header->format = format;
	header->feedback.format1.format = 1;
	header->feedback.format1.transmission_feedback0 = 1;
	header->feedback.format1.buffer_status = buffer_status;
	dect_phy_mac_client_harq_pcc_handle(&pcc);
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
}

static void ra_scheduling_enable(void)
{
	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.repetition = 2;
	neighbors[0].ra_ie.validity = 100;
	enable_scheduling();
}

ZTEST(harq_client, test_ft_buffer_status_polls_without_paging_until_limit)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	ra_scheduling_enable();
	for (int i = 0; i < DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX; i++) {
		unsigned int allocations =
			dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;

		ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 4);
		zassert_equal(association->ft_buffer_status, 4);
		zassert_true(association->harq_occasion_pending);
		dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
		zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
			      allocations + 1, "Keep Alive expected for the buffer status");
		zassert_equal(association->ft_buffer_poll_count, i + 1);
		zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	}
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 4);
	zassert_false(association->harq_occasion_pending, "Polls are limited without data");
	zassert_false(dect_phy_mac_client_harq_tx_busy(1));
}

ZTEST(harq_client, test_ft_data_or_paging_rearms_buffer_status_polls)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	ra_scheduling_enable();
	association->ft_buffer_poll_count = DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX;
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_000, 2);
	zassert_equal(association->ft_buffer_poll_count, 0);
	zassert_equal(association->ft_buffer_status, 2);
	zassert_true(association->harq_occasion_pending);

	association->harq_occasion_pending = false;
	association->ft_buffer_poll_count = DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX;
	zassert_ok(dect_phy_mac_client_paging_handle(1));
	zassert_equal(association->ft_buffer_poll_count, 0);
}

ZTEST(harq_client, test_ft_without_queued_data_is_not_polled)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	ra_scheduling_enable();
	association->ft_buffer_status = 4;
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 0);
	zassert_equal(association->ft_buffer_status, 0);
	zassert_false(association->harq_occasion_pending);
}

static struct dect_phy_mac_client_association_data *reply_poll_data_send(void)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	ra_scheduling_enable();
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], &params));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(association->reply_poll_count,
		      CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT);
	return association;
}

static void reply_poll_make_due(struct dect_phy_mac_client_association_data *association)
{
	association->reply_poll_at_ms = k_uptime_get_32() - 1;
	if (association->reply_poll_at_ms == 0) {
		association->reply_poll_at_ms = UINT32_MAX;
	}
}

ZTEST(harq_client, test_data_tx_polls_for_reply_after_delay_until_limit)
{
	struct dect_phy_mac_client_association_data *association = reply_poll_data_send();

	for (int i = 0; i < CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT; i++) {
		unsigned int allocations =
			dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;
		int32_t wait_ms;

		ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 0);
		zassert_true(association->harq_occasion_pending);
		wait_ms = (int32_t)(association->reply_poll_at_ms - k_uptime_get_32());
		zassert_true(wait_ms > 0 &&
			     wait_ms <= CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_DELAY_MS);
		dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
		zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
			      allocations, "Reply poll waits for the delay");
		zassert_true(association->harq_occasion_pending);

		reply_poll_make_due(association);
		dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
		zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
			      allocations + 1, "Keep Alive expected for the reply poll");
		zassert_equal(association->reply_poll_count,
			      CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT - i - 1);
		zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	}
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 0);
	zassert_false(association->harq_occasion_pending, "Reply polls are limited");
	zassert_false(dect_phy_mac_client_harq_tx_busy(1));
}

ZTEST(harq_client, test_ft_data_stops_reply_polls)
{
	struct dect_phy_mac_client_association_data *association = reply_poll_data_send();

	/* The polls stop when the FT signals queued data in the feedback buffer status */
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_000, 1);
	zassert_equal(association->reply_poll_count, 0);
	zassert_equal(association->reply_poll_at_ms, 0);
}

ZTEST(harq_client, test_empty_ft_response_keeps_reply_polls)
{
	struct dect_phy_mac_client_association_data *association = reply_poll_data_send();

	/* An empty HARQ response can still be followed by a reply, for example from CDD */
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_000, 0);
	zassert_not_equal(association->reply_poll_count, 0);
}

ZTEST(harq_client, test_buffer_status_poll_precedes_reply_poll)
{
	struct dect_phy_mac_client_association_data *association = reply_poll_data_send();

	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 4);
	zassert_true(association->harq_occasion_pending);
	zassert_equal(association->reply_poll_at_ms, 0, "No delay for the buffer status poll");
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(association->ft_buffer_poll_count, 1);
	zassert_equal(association->reply_poll_count,
		      CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT);
}

ZTEST(harq_client, test_keep_alive_does_not_arm_reply_polls)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	ra_scheduling_enable();
	zassert_ok(dect_phy_mac_client_keep_alive_tx(association, "Test"));
	zassert_equal(association->reply_poll_count, 0);
	ft_harq_response_receive(association, DECT_PHY_HEADER_FORMAT_001, 0);
	zassert_false(association->harq_occasion_pending);
}

ZTEST(harq_client, test_paging_sends_queued_data_instead_of_keep_alive)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	ra_scheduling_enable();
	zassert_equal(dect_phy_mac_client_tx_queue_add(association, &params, false), 1);
	zassert_ok(dect_phy_mac_client_paging_handle(1));
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0,
		      "No separate Keep Alive for queued data");
	zassert_true(association->harq_occasion_pending);
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(association->tx_queue_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 1);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

static struct dect_phy_mac_client_association_data *dl_hold_setup(void)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	association->dl_hold_active = false;
	association->dl_holds = 0;
	ra_scheduling_enable();
	dect_phy_mac_ft_assoc_tx_queue_fill_percent_fake.return_val =
		CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HIGH_PERCENT;
	return association;
}

ZTEST(harq_client, test_relay_holds_the_paging_answer_while_its_child_queues_are_full)
{
	struct dect_phy_mac_client_association_data *association = dl_hold_setup();

	zassert_ok(dect_phy_mac_client_paging_handle(1));
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0,
		      "No Keep Alive while the child queues are full");
	zassert_true(association->paging_keep_alive_pending);
	zassert_true(association->harq_occasion_pending);
	zassert_equal(association->dl_holds, 1);
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
	zassert_true(association->harq_occasion_pending);
	zassert_equal(association->dl_holds, 1, "One hold, not one for each step");

	dect_phy_mac_ft_assoc_tx_queue_fill_percent_fake.return_val = 0;
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 1,
		      "The Keep Alive goes when the queues have room");
	zassert_false(association->paging_keep_alive_pending);
}

ZTEST(harq_client, test_relay_downlink_hold_is_bounded_and_restarts)
{
	struct dect_phy_mac_client_association_data *association = dl_hold_setup();

	zassert_true(client_dl_hold(association));
	zassert_true(client_dl_hold(association));
	association->dl_hold_since_ms = k_uptime_get() -
		CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_DL_HOLD_MS - 1;
	zassert_false(client_dl_hold(association), "One Keep Alive after the time");
	zassert_false(association->dl_hold_active);
	zassert_true(client_dl_hold(association), "The hold starts again");
	zassert_equal(association->dl_holds, 2);
	dect_phy_mac_ft_assoc_tx_queue_fill_percent_fake.return_val = 0;
	zassert_false(client_dl_hold(association));
	zassert_false(association->dl_hold_active);
}

ZTEST(harq_client, test_relay_downlink_hold_does_not_delay_association_maintenance)
{
	struct dect_phy_mac_client_association_data *association = dl_hold_setup();

	association->maintenance_keep_alive_pending = true;
	association->paging_keep_alive_pending = true;
	association->harq_occasion_pending = true;
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 1);
	zassert_false(association->paging_keep_alive_pending, "Sent in this occasion");
	zassert_equal(association->dl_holds, 0, "Not held");
}

ZTEST(harq_client, test_direct_data_send_cannot_interrupt_association)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_equal(dect_phy_mac_client_rach_tx_send(&neighbors[0], &data), -EBUSY);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_association_timeout_stops_producer_and_discards_queue)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1};

	periodic_start(1);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association->association_resp_deadline_ms = k_uptime_get() - 1;
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &data));
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->tx_queue_count, 0);
	zassert_false(client_rach_tx_work_data.active);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 0);
	dect_phy_mac_client_rach_tx_worker(&client_rach_tx_work_data.work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_association_timeout_preserves_other_peer_producer)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	start_attempt(1);
	periodic_start(2);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_true(client_rach_tx_work_data.active);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_duplicate_association_does_not_replace_pending_operations)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[0], &params), -EBUSY);
	params.target_long_rd_id = 2;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[1], &params), -EBUSY);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_ctrl_busy_association_preserves_callbacks_and_feedback)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	dect_phy_mac_common_header_t response = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response_ie = {.ack_bit = 1};
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	dect_phy_ctrl_ext_command_is_running_fake.return_val = true;
	zassert_equal(dect_phy_mac_ctrl_associate(&params), -EBUSY);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	dect_phy_mac_client_associate_resp_handle(&response, &response_ie,
		dect_phy_mac_client_association_data_get(1)->association_rx_phy_handle,
		&peer_capability);
	association = start_attempt(0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.pcc_status.handle = association->harq[0].harq_rx_phy_handle;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	header->format = DECT_PHY_HEADER_FORMAT_001;
	header->feedback.format1.format = 1;
	header->feedback.format1.transmission_feedback0 = 1;
	mac_data.ext_cmd.pcc_rcv_cb(&pcc);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
}

ZTEST(harq_client, test_ctrl_start_failure_releases_only_new_callback_registration)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	zassert_equal(dect_phy_mac_ctrl_associate(&params), -ENOMEM);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
	RESET_FAKE(dect_phy_ctrl_ext_command_stop);
	dect_phy_ctrl_ext_command_is_running_fake.return_val = true;
	zassert_equal(dect_phy_mac_ctrl_associate(&params), -ENOMEM);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_ctrl_failed_paging_preserves_active_callbacks)
{
	dect_phy_ctrl_ext_command_is_running_fake.return_val = true;
	dect_phy_mac_ctrl_paging_handle(1);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	dect_phy_ctrl_ext_command_is_running_fake.return_val = false;
	dect_phy_mac_ctrl_paging_handle(1);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
}

ZTEST(harq_client, test_association_tx_failure_aborts_only_pending_peer)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_client_association_data *other = start_attempt(1);
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1};
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY,
	};
	uint32_t other_rx = other->harq[0].harq_rx_phy_handle;

	periodic_start(1);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association->association_resp_deadline_ms = k_uptime_get() + 3000;
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q,
				    &association->association_resp_wait_work, K_SECONDS(3));
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &data));
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(association->association_resp_deadline_ms, 0);
	zassert_false(k_work_delayable_is_pending(&association->association_resp_wait_work));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->tx_queue_count, 0);
	zassert_false(client_rach_tx_work_data.active);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 0);
	zassert_equal(other->harq[0].harq_rx_phy_handle, other_rx);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle_fake.arg0_val,
		DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE);

	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	zassert_true(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_true(dect_phy_mac_client_association_ongoing());
}

ZTEST(harq_client, test_late_rx_completion_keeps_pending_association_callbacks)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED,
	};

	dect_phy_mac_client_harq_association_reset(association);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_successful_or_stale_association_tx_does_not_abort_peer)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	dect_phy_mac_client_association_op_completed(&completed);
	zassert_true(dect_phy_mac_client_association_ongoing());
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	completed.status = NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY;
	dect_phy_mac_client_association_op_completed(&completed);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

/* A PT reserves the airtime of the association request and of the response RX in one parent
 * transaction. There is no separate RX item to allocate or to add.
 */
ZTEST(harq_client, test_association_tx_allocation_failure_does_not_start_association)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	periodic_start(1);
	enable_scheduling();
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake = NULL;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[0], &params), -ENOMEM);
	zassert_false(client_rach_tx_work_data.active);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
	zassert_false(k_work_delayable_is_pending(&association->association_resp_wait_work));
}

ZTEST(harq_client, test_association_queue_rejection_is_not_reported_as_success)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = add_association_rejected;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[0], &params), -EBUSY);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_false(k_work_delayable_is_pending(&association->association_resp_wait_work));
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_dealloc_fake.call_count, 1);
}

ZTEST(harq_client, test_local_dissociate_retires_operations_even_if_release_tx_fails)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	uint32_t rx = association->harq[0].harq_rx_phy_handle;

	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_false(dect_phy_mac_client_harq_rx_completed(rx));
	zassert_equal(association->harq[0].harq_watchdog_deadline_ms, 0);
	zassert_equal(association->target_long_rd_id, 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
}

ZTEST(harq_client, test_parent_short_rd_id_change_releases_association)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	association->parent_short_rd_id = 31125;
	dect_phy_mac_client_parent_short_rd_id_check(1, 31125);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	dect_phy_mac_client_parent_short_rd_id_check(2, 29010);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED,
		      "Another RD's beacon must not release the parent");
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	dect_phy_mac_client_parent_short_rd_id_check(1, 29010);
	zassert_equal(association->state,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP,
		      "An association being set up has no linked Short RD ID");
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	dect_phy_mac_client_parent_short_rd_id_check(1, 29010);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->target_long_rd_id, 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
}

ZTEST(harq_client, test_failure_and_completion_are_isolated_between_peers)
{
	struct dect_phy_mac_client_association_data *first = start_attempt(0);
	struct dect_phy_mac_client_association_data *second = start_attempt(1);
	uint32_t first_tx = first->harq[0].harq_tx_phy_handle;

	dect_phy_mac_client_harq_tx_op_failed(second->harq[0].harq_tx_phy_handle);
	zassert_equal(second->harq[0].harq_not_sent_count, 1);
	zassert_equal(first->harq[0].harq_not_sent_count, 0);
	zassert_equal(first->harq[0].harq_tx_phy_handle, first_tx);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_RETX);
	zassert_true(dect_phy_mac_client_harq_rx_completed(second->harq[0].harq_rx_phy_handle));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

static void periodic_start(uint32_t peer)
{
	struct dect_phy_mac_rach_tx_params params = {
		.target_long_rd_id = peer,
		.interval_secs = 2,
	};

	zassert_ok(dect_phy_mac_client_rach_tx_start(&neighbors[peer - 1], &params));
	zassert_true(client_rach_tx_work_data.active);
	/* Model the interval timer; the test control queue is deliberately unstarted. */
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &client_rach_tx_work_data.work,
				    K_SECONDS(2));
	zassert_true(k_work_delayable_is_pending(&client_rach_tx_work_data.work));
}

ZTEST(harq_client, test_local_release_stops_matching_periodic_traffic_even_on_tx_failure)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	start_attempt(0);
	periodic_start(1);
	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_false(client_rach_tx_work_data.active);
	zassert_false(k_work_delayable_is_pending(&client_rach_tx_work_data.work));
	unsigned int allocations =
		dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;

	/* A callback already queued when canceled must not transmit or reschedule. */
	dect_phy_mac_client_rach_tx_worker(&client_rach_tx_work_data.work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
		      allocations);
	zassert_false(k_work_delayable_is_pending(&client_rach_tx_work_data.work));
}

ZTEST(harq_client, test_remote_release_stops_matching_periodic_traffic)
{
	dect_phy_mac_association_rel_t release = {0};

	start_attempt(0);
	periodic_start(1);
	dect_phy_mac_client_association_rel_handle(neighbors[0].short_rd_id, &release);
	zassert_false(client_rach_tx_work_data.active);
	zassert_false(k_work_delayable_is_pending(&client_rach_tx_work_data.work));
}

ZTEST(harq_client, test_local_release_keeps_other_peer_periodic_traffic)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	start_attempt(0);
	start_attempt(1);
	periodic_start(2);
	dect_phy_mac_client_dissociate(&neighbors[0], &params);
	zassert_true(client_rach_tx_work_data.active);
	zassert_true(k_work_delayable_is_pending(&client_rach_tx_work_data.work));
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_remote_release_keeps_other_peer_periodic_traffic)
{
	dect_phy_mac_association_rel_t release = {0};

	start_attempt(0);
	start_attempt(1);
	periodic_start(2);
	dect_phy_mac_client_association_rel_handle(neighbors[0].short_rd_id, &release);
	zassert_true(client_rach_tx_work_data.active);
	zassert_true(k_work_delayable_is_pending(&client_rach_tx_work_data.work));
}

ZTEST(harq_client, test_attempt_timing_keeps_scheduled_tx_and_rx_windows)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint64_t tx = MS_TO_MODEM_TICKS(200);
	uint64_t tx_end = tx + 2 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;

	enable_scheduling();
	settings.harq.harq_feedback_rx_subslot_count = 6;
	zassert_ok(dect_phy_mac_client_harq_rx_schedule(association, &neighbors[0], tx, 2, 0));
	zassert_equal(association->harq[0].harq_timing.tx_start, tx);
	zassert_equal(association->harq[0].harq_timing.tx_end, tx_end);
	zassert_equal(association->harq[0].harq_timing.rx_start,
		      tx_end + DECT_PHY_MAC_CLIENT_HARQ_RESP_DELAY_SUBSLOTS *
				       DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	zassert_equal(association->harq[0].harq_timing.rx_end -
			      association->harq[0].harq_timing.rx_start,
		      6 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	zassert_false(association->harq[0].harq_timing.tx_observed);
	zassert_false(association->harq[0].harq_timing.rx_observed);
	zassert_true(association->harq[0].harq_timing.rx_queued);
}

ZTEST(harq_client, test_rx_allocation_failure_cannot_report_previous_attempt_timing)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	association->harq[0].harq_timing.tx_observed = true;
	association->harq[0].harq_timing.rx_observed = true;
	association->harq[0].harq_timing.rx_queued = true;
	zassert_equal(dect_phy_mac_client_harq_rx_schedule(association, &neighbors[0],
							   MS_TO_MODEM_TICKS(200), 2, 0),
		      -ENOMEM);
	zassert_equal(association->harq[0].harq_timing.tx_start, MS_TO_MODEM_TICKS(200));
	zassert_false(association->harq[0].harq_timing.tx_observed);
	zassert_false(association->harq[0].harq_timing.rx_observed);
	zassert_false(association->harq[0].harq_timing.rx_queued);
}

ZTEST(harq_client, test_completion_timing_matches_only_current_attempt_and_peer)
{
	struct dect_phy_mac_client_association_data *first = start_attempt(0);
	struct dect_phy_mac_client_association_data *second = start_attempt(1);
	struct dect_phy_common_op_completed_params completed = {
		.handle = first->harq[0].harq_tx_phy_handle,
		.time = 12345,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_client_harq_op_completed(&completed);
	zassert_true(first->harq[0].harq_timing.tx_observed);
	zassert_equal(first->harq[0].harq_timing.tx_completed, completed.time);
	zassert_false(second->harq[0].harq_timing.tx_observed);
	completed.handle = first->harq[0].harq_rx_phy_handle;
	completed.status = NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT;
	dect_phy_mac_client_harq_op_completed(&completed);
	zassert_true(first->harq[0].harq_timing.rx_observed);
	zassert_equal(first->harq[0].harq_timing.rx_status, NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
	first->harq[0].harq_rx_phy_handle = dect_phy_mac_client_harq_phy_op_handle_alloc();
	completed.status = NRF_MODEM_DECT_PHY_SUCCESS;
	dect_phy_mac_client_harq_op_completed(&completed);
	zassert_equal(first->harq[0].harq_timing.rx_status, NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT);
}

ZTEST(harq_client, test_missing_feedback_timing_report_is_verbose_only)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint32_t rx = association->harq[0].harq_rx_phy_handle;
	unsigned int expected = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS) ? 3 : 0;

	association->bg_scan_phy_handle = 1006;
	association->harq[0].harq_timing.tx_start = 12345;
	zassert_true(dect_phy_mac_client_harq_rx_completed(rx));
	zassert_equal(timing_print_count, expected);
	if (expected) {
		zassert_equal(dect_phy_mac_nbr_bg_scan_timing_get_fake.arg0_val, 1006);
		zassert_equal(dect_phy_mac_nbr_bg_scan_timing_get_fake.arg1_val, 12345);
	}
	zassert_false(dect_phy_mac_client_harq_rx_completed(rx));
	zassert_equal(timing_print_count, expected);
}

ZTEST(harq_client, test_parent_beacon_wait_logging_preserves_wait_and_deduplication)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	unsigned int expected = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS) ? 1 : 0;

	dect_phy_mac_client_parent_beacon_wait(&neighbors[0]);
	zassert_true(dect_phy_mac_client_waiting_parent_beacon(association));
	zassert_equal(parent_beacon_wait_print_count, expected);
	dect_phy_mac_client_parent_beacon_wait(&neighbors[0]);
	zassert_equal(parent_beacon_wait_print_count, expected);
	neighbors[0].time_rcvd_mdm_ticks++;
	zassert_false(dect_phy_mac_client_waiting_parent_beacon(association));
	dect_phy_mac_client_parent_beacon_wait(&neighbors[0]);
	zassert_true(dect_phy_mac_client_waiting_parent_beacon(association));
	zassert_equal(parent_beacon_wait_print_count, 2 * expected);
}

ZTEST(harq_client, test_combined_rx_failure_keeps_lbt_warning_and_retries_data)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint32_t tx = association->harq[0].harq_tx_phy_handle;
	uint32_t rx = association->harq[0].harq_rx_phy_handle;
	struct dect_phy_common_op_completed_params completed = {
		.handle = tx,
		.status = NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY,
	};

	enable_scheduling();
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(lbt_busy_print_count, 1);
	completed.handle = rx;
	completed.status = NRF_MODEM_DECT_PHY_ERR_COMBINED_OP_FAILED;
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(lbt_busy_print_count, 1);
	zassert_equal(harq_rx_failure_print_count, 0);
	zassert_equal(timing_print_count, 0);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_not_equal(association->harq[0].harq_tx_phy_handle, 0);
	zassert_not_equal(association->harq[0].harq_tx_phy_handle, tx);
	zassert_not_equal(association->harq[0].harq_rx_phy_handle, 0);
	zassert_not_equal(association->harq[0].harq_rx_phy_handle, rx);
}

ZTEST(harq_client, test_independent_harq_rx_failure_still_logs)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_CLIENT_HARQ_RX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT,
	};

	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(harq_rx_failure_print_count, 1);
}

ZTEST(harq_client, test_successful_feedback_does_not_print_timing)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_feedback_t feedback = {0};

	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	zassert_equal(timing_print_count, 0);
}

static struct dect_phy_mac_client_association_data *contention_setup(void)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.repetition = 2;
	neighbors[0].ra_ie.validity = 100;
	neighbors[0].ra_ie.cw_min_sig = 1;
	neighbors[0].ra_ie.cw_max_sig = 7;
	return association;
}

ZTEST(harq_client, test_dual_role_parent_resources_expire_at_validity_boundary)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(4100);
	zassert_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3), 0);
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(4100);
	zassert_not_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3), 0);
}

ZTEST(harq_client, test_stale_parent_release_succeeds_locally_and_preserves_cluster)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(300000ULL);
	unsigned int submissions = dect_phy_api_scheduler_list_item_add_fake.call_count;

	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->target_long_rd_id, 0);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, submissions);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_beacon_loss_releases_only_parent_and_preserves_cluster)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_client_association_data *other = start_attempt(1);

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	association->bg_scan_phy_handle = 1006;
	association->bg_scan_ongoing = true;
	dect_phy_mac_nbr_bg_scan_loss_is_current_fake.return_val = true;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(300000ULL);
	struct dect_phy_mac_nbr_bg_scan_op_completed_info info = {
		.cause = DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_UNREACHABLE,
		.phy_op_handle = 1006,
		.target_long_rd_id = 1,
		.generation = 7,
		.missed_beacons = 20,
	};

	dect_phy_mac_client_nbr_scan_completed_cb(&info);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->target_long_rd_id, 0);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(other->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(other->target_long_rd_id, 2);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_nbr_bg_scan_loss_is_current_fake.arg1_val, 7);
}

ZTEST(harq_client, test_obsolete_beacon_loss_notification_does_not_release_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_nbr_bg_scan_op_completed_info info = {
		.cause = DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_UNREACHABLE,
		.phy_op_handle = 1006,
		.target_long_rd_id = 1,
		.generation = 7,
	};

	association->bg_scan_phy_handle = 1006;
	dect_phy_mac_client_nbr_scan_completed_cb(&info);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 0);
	dect_phy_mac_nbr_bg_scan_loss_is_current_fake.return_val = true;
	info.phy_op_handle++;
	dect_phy_mac_client_nbr_scan_completed_cb(&info);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_inactivity_release_encodes_long_inactivity_cause)
{
	uint8_t data[DECT_DATA_MAX_LEN];
	uint8_t *end = data;
	union nrf_modem_dect_phy_hdr header;
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = 1,
		.mcs = 1,
	};

	zassert_true(dect_phy_mac_client_association_rel_pdu_encode(&params, 0, 0, 10,
		&end, &header, DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY) >= 0);
	uint8_t offset =
		dect_phy_mac_pdy_type_n_common_header_len_get(DECT_PHY_MAC_HEADER_TYPE_UNICAST);
	dect_phy_mac_mux_header_t mux;

	zassert_true(dect_phy_mac_pdu_mux_header_decode(data + offset, end - data - offset, &mux));
	zassert_equal(mux.ie_type, DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL);
	offset += dect_phy_mac_pdu_mux_header_length_get(&mux);
	dect_phy_mac_association_rel_t release;

	zassert_true(dect_phy_mac_pdu_sdu_association_rel_decode(data + offset,
		end - data - offset, &release));
	zassert_equal(release.rel_cause, DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY);
}

static struct dect_phy_mac_client_association_data *start_parent_acquisition(uint64_t now)
{
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = 1, .mcs = 1, .tx_power_dbm = -12,
	};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.repetition = 2;
	neighbors[0].ra_ie.validity = 100;
	neighbors[0].ra_ie.cw_min_sig = 1;
	neighbors[0].ra_ie.cw_max_sig = 7;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = now;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);

	zassert_true(association->association_request_pending);
	zassert_true(association->bg_scan_ongoing);
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 0);
	return association;
}

static uint8_t tracking_threshold;
static uint16_t tracking_search_channels;

static int capture_tracking_threshold(struct dect_phy_mac_nbr_bg_scan_params *params)
{
	tracking_threshold = params->max_beacon_rx_failures;
	tracking_search_channels = params->max_search_channels;
	return 0;
}

ZTEST(harq_client, test_association_captures_beacon_threshold_before_tracking)
{
	dect_phy_mac_nbr_bg_scan_start_fake.custom_fake = capture_tracking_threshold;
	zassert_ok(dect_common_settings_mac_beacon_rx_failures_set(7));
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	zassert_equal(association->max_beacon_rx_failures, 7);
	zassert_equal(tracking_threshold, 7);
	zassert_equal(tracking_search_channels,
		      CONFIG_DECT_PHY_MAC_SAMPLE_PT_PARENT_SEARCH_MAX_CHANNELS);
	zassert_ok(dect_common_settings_mac_beacon_rx_failures_set(0));
	zassert_equal(association->max_beacon_rx_failures, 7);
	zassert_ok(dect_phy_mac_client_parent_tracking_start(association));
	zassert_equal(tracking_threshold, 7);
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = 1, .mcs = 1, .tx_power_dbm = -12,
	};

	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	zassert_equal(association->max_beacon_rx_failures, 0);
	zassert_equal(tracking_threshold, 0);
}

ZTEST(harq_client, test_single_role_association_captures_threshold_before_response)
{
	dect_phy_mac_nbr_bg_scan_start_fake.custom_fake = capture_tracking_threshold;
	contention_setup();
	enable_scheduling();
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = 1, .mcs = 1, .tx_power_dbm = -12,
	};

	zassert_ok(dect_common_settings_mac_beacon_rx_failures_set(3));
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response = {0};

	zassert_equal(association->max_beacon_rx_failures, 3);
	zassert_ok(dect_common_settings_mac_beacon_rx_failures_set(0));
	response.ack_bit = 1;
	dect_phy_mac_client_associate_resp_handle(&header, &response,
		dect_phy_mac_client_association_data_get(1)->association_rx_phy_handle,
		&peer_capability);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(association->max_beacon_rx_failures, 3);
	zassert_equal(tracking_threshold, 3);
}

ZTEST(harq_client, test_association_applies_response_harq_directions)
{
	contention_setup();
	enable_scheduling();
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = 1, .mcs = 1, .tx_power_dbm = -12,
	};
	dect_phy_mac_rd_capability_ie_t capability = peer_capability;
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	uint8_t requested = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE) ? 2 : 1;
	dect_phy_mac_association_resp_t response = {
		.ack_bit = 1,
		.harq_conf_bit = 1,
		.harq_rx_process_count = requested,
		.harq_tx_process_count = 1,
	};
	uint8_t tx, rx;

	capability.harq_process_count = 1;
	dect_phy_ctrl_modem_harq_soft_buf_size_get_fake.return_val = 25344;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);

	zassert_equal(association->harq_requested, requested);
	dect_phy_mac_client_associate_resp_handle(&header, &response,
						 association->association_rx_phy_handle,
						 &capability);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	dect_phy_mac_harq_peer_limits_get(1, &tx, &rx);
	zassert_equal(tx, requested);
	zassert_equal(rx, 1);
	zassert_equal(association->harq_tx_limit, tx);
	zassert_equal(association->harq_rx_limit, rx);
}

ZTEST(harq_client, test_expired_parent_acquisition_keeps_tracking_until_fresh_beacon)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));
	int64_t acquisition_deadline = association->association_resp_deadline_ms;
	unsigned int allocations =
		dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;

	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_true(association->association_request_pending);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
		      allocations);
	zassert_equal(association->association_resp_deadline_ms, acquisition_deadline);
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->association_request_pending);
	zassert_true(association->bg_scan_ongoing);
	zassert_true(tx_item.sched_config.tx.combined_tx_rx_use);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
	zassert_true(association->association_resp_deadline_ms < acquisition_deadline);
	zassert_equal(association->tx_mcs, 1);
	zassert_equal(association->tx_power_dbm, -12);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
}

ZTEST(harq_client, test_parent_acquisition_handles_tx_beyond_freshness_deadline)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(3850));

	zassert_true(association->association_request_pending);
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(4100);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(4105);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->association_request_pending);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
}

ZTEST(harq_client, test_parent_acquisition_timeout_rolls_back_tracking_and_ignores_later_beacon)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_false(association->association_request_pending);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 1);
	zassert_is_null(association->target_nbr);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_acquisition_ignores_response_before_request_is_sent)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response = {0};

	response.ack_bit = 1;
	dect_phy_mac_client_associate_resp_handle(&header, &response,
		dect_phy_mac_client_association_data_get(1)->association_rx_phy_handle,
		&peer_capability);
	zassert_true(association->association_request_pending);
	zassert_false(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_true(k_work_delayable_is_pending(&association->association_resp_wait_work));
}

ZTEST(harq_client, test_deferred_parent_request_queue_failure_is_not_retried_silently)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = NULL;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_false(association->association_request_pending);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 1);
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
}

ZTEST(harq_client, test_parent_acquisition_cancel_never_sends_request_or_release)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_false(association->association_request_pending);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
	zassert_false(k_work_delayable_is_pending(&association->association_resp_wait_work));
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_dissociate_id_routes_pending_parent_to_acquisition_cancellation)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	zassert_true(dect_phy_mac_client_association_exists(1));
	zassert_false(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_ok(dect_phy_mac_ctrl_dissociate(&params));
	zassert_false(association->association_request_pending);
	zassert_false(dect_phy_mac_client_association_exists(1));
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.call_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_acquisition_invalid_fresh_resources_abort_instead_of_retry)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(300000ULL);
	neighbors[0].ra_ie.repetition = 0;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->association_request_pending);
	zassert_false(association->bg_scan_ongoing);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_acquisition_timeout_accounts_for_slow_beacon_period)
{
	neighbors[0].beacon_msg.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_32000MS;
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	zassert_true(association->association_resp_deadline_ms - k_uptime_get() >= 64000);
	association->association_resp_deadline_ms = k_uptime_get() + 10;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->association_request_pending);
	zassert_true(association->association_resp_deadline_ms - k_uptime_get() > 2000);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
}

ZTEST(harq_client, test_parent_acquisition_timeout_preserves_own_cluster_callbacks)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_dual_role_parent_validity_includes_longer_rach_advertisement)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	neighbors[0].beacon_msg.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS;
	neighbors[0].ra_ie.validity = 250;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(2400);
	zassert_not_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3), 0);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(2600);
	zassert_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3), 0);
}

ZTEST(harq_client, test_parent_occasion_checks_full_response_envelope_on_other_carrier)
{
	contention_setup();
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(25),
		.duration = MS_TO_MODEM_TICKS(30),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1667,
	};
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	uint64_t selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);

	zassert_true(selected >= cluster.start + cluster.duration);
	zassert_ok(dect_phy_mac_radio_cancel(token));
}

ZTEST(harq_client, test_dual_role_rejects_parent_in_another_network_before_radio_start)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	neighbors[0].nw_id_32bit = 42;
	settings.common.network_id = 43;
	zassert_equal(dect_phy_mac_ctrl_associate(&params), -EINVAL);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_service_probe_does_not_accept_only_free_startup_airtime)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(2005),
		.duration = MS_TO_MODEM_TICKS(1010),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1667,
	};
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	zassert_not_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 1), 0);
	zassert_equal(dect_phy_mac_client_parent_service_check(MS_TO_MODEM_TICKS(1000)), -EBUSY);
	zassert_ok(dect_phy_mac_radio_cancel(token));
	zassert_ok(dect_phy_mac_client_parent_service_check(MS_TO_MODEM_TICKS(1000)));
}

ZTEST(harq_client, test_matched_short_periods_preserve_actual_parent_rach_service)
{
	static const uint32_t periods[] = {500, 1000, 1500, 2000, 4000};
	static const dect_phy_mac_cluster_beacon_period_t codes[] = {
		DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_500MS,
		DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS,
		DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1500MS,
		DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS,
		DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_4000MS,
	};

	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	dect_app_modem_time_now_fake.return_val = neighbors[0].time_rcvd_mdm_ticks;
	neighbors[0].ra_ie.sfn_included = true;
	neighbors[0].ra_ie.system_frame_number = DECT_PHY_MAC_CLUSTER_BEACON_RA_SFN;
	neighbors[0].ra_ie.start_subslot = DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT;
	neighbors[0].ra_ie.response_win = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN;
	neighbors[0].ra_ie.repetition = DECT_PHY_MAC_CLUSTER_BEACON_RA_REPETITION;
	for (int i = 0; i < ARRAY_SIZE(periods); i++) {
		neighbors[0].beacon_msg.cluster_beacon_period = codes[i];
		neighbors[0].ra_ie.validity = dect_phy_mac_cluster_beacon_ra_validity(
			periods[i], DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE,
			DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT,
			DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS,
			DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN, false);
		struct dect_phy_mac_radio_window tracking = {
			.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 1,
				  .generation = i + 1},
			.start = MS_TO_MODEM_TICKS(80),
			.duration = MS_TO_MODEM_TICKS(30),
			.period = MS_TO_MODEM_TICKS(periods[i]),
			.channel = 1665,
		};
		dect_phy_mac_radio_token_t parent;
		bool admitted = false;

		zassert_ok(dect_phy_mac_radio_reserve(&tracking, &parent));
		for (int phase = 0; phase < periods[i]; phase += 10) {
			struct dect_phy_mac_radio_window cluster = {
				.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = i + 1},
				.start = MS_TO_MODEM_TICKS(1100 + phase),
				.duration = dect_phy_mac_cluster_beacon_radio_duration(
					periods[i], DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT,
					DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS,
					DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN, false,
					DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE),
				.period = MS_TO_MODEM_TICKS(periods[i]),
				.before = US_TO_MODEM_TICKS(485),
				.after = US_TO_MODEM_TICKS(485),
				.channel = 1673,
			};
			dect_phy_mac_radio_token_t token;

			if (dect_phy_mac_radio_reserve(&cluster, &token)) {
				continue;
			}
			int ret = dect_phy_mac_client_parent_service_check(
				cluster.start + cluster.duration);

			zassert_ok(dect_phy_mac_radio_cancel(token));
			if (!ret) {
				printk("Matched beacon period %u ms admitted: cluster start %llu, "
				       "envelope %llu ticks, RACH validity %u frames\n",
				       periods[i], cluster.start, cluster.duration,
				       neighbors[0].ra_ie.validity);
				admitted = true;
				break;
			}
		}
		zassert_ok(dect_phy_mac_radio_cancel(parent));
		zassert_true(admitted, "No matched %u ms cluster/parent service phase", periods[i]);
	}
}

ZTEST(harq_client, test_service_forecast_beyond_cached_expiry_does_not_authorize_tx)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	uint64_t observed = neighbors[0].time_rcvd_mdm_ticks;
	uint64_t forecast = observed + MS_TO_MODEM_TICKS(6000);
	int error;

	zassert_ok(dect_phy_mac_client_parent_service_check(forecast));
	zassert_equal(neighbors[0].time_rcvd_mdm_ticks, observed);
	zassert_equal(dect_phy_mac_client_next_rach_tx_time_from(
		&neighbors[0], 1, forecast, false, &error), 0);
	zassert_equal(error, -EAGAIN);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_service_forecast_still_requires_fresh_observed_parent)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_app_modem_time_now_fake.return_val =
		neighbors[0].time_rcvd_mdm_ticks + MS_TO_MODEM_TICKS(4000);
	zassert_equal(dect_phy_mac_client_parent_service_check(MS_TO_MODEM_TICKS(6000)),
		      -EAGAIN);
}

ZTEST(harq_client, test_future_service_forecast_rejects_recurring_cluster_starvation)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(2005),
		.duration = MS_TO_MODEM_TICKS(1010),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1667,
	};
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	zassert_equal(dect_phy_mac_client_parent_service_check(MS_TO_MODEM_TICKS(6000)),
		      -EBUSY);
	zassert_ok(dect_phy_mac_radio_cancel(token));
	zassert_ok(dect_phy_mac_client_parent_service_check(MS_TO_MODEM_TICKS(6000)));
}

ZTEST(harq_client, test_dual_role_uses_actual_conflicts_not_fixed_own_beacon_delay)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	uint64_t selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 1);

	zassert_not_equal(selected, 0);
	zassert_true(selected < MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS));
}

ZTEST(harq_client, test_parent_service_probe_rejects_modem_time_overflow)
{
	contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_equal(dect_phy_mac_client_parent_service_check(UINT64_MAX), -ERANGE);
}

ZTEST(harq_client, test_dual_role_admits_tracking_before_sending_association)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_nbr_bg_scan_start_fake.return_val = -EBUSY;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[0], &params), -EBUSY);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
	zassert_false(dect_phy_mac_client_is_active());
}

ZTEST(harq_client, test_dual_role_preserves_admitted_tracking_on_association_response)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response = {0};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	zassert_equal(dect_phy_mac_nbr_bg_scan_start_fake.call_count, 1);
	response.ack_bit = 1;
	dect_phy_mac_client_associate_resp_handle(&header, &response,
		dect_phy_mac_client_association_data_get(1)->association_rx_phy_handle,
		&peer_capability);
	zassert_equal(dect_phy_mac_nbr_bg_scan_start_fake.call_count, 1);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 0);
	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_true(dect_phy_mac_client_association_data_get(1)->bg_scan_ongoing);
}

static void assert_parent_transaction(uint32_t rx_handle, uint32_t duration, uint8_t delay)
{
	const struct dect_phy_api_scheduler_list_item_config *conf = &tx_item.sched_config;
	const struct nrf_modem_dect_phy_rx_params *rx = &conf->tx.combined_rx_op;
	struct dect_phy_mac_radio_status status;

	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
	zassert_true(conf->tx.combined_tx_rx_use);
	zassert_equal(rx->handle, rx_handle);
	zassert_not_equal(rx_handle, tx_item.phy_op_handle);
	zassert_equal(rx->start_time, delay * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	zassert_equal(rx->duration, duration);
	zassert_equal(rx->carrier, neighbors[0].channel);
	zassert_equal(rx->filter.receiver_identity, settings.common.short_rd_id);
	zassert_not_equal(conf->radio_reservation, 0);
	zassert_equal(conf->cb_radio_release, dect_phy_mac_radio_release);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_equal(status.operations, 0);
	uint64_t end = conf->frame_time +
		conf->length_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS +
		rx->start_time + rx->duration;

	zassert_equal(dect_phy_mac_client_parent_occasion_check(&neighbors[0], end - 1, 1, false),
		      -EBUSY);
}

ZTEST(harq_client, test_dual_role_association_queues_one_complete_owned_transaction)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	assert_parent_transaction(client_data.associations[0].association_rx_phy_handle,
				  2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 3);
	zassert_equal(tx_item.sched_config.tx.combined_rx_op.mode,
		      NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS);
}

ZTEST(harq_client, test_pt_association_uses_combined_response_rx)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	assert_parent_transaction(DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE,
				  2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 3);
}

ZTEST(harq_client, test_dual_role_association_dispatch_admits_lbt_once)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	uint64_t cookie = 0;

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	const struct dect_phy_api_scheduler_list_item_config *conf = &tx_item.sched_config;
	uint64_t lbt = conf->tx.phy_lbt_period;
	uint64_t duration = conf->length_slots * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS +
		lbt + conf->tx.combined_rx_op.start_time + conf->tx.combined_rx_op.duration;

	zassert_true(lbt > 0);
	zassert_ok(conf->cb_radio_prepare(conf->radio_reservation, tx_item.phy_op_handle,
		conf->frame_time - lbt, duration, conf->channel, &cookie));
	zassert_not_equal(cookie, 0);
	conf->cb_radio_retire(cookie);
}

ZTEST(harq_client, test_dual_role_stale_association_failure_cannot_abort_new_exchange)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	struct dect_phy_common_op_completed_params failure = {.status = -EIO};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	failure.handle = tx_item.phy_op_handle;
	dect_phy_mac_client_association_op_completed(&failure);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	zassert_not_equal(tx_item.phy_op_handle, failure.handle);
	dect_phy_mac_client_association_op_completed(&failure);
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_true(client_data.associations[0].bg_scan_ongoing);
}

ZTEST(harq_client, test_dual_role_association_handles_wrap_to_range_start)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	uint32_t saved = next_association_handle;

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	next_association_handle = DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_END;
	int ret = dect_phy_mac_client_associate(&neighbors[0], &params);
	uint32_t next = next_association_handle;

	next_association_handle = saved;
	zassert_ok(ret);
	zassert_equal(client_data.associations[0].association_tx_phy_handle,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_END);
	zassert_equal(client_data.associations[0].association_rx_phy_handle,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START);
	zassert_equal(next, DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START + 1);
	zassert_true(dect_phy_mac_client_association_ongoing());
}

ZTEST(harq_client, test_dual_role_association_queue_failure_releases_grant_and_tracking)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	struct dect_phy_mac_radio_status status;

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = NULL;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[0], &params), -EBUSY);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 1);
	zassert_false(dect_phy_mac_client_association_ongoing());
}

ZTEST(harq_client, test_dual_role_harq_data_queues_one_complete_owned_transaction)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};

	dect_phy_mac_client_harq_association_reset(association);
	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	settings.harq.harq_feedback_rx_subslot_count = 6;
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], &params));
	assert_parent_transaction(association->harq[0].harq_rx_phy_handle,
				  6 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS, 2);
	zassert_true(association->harq[0].harq_timing.rx_queued);
	zassert_equal(association->harq[0].harq_timing.tx_start, tx_item.sched_config.frame_time);
	zassert_equal(tx_item.sched_config.tx.combined_rx_op.mode,
		      NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT);
}

ZTEST(harq_client, test_dual_role_harq_retry_queues_one_complete_owned_transaction)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	settings.harq.harq_feedback_rx_subslot_count = 6;
	expire(association);
	assert_parent_transaction(association->harq[0].harq_rx_phy_handle,
				  6 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS, 2);
}

ZTEST(harq_client, test_dual_role_keep_alive_without_harq_is_still_atomic)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	/* Existing busy HARQ process forces the non-HARQ Keep Alive path. */
	zassert_ok(dect_phy_mac_client_keep_alive_tx(association, "Test"));
	assert_parent_transaction(DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE,
				  2 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 3);
}

ZTEST(harq_client, test_dual_role_keep_alive_with_harq_is_atomic)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	dect_phy_mac_client_harq_association_reset(association);
	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	settings.harq.harq_feedback_rx_subslot_count = 6;
	zassert_ok(dect_phy_mac_client_keep_alive_tx(association, "Test"));
	assert_parent_transaction(association->harq[0].harq_rx_phy_handle,
				  6 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS, 2);
}

ZTEST(harq_client, test_dual_role_parent_release_retires_queued_non_harq_transaction)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_mac_association_rel_t release = {0};
	struct dect_phy_mac_radio_status status;

	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_keep_alive_tx(association, "Test"));
	dect_phy_mac_radio_token_t reservation = tx_item.sched_config.radio_reservation;
	uint64_t cookie;

	dect_phy_mac_client_association_rel_handle(neighbors[0].short_rd_id, &release);
	zassert_equal(dect_phy_mac_radio_prepare(reservation, tx_item.phy_op_handle,
		tx_item.sched_config.frame_time, MS_TO_MODEM_TICKS(1), neighbors[0].channel,
		&cookie), -ENOENT);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_dual_role_current_association_failure_keeps_child_callbacks)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	struct dect_phy_common_op_completed_params failure = {.status = -EIO};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	failure.handle = tx_item.phy_op_handle;
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&failure);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_dual_role_raw_tx_has_owned_airtime_without_spurious_response_rx)
{
	struct dect_phy_mac_tx_raw_params params = {
		.target_long_rd_id = 1, .pdu_len = 1, .pdu_data = {0},
	};
	struct dect_phy_mac_radio_status status;

	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_tx_raw(&neighbors[0], &params));
	zassert_false(tx_item.sched_config.tx.combined_tx_rx_use);
	zassert_not_equal(tx_item.sched_config.radio_reservation, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
}

ZTEST(harq_client, test_dual_role_plain_data_tx_has_owned_airtime)
{
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};

	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], &params));
	zassert_false(tx_item.sched_config.tx.combined_tx_rx_use);
	zassert_not_equal(tx_item.sched_config.radio_reservation, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_dual_role_release_tx_admitted_after_retiring_parent_work)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	struct dect_phy_mac_radio_status status;

	enable_delayed_allocation();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(tx_item.phy_op_handle, DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE);
	zassert_not_equal(tx_item.sched_config.radio_reservation, 0);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_admission_rejects_conflict_only_in_response_tail)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(110),
		.duration = MS_TO_MODEM_TICKS(5),
		.channel = 1667,
	};
	dect_phy_mac_radio_token_t token;

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	struct dect_phy_api_scheduler_list_item *item = alloc_tx(&conf);

	item->phy_op_handle = DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE;
	conf->frame_time = MS_TO_MODEM_TICKS(100);
	conf->length_slots = 1;
	conf->channel = neighbors[0].channel;
	zassert_equal(dect_phy_mac_client_parent_tx_enqueue(item, &neighbors[0],
		DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE, NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS,
		MS_TO_MODEM_TICKS(20), 3), -EBUSY);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
	zassert_equal(conf->radio_reservation, 0);
	zassert_ok(dect_phy_mac_radio_cancel(token));
}

ZTEST(harq_client, test_dual_role_rolls_back_tracking_when_association_tx_cannot_queue)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake = NULL;
	zassert_equal(dect_phy_mac_client_associate(&neighbors[0], &params), -ENOMEM);
	zassert_equal(dect_phy_mac_nbr_bg_scan_start_fake.call_count, 1);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 1);
	zassert_false(dect_phy_mac_client_is_active());
}

ZTEST(harq_client, test_dual_role_cannot_keep_association_when_tracking_admission_fails)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response = {0};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	dect_phy_mac_nbr_bg_scan_start_fake.return_val = -EBUSY;
	response.ack_bit = 1;
	dect_phy_mac_client_associate_resp_handle(&header, &response,
		dect_phy_mac_client_association_data_get(1)->association_rx_phy_handle,
		&peer_capability);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_is_null(association->target_nbr);
	zassert_false(dect_phy_mac_client_harq_tx_ongoing());
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_device_type_change_waits_for_retained_radio_ownership)
{
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_PARENT, .link_id = 42, .generation = 1},
		.start = MS_TO_MODEM_TICKS(100),
		.duration = MS_TO_MODEM_TICKS(10),
		.channel = 1665,
	};
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&window, &token));
	zassert_equal(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT),
		      -EBUSY);
	zassert_equal(settings_save_one_fake.call_count, 0);
	zassert_ok(dect_phy_mac_radio_cancel(token));
}

ZTEST(harq_client, test_dissociate_unknown_id_has_no_side_effects)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 999};

	start_attempt(0);
	zassert_equal(dect_phy_mac_ctrl_dissociate(&params), -ENOENT);
	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.call_count, 0);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
}

ZTEST(harq_client, test_dissociate_ambiguous_id_preserves_both_links)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	start_attempt(0);
	dect_phy_mac_ft_assoc_pt_is_associated_fake.return_val = true;
	zassert_equal(dect_phy_mac_ctrl_dissociate(&params), -ENOTUNIQ);
	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.call_count, 0);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
}

ZTEST(harq_client, test_dissociate_parent_retains_existing_release_path)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	start_attempt(0);
	enable_delayed_allocation();
	zassert_ok(dect_phy_mac_ctrl_dissociate(&params));
	zassert_false(dect_phy_mac_client_association_exists(1));
	zassert_equal(tx_item.phy_op_handle, DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE);
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.call_count, 0);
}

ZTEST(harq_client, test_dissociate_child_without_neighbor_stops_only_matching_producer)
{
	struct dect_phy_mac_associate_params params = {
		.target_long_rd_id = 999, .mcs = 2, .tx_power_dbm = -4,
	};

	start_attempt(0);
	periodic_start(1);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_ft_assoc_pt_is_associated_fake.return_val = true;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	ul_tx_work_params.target_long_rd_id = 999;
	k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &ul_tx_work, K_SECONDS(1));
	zassert_ok(dect_phy_mac_ctrl_dissociate(&params));
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.call_count, 1);
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.arg0_val, 999);
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.arg1_val, 2);
	zassert_equal(dect_phy_mac_ft_assoc_release_start_fake.arg2_val, -4);
	zassert_false(k_work_delayable_is_pending(&ul_tx_work));
	zassert_true(client_rach_tx_work_data.active);
	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_dissociate_child_preserves_other_child_producer)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 999};

	dect_phy_mac_ft_assoc_pt_is_associated_fake.return_val = true;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	ul_tx_work_params.target_long_rd_id = 888;
	k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &ul_tx_work, K_SECONDS(1));
	zassert_ok(dect_phy_mac_ctrl_dissociate(&params));
	zassert_true(k_work_delayable_is_pending(&ul_tx_work));
}

ZTEST(harq_client, test_periodic_child_producer_stops_when_release_rejects_data)
{
	dect_phy_mac_ft_assoc_pt_is_associated_fake.return_val = true;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_phy_mac_ft_assoc_max_sdu_len_get_fake.return_val = 100;
	dect_phy_mac_ft_assoc_tx_data_add_fake.return_val = -ESHUTDOWN;
	ul_tx_work_params.target_long_rd_id = 999;
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	ul_tx_work_active = true;
	dect_phy_mac_ctrl_ul_tx_worker(&ul_tx_work.work);
	zassert_false(k_work_delayable_is_pending(&ul_tx_work));
	zassert_false(ul_tx_work_active);
	dect_phy_mac_ft_assoc_tx_data_add_fake.return_val = 0;
	dect_phy_mac_ctrl_ul_tx_worker(&ul_tx_work.work);
	zassert_equal(dect_phy_mac_ft_assoc_tx_data_add_fake.call_count, 1);
}

ZTEST(harq_client, test_cluster_stop_preserves_parent_callbacks_and_state)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	mac_data.beacon_tx_on_going = true;
	mac_data.ext_cmd.direct_op_complete_cb =
		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb;
	beacon_stopper_work_data.cause = DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED;
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 1);
	zassert_false(mac_data.beacon_tx_on_going);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	zassert_equal(mac_data.ext_cmd.direct_op_complete_cb,
		      dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb);
}

ZTEST(harq_client, test_rach_producer_stop_does_not_stop_cluster_callbacks)
{
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	zassert_ok(dect_phy_mac_ctrl_rach_tx_stop());
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_cluster_start_with_parent_avoids_suspending_tracking_for_survey)
{
	start_attempt(0);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 1667;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_ctrl_rssi_scan_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 1);
	zassert_true(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_cluster_start_during_mesh_discovery_does_not_suspend_scans)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	mesh.enabled = true;
	mesh.scan_pending = true;
	mesh.scan_handle = 700006;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 1673;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_ctrl_rssi_scan_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 1);
	zassert_true(mesh.scan_pending);
	zassert_true(mac_data.beacon_tx_on_going);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_mesh_root_cluster_start_avoids_legacy_rssi_command)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	mesh.enabled = true;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 1665;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_ctrl_rssi_scan_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 1);
	zassert_true(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_release_tx_wait_covers_the_scheduled_release)
{
	zassert_equal(dect_phy_mac_client_release_tx_wait_ms(), 0);
	client_data.release_tx_end_mdm_ticks = MS_TO_MODEM_TICKS(500);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(100);
	zassert_true(dect_phy_mac_client_release_tx_wait_ms() >= 400);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(500);
	zassert_equal(dect_phy_mac_client_release_tx_wait_ms(), 0);
}

/* The own cluster cannot overlap the Association Release TX of the parent that was left. */
ZTEST(harq_client, test_cluster_start_waits_for_association_release_tx)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	mesh.enabled = true;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 1665;
	client_data.release_tx_end_mdm_ticks = MS_TO_MODEM_TICKS(500);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(100);
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_tx_on_going);
	zassert_true(k_work_delayable_is_pending(&beacon_start_retry_work));
	k_work_cancel_delayable(&beacon_start_retry_work);

	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(600);
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 1);
	zassert_true(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_cluster_admission_waits_for_pending_parent_exchange)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_mac_beacon_start_params params = {.beacon_channel = 1667};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_equal(dect_phy_mac_ctrl_cluster_beacon_start(&params), -EBUSY);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params = params;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_cluster_auto_channel_surveys_without_suspending_parent_tracking)
{
	start_attempt(0);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	beacon_starter_work_data.cmd_params.beacon_interval_ms = 500;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_ctrl_rssi_scan_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 1);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 1);
	/* The survey dwell covers one beacon period plus one frame. */
	zassert_equal(dect_phy_mac_channel_start_fake.arg3_val, 510);
	zassert_equal(beacon_starter_work_data.parent_channels[0], neighbors[0].channel);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_tx_on_going);
	zassert_true(dect_phy_mac_client_association_exists(1));
}

ZTEST(harq_client, test_cluster_auto_channel_completion_starts_measured_channel)
{
	start_attempt(0);
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	dect_phy_mac_ctrl_channel_selected(0, 1667);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 1);
	zassert_true(mac_data.beacon_tx_on_going);
	zassert_false(mac_data.beacon_start_pending);
}

ZTEST(harq_client, test_cluster_auto_channel_parent_change_rejects_stale_survey)
{
	start_attempt(0);
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	neighbors[0].channel++;
	dect_phy_mac_ctrl_channel_selected(0, 1667);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_tx_on_going);
	zassert_false(mac_data.beacon_start_pending);
}

ZTEST(harq_client, test_cluster_auto_channel_parent_exchange_blocks_selected_start)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	dect_phy_mac_ctrl_channel_selected(0, 1667);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_start_pending);
	zassert_false(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_cluster_auto_channel_failure_and_duplicate_start)
{
	struct dect_phy_mac_beacon_start_params params = {0};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_ctrl_cluster_beacon_start(&params));
	zassert_equal(dect_phy_mac_ctrl_cluster_beacon_start(&params), -EALREADY);
	k_work_cancel(&beacon_starter_work_data.work);
	dect_phy_mac_ctrl_channel_selected(-ENODATA, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_start_pending);
	zassert_false(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_cluster_drain_preserves_callbacks_for_queued_start)
{
	mac_data.beacon_start_pending = true;
	dect_phy_mac_ctrl_beacon_drain_worker(&beacon_drain_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	mac_data.beacon_start_pending = false;
	dect_phy_mac_ctrl_beacon_drain_worker(&beacon_drain_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
}

ZTEST(harq_client, test_cluster_auto_channel_band_change_rejects_stale_survey)
{
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	settings.common.band_nbr++;
	dect_phy_mac_ctrl_channel_selected(0, 1667);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_start_pending);
	zassert_false(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_cluster_auto_channel_rejects_standalone_rx_before_survey)
{
	struct dect_phy_mac_beacon_start_params params = {0};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_ctrl_rx_is_ongoing_fake.return_val = true;
	zassert_equal(dect_phy_mac_ctrl_cluster_beacon_start(&params), -EBUSY);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params = params;
	mac_data.beacon_start_pending = true;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_start_pending);
}

ZTEST(harq_client, test_cluster_auto_channel_rechecks_controller_before_queued_start)
{
	struct dect_phy_mac_beacon_start_params params = {0};

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_ctrl_cluster_beacon_start(&params));
	k_work_cancel(&beacon_starter_work_data.work);
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	dect_phy_ctrl_ext_command_start_fake.return_val = -EBUSY;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 0);
	zassert_false(mac_data.beacon_start_pending);
	zassert_false(mac_data.beacon_tx_on_going);
}

ZTEST(harq_client, test_uniform_backoff_covers_both_cw_endpoints_on_start_grid)
{
	contention_setup();
	uint64_t base = MS_TO_MODEM_TICKS(20) + 2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	for (uint32_t i = 0; i <= 8; i++) {
		test_rand32_get_fake.return_val = 9 + i;
		zassert_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3),
			      base + i * 2 * NRF_MODEM_DECT_SYMBOL_DURATION);
	}
}

ZTEST(harq_client, test_random_draw_rejects_modulo_bias)
{
	contention_setup();
	uint32_t draws[] = {0, 9};

	SET_RETURN_SEQ(test_rand32_get, draws, ARRAY_SIZE(draws));
	uint64_t time = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);

	zassert_equal(test_rand32_get_fake.call_count, 2);
	zassert_equal(time, MS_TO_MODEM_TICKS(20) +
		2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
}

ZTEST(harq_client, test_collision_doubles_cw_caps_and_response_resets_only_peer)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_client_association_data *other = start_attempt(1);

	other->rach.cw = 32;
	dect_phy_mac_client_rach_cw_update(association, true);
	zassert_equal(association->rach.cw, 16);
	for (int i = 0; i < 10; i++) {
		dect_phy_mac_client_rach_cw_update(association, true);
	}
	zassert_equal(association->rach.cw, 1792);
	dect_phy_mac_client_rach_cw_update(association, false);
	zassert_equal(association->rach.cw, 8);
	zassert_equal(other->rach.cw, 32);
}

ZTEST(harq_client, test_missing_feedback_expands_cw_only_after_successful_tx)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_client_association_data *other = start_attempt(1);

	association->harq[0].harq_timing.tx_observed = true;
	association->harq[0].harq_timing.tx_status = NRF_MODEM_DECT_PHY_SUCCESS;
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	zassert_equal(association->rach.cw, 16);
	other->rach.cw = 8;
	neighbors[1].ra_ie.cw_min_sig = 1;
	neighbors[1].ra_ie.cw_max_sig = 7;
	other->harq[0].harq_timing.tx_observed = true;
	other->harq[0].harq_timing.tx_status = NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY;
	zassert_true(dect_phy_mac_client_harq_rx_completed(other->harq[0].harq_rx_phy_handle));
	zassert_equal(other->rach.cw, 8);
}

static void response_resets_cw(bool ack)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	association->rach.cw = 128;
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.pcc_status.handle = association->harq[0].harq_rx_phy_handle;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	header->format = DECT_PHY_HEADER_FORMAT_001;
	header->feedback.format1.format = 1;
	header->feedback.format1.transmission_feedback0 = ack;
	dect_phy_mac_client_harq_pcc_handle_locked(&pcc);
	zassert_equal(association->rach.cw, 8);
}

ZTEST(harq_client, test_ack_resets_contention_window)
{
	response_resets_cw(true);
}

ZTEST(harq_client, test_nack_resets_contention_window)
{
	response_resets_cw(false);
}

ZTEST(harq_client, test_rach_state_follows_the_response_rules)
{
	struct dect_phy_mac_rach_state state;

	dect_phy_mac_rach_state_reset(&state);
	zassert_equal(dect_phy_mac_rach_cw_get(&state, 8, 1792), 8);
	/* Clause 5.3.4: a missing response doubles CW_CURRENT and starts the timer once */
	zassert_true(dect_phy_mac_rach_collision(&state, 8, 1792, 1000));
	zassert_equal(state.cw, 16);
	zassert_false(dect_phy_mac_rach_collision(&state, 8, 1792, 5000));
	zassert_equal(state.cw, 32);
	zassert_equal(state.failure_start_ms, 1000);
	zassert_equal(dect_phy_mac_rach_failure_remaining_ms(&state, 5000), 6000);
	zassert_false(dect_phy_mac_rach_failure_expired(&state, 10999));
	zassert_true(dect_phy_mac_rach_failure_expired(&state, 11000));
	for (int i = 0; i < 10; i++) {
		dect_phy_mac_rach_collision(&state, 8, 1792, 5000);
	}
	zassert_equal(state.cw, 1792);
	/* Clause 5.3.3: a Random Access Resource IE stops the timer and keeps CW_CURRENT */
	dect_phy_mac_rach_resource_received(&state);
	zassert_false(dect_phy_mac_rach_failure_expired(&state, 20000));
	zassert_equal(state.cw, 1792);
	/* Clause 5.3.4: a response sets CW_CURRENT to CW_MIN and stops the timer */
	zassert_true(dect_phy_mac_rach_collision(&state, 8, 1792, 30000));
	dect_phy_mac_rach_response(&state, 8);
	zassert_equal(state.cw, 8);
	zassert_false(state.failure_running);
	/* The time stamp wraps */
	state.failure_running = true;
	state.failure_start_ms = UINT32_MAX - 99;
	zassert_equal(dect_phy_mac_rach_failure_remaining_ms(&state, 100),
		      DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS - 200);
}

ZTEST(harq_client, test_rach_collision_backs_off_also_when_the_parent_signals_cw_min_zero)
{
	struct dect_phy_mac_rach_state state;

	dect_phy_mac_rach_state_reset(&state);
	/* No collision: CW_CURRENT stays at CW_MIN 0 */
	zassert_equal(dect_phy_mac_rach_cw_get(&state, 0, 1792), 0);
	/* The doubling starts from one step instead of staying at zero */
	dect_phy_mac_rach_collision(&state, 0, 1792, 1000);
	zassert_equal(state.cw, 2 * DECT_PHY_MAC_RACH_CW_STEP);
	dect_phy_mac_rach_collision(&state, 0, 1792, 2000);
	zassert_equal(state.cw, 4 * DECT_PHY_MAC_RACH_CW_STEP);
	for (int i = 0; i < 10; i++) {
		dect_phy_mac_rach_collision(&state, 0, 1792, 3000);
	}
	zassert_equal(state.cw, 1792);
	/* A response returns to CW_MIN 0 */
	dect_phy_mac_rach_response(&state, 0);
	zassert_equal(dect_phy_mac_rach_cw_get(&state, 0, 1792), 0);
	/* CW_MAX below one step caps the window */
	dect_phy_mac_rach_collision(&state, 0, 0, 4000);
	zassert_equal(state.cw, 0);
}

ZTEST(harq_client, test_collision_starts_the_failure_timer_and_a_beacon_stops_it)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	dect_phy_mac_client_rach_cw_update(association, true);
	zassert_true(association->rach.failure_running);
	dect_phy_mac_client_parent_resource_received(2);
	zassert_true(association->rach.failure_running, "Another RD's beacon must not stop it");
	dect_phy_mac_client_parent_resource_received(1);
	zassert_false(association->rach.failure_running);
	dect_phy_mac_client_rach_cw_update(association, true);
	dect_phy_mac_client_rach_cw_update(association, false);
	zassert_false(association->rach.failure_running);
	zassert_equal(association->rach.cw, 8);
}

ZTEST(harq_client, test_failure_timer_expiry_releases_the_association)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	dect_phy_mac_client_rach_cw_update(association, true);
	/* The timer was started 10 s ago, and a restart made the queued work early */
	association->rach.failure_start_ms = k_uptime_get_32() - 9000;
	client_rach_failure_worker(&association->rach_failure_work.work);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED,
		      "The timer has not expired yet");
	zassert_true(association->rach.failure_running);
	association->rach.failure_start_ms = k_uptime_get_32() -
					     DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS;
	client_rach_failure_worker(&association->rach_failure_work.work);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_false(association->rach.failure_running);
}

ZTEST(harq_client, test_failure_timer_expiry_ends_the_association_attempt)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association->association_resp_deadline_ms = k_uptime_get() + 3000;
	dect_phy_mac_client_rach_cw_update(association, true);
	association->rach.failure_start_ms = k_uptime_get_32() -
					     DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS;
	client_rach_failure_worker(&association->rach_failure_work.work);
	zassert_true(association->association_resp_deadline_ms <= k_uptime_get(),
		     "The response wait worker ends the attempt");
}

ZTEST(harq_client, test_association_request_is_repeated_after_the_response_window)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	uint16_t cw_min = neighbors[0].ra_ie.cw_min_sig * 8U;

	enable_scheduling();
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	zassert_equal(association->state,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
	zassert_equal(association->request_attempts, 1);
	zassert_true(association->request_window_end_ms > k_uptime_get(),
		     "The response window has not ended");
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(association->request_attempts, 1, "No repeat inside the window");
	zassert_false(association->rach.failure_running);

	/* No response in the window: CW_CURRENT doubles and the request is sent again */
	release_item(&tx_item);
	release_item(&rx_item);
	association->request_window_end_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(association->request_attempts, 2);
	zassert_equal(association->rach.cw, 2 * cw_min);
	zassert_true(association->rach.failure_running);
	zassert_true(association->request_window_end_ms > k_uptime_get());
	zassert_equal(association->state,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);

	/* After the last transmission the response deadline ends the attempt */
	release_item(&tx_item);
	release_item(&rx_item);
	association->request_attempts = DECT_PHY_MAC_RACH_REQUEST_ATTEMPTS;
	association->request_window_end_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(association->request_attempts, DECT_PHY_MAC_RACH_REQUEST_ATTEMPTS);
	zassert_equal(association->rach.cw, 4 * cw_min);
	zassert_equal(association->state,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(association->rach.cw, 0);
	zassert_false(association->rach.failure_running);
}

ZTEST(harq_client, test_backoff_counts_only_ra_time_and_packet_fits)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	association->rach.cw = 256;
	test_rand32_get_fake.return_val = 50;
	uint64_t time = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);
	uint64_t window = MS_TO_MODEM_TICKS(40);

	zassert_equal(time, window + 2 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS +
		5 * 2 * NRF_MODEM_DECT_SYMBOL_DURATION);
	zassert_true(time + 3 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS <=
		window + 10 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS);
}

ZTEST(harq_client, test_backoff_exact_fit_ra_window_defers_to_next_window)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	/* 5-slot (10-subslot) RA window with 1-slot PDU: guard(2) + duration(2) +
	 * response_room(6) == length(10). Non-zero backoff < positions expires inside
	 * the window with too little room left and must defer to the start of the next
	 * RA window rather than preserving backoff forever.
	 */
	neighbors[0].ra_ie.length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	neighbors[0].ra_ie.length = 5;
	neighbors[0].ra_ie.response_win = 6;
	association->rach.cw = 8;

	/* Values >= threshold (4 for range 9) pass rejection sampling: 9 % 9 == 0, 10 % 9 == 1. */
	test_rand32_get_fake.return_val = 9;
	uint64_t first = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 1);

	zassert_not_equal(first, 0);
	test_rand32_get_fake.return_val = 10;
	uint64_t deferred = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 1);

	zassert_equal(deferred, first + MS_TO_MODEM_TICKS(20));
}

ZTEST(harq_client, test_large_backoff_crosses_resource_validity_to_next_beacon)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	association->rach.cw = 1792;
	neighbors[0].ra_ie.validity = 2;
	test_rand32_get_fake.return_val = 1792;
	int error;

	zassert_equal(dect_phy_mac_client_next_rach_tx_time_from(
		&neighbors[0], 3, 0, false, &error), 0);
	zassert_equal(error, -EAGAIN);
	zassert_true(association->waiting_parent_beacon);
}

ZTEST(harq_client, test_invalid_resource_and_oversized_packet_are_rejected)
{
	contention_setup();
	neighbors[0].ra_ie.repetition = 0;
	zassert_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3), 0);
	neighbors[0].ra_ie.repetition = 2;
	neighbors[0].ra_ie.length = 1;
	zassert_equal(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3), 0);
}

ZTEST(harq_client, test_status_separates_parent_acquisition_from_other_neighbors)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	unsigned int logs_before = log_calls;

	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_false(dect_phy_mac_client_associated_by_target_long_rd_id(2));
	dect_phy_mac_nbr_status_print(test_status_print, NULL);
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(associated_yes_count, 1);
	zassert_equal(associated_no_count, 1);
	zassert_equal(strcmp(parent_status_line,
		"  Parent long RD ID 1 (0x00000001): associated, paged 0 times"), 0);
	zassert_not_null(strstr(neighbor_status_line, "Neighbor long RD ID 2 (0x00000002):"));
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_false(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	associated_yes_count = 0;
	associated_no_count = 0;
	dect_phy_mac_nbr_status_print(test_status_print, NULL);
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(associated_yes_count, 1);
	zassert_equal(associated_no_count, 1);
	zassert_equal(strcmp(parent_status_line,
		"  Parent long RD ID 1 (0x00000001): acquiring, paged 0 times"), 0);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED;
	zassert_false(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	associated_yes_count = 0;
	associated_no_count = 0;
	dect_phy_mac_nbr_status_print(test_status_print, NULL);
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(associated_yes_count, 0);
	zassert_equal(associated_no_count, 2);
	zassert_equal(empty_status_count, 1);
	zassert_equal(log_calls, logs_before, "Status must use its output callback, not logging");
}

ZTEST(harq_client, test_status_shows_the_random_access_of_the_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_mac_random_access_resource_ie_t *ra = &association->target_nbr->ra_ie;

	ra->repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	ra->length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	ra->length = 22;
	ra->max_rach_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	ra->max_rach_length = 8;
	ra->start_subslot = 2;
	ra->repetition = 10;
	ra->validity = 93;
	ra->system_frame_number = 1;
	ra->response_win = 8;
	ra->dect_delay = 1;
	ra->cw_min_sig = 0;
	ra->cw_max_sig = 7;
	ra_status_count = 0;
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(ra_status_count, 2);
	zassert_equal(strcmp(ra_status_lines[0],
		"    Random access of the parent: start subslot 2, length 22 slots, "
		"max packet 8 slots"), 0, "%s", ra_status_lines[0]);
	zassert_equal(strcmp(ra_status_lines[1],
		"      Every 10 frames, valid for 93 frames, SFN 1, response window 8, "
		"DECT delay 1, CW 0/7"), 0, "%s", ra_status_lines[1]);

	ra->repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_SUBSLOTS;
	ra_status_count = 0;
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(ra_status_count, 2);
	zassert_not_null(strstr(ra_status_lines[1], "Repeat type 2, repetition 10"));
}

ZTEST(harq_client, test_status_shows_the_capability_of_the_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	/* Without a recorded Association Response, no capability line */
	capability_status_count = 0;
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(capability_status_count, 0);

	association->parent_capability = (dect_phy_mac_rd_capability_ie_t){
		.release = 1,
		.operating_mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_FT_ONLY,
		.mesh = true,
		.mac_security = 1,
		.dlc_service_type = 1,
		.power_class = 2,
		.rx_gain = 5,
		.max_mcs = 4,
		.harq_process_count = 1,
	};
	association->parent_capability_valid = true;
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(capability_status_count, 2);
	zassert_equal(strcmp(capability_status_lines[0],
		"    RD capability: release 1, FT only, Mesh yes, MAC security Mode 1"), 0,
		"%s", capability_status_lines[0]);
	zassert_equal(strcmp(capability_status_lines[1],
		"      power class III (max 19 dBm), RX gain 0 dB, max MCS 4, DLC service 1, "
		"HARQ processes 2"), 0, "%s", capability_status_lines[1]);

	/* Reserved codes and a class without a known maximum power */
	association->parent_capability.power_class = 5;
	association->parent_capability.rx_gain = 9;
	association->parent_capability.operating_mode = 3;
	capability_status_count = 0;
	dect_phy_mac_client_status_print(test_status_print, NULL);
	zassert_equal(capability_status_count, 2);
	zassert_not_null(strstr(capability_status_lines[0], "reserved, Mesh"));
	zassert_not_null(strstr(capability_status_lines[1],
		"power class VI, RX gain reserved,"), "%s", capability_status_lines[1]);
}

ZTEST(harq_client, test_dlc_admit_stats_count_queue_full)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	const uint8_t byte = 0x5a;

	for (int i = 0; i < CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS; i++) {
		zassert_ok(client_dlc_enqueue(association, &byte, 1, false, false));
	}
	for (int i = 0; i < 3; i++) {
		zassert_equal(client_dlc_enqueue(association, &byte, 1, false, false), -ENOBUFS);
	}
	zassert_equal(association->dlc_admit.queue_full, 3);
}

ZTEST(harq_client, test_status_excludes_children_from_other_neighbors)
{
	dect_phy_mac_ft_assoc_pt_is_associated_fake.return_val = true;
	dect_phy_mac_nbr_status_print(test_status_print, NULL);
	zassert_equal(associated_no_count, 0);
	zassert_equal(empty_status_count, 1);
}

static void pipeline_release_all(void);

static void after(void *fixture)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
	static const uint8_t zero_key[16];

	dect_phy_mac_security_configure(7, false, zero_key, zero_key);
#endif
	release_item(&tx_item);
	release_item(&rx_item);
	for (int i = 0; i < DECT_PHY_MAC_MAX_PARENTS; i++) {
		client_dlc_flush(&client_data.associations[i]);
		/* The queue of the test is never started: a fired timer would stay in its list */
		k_work_cancel_delayable(&client_data.associations[i].rach_failure_work);
	}
	pipeline_release_all();
	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS + DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		dect_phy_mac_harq_peer_reset(100 + i);
	}
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
}

ZTEST(harq_client, test_cluster_stop_retains_callbacks_until_accepted_operations_drain)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = true;
	mac_data.ext_cmd.direct_op_complete_cb =
		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb;
	beacon_stopper_work_data.cause = DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED;
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	zassert_not_null(mac_data.ext_cmd.direct_op_complete_cb);
	zassert_true(k_work_delayable_is_pending(&beacon_drain_work));
	dect_phy_mac_ctrl_beacon_drain_worker(&beacon_drain_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = false;
	dect_phy_mac_ctrl_beacon_drain_worker(&beacon_drain_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
}

ZTEST(harq_client, test_cluster_drain_keeps_parent_callbacks_and_rejects_restart_survey)
{
	start_attempt(0);
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = true;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_ctrl_rssi_scan_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = false;
	dect_phy_mac_ctrl_beacon_drain_worker(&beacon_drain_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_acquisition_timeout_preserves_draining_cluster_callbacks)
{
	struct dect_phy_mac_client_association_data *association =
		start_parent_acquisition(MS_TO_MODEM_TICKS(300000ULL));

	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = true;
	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_old_cluster_drain_does_not_stop_a_new_cluster_start)
{
	mac_data.beacon_tx_on_going = true;
	dect_phy_mac_ctrl_beacon_drain_worker(&beacon_drain_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

static dect_phy_mac_association_req_t transmitted_request(bool reset)
{
	dect_phy_mac_type_header_t type;
	dect_phy_mac_common_header_t header;
	dect_phy_mac_association_req_t request = {0};
	sys_dlist_t sdus;
	unsigned int found = 0;
	unsigned int capabilities = 0;
	uint16_t length = tx_item.sched_config.tx.encoded_payload_pdu_size;

	zassert_true(dect_phy_mac_pdu_type_header_decode(tx_payload, length, &type));
	zassert_true(dect_phy_mac_pdu_common_header_decode(tx_payload + 1, length - 1,
							 &type, &header));
	zassert_equal(header.reset, reset);
	uint8_t header_length = dect_phy_mac_pdy_type_n_common_header_len_get(type.type);

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(tx_payload + header_length,
						 length - header_length, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ) {
			request = sdu->message.association_req;
			zassert_equal(sdu->mux_header.payload_length,
				4 + request.flow_count + 7 * request.ft_mode_bit);
			found++;
		} else if (sdu->message_type == DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE) {
			zassert_equal(sdu->message.rd_capability.release, 2);
			zassert_equal(sdu->message.rd_capability.dlc_service_type, 1);
			zassert_equal(sdu->message.rd_capability.operating_mode,
				mac_device_type == DECT_PHY_MAC_DEVICE_TYPE_PT_FT ?
					DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_AND_FT :
					DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_ONLY);
			capabilities++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 1);
	zassert_equal(capabilities, 1);
	return request;
}

static void mode_response(struct dect_phy_mac_client_association_data *association, bool accepted)
{
	dect_phy_mac_common_header_t header = {.transmitter_id = association->target_long_rd_id};
	dect_phy_mac_association_resp_t response = {.ack_bit = accepted, .flow_count = 7};

	dect_phy_mac_client_associate_resp_handle(&header, &response,
						 association->association_rx_phy_handle,
						 &peer_capability);
}

static struct dect_phy_mac_client_association_data *mode_update_setup(void)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	association->bg_scan_ongoing = true;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_phy_mac_client_cluster_state_changed();
	zassert_true(association->mode_change_pending);
	zassert_false(association->association_request_pending);
	zassert_true(dect_phy_mac_client_association_ongoing());
	return association;
}

ZTEST(harq_client, test_parent_dlc_capability_enforced_from_wire)
{
	for (uint8_t dlc = 0; dlc <= 4; dlc++) {
		struct dect_phy_mac_client_association_data *association = start_attempt(0);
		struct dect_phy_commmon_op_pdc_rcv_params rcv;
		bool compatible = dlc == 1 || dlc == 3 || dlc == 4;
		unsigned int submissions = dect_phy_api_scheduler_list_item_add_fake.call_count;

		enable_scheduling();
		association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
		association_wire_frame(&rcv, false, 1, true);
		rcv.data[15] = dlc << 2;
		zassert_true(dect_phy_mac_handle(&rcv));
		zassert_equal(association->state, compatible ?
			DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED :
			DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
		if (!compatible) {
			static const uint8_t release[] = {0x4c, 1, 0x30};

			zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count,
				      submissions + 1);
			zassert_equal(tx_item.phy_op_handle,
				      DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE);
			zassert_mem_equal(tx_payload + 11, release, sizeof(release));
			zassert_equal(dect_phy_mac_harq_tx_state_get(1),
				      DECT_PHY_MAC_HARQ_TX_STATE_FREE);
		}
	}
}

ZTEST(harq_client, test_incompatible_mode_response_releases_parent)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	static const uint8_t release[] = {0x4c, 1, 0x30};

	association_wire_frame(&rcv, false, 1, true);
	rcv.data[15] = 2 << 2;
	rcv.rx_status.handle = association->association_rx_phy_handle;
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_false(association->mode_change_pending);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_mem_equal(tx_payload + 11, release, sizeof(release));
}

ZTEST(harq_client, test_stale_incompatible_mode_response_does_not_release_parent)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	association_wire_frame(&rcv, false, 1, true);
	rcv.data[15] = 0;
	rcv.rx_status.handle = association->association_rx_phy_handle - 1;
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_true(association->mode_change_pending);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_incompatible_parent_release_submission_failure_cleans_up)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	association_wire_frame(&rcv, false, 1, false);
	rcv.data[18] = 0;
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_is_null(association->target_nbr);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_initial_dual_role_request_describes_admitted_cluster_at_actual_tx)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	dect_phy_mac_association_req_t request = transmitted_request(true);
	dect_phy_mac_association_req_t expected = {0};

	own_cluster_fields(tx_item.sched_config.frame_time, &expected);
	zassert_equal(request.setup_cause, DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT);
	zassert_equal(request.flow_count, 1);
	zassert_true(request.ft_mode_bit);
	zassert_equal(request.next_cluster_channel, 1667);
	zassert_equal(request.cluster_beacon_period, DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS);
	zassert_equal(request.nw_beacon_period, DECT_PHY_MAC_NW_BEACON_PERIOD_50MS);
	zassert_equal(request.time_to_next, expected.time_to_next);
	zassert_false(request.current_cluster_channel_bit);
	mode_response(dect_phy_mac_client_association_data_get(1), true);
	zassert_true(dect_phy_mac_client_association_data_get(1)->ft_mode);
	zassert_false(dect_phy_mac_client_association_ongoing());
}

ZTEST(harq_client, test_initial_pt_request_does_not_claim_own_ft_operation)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	dect_phy_mac_association_req_t request = transmitted_request(true);

	zassert_false(request.ft_mode_bit);
	zassert_equal(request.flow_count, 1);
}

ZTEST(harq_client, test_mode_response_requires_capability_before_state_change)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	struct dect_phy_commmon_op_pdc_rcv_params rcv;

	association_wire_frame(&rcv, false, 0, false);
	rcv.rx_status.handle = association->association_rx_phy_handle;
	zassert_false(dect_phy_mac_handle(&rcv));
	zassert_true(association->mode_change_pending);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	association_wire_frame(&rcv, false, 1, true);
	rcv.rx_status.handle = association->association_rx_phy_handle;
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_false(association->mode_change_pending);
	zassert_true(association->ft_mode);
}

ZTEST(harq_client, test_mode_ack_preserves_parent_harq_tracking_and_queue)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1};
	dect_phy_mac_association_req_t request = transmitted_request(false);
	uint32_t harq_tx = association->harq[0].harq_tx_phy_handle;

	zassert_equal(request.setup_cause, DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE);
	zassert_equal(request.flow_count, 0);
	zassert_true(request.ft_mode_bit);
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &data));
	zassert_equal(association->tx_queue_count, 1);
	mode_response(association, true);
	zassert_true(association->ft_mode);
	zassert_false(association->mode_change_pending);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_true(association->bg_scan_ongoing);
	zassert_equal(association->harq[0].harq_tx_phy_handle, harq_tx);
	zassert_equal(association->tx_queue_count, 1);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 0);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

static void finish_cluster_rollback(struct dect_phy_mac_client_association_data *association,
				    bool restore_parent)
{
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_PARENT_MODE_CHANGE);
	k_work_cancel(&beacon_stopper_work_data.work);
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 1);
	zassert_equal(association->mode_change_pending, restore_parent);
	if (restore_parent) {
		dect_phy_mac_association_req_t request = transmitted_request(false);

		zassert_false(request.ft_mode_bit);
		zassert_equal(request.flow_count, 0);
		mode_response(association, true);
	}
	zassert_false(association->ft_mode);
	zassert_false(association->mode_change_pending);
	zassert_true(association->bg_scan_ongoing);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_ft_mode_rejection_rolls_back_cluster_not_parent)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();

	mode_response(association, false);
	finish_cluster_rollback(association, false);
}

ZTEST(harq_client, test_ft_mode_timeout_restores_parent_pt_only_after_rollback)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();

	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	finish_cluster_rollback(association, true);
}

ZTEST(harq_client, test_stop_during_mode_update_serializes_inverse_and_ignores_old_response)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	uint32_t old_rx = association->association_rx_phy_handle;
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response = {.ack_bit = 1};

	dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
	dect_phy_mac_client_cluster_state_changed();
	zassert_equal(association->association_rx_phy_handle, old_rx);
	mode_response(association, true);
	zassert_true(association->mode_change_pending);
	zassert_false(association->requested_ft_mode);
	zassert_not_equal(association->association_rx_phy_handle, old_rx);
	dect_phy_mac_client_associate_resp_handle(&header, &response, old_rx, &peer_capability);
	zassert_true(association->mode_change_pending);
	mode_response(association, true);
	zassert_false(association->mode_change_pending);
	zassert_false(association->ft_mode);
}

ZTEST(harq_client, test_pt_only_notification_failure_releases_only_that_parent)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	struct dect_phy_mac_client_association_data *other = start_attempt(1);

	mode_response(association, true);
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
	dect_phy_mac_client_cluster_state_changed();
	zassert_true(association->mode_change_pending);
	mode_response(association, false);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_false(association->mode_change_pending);
	zassert_equal(other->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_current_mode_tx_failure_rolls_back_but_old_completion_is_ignored)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();
	struct dect_phy_common_op_completed_params completed = {
		.handle = association->association_tx_phy_handle - 1,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT,
	};

	dect_phy_mac_client_association_op_completed(&completed);
	zassert_true(association->mode_change_pending);
	completed.handle = association->association_tx_phy_handle;
	dect_phy_mac_client_association_op_completed(&completed);
	finish_cluster_rollback(association, true);
}

ZTEST(harq_client, test_mode_update_waits_for_fresh_parent_without_resetting_harq)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_mac_client_cluster_state_changed();
	zassert_true(association->mode_change_pending);
	zassert_true(association->association_request_pending);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
	neighbors[0].time_rcvd_mdm_ticks = dect_app_modem_time_now_fake.return_val;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(association->association_request_pending);
	zassert_true(association->mode_change_pending);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 1);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	mode_response(association, true);
	zassert_true(association->ft_mode);
}

ZTEST(harq_client, test_user_release_cancels_deferred_mode_update_not_parent_acquisition)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(300000ULL);
	dect_phy_mac_client_cluster_state_changed();
	zassert_true(association->association_request_pending);
	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_false(association->mode_change_pending);
	zassert_false(association->bg_scan_ongoing);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_initial_association_nack_is_not_treated_as_acceptance)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	mode_response(dect_phy_mac_client_association_data_get(1), false);
	zassert_false(dect_phy_mac_client_is_active());
	zassert_equal(dect_phy_mac_nbr_bg_scan_stop_fake.call_count, 1);
}

ZTEST(harq_client, test_initial_association_ignores_retired_response_rx_handle)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	dect_phy_mac_common_header_t header = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t response = {.ack_bit = 1};

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	zassert_ok(dect_phy_mac_client_associate(&neighbors[0], &params));
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);

	dect_phy_mac_client_associate_resp_handle(&header, &response,
						 association->association_rx_phy_handle - 1,
						 &peer_capability);
	zassert_equal(association->state,
		      DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
	mode_response(association, true);
	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
}

ZTEST(harq_client, test_multi_parent_rollback_notifies_only_accepted_parent)
{
	struct dect_phy_mac_client_association_data *first = mode_update_setup();

	release_item(&tx_item);
	struct dect_phy_mac_client_association_data *second = start_attempt(1);

	neighbors[1].ra_ie = neighbors[0].ra_ie;
	dect_phy_mac_client_cluster_state_changed();
	zassert_true(first->mode_change_pending);
	zassert_true(second->mode_change_pending);
	zassert_not_equal(first->association_rx_phy_handle, second->association_rx_phy_handle);
	release_item(&tx_item);
	mode_response(first, true);
	mode_response(second, false);
	zassert_true(first->ft_mode);
	zassert_false(second->ft_mode);
	finish_cluster_rollback(first, true);
	zassert_false(second->mode_change_pending);
	zassert_equal(second->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(dect_phy_mac_harq_tx_state_get(2), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_pt_only_notification_timeout_releases_parent)
{
	struct dect_phy_mac_client_association_data *association = mode_update_setup();

	mode_response(association, true);
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
	dect_phy_mac_client_cluster_state_changed();
	zassert_true(association->mode_change_pending);
	association->association_resp_deadline_ms = k_uptime_get() - 1;
	dect_phy_mac_client_associate_resp_timeout_worker(
		&association->association_resp_wait_work.work);
	zassert_false(dect_phy_mac_client_is_active());
	zassert_false(association->mode_change_pending);
}

ZTEST(harq_client, test_cluster_start_controller_notifies_existing_parent)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	enable_scheduling();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	beacon_starter_work_data.cmd_params.beacon_channel = 1667;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 1);
	zassert_true(association->mode_change_pending);
	zassert_true(mac_data.beacon_tx_on_going);
	zassert_true(transmitted_request(false).ft_mode_bit);
}

ZTEST(harq_client, test_unsendable_ft_update_rolls_back_without_resetting_parent)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	association->bg_scan_ongoing = true;
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_phy_mac_client_cluster_state_changed();
	zassert_false(association->mode_change_pending);
	finish_cluster_rollback(association, false);
}

ZTEST(harq_client, test_stale_parent_retx_wait_preserves_data_and_failure_budget)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	enable_scheduling();
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(5000);
	dect_phy_mac_harq_tx_feedback_handle(1, NULL);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_RETX);
	dect_phy_mac_client_harq_tx_continue(association, 0);
	zassert_true(association->waiting_parent_beacon);
	unsigned int allocations =
		dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;

	for (int i = 0; i < 100; i++) {
		dect_phy_mac_client_harq_tx_continue(association, 0);
	}
	zassert_equal(association->harq[0].harq_retx_sched_fail_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
		      allocations);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_RETX);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(5000);
	dect_phy_mac_client_harq_tx_continue(association, 0);
	zassert_false(association->waiting_parent_beacon);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 2);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_stale_parent_queued_data_wait_does_not_consume_queue_retry_budget)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_rach_tx_params data = {.target_long_rd_id = 1, .mcs = 0};

	enable_scheduling();
	dect_phy_mac_harq_tx_flush(1);
	association->harq[0].harq_tx_phy_handle = 0;
	association->harq[0].harq_rx_phy_handle = 0;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(5000);
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &data));
	zassert_true(association->waiting_parent_beacon);
	zassert_ok(dect_phy_mac_client_rach_tx(&neighbors[0], &data));
	zassert_equal(association->tx_queue_count, 1);
	association->harq_occasion_pending = true;
	for (int i = 0; i < 100; i++) {
		dect_phy_mac_client_harq_tx_continue(association, 0);
		dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	}
	zassert_equal(association->tx_queue_retry_count, 0);
	zassert_equal(association->harq[0].harq_retx_sched_fail_count, 0);
	zassert_equal(association->tx_queue_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(5000);
	dect_phy_mac_client_harq_tx_continue(association, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 2);
	zassert_false(association->waiting_parent_beacon);
}

ZTEST(harq_client, test_pt_and_dual_role_share_expiry_boundary_and_error)
{
	contention_setup();
	for (int role = DECT_PHY_MAC_DEVICE_TYPE_PT; role <= DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	     role++) {
		if (role == DECT_PHY_MAC_DEVICE_TYPE_FT) {
			continue;
		}
		mac_device_type = role;
		dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(4000);
		int error;

		zassert_equal(dect_phy_mac_client_next_rach_tx_time_from(
			&neighbors[0], 1, 0, false, &error), 0);
		zassert_equal(error, -EAGAIN);
		neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(4000);
		zassert_not_equal(dect_phy_mac_client_next_rach_tx_time_from(
			&neighbors[0], 1, 0, false, &error), 0);
		neighbors[0].time_rcvd_mdm_ticks = 0;
	}
}

ZTEST(harq_client, test_release_cancels_stale_parent_wait_and_deferred_retx)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	enable_scheduling();
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(5000);
	dect_phy_mac_harq_tx_feedback_handle(1, NULL);
	dect_phy_mac_client_harq_tx_continue(association, 0);
	zassert_true(association->waiting_parent_beacon);
	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &params));
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_false(k_work_delayable_is_pending(&association->harq[0].harq_watchdog_work));
	zassert_false(k_work_delayable_is_pending(&association->harq_occasion_work));
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 0);
}

ZTEST(harq_client, test_routed_parent_binary_payload_survives_queue_and_wire_encoding)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	const uint8_t bytes[] = {0, 0x85, 0, 0, 0, 3, 0, 0, 0, 1, 1, 8, 0, 3, 'x'};
	sys_dlist_t sdus;
	unsigned int found = 0;

	enable_scheduling();
	zassert_ok(dect_phy_mac_client_routed_tx(1, bytes, sizeof(bytes)));
	zassert_false(dect_phy_mac_client_tx_queue_is_empty(association));
	association->harq_occasion_pending = true;
	dect_phy_mac_harq_tx_flush(1);
	association->harq[0].harq_tx_phy_handle = 0;
	association->harq[0].harq_rx_phy_handle = 0;
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_true(dect_phy_mac_client_tx_queue_is_empty(association));
	uint8_t header_length = dect_phy_mac_pdy_type_n_common_header_len_get(
		DECT_PHY_MAC_HEADER_TYPE_PDU);
	uint16_t length = tx_item.sched_config.tx.encoded_payload_pdu_size;

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(tx_payload + header_length,
						 length - header_length, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(sdu->message.data_sdu.dlc_ie_type,
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING);
			zassert_equal(sdu->message.data_sdu.seg_info,
				      DECT_PHY_MAC_DLC_SI_COMPLETE);
			zassert_equal(sdu->message.data_sdu.data_length, sizeof(bytes));
			zassert_mem_equal(sdu->message.data_sdu.data, bytes, sizeof(bytes));
			found++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 1);
}

ZTEST(harq_client, test_shell_rach_tx_initializes_direct_dlc_fields_after_routed_command)
{
	char args[][24] = {"rach_tx", "-t", "1", "-d", "child-still-connected"};
	char *argv[ARRAY_SIZE(args)];
	struct dect_phy_mac_rach_tx_params *params = &client_rach_tx_work_data.cmd_params;
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	union nrf_modem_dect_phy_hdr header;
	sys_dlist_t sdus;
	unsigned int found = 0;

	for (int i = 0; i < ARRAY_SIZE(args); i++) {
		argv[i] = args[i];
	}
	params->dlc_data_length = UINT16_MAX;
	params->dlc_routed = true;
	zassert_ok(dect_test_mac_rach_tx_cmd(ARRAY_SIZE(argv), argv));
	zassert_equal(params->dlc_data_length, 0);
	zassert_false(params->dlc_routed);
	zassert_str_equal(params->tx_data_str, "child-still-connected");
	zassert_true(dect_phy_mac_client_data_pdu_encode(params, 0, 0, 10, &end, &header) >= 0);
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + DECT_PHY_MAC_PDU_HEADER_SIZE,
		end - pdu - DECT_PHY_MAC_PDU_HEADER_SIZE, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(sdu->message.data_sdu.dlc_ie_type,
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING);
			zassert_equal(sdu->message.data_sdu.data_length,
				      sizeof("child-still-connected"));
			zassert_mem_equal(sdu->message.data_sdu.data, "child-still-connected",
					  sizeof("child-still-connected"));
			found++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 1);
}

static void direct_dlc_tx_check(const char *data, uint16_t sequence)
{
	uint16_t length = tx_item.sched_config.tx.encoded_payload_pdu_size;
	sys_dlist_t sdus;
	unsigned int found = 0;

	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(tx_payload + DECT_PHY_MAC_PDU_HEADER_SIZE,
		length - DECT_PHY_MAC_PDU_HEADER_SIZE, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		sys_dnode_t *node = sys_dlist_get(&sdus);
		dect_phy_mac_sdu_t *sdu = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(sdu->message.data_sdu.dlc_ie_type,
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
			zassert_equal(sdu->message.data_sdu.seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
			zassert_equal(sdu->message.data_sdu.seq_nbr, sequence);
			zassert_equal(sdu->message.data_sdu.data_length, strlen(data) + 1);
			zassert_mem_equal(sdu->message.data_sdu.data, data, strlen(data) + 1);
			found++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 1);
}

ZTEST(harq_client, test_associated_direct_tx_uses_dlc_service_1_with_new_sequences)
{
	struct dect_phy_mac_client_association_data *association = &client_data.associations[0];
	struct dect_phy_mac_rach_tx_params first = {.target_long_rd_id = 1};
	struct dect_phy_mac_rach_tx_params second = {.target_long_rd_id = 1};

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	association->target_long_rd_id = 1;
	association->target_nbr = &neighbors[0];
	ra_scheduling_enable();
	strcpy(first.tx_data_str, "first");
	strcpy(second.tx_data_str, "second");
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], &first));
	zassert_true(first.dlc_serv_1);
	direct_dlc_tx_check("first", first.dlc_sequence);
	dect_phy_mac_harq_tx_flush(1);
	association->harq[0].harq_tx_phy_handle = 0;
	association->harq[0].harq_rx_phy_handle = 0;
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], &second));
	zassert_equal(second.dlc_sequence,
		      (first.dlc_sequence + 1) & DECT_PHY_MAC_DLC_SEQUENCE_MASK);
	direct_dlc_tx_check("second", second.dlc_sequence);
}

ZTEST(harq_client, test_routed_uplink_restores_callbacks_and_accepts_ack_after_idle)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;
	const uint8_t bytes[] = {0, 0x10, 0, 0, 0, 3, 3, 'x'};
	struct dect_phy_common_op_completed_params completed = {
		.handle = association->harq[0].harq_rx_phy_handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_harq_tx_flush(1);
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
	enable_scheduling();
	zassert_ok(dect_phy_mac_ctrl_routed_tx(1, bytes, sizeof(bytes)));
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 1);
	struct dect_phy_ctrl_ext_callbacks callbacks =
		dect_phy_ctrl_ext_command_start_fake.arg0_val;

	zassert_equal(callbacks.pcc_rcv_cb, dect_phy_mac_client_harq_pcc_handle);
	zassert_equal(callbacks.op_complete_cb,
		      dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.pcc_status.handle = association->harq[0].harq_rx_phy_handle;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	header->format = DECT_PHY_HEADER_FORMAT_001;
	header->feedback.format1.format = 1;
	header->feedback.format1.transmission_feedback0 = 1;
	/* The TX completes before the response arrives */
	completed.handle = association->harq[0].harq_tx_phy_handle;
	callbacks.op_complete_cb(&completed);
	zassert_true(association->harq[0].harq_timing.tx_observed);
	callbacks.pcc_rcv_cb(&pcc);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	completed.handle = association->harq[0].harq_rx_phy_handle;
	callbacks.op_complete_cb(&completed);
	zassert_equal(association->harq[0].harq_rx_phy_handle, 0);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1,
		      "Pending reply poll keeps the command");
	zassert_true(association->harq_occasion_pending);
	association->reply_poll_count = 0;
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 2);
}

ZTEST(harq_client, test_routed_uplink_registration_failure_does_not_queue_data)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	dect_phy_ctrl_ext_command_start_fake.return_val = -EBUSY;
	zassert_equal(dect_phy_mac_ctrl_routed_tx(1, (const uint8_t *)"x", 1), -EBUSY);
	zassert_true(dect_phy_mac_client_tx_queue_is_empty(association));
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_routed_uplink_failure_restores_idle_but_preserves_active_roles)
{
	zassert_equal(dect_phy_mac_ctrl_routed_tx(1, (const uint8_t *)"x", 1), -ENOENT);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
	dect_phy_ctrl_ext_command_is_running_fake.return_val = true;
	zassert_equal(dect_phy_mac_ctrl_routed_tx(1, (const uint8_t *)"x", 1), -ENOENT);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
}

ZTEST(harq_client, test_routed_uplink_requires_pt_role)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_equal(dect_phy_mac_ctrl_routed_tx(1, (const uint8_t *)"x", 1), -EACCES);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
}

static void mesh_test_setup(void)
{
	settings.common.network_id = 0x12345678;
	settings.common.transmitter_id = 3;
	settings.common.short_rd_id = 30;
	settings.common.band_nbr = 1;
	mesh.enabled = true;
	mesh.advertising = true;
	mesh.config_enabled = true;
	mesh.channel_count = 1;
	mesh.channels[0] = 1665;
	mesh.feasible.cost = UINT8_MAX;
}

static void mesh_status_capture(void)
{
	mesh_status_output[0] = '\0';
	capture_mesh_status = true;
	dect_phy_mac_mesh_status_print(test_status_print, NULL);
	capture_mesh_status = false;
}

ZTEST(harq_client, test_mesh_status_hidden_when_disabled_and_summary_when_enabled)
{
	mesh_status_capture();
	zassert_equal(strlen(mesh_status_output), 0);
	mesh_status_output[0] = '\0';
	capture_mesh_status = true;
	unsigned int logs_before = log_calls;

	dect_test_mac_status_cmd();
	capture_mesh_status = false;
	zassert_equal(log_calls, logs_before, "Shell status must not enqueue log messages");
	zassert_is_null(strstr(mesh_status_output, "Mesh:"));
	mesh_test_setup();
	mesh.automatic = true;
	mesh.auto_band = true;
	mesh.parent = 2;
	mesh.route.sink = 1;
	mesh_status_capture();
	zassert_not_null(strstr(mesh_status_output, "Mesh:"));
	zassert_not_null(strstr(mesh_status_output, "Mode: automatic"));
	zassert_not_null(strstr(mesh_status_output, "parent connected, route unavailable"));
	zassert_not_null(strstr(mesh_status_output, "Sink long RD ID: 1 (0x00000001)"));
	zassert_not_null(strstr(mesh_status_output, "Route cost: unavailable"));
	zassert_not_null(strstr(mesh_status_output, "Discovery: idle; scope: configured band"));
	zassert_equal(strstr(mesh_status_output, "diagnostics") != NULL,
		      IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS));
	zassert_is_null(strstr(mesh_status_output, "Candidate"));
	mesh.reachable = true;
	mesh.route.cost = 2;
	mesh_status_capture();
	zassert_not_null(strstr(mesh_status_output, "Upstream: reachable"));
	zassert_not_null(strstr(mesh_status_output, "Route cost: 2"));
	mesh.parent = 0;
	mesh.route.cost = 0;
	mesh_status_capture();
	zassert_not_null(strstr(mesh_status_output, "Upstream: root"));
	mesh_status_output[0] = '\0';
	capture_mesh_status = true;
	dect_test_mac_status_cmd();
	capture_mesh_status = false;
	zassert_not_null(strstr(mesh_status_output, "Mesh:"));
	zassert_not_null(strstr(mesh_status_output, "Upstream: root"));
}

ZTEST(harq_client, test_mesh_status_summarizes_discovery_target_and_recovery)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	mesh_test_setup();
	mesh.scan_pending = true;
	mesh.scan_handle = 700000;
	mesh.scan_channel = 1342;
	mesh.scan_duration_ms = 4020;
	mesh.recovery = MESH_RECOVERY_DISCOVERY;
	mesh.recovery_deadline = k_uptime_get() + 10000;
	mesh_status_capture();
	zassert_not_null(strstr(mesh_status_output, "Target parent long RD ID: 2 (0x00000002)"));
	zassert_not_null(strstr(mesh_status_output, "scanning channel 1342 (4020 ms)"));
	zassert_not_null(strstr(mesh_status_output, "Recovery: cluster paused"));
	mesh.scan_pending = false;
	mesh.recovery = MESH_RECOVERY_RESTORING;
	mesh_status_capture();
	zassert_not_null(strstr(mesh_status_output, "Discovery: waiting"));
	zassert_not_null(strstr(mesh_status_output, "Recovery: restoring cluster"));
	mesh.recovery = MESH_RECOVERY_IDLE;
}

ZTEST(harq_client, test_mesh_status_command_is_read_only)
{
	char command[] = "mesh";
	char subcommand[] = "status";
	char *argv[2];

	argv[0] = command;
	argv[1] = subcommand;

	bool enabled = mesh.enabled;

	zassert_ok(dect_test_mac_mesh_cmd(ARRAY_SIZE(argv), argv));
	zassert_equal(mesh.enabled, enabled);
}

void dect_test_mesh_enable(void)
{
	mesh.enabled = true;
}

static void mesh_test_observe_with_power(int index, uint32_t sink, uint8_t cost,
					 int16_t rssi_2, uint8_t min_quality, int8_t tx_power_dbm)
{
	neighbors[index].nw_id_32bit = settings.common.network_id;
	neighbors[index].nw_id_24msb = settings.common.network_id >> 8;
	neighbors[index].nw_id_8lsb = settings.common.network_id & 0xff;
	neighbors[index].time_rcvd_mdm_ticks++;
	dect_phy_mac_route_info_t route = {
		.sink = sink, .cost = cost, .application_sequence = 17,
	};

	dect_phy_mac_mesh_observe(settings.common.network_id, neighbors[index].long_rd_id,
		neighbors[index].short_rd_id, 1665, neighbors[index].time_rcvd_mdm_ticks, &route,
		rssi_2, min_quality, tx_power_dbm);
}

static void mesh_test_observe_with_quality(int index, uint32_t sink, uint8_t cost,
					   int16_t rssi_2, uint8_t min_quality)
{
	mesh_test_observe_with_power(index, sink, cost, rssi_2, min_quality, 0);
}

static void mesh_test_observe(int index, uint32_t sink, uint8_t cost)
{
	mesh_test_observe_with_quality(index, sink, cost, -140, 0);
}

ZTEST(harq_client, test_stale_parent_failure_rejoins_strict_target_with_saved_bound)
{
	dect_phy_mac_association_rel_t release = {0};
	dect_phy_mac_common_header_t response = {.transmitter_id = 1};
	dect_phy_mac_association_resp_t accepted = {.ack_bit = 1};

	zassert_ok(dect_common_settings_mac_nw_join_target_set(1));
	mesh_test_setup();
	parent_missing_feedback_check(false);
	dect_phy_mac_client_association_rel_handle(neighbors[1].short_rd_id, &release);
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_equal(mesh.attempting, 1);
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);

	zassert_not_null(association);
	zassert_equal(association->state,
		DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP);
	dect_phy_mac_client_associate_resp_handle(&response, &accepted,
		association->association_rx_phy_handle, &peer_capability);
	mesh_run();
	zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	zassert_equal(mesh.parent, 1);
	zassert_true(mesh.reachable);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_strict_target_excludes_other_feasible_parents)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	mesh_test_setup();
	enable_scheduling();
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_true(mesh.scan_pending);
	dect_phy_mac_mesh_stop();
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	mesh_test_observe(1, 1, 1);
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	zassert_true(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_is_not_limited_by_the_cost_bound)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	/* A route that the bound rejects: the cost is not below the bound */
	mesh_test_observe(1, 1, 1);
	enable_scheduling();
	mesh_run();
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.attempting, 2);
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 2, "The bound follows the route of the target");
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_is_not_limited_by_the_bound_sink)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(1, 7, 1);
	enable_scheduling();
	mesh_run();
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.feasible.sink, 7);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_still_needs_a_valid_route)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	mesh_test_setup();
	enable_scheduling();
	/* Unreachable and own sink are not valid routes for a target either */
	mesh_test_observe(1, 1, UINT8_MAX);
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	mesh_test_observe(1, settings.common.transmitter_id, 1);
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_has_no_sink_hold_down)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.sink_hold_deadline, 0);
	zassert_equal(mesh.feasible.sink, 1, "The bound stays until the target gives a route");
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_without_target_holds_the_sink)
{
	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	enable_scheduling();
	mesh_run();
	zassert_not_equal(mesh.sink_hold_deadline, 0);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_bound_follows_the_parent_route)
{
	struct dect_phy_mac_client_association_data *association;

	zassert_ok(dect_common_settings_mac_nw_join_target_set(1));
	association = start_attempt(0);
	int saves = settings_save_one_fake.call_count;

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_true(mesh.reachable);
	zassert_equal(settings_save_one_fake.call_count, saves);

	/* The parent moved away from the sink: it stays the parent, and the cost follows */
	mesh_test_observe(0, 1, 2);
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_true(mesh.reachable);
	zassert_equal(mesh.feasible.cost, 3);
	zassert_equal(mesh.route.cost, 3);
	zassert_equal(settings_save_one_fake.call_count, saves + 1);
	mesh_run();
	zassert_equal(settings_save_one_fake.call_count, saves + 1, "Stored only when it changes");
}

ZTEST(harq_client, test_mesh_equal_cost_parent_with_the_higher_rssi_wins)
{
	/* Both RDs are sinks of their own, so the cost is 0 for both, and both use 10 dBm */
	mesh_test_setup();
	mesh_test_observe_with_power(0, 1, 0, -150, 0, 10);
	mesh_test_observe_with_power(1, 2, 0, -120, 0, 10);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_equal_cost_parent_with_the_higher_rssi_wins_whatever_its_tx_power)
{
	/* ETSI TS 103 636-4 clause 5.1.4 selects the highest RSSI-2 among equal route costs. The
	 * RD 1 has -60 dBm at 23 dBm, the RD 2 has -75 dBm at 0 dBm, and the RD 1 wins.
	 */
	mesh_test_setup();
	mesh_test_observe_with_power(0, 1, 0, -120, 0, 23);
	mesh_test_observe_with_power(1, 2, 0, -150, 0, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 1);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_equal_cost_parent_with_the_higher_rssi_and_lower_id_wins)
{
	mesh_test_setup();
	mesh_test_observe_with_quality(0, 1, 0, -120, 0);
	mesh_test_observe_with_quality(1, 2, 0, -150, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 1);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_equal_cost_and_rssi_takes_the_lowest_long_rd_id)
{
	mesh_test_setup();
	mesh_test_observe_with_quality(0, 1, 0, -120, 0);
	mesh_test_observe_with_quality(1, 2, 0, -120, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 1);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_lower_cost_wins_over_a_higher_rssi)
{
	/* Both links are good, so the link cost is 1 for both */
	mesh_test_setup();
	mesh_test_observe_with_quality(0, 1, 1, -120, 0);
	mesh_test_observe_with_quality(1, 2, 0, -140, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_link_cost_grows_with_the_missing_margin)
{
	mac_min_sensitivity_dbm = -100;
	/* Good margin 20 dB, step 6 dB */
	zassert_equal(mesh_link_cost(-160, 0), 1, "20 dB over the minimum");
	zassert_equal(mesh_link_cost(-100, 0), 1, "50 dB over the minimum");
	zassert_equal(mesh_link_cost(-162, 0), 2, "19 dB over the minimum");
	zassert_equal(mesh_link_cost(-172, 0), 2, "14 dB over the minimum");
	zassert_equal(mesh_link_cost(-174, 0), 3, "13 dB over the minimum");
	zassert_equal(mesh_link_cost(-200, 0), 5, "At the minimum");
	zassert_equal(mesh_link_cost(-206, 1), 6, "MIN_QUALITY 1 makes the margin -6 dB");
	zassert_equal(mesh_link_cost(NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED, 0), 1);
}

ZTEST(harq_client, test_mesh_poor_link_to_the_lower_cost_parent_gives_way_to_the_next_route)
{
	mesh_test_setup();
	/* The RD 1 is the sink, but its link is at -95 dBm: 5 dB over the minimum, so the link
	 * costs 4 and the own route cost is 4. The RD 2 has the cost 1 and a good link: own cost 2.
	 */
	mesh_test_observe_with_quality(0, 1, 0, -190, 0);
	mesh_test_observe_with_quality(1, 1, 1, -140, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	zassert_equal(mesh.feasible.cost, 2, "The bound is the own route cost");
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_the_only_parent_with_a_poor_link_is_selected_with_its_cost)
{
	mesh_test_setup();
	mesh_test_observe_with_quality(0, 1, 0, -190, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 1);
	zassert_equal(mesh.feasible.cost, 4, "The own route cost includes the link cost");
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_bound_of_the_sink_child_lets_a_poor_link_give_way_to_a_sibling)
{
	mesh_test_setup();
	/* After a restart: the stored bound is the one of a direct child of the sink */
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe_with_quality(0, 1, 0, -190, 0);
	mesh_test_observe_with_quality(1, 1, 1, -140, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2, "The route with the bound cost is allowed");
	zassert_equal(mesh.feasible.cost, 2);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_bound_still_refuses_a_route_that_a_descendant_could_advertise)
{
	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	/* A child of this RD advertises at least the bound plus one */
	mesh_test_observe_with_quality(1, 1, 2, -140, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 0);
	zassert_false(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_tracked_parent_keeps_the_strict_bound)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(0, 1, 0);
	mesh_run();
	/* The parent now advertises the bound cost: the relaxed bound is not for a parent */
	mesh_test_observe(0, 1, 1);
	zassert_false(dect_phy_mac_mesh_parent_route_usable(1));
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
}

ZTEST(harq_client, test_beacon_public_start_rejects_bad_period_before_state_changes)
{
	static const uint32_t invalid[] = {1, 100, 501, 8000, 32000, UINT32_MAX};
	struct dect_phy_mac_beacon_start_params params = {0};

	zassert_equal(dect_phy_mac_ctrl_cluster_beacon_start(NULL), -EINVAL);
	for (int i = 0; i < ARRAY_SIZE(invalid); i++) {
		params.beacon_interval_ms = invalid[i];
		zassert_equal(dect_phy_mac_ctrl_cluster_beacon_start(&params), -EINVAL);
	}
	zassert_false(mac_data.beacon_start_pending);
	zassert_false(mac_data.beacon_tx_on_going);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_start_fake.call_count, 0);
}

static dect_phy_mac_radio_token_t mesh_recovery_cluster;

static int mesh_test_pause(struct dect_phy_mac_beacon_start_params *saved)
{
	saved->beacon_channel = 1673;
	saved->beacon_interval_ms = 2000;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
	(void)dect_phy_mac_radio_cancel(mesh_recovery_cluster);
	return 0;
}

static int mesh_test_resume(void)
{
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	return 0;
}

static void mesh_recovery_setup(void)
{
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = 34668479ULL,
		.duration = MS_TO_MODEM_TICKS(1041),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1673,
	};

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {
		.network = settings.common.network_id, .local = 3, .sink = 1, .cost = 1,
	};
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	dect_phy_mac_cluster_beacon_pause_fake.custom_fake = mesh_test_pause;
	dect_phy_mac_cluster_beacon_resume_fake.custom_fake = mesh_test_resume;
	enable_scheduling();
	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &mesh_recovery_cluster));
}

static void mesh_finish_scan(void)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = rx_item.phy_op_handle, .status = NRF_MODEM_DECT_PHY_SUCCESS,
	};
	uint64_t end = rx_item.sched_config.frame_time + rx_item.sched_config.duration;

	release_item(&rx_item);
	mesh_scan_complete(&completed, mesh.scan_start);
	mesh.scan_ready = k_uptime_get();
	dect_app_modem_time_now_fake.return_val = end + MS_TO_MODEM_TICKS(250);
}

ZTEST(harq_client, test_mesh_recovery_after_repeated_scan_completion_failures)
{
	mesh_recovery_setup();
	for (int i = 0; i < MESH_GAP_SWEEP_SCANS; i++) {
		mesh_run();
		zassert_true(mesh.scan_pending);
		struct dect_phy_common_op_completed_params completed = {
			.handle = rx_item.phy_op_handle,
			.status = DECT_SCHEDULER_DELAYED_ERROR,
		};

		release_item(&rx_item);
		mesh_scan_complete(&completed, mesh.scan_start);
		mesh.scan_ready = k_uptime_get();
		mesh_run();
		zassert_equal(mesh.scan_failures, i + 1);
		zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 0);
	}
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_DISCOVERY);
	zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 1);
	zassert_equal(mesh.scan_failures, 0);
	zassert_equal(mesh.scan_duration_ms, MESH_SCAN_FULL_MS);
	mesh_finish_scan();
	mesh.recovery_deadline = k_uptime_get();
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 1);
	zassert_true(mesh.recovery_retry_after > k_uptime_get());
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_recovery_after_repeated_scan_submission_failures)
{
	mesh_recovery_setup();
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = NULL;
	dect_phy_api_scheduler_list_item_add_fake.return_val = false;
	for (int i = 0; i < MESH_GAP_SWEEP_SCANS; i++) {
		mesh_run();
		zassert_false(mesh.scan_pending);
		zassert_equal(mesh.scan_failures, i + 1);
		zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 0);
	}
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_DISCOVERY);
	zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 1);
	zassert_equal(mesh.scan_failures, 0);
	zassert_equal(mesh.scan_duration_ms, MESH_SCAN_FULL_MS);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_successful_scan_resets_failure_streak)
{
	mesh_recovery_setup();
	mesh.scan_failures = MESH_GAP_SWEEP_SCANS - 1;
	mesh_run();
	zassert_true(mesh.scan_pending);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_failures, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 0);
	dect_phy_mac_mesh_stop();
	dect_phy_mac_radio_release(mesh_recovery_cluster);
}

static void mesh_conflicting_root_recovery_check(bool automatic)
{
	uint64_t root_start = 34668479ULL + MS_TO_MODEM_TICKS(100);
	uint64_t period = MS_TO_MODEM_TICKS(2000);

	mesh_recovery_setup();
	mesh.automatic = automatic;
	mesh.auto_cluster_owned = automatic;
	for (int i = 0; i < MESH_GAP_SWEEP_SCANS; i++) {
		mesh_run();
		zassert_true(mesh.scan_pending);
		uint64_t distance = (root_start % period + period -
			rx_item.sched_config.frame_time % period) % period;

		zassert_true(distance >= rx_item.sched_config.duration,
			     "Conflicting root unexpectedly visible in an owned cluster gap");
		zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 0);
		mesh_finish_scan();
	}
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_DISCOVERY);
	zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 1);
	zassert_equal(mesh.scan_duration_ms, 4020);
	zassert_true(mesh.scan_pending);
	zassert_false(dect_phy_mac_cluster_beacon_is_running());
	uint64_t distance = (root_start % period + period - mesh.scan_start % period) % period;

	zassert_true(distance < rx_item.sched_config.duration);
	neighbors[0].time_rcvd_mdm_ticks = mesh.scan_start + distance;
	mesh_test_observe(0, 1, 0);
	mesh_finish_scan();
	mesh_run();
	zassert_true(mesh.recovery_attempted);
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 0);
	struct dect_phy_mac_client_association_data *association =
		&client_data.associations[0];

	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 1);
	zassert_true(dect_phy_mac_cluster_beacon_is_running());
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	zassert_equal(mesh.attempting, 0);
	zassert_equal(mesh.owned_parent, automatic ? 1 : 0);
	dect_phy_mac_mesh_stop();
	if (automatic) {
		mesh_run();
		zassert_true(dect_phy_mac_client_association_exists(1));
		k_work_cancel(&beacon_stopper_work_data.work);
		dect_phy_mac_cluster_beacon_is_running_fake.return_val = false;
		dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
		mesh_run();
		zassert_false(dect_phy_mac_client_association_exists(1));
		zassert_false(association->bg_scan_ongoing);
		zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
		dect_phy_mac_mesh_stop();
	} else {
		zassert_true(dect_phy_mac_client_associated_by_target_long_rd_id(1));
	}
}

ZTEST(harq_client, test_mesh_conflicting_root_restart_recovers_only_after_cluster_pause)
{
	mesh_conflicting_root_recovery_check(false);
}

ZTEST(harq_client, test_mesh_auto_stop_after_recovery_releases_parent_and_allows_restart)
{
	mesh_conflicting_root_recovery_check(true);
}

ZTEST(harq_client, test_mesh_last_parent_probe_retries_failed_admission_then_moves_on)
{
	mesh_test_setup();
	mesh.auto_band = true;
	mesh.band_cursor = 1669;
	mesh.parent = 1;
	mesh_test_observe(0, 1, 0);
	dect_phy_mac_mesh_parent_lost(1);
	mesh.candidates[0].seen = k_uptime_get() - MESH_CANDIDATE_LIFETIME_MS - 1;
	mesh_run();
	zassert_false(mesh.scan_pending);
	zassert_true(mesh.last_parent_probe);
	zassert_equal(mesh.band_cursor, 1669);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1665);
	zassert_false(mesh.last_parent_probe);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1669);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_pause_drain_blocks_new_rx_and_timeout_restores_with_cooldown)
{
	mesh_recovery_setup();
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = true;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_DISCOVERY);
	zassert_false(mesh.scan_pending);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
	mesh.recovery_deadline = k_uptime_get() - 1;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_RESTORING);
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 0);
	dect_phy_mac_cluster_beacon_direct_active_fake.return_val = false;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_true(mesh.recovery_retry_after > k_uptime_get());
	zassert_true(dect_phy_mac_cluster_beacon_is_running());
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 1);
	dect_phy_mac_mesh_stop();
	release_item(&rx_item);
}

ZTEST(harq_client, test_mesh_pause_failure_keeps_cluster_and_enters_cooldown)
{
	mesh_recovery_setup();
	dect_phy_mac_cluster_beacon_pause_fake.custom_fake = NULL;
	dect_phy_mac_cluster_beacon_pause_fake.return_val = -EBUSY;
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_true(dect_phy_mac_cluster_beacon_is_running());
	zassert_true(mesh.recovery_retry_after > k_uptime_get());
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 0);
	dect_phy_mac_mesh_stop();
	release_item(&rx_item);
	dect_phy_mac_radio_release(mesh_recovery_cluster);
}

ZTEST(harq_client, test_mesh_stop_waits_accepted_discovery_before_restoring_cluster)
{
	mesh_recovery_setup();
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	dect_phy_mac_radio_token_t accepted;

	zassert_ok(dect_phy_mac_radio_prepare(rx_item.sched_config.radio_reservation,
		rx_item.phy_op_handle, rx_item.sched_config.frame_time,
		rx_item.sched_config.duration, 1665, &accepted));
	dect_phy_mac_mesh_stop();
	k_work_cancel_delayable(&mesh_work);
	zassert_false(mesh.enabled);
	zassert_equal(mesh.recovery, MESH_RECOVERY_RESTORING);
	zassert_true(dect_phy_mac_mesh_active());
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 0);
	release_item(&rx_item);
	mesh_run();
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 0);
	dect_phy_mac_radio_retire(accepted);
	mesh_run();
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 1);
	zassert_false(dect_phy_mac_mesh_active());
}

ZTEST(harq_client, test_mesh_failed_paused_acquisition_restores_without_retry_loop)
{
	mesh_recovery_setup();
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	mesh_finish_scan();
	mesh.recovery_attempted = true;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 1);
	zassert_true(mesh.recovery_retry_after > k_uptime_get());
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_paused_deadline_cancels_pending_association_and_restores)
{
	mesh_recovery_setup();
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	neighbors[0].time_rcvd_mdm_ticks = mesh.scan_start;
	mesh_test_observe(0, 1, 0);
	mesh_finish_scan();
	mesh_run();
	zassert_true(dect_phy_mac_client_association_ongoing());
	mesh.recovery_deadline = k_uptime_get() - 1;
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 1);
	zassert_true(mesh.recovery_retry_after > k_uptime_get());
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_paused_discovery_retains_feasibility_and_covers_each_channel)
{
	mesh_recovery_setup();
	mesh.channels[1] = 1673;
	mesh.channel_count = 2;
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS * mesh.channel_count;
	mesh_run();
	zassert_equal(rx_item.sched_config.channel, 1665);
	zassert_equal(mesh.scan_duration_ms, 4020);
	/* A different sink must not displace the established feasible sink during recovery. */
	neighbors[0].time_rcvd_mdm_ticks = mesh.scan_start;
	mesh_test_observe(0, 2, 0);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(rx_item.sched_config.channel, 1673);
	zassert_equal(mesh.scan_duration_ms, 4020);
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	dect_phy_mac_mesh_stop();
	release_item(&rx_item);
}

ZTEST(harq_client, test_mesh_explicit_beacon_stop_during_pause_does_not_restart_cluster)
{
	mesh_recovery_setup();
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	dect_phy_mac_cluster_beacon_resume_fake.custom_fake = NULL;
	dect_phy_mac_cluster_beacon_resume_fake.return_val = -EALREADY;
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_false(dect_phy_mac_cluster_beacon_is_running());
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 1);
	release_item(&rx_item);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_route_info_codec_exact_bytes_and_mux_round_trip)
{
	const uint8_t expected[] = {0x51, 6, 0x12, 0x34, 0x56, 0x78, 4, 17};
	dect_phy_mac_route_info_t info;
	sys_dlist_t sdus;
	uint8_t bytes[sizeof(expected)];
	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	zassert_not_null(sdu);
	zassert_true(dect_phy_mac_pdu_route_info_decode(expected + 2, 6, &info));
	zassert_equal(info.sink, 0x12345678);
	zassert_equal(info.cost, 4);
	zassert_equal(info.application_sequence, 17);
	for (int len = 0; len < 6; len++) {
		zassert_false(dect_phy_mac_pdu_route_info_decode(expected + 2, len, &info));
	}
	zassert_false(dect_phy_mac_pdu_route_info_decode(expected, 7, &info));
	sdu->message_type = DECT_PHY_MAC_MESSAGE_ROUTE_INFO;
	sdu->message.route_info = info;
	sdu->mux_header = (dect_phy_mac_mux_header_t) {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE,
		.payload_length = 6,
	};
	sys_dlist_init(&sdus);
	sys_dlist_append(&sdus, &sdu->dnode);
	zassert_equal(dect_phy_mac_pdu_sdus_encode(bytes, &sdus) - bytes, sizeof(bytes));
	zassert_mem_equal(bytes, expected, sizeof(bytes));
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes, sizeof(bytes), &sdus));
	sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_ROUTE_INFO);
	zassert_equal(sdu->message.route_info.cost, 4);
	dect_phy_mac_mem_free(sdu);
}

ZTEST(harq_client, test_resource_allocation_ie_codec)
{
	/* TS 103 636-4 V2.2.1, Figure 6.4.3.3-1: the bits are numbered from the most
	 * significant one. Uplink allocation from the subslot 10, 3 slots long, repeated every
	 * second frame and permanent.
	 */
	const uint8_t ul_repeated[] = {0x82, 0x00, 0x0a, 0x83, 0x02, 0xff};
	/* Downlink and uplink with all the optional parts and the 8-bit start subslots */
	const uint8_t all_parts[] = {0xf5, 0xc0, 0x02, 0x04, 0x1e, 0x85, 0x12, 0x34, 0x08,
				     0x14, 0x55, 0x06, 0xa4, 0x07};
	/* Downlink at the 9-bit start subslot 300 */
	const uint8_t dl_9bit[] = {0x40, 0x00, 0x01, 0x2c, 0x02};
	dect_phy_mac_resource_alloc_ie_t ie = {
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL,
		.repeat = DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES,
		.repetition = 2,
		.validity = DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT,
		.ul = {.start_subslot = 10, .length_in_slots = true, .length = 3},
	};
	dect_phy_mac_resource_alloc_ie_t decoded;
	uint8_t bytes[32];
	uint8_t bad[8];

	zassert_equal(dect_phy_mac_pdu_resource_alloc_ie_length_get(&ie, false),
		      sizeof(ul_repeated));
	zassert_equal(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes) - bytes,
		      sizeof(ul_repeated));
	zassert_mem_equal(bytes, ul_repeated, sizeof(ul_repeated));
	zassert_true(dect_phy_mac_pdu_resource_alloc_ie_decode(bytes, sizeof(ul_repeated), false,
							       &decoded));
	zassert_equal(decoded.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL);
	zassert_equal(decoded.repeat, DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES);
	zassert_equal(decoded.repetition, 2);
	zassert_equal(decoded.validity, DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT);
	zassert_equal(decoded.ul.start_subslot, 10);
	zassert_true(decoded.ul.length_in_slots);
	zassert_equal(decoded.ul.length, 3);
	zassert_false(decoded.short_rd_id_present || decoded.sfn_present ||
		      decoded.channel_present || decoded.failure_timer_present);

	ie = (dect_phy_mac_resource_alloc_ie_t){
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL,
		.add = true,
		.short_rd_id_present = true,
		.short_rd_id = 0x1234,
		.repeat = DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_SUBSLOTS,
		.repetition = 8,
		.validity = 20,
		.sfn_present = true,
		.sfn_value = 0x55,
		.channel_present = true,
		.channel = 1700,
		.failure_timer_present = true,
		.failure_timer = 7,
		.dl = {.start_subslot = 2, .length = 4},
		.ul = {.start_subslot = 30, .length_in_slots = true, .length = 5},
	};
	zassert_equal(dect_phy_mac_pdu_resource_alloc_ie_length_get(&ie, false), sizeof(all_parts));
	zassert_equal(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes) - bytes,
		      sizeof(all_parts));
	zassert_mem_equal(bytes, all_parts, sizeof(all_parts));
	zassert_true(dect_phy_mac_pdu_resource_alloc_ie_decode(all_parts, sizeof(all_parts), false,
							       &decoded));
	zassert_true(decoded.add);
	zassert_equal(decoded.short_rd_id, 0x1234);
	zassert_equal(decoded.repeat, DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_SUBSLOTS);
	zassert_equal(decoded.repetition, 8);
	zassert_equal(decoded.validity, 20);
	zassert_equal(decoded.sfn_value, 0x55);
	zassert_equal(decoded.channel, 1700);
	zassert_equal(decoded.failure_timer, 7);
	zassert_equal(dect_phy_mac_pdu_resource_alloc_failure_timer_ms(decoded.failure_timer),
		      1000);
	zassert_equal(decoded.dl.start_subslot, 2);
	zassert_false(decoded.dl.length_in_slots);
	zassert_equal(decoded.dl.length, 4);
	zassert_equal(decoded.ul.start_subslot, 30);
	zassert_true(decoded.ul.length_in_slots);
	zassert_equal(decoded.ul.length, 5);

	/* The 9-bit start subslot of mu above 4 */
	ie = (dect_phy_mac_resource_alloc_ie_t){
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL,
		.dl = {.start_subslot = 300, .length = 2},
	};
	zassert_equal(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, true, bytes) - bytes,
		      sizeof(dl_9bit));
	zassert_mem_equal(bytes, dl_9bit, sizeof(dl_9bit));
	zassert_true(dect_phy_mac_pdu_resource_alloc_ie_decode(dl_9bit, sizeof(dl_9bit), true,
							       &decoded));
	zassert_equal(decoded.dl.start_subslot, 300);
	zassert_equal(decoded.dl.length, 2);
	/* The 8-bit subslot does not take 300 */
	zassert_is_null(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes));

	/* The release IE is one octet and its other bits are ignored */
	ie = (dect_phy_mac_resource_alloc_ie_t){
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE,
	};
	zassert_equal(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes) - bytes,
		      DECT_PHY_MAC_RESOURCE_ALLOC_RELEASE_IE_LEN);
	zassert_equal(bytes[0], 0x00);
	bad[0] = 0x3f;
	zassert_true(dect_phy_mac_pdu_resource_alloc_ie_decode(bad, 1, false, &decoded));
	zassert_equal(decoded.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE);
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(bad, 0, false, &decoded));

	/* Short payloads, the reserved values and the undefined repetition 0 are rejected */
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(ul_repeated, 3, false, &decoded));
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(ul_repeated,
								sizeof(ul_repeated) - 1, false,
								&decoded));
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(dl_9bit, sizeof(dl_9bit) - 1, true,
								&decoded));
	memcpy(bad, ul_repeated, sizeof(ul_repeated));
	bad[0] = 0x80 | (5 << 1);
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(bad, sizeof(ul_repeated), false,
								&decoded));
	memcpy(bad, ul_repeated, sizeof(ul_repeated));
	bad[4] = 0;
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(bad, sizeof(ul_repeated), false,
								&decoded));
	/* Downlink with only the timer, the reserved timer code 1 */
	memcpy(bad, (uint8_t[]){0x40, 0x40, 0x02, 0x04, 0x01}, 5);
	zassert_false(dect_phy_mac_pdu_resource_alloc_ie_decode(bad, 5, false, &decoded));

	/* Encoder rejects fields that do not fit and the repetition 0 */
	ie = (dect_phy_mac_resource_alloc_ie_t){
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL,
		.ul = {.start_subslot = 0, .length = 0},
	};
	zassert_is_null(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes));
	ie.ul.length = 128;
	zassert_is_null(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes));
	ie.ul.length = 1;
	ie.repeat = DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES;
	zassert_is_null(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes));
	ie.repetition = 1;
	zassert_not_null(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes));
	ie.channel_present = true;
	ie.channel = 0x2000;
	zassert_is_null(dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes));
}

ZTEST(harq_client, test_radio_device_status_ie_codec_and_duration_codes)
{
	const uint8_t memory_full_100ms[] = {0x01, (1 << 4) | 1};
	dect_phy_mac_radio_device_status_ie_t ie = {
		.status = DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL,
		.duration = 1,
	};
	dect_phy_mac_radio_device_status_ie_t decoded;
	uint8_t bytes[2];
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	zassert_not_null(sdu);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_ie_encode(&ie, bytes + 1) - bytes - 1,
		      DECT_PHY_MAC_RADIO_DEVICE_STATUS_IE_LEN);
	zassert_equal(bytes[1], memory_full_100ms[1]);
	zassert_true(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 1, &decoded));
	zassert_equal(decoded.status, DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL);
	zassert_equal(decoded.duration, 1);
	zassert_false(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 0, &decoded));
	/* Reserved status flags and durations are rejected */
	bytes[1] = 0;
	zassert_false(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 1, &decoded));
	bytes[1] = (3 << 4) | 1;
	zassert_false(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 1, &decoded));
	bytes[1] = (1 << 4) | 12;
	zassert_false(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 1, &decoded));
	bytes[1] = (1 << 4) | DECT_PHY_MAC_RADIO_DEVICE_STATUS_DURATION_UNKNOWN;
	zassert_true(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 1, &decoded));
	/* The two most significant bits are ignored */
	bytes[1] |= 0xc0;
	zassert_true(dect_phy_mac_pdu_radio_device_status_ie_decode(bytes + 1, 1, &decoded));

	/* The IE in a MAC PDU: one-byte IE type 1 with the payload */
	sdu->message_type = DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE;
	sdu->message.radio_status = ie;
	sdu->mux_header = (dect_phy_mac_mux_header_t) {
		.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE,
		.ie_type = DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE,
		.payload_length = 1,
	};
	sys_dlist_init(&sdus);
	sys_dlist_append(&sdus, &sdu->dnode);
	zassert_equal(dect_phy_mac_pdu_sdus_encode(bytes, &sdus) - bytes, sizeof(bytes));
	zassert_equal(bytes[0], 0xe1);
	zassert_equal(bytes[1], memory_full_100ms[1]);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes, sizeof(bytes), &sdus));
	sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE);
	zassert_equal(sdu->message.radio_status.duration, 1);
	dect_phy_mac_mem_free(sdu);

	/* Table 6.4.3.13-1: 50, 100, 200, 400, 600, 800, 1000, 1500, 2000, 3000, 4000 ms */
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(1), 0);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(50), 0);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(51), 1);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(1000), 6);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(1001), 7);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(4000), 10);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_code(9000), 10);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_ms(10), 4000);
	zassert_equal(dect_phy_mac_pdu_radio_device_status_duration_ms(11), 0);
}

static void status_rx(struct dect_phy_mac_client_association_data *association,
		      uint8_t status, uint8_t duration)
{
	dect_phy_mac_radio_device_status_ie_t ie = {.status = status, .duration = duration};

	dect_phy_mac_client_radio_status_rx(association->target_nbr->short_rd_id, &ie);
}

ZTEST(harq_client, test_memory_full_from_the_ft_holds_new_pdus_until_normal_status)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[100] = {1};
	unsigned int submissions;

	dect_phy_mac_client_harq_association_reset(association);
	status_rx(association, DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL, 3);
	zassert_equal(association->fc_holds, 1);
	zassert_true(client_fc_hold_remaining(association) > 300);
	zassert_true(client_fc_hold_remaining(association) <= 400);
	/* The status in each response extends the hold without counting a new one */
	status_rx(association, DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL, 3);
	zassert_equal(association->fc_holds, 1);

	submissions = dect_phy_api_scheduler_list_item_add_fake.call_count;
	zassert_ok(client_dlc_enqueue(association, data, sizeof(data), true, false));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending, "The PDU is prepared and waits");
	zassert_equal(association->dlc_tx_handle, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, submissions);
	zassert_true(k_work_delayable_remaining_get(&association->dlc_work) > 0);

	status_rx(association, DECT_PHY_MAC_RADIO_DEVICE_STATUS_NORMAL, 0);
	zassert_equal(client_fc_hold_remaining(association), 0);
	zassert_equal(association->fc_holds, 1);
	client_dlc_flush(association);
}

ZTEST(harq_client, test_memory_full_with_unknown_duration_holds_for_a_bounded_time)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	status_rx(association, DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL,
		  DECT_PHY_MAC_RADIO_DEVICE_STATUS_DURATION_UNKNOWN);
	zassert_true(client_fc_hold_remaining(association) > 0);
	zassert_true(client_fc_hold_remaining(association) <= 1000);
	status_rx(association, DECT_PHY_MAC_RADIO_DEVICE_STATUS_NORMAL, 0);
	zassert_equal(client_fc_hold_remaining(association), 0);
}

ZTEST(harq_client, test_status_of_another_ft_does_not_hold_this_parent)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	dect_phy_mac_radio_device_status_ie_t ie = {
		.status = DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL,
		.duration = 3,
	};

	dect_phy_mac_client_radio_status_rx(association->target_nbr->short_rd_id + 1, &ie);
	zassert_equal(client_fc_hold_remaining(association), 0);
	zassert_equal(association->fc_holds, 0);
}

ZTEST(harq_client, test_parent_queue_fill_percent_follows_the_dlc_queue)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[100] = {1};
	uint32_t sdus;

	dect_phy_mac_client_harq_association_reset(association);
	zassert_equal(dect_phy_mac_client_parent_queue_fill_percent(), 0);
	zassert_ok(client_dlc_enqueue(association, data, sizeof(data), true, false));
	zassert_ok(client_dlc_enqueue(association, data, sizeof(data), true, false));
	sdus = 2 * 100U / CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS;
	zassert_true(dect_phy_mac_client_parent_queue_fill_percent() >= sdus);
	client_dlc_flush(association);
	zassert_equal(dect_phy_mac_client_parent_queue_fill_percent(), 0);
}

ZTEST(harq_client, test_network_beacon_decode_optional_fields_and_every_truncation)
{
	uint8_t bytes[] = {0x1f, 0x56, 0x06, 0x81, 0, 0, 3, 0xe8,
			    13, 6, 0x81, 6, 0x83, 6, 0x85, 6, 0x87};
	dect_phy_mac_network_beacon_t beacon;

	zassert_true(dect_phy_mac_pdu_network_beacon_decode(bytes, sizeof(bytes), &beacon));
	zassert_equal(beacon.next_channel, 1665);
	zassert_equal(beacon.current_channel, 1665);
	zassert_equal(beacon.time_to_next, 1000);
	zassert_equal(beacon.channel_count, 3);
	zassert_equal(beacon.channels[2], 1671);
	for (int len = 0; len < sizeof(bytes); len++) {
		zassert_false(dect_phy_mac_pdu_network_beacon_decode(bytes, len, &beacon));
	}
	bytes[0] |= 0x80;
	zassert_false(dect_phy_mac_pdu_network_beacon_decode(bytes, sizeof(bytes), &beacon));
	bytes[0] = 0;
	zassert_true(dect_phy_mac_pdu_network_beacon_decode(bytes, 8, &beacon));
	bytes[1] = 0x76;
	zassert_false(dect_phy_mac_pdu_network_beacon_decode(bytes, 8, &beacon));
	bytes[1] = 0x5b;
	zassert_false(dect_phy_mac_pdu_network_beacon_decode(bytes, 8, &beacon));
}

ZTEST(harq_client, test_network_beacon_encoding_matches_the_figure_and_decodes_back)
{
	/* TS 103 636-4 V2.2.1, Figure 6.4.2.2-1: with all optional fields */
	static const uint8_t expected[] = {0x1f, 0x56, 0x06, 0x81, 0, 0, 0x20, 0x8d,
					   13, 6, 0x81, 6, 0x83, 6, 0x85, 6, 0x87};
	dect_phy_mac_network_beacon_t beacon = {
		.max_power_present = true,
		.power_constraint = true,
		.current_channel_present = true,
		.channel_count = 3,
		.network_period = DECT_PHY_MAC_NW_BEACON_PERIOD_2000MS,
		.cluster_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS,
		.next_channel = 1665,
		.time_to_next = 0x208d,
		.max_power = 13,
		.current_channel = 1665,
		.channels = {1667, 1669, 1671},
	};
	uint8_t bytes[sizeof(expected) + 1] = {0};
	dect_phy_mac_network_beacon_t decoded;

	zassert_equal(dect_phy_mac_pdu_network_beacon_length_get(&beacon), sizeof(expected));
	zassert_equal(dect_phy_mac_pdu_network_beacon_encode(&beacon, bytes),
		      bytes + sizeof(expected));
	zassert_mem_equal(bytes, expected, sizeof(expected));
	zassert_equal(bytes[sizeof(expected)], 0, "Nothing is written after the IE");
	zassert_true(dect_phy_mac_pdu_network_beacon_decode(bytes, sizeof(expected), &decoded));
	zassert_true(decoded.max_power_present && decoded.power_constraint &&
		     decoded.current_channel_present);
	zassert_equal(decoded.channel_count, 3);
	zassert_equal(decoded.network_period, beacon.network_period);
	zassert_equal(decoded.cluster_period, beacon.cluster_period);
	zassert_equal(decoded.next_channel, beacon.next_channel);
	zassert_equal(decoded.time_to_next, beacon.time_to_next);
	zassert_equal(decoded.max_power, 13);
	zassert_equal(decoded.current_channel, 1665);
	zassert_equal(decoded.channels[0], 1667);
	zassert_equal(decoded.channels[2], 1671);

	/* The mandatory octets only */
	beacon.max_power_present = false;
	beacon.power_constraint = false;
	beacon.current_channel_present = false;
	beacon.channel_count = 0;
	zassert_equal(dect_phy_mac_pdu_network_beacon_length_get(&beacon),
		      DECT_PHY_MAC_NETWORK_BEACON_MIN_LEN);
	zassert_equal(dect_phy_mac_pdu_network_beacon_encode(&beacon, bytes),
		      bytes + DECT_PHY_MAC_NETWORK_BEACON_MIN_LEN);
	zassert_equal(bytes[0], 0);
	zassert_true(dect_phy_mac_pdu_network_beacon_decode(
		bytes, DECT_PHY_MAC_NETWORK_BEACON_MIN_LEN, &decoded));
	zassert_equal(decoded.next_channel, 1665);
	zassert_equal(decoded.time_to_next, 0x208d);
}

ZTEST(harq_client, test_mesh_feasible_storage_survives_reload_and_save_failure)
{
	const struct dect_phy_mac_mesh_feasible bound = {
		.network = 0x12345678, .local = 3, .sink = 1, .cost = 2,
	};
	uint8_t wire[13];
	struct dect_phy_mac_mesh_feasible loaded;

	zassert_ok(dect_common_settings_mesh_feasible_set(&bound));
	zassert_str_equal(settings_save_one_fake.arg0_val,
		DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY);
	sys_put_be32(bound.network, wire);
	sys_put_be32(3, wire + 4);
	sys_put_be32(1, wire + 8);
	wire[12] = 2;
	mesh_feasible.cost = UINT8_MAX;
	zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY,
		sizeof(wire), read_device_type, wire));
	zassert_ok(dect_common_settings_mesh_feasible_get(&loaded));
	zassert_equal(loaded.cost, 2);
	zassert_equal(loaded.sink, 1);
	settings_save_one_fake.return_val = -EIO;
	struct dect_phy_mac_mesh_feasible shorter = bound;

	shorter.cost = 1;
	zassert_equal(dect_common_settings_mesh_feasible_set(&shorter), -EIO);
	zassert_ok(dect_common_settings_mesh_feasible_get(&loaded));
	zassert_equal(loaded.cost, 2);
}

ZTEST(harq_client, test_mesh_corrupt_storage_fails_closed_until_explicit_reset)
{
	uint8_t wire[13] = {0};
	struct dect_phy_mac_mesh_feasible loaded;

	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY,
		12, read_device_type, wire), -EINVAL);
	zassert_equal(dect_common_settings_mesh_feasible_get(&loaded), -EBADMSG);
	wire[12] = 1;
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY,
		sizeof(wire), read_device_type, wire), -EINVAL);
	zassert_ok(dect_phy_mac_mesh_reset());
	zassert_ok(dect_common_settings_mesh_feasible_get(&loaded));
	zassert_equal(loaded.sink, 0);
	zassert_equal(loaded.cost, UINT8_MAX);
}

static ssize_t mesh_read_error(void *arg, void *data, size_t len)
{
	return -EIO;
}

static ssize_t mesh_read_short(void *arg, void *data, size_t len)
{
	return len - 1;
}

ZTEST(harq_client, test_mesh_storage_read_errors_and_invalid_writes_fail_closed)
{
	struct dect_phy_mac_mesh_feasible bound = {.sink = 1, .local = 1, .cost = 1};
	struct dect_phy_mac_mesh_feasible loaded;

	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY,
		13, mesh_read_error, NULL), -EIO);
	zassert_equal(dect_common_settings_mesh_feasible_get(&loaded), -EBADMSG);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY,
		13, mesh_read_short, NULL), -EIO);
	zassert_equal(dect_common_settings_mesh_feasible_set(&bound), -EINVAL);
	zassert_equal(settings_save_one_fake.call_count, 0);
	zassert_equal(dect_common_settings_mesh_feasible_get(&loaded), -EBADMSG);
}

ZTEST(harq_client, test_mesh_ordinary_settings_reset_does_not_erase_feasibility)
{
	struct dect_phy_mac_mesh_feasible bound = {
		.network = 0x12345678, .local = 3, .sink = 1, .cost = 2,
	};
	struct dect_phy_mac_mesh_feasible loaded;

	zassert_ok(dect_common_settings_mesh_feasible_set(&bound));
	zassert_ok(dect_common_settings_defaults_set());
	zassert_ok(dect_common_settings_mesh_feasible_get(&loaded));
	zassert_equal(loaded.network, bound.network);
	zassert_equal(loaded.local, bound.local);
	zassert_equal(loaded.sink, bound.sink);
	zassert_equal(loaded.cost, bound.cost);
}

ZTEST(harq_client, test_mesh_start_requires_idle_valid_channels_and_stored_identity)
{
	const uint16_t channel = 1665;

	settings.common.transmitter_id = 3;
	settings.common.band_nbr = 1;
	zassert_equal(dect_phy_mac_mesh_start(NULL, 0), -EINVAL);
	zassert_equal(dect_phy_mac_mesh_start(NULL, 1), -EINVAL);
	zassert_equal(dect_phy_mac_mesh_start(&channel, 5), -EINVAL);
	mesh_feasible.sink = 1;
	mesh_feasible.local = 4;
	mesh_feasible.cost = 2;
	/* A bound of another identity protects nothing: it is cleared and the start goes on */
	zassert_ok(dect_phy_mac_mesh_start(&channel, 1));
	zassert_equal(mesh_feasible.sink, 0);
	zassert_equal(mesh_feasible.cost, UINT8_MAX);
	zassert_equal(mesh.feasible.sink, 0);
	dect_phy_mac_mesh_stop();
	dect_phy_ctrl_ext_command_is_running_fake.return_val = true;
	zassert_equal(dect_phy_mac_mesh_start(&channel, 1), -EBUSY);
	zassert_false(dect_phy_mac_mesh_active());
}

ZTEST(harq_client, test_mesh_opt_in_off_by_default_and_stop_keeps_bound)
{
	dect_phy_mac_route_info_t route;
	const uint16_t channel = 1665;

	zassert_false(dect_phy_mac_mesh_active());
	zassert_false(dect_phy_mac_mesh_route_get(&route));
	settings.common.transmitter_id = 3;
	settings.common.band_nbr = 1;
	zassert_ok(dect_phy_mac_mesh_start(&channel, 1));
	zassert_true(dect_phy_mac_ctrl_is_active());
	zassert_equal(dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_ON), -EBUSY);
	zassert_equal(dect_phy_mac_mesh_reset(), -EBUSY);
	zassert_true(dect_phy_mac_mesh_route_get(&route));
	zassert_equal(route.cost, UINT8_MAX);
	dect_phy_mac_mesh_stop();
	zassert_false(dect_phy_mac_mesh_active());
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 1);
	zassert_equal(settings_save_one_fake.call_count, 0);
}

ZTEST(harq_client, test_mesh_sink_advertises_zero_cost_without_parent_discovery)
{
	dect_phy_mac_route_info_t route;

	settings.common.transmitter_id = 1;
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	zassert_ok(dect_phy_mac_mesh_start(NULL, 0));
	mesh_run();
	zassert_true(dect_phy_mac_mesh_route_get(&route));
	zassert_equal(route.sink, 1);
	zassert_equal(route.cost, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_rx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_mesh_feasibility_rejects_longer_paths_other_sinks_and_own_sink)
{
	const struct dect_phy_mac_mesh_feasible bound = {.sink = 1, .cost = 2};
	dect_phy_mac_route_info_t route = {.sink = 1, .cost = 1};

	settings.common.transmitter_id = 3;
	zassert_true(mesh_route_is_feasible(&route, &bound));
	route.cost = 2;
	zassert_false(mesh_route_is_feasible(&route, &bound));
	route.cost = 0;
	route.sink = 2;
	zassert_false(mesh_route_is_feasible(&route, &bound));
	route.sink = 3;
	zassert_false(mesh_route_is_feasible(&route, &bound));
	route.sink = 1;
	route.cost = UINT8_MAX;
	zassert_false(mesh_route_is_feasible(&route, &bound));
}

ZTEST(harq_client, test_mesh_observation_filters_network_channel_self_and_stale_time)
{
	const dect_phy_mac_route_info_t route = {.sink = 1};

	mesh_test_setup();
	dect_phy_mac_mesh_observe(0, 1, 10, 1665, 1, &route, -140, 0, 0);
	dect_phy_mac_mesh_observe(settings.common.network_id, 3, 10, 1665, 1, &route, -140, 0, 0);
	dect_phy_mac_mesh_observe(settings.common.network_id, 1, 10, 1673, 1, &route, -140, 0, 0);
	zassert_false(mesh.candidates[0].used);
	mesh_test_observe(0, 1, 0);
	zassert_true(mesh.candidates[0].used);
	dect_phy_mac_route_info_t poison = {.sink = 1, .cost = UINT8_MAX};

	dect_phy_mac_mesh_observe(settings.common.network_id, 1, 10, 1665, 0, &poison, -140, 0, 0);
	zassert_equal(mesh.candidates[0].route.cost, 0);
}

ZTEST(harq_client, test_mesh_selects_lowest_cost_and_persists_before_association)
{
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	mesh_test_observe(1, 1, 1);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	zassert_equal(settings_save_one_fake.call_count, 1);
	zassert_equal(mesh.attempting, 1);
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_false(mesh.reachable);
}

static void mesh_quality_boundary_check(bool mesh_enabled)
{
	mesh_test_setup();
	mesh.config_enabled = mesh_enabled;
	mac_min_sensitivity_dbm = -95;
	/* With the advertised 3 dB margin, -92 dBm is accepted, but -92.5 dBm is not. */
	mesh_test_observe_with_quality(0, 1, 0, -185, 1);
	mesh_test_observe_with_quality(1, 1, 1, -184, 1);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	zassert_true(dect_phy_mac_client_association_ongoing());
}

ZTEST(harq_client, test_mesh_selects_only_candidates_meeting_radio_quality)
{
	mesh_quality_boundary_check(true);
}

ZTEST(harq_client, test_star_selects_only_candidates_meeting_radio_quality)
{
	mesh_quality_boundary_check(false);
}

ZTEST(harq_client, test_mesh_unknown_rssi_does_not_hide_usable_candidate)
{
	mesh_test_setup();
	mesh_test_observe_with_quality(0, 1, 0, NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED, 0);
	mesh_test_observe_with_quality(1, 1, 1, -200, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
}

ZTEST(harq_client, test_mesh_radio_quality_dip_preserves_associated_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(0, 1, 0);
	mesh_run();
	mesh_test_observe_with_quality(0, 1, 0, -250, 3);
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_true(dect_phy_mac_mesh_parent_route_usable(1));
	mesh_test_observe_with_quality(0, 1, UINT8_MAX, -250, 3);
	zassert_false(dect_phy_mac_mesh_parent_route_usable(1));
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_mesh_weak_candidate_does_not_extend_sink_hold)
{
	int64_t deadline = k_uptime_get() + MESH_SINK_HOLD_MS;

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh.sink_hold_deadline = deadline;
	mesh_test_observe_with_quality(0, 1, 0, -201, 0);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 0);
	zassert_equal(mesh.sink_hold_deadline, deadline);
}

ZTEST(harq_client, test_mesh_storage_failure_prevents_association_and_rank_change)
{
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	settings_save_one_fake.return_val = -EIO;
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.feasible.cost, UINT8_MAX);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_mesh_poison_retains_parent_and_restores_only_feasible_route)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_mac_route_info_t route;

	mesh_test_setup();
	dect_phy_mac_mesh_application_sequence_set(0);
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_true(dect_phy_mac_mesh_route_get(&route));
	zassert_equal(route.cost, 1);
	/* The advertised ASN is that of the held CDC, not the parent's beacon ASN. */
	zassert_equal(route.application_sequence, 0);
	dect_phy_mac_mesh_application_sequence_set(17);
	zassert_true(dect_phy_mac_mesh_route_get(&route));
	zassert_equal(route.application_sequence, 17);
	dect_phy_mac_mesh_application_sequence_set(0);
	mesh_test_observe(0, 1, UINT8_MAX);
	zassert_true(dect_phy_mac_mesh_route_get(&route));
	zassert_equal(route.cost, UINT8_MAX);
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_false(dect_phy_mac_mesh_parent_route_usable(1));
	zassert_equal(mesh.feasible.cost, 1);
	mesh_test_observe(0, 1, UINT8_MAX);
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_false(dect_phy_mac_mesh_parent_route_usable(1));
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_true(dect_phy_mac_mesh_parent_route_usable(1));
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
	zassert_equal(settings_save_one_fake.call_count, 0);
}

ZTEST(harq_client, test_mesh_finite_infeasible_parent_still_releases_link)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(0, 1, 0);
	mesh_run();
	mesh_test_observe(0, 1, 1);
	zassert_false(dect_phy_mac_mesh_parent_route_usable(1));
	mesh_run();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	zassert_equal(mesh.feasible.cost, 1);
}

ZTEST(harq_client, test_mesh_stale_route_withdraws_without_shortening_beacon_loss_threshold)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	mesh_test_setup();
	mesh.feasible = (struct dect_phy_mac_mesh_feasible) {.sink = 1, .cost = 1};
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_true(mesh.reachable);
	mesh.candidates[0].seen = k_uptime_get() - MESH_CANDIDATE_LIFETIME_MS - 1;
	mesh_run();
	zassert_false(mesh.reachable);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_mesh_discovery_uses_owned_gap_and_stop_retires_queued_scan)
{
	struct dect_phy_mac_radio_status status;

	mesh_test_setup();
	enable_scheduling();
	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_equal(rx_item.sched_config.channel, 1665);
	zassert_equal(rx_item.sched_config.rx.mode, NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS);
	zassert_not_equal(rx_item.sched_config.radio_reservation, 0);
	zassert_equal(rx_item.sched_config.cb_radio_prepare, dect_phy_mac_radio_prepare);
	zassert_equal(rx_item.sched_config.cb_radio_release, dect_phy_mac_radio_release);
	dect_phy_mac_mesh_stop();
	zassert_false(mesh.scan_pending);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
}

ZTEST(harq_client, test_mesh_old_scan_completion_cannot_complete_new_scan)
{
	struct dect_phy_common_op_completed_params completed = {.handle = 700001};

	mesh_test_setup();
	mesh.scan_pending = true;
	mesh.scan_handle = 700002;
	mesh_scan_complete(&completed, 0);
	zassert_false(mesh.scan_done);
	completed.handle++;
	mesh_scan_complete(&completed, 0);
	zassert_true(mesh.scan_done);
}

ZTEST(harq_client, test_mesh_recovery_sweeps_admitted_gap_instead_of_repeating_its_start)
{
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = 1,
		.duration = MS_TO_MODEM_TICKS(1200),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1673,
	};
	dect_phy_mac_radio_token_t token;
	uint64_t previous_phase = 0;
	uint64_t previous_duration = 0;
	bool wrapped = false;

	mesh_test_setup();
	enable_scheduling();
	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	for (int i = 0; i < 16; i++) {
		mesh_run();
		zassert_true(mesh.scan_pending);
		uint64_t start = rx_item.sched_config.frame_time;
		uint64_t phase = start % cluster.period;

		zassert_true(phase >= cluster.start + cluster.duration);
		zassert_true(phase + rx_item.sched_config.duration <= cluster.period);
		zassert_true(start >= dect_app_modem_time_now_fake.return_val +
			MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS));
		if (i) {
			if (previous_phase + previous_duration / 2 +
			    MS_TO_MODEM_TICKS(MESH_SCAN_MIN_MS) <= cluster.period) {
				zassert_equal(phase,
					previous_phase + previous_duration / 2);
			} else {
				zassert_true(phase < previous_phase);
				wrapped = true;
			}
		}
		previous_phase = phase;
		previous_duration = rx_item.sched_config.duration;
		struct dect_phy_common_op_completed_params completed = {
			.handle = rx_item.phy_op_handle,
			.status = NRF_MODEM_DECT_PHY_SUCCESS,
		};

		release_item(&rx_item);
		mesh_scan_complete(&completed, start);
		mesh.scan_ready = k_uptime_get();
		dect_app_modem_time_now_fake.return_val =
			start + previous_duration + MS_TO_MODEM_TICKS(250);
	}
	zassert_true(wrapped);
	zassert_equal(mesh.scans_scheduled, 16);
	zassert_equal(mesh.scans_completed, 15);
	dect_phy_mac_mesh_stop();
	dect_phy_mac_radio_release(token);
}

static void mesh_short_period_recovery_check(uint16_t period_ms)
{
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = MS_TO_MODEM_TICKS(100),
		.duration = MS_TO_MODEM_TICKS(period_ms / 2 + 40),
		.period = MS_TO_MODEM_TICKS(period_ms),
		.channel = 1677,
	};
	dect_phy_mac_radio_token_t token;

	mesh_test_setup();
	enable_scheduling();
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	mesh.scan_phase_valid[0] = true;
	mesh.scan_phase[0] = MS_TO_MODEM_TICKS(200);
	for (int i = 0; i < MESH_GAP_SWEEP_SCANS; i++) {
		mesh_run();
		zassert_true(mesh.scan_pending);
		zassert_true(mesh.scan_duration_ms >= MESH_SCAN_MIN_MS);
		zassert_true(mesh.scan_duration_ms < MESH_SCAN_MS);
		uint64_t phase = (mesh.scan_start + cluster.period - cluster.start) %
			cluster.period;

		zassert_true(phase >= cluster.duration);
		zassert_true(phase + rx_item.sched_config.duration <= cluster.period);
		mesh_finish_scan();
	}
	zassert_equal(mesh.gap_scans, MESH_GAP_SWEEP_SCANS - 1);
	/* Consume the last completion and reach bounded pause recovery. */
	dect_phy_mac_cluster_beacon_pause_fake.return_val = -EIO;
	mesh_run();
	zassert_equal(dect_phy_mac_cluster_beacon_pause_fake.call_count, 1);
	dect_phy_mac_mesh_stop();
	dect_phy_mac_radio_release(token);
}

ZTEST(harq_client, test_mesh_one_second_recovery_escapes_busy_initial_phase)
{
	mesh_short_period_recovery_check(1000);
}

ZTEST(harq_client, test_mesh_half_second_recovery_escapes_busy_initial_phase)
{
	mesh_short_period_recovery_check(500);
}

ZTEST(harq_client, test_mesh_recovery_covers_logged_root_phase_in_cluster_gap_tail)
{
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = 34668479 - MS_TO_MODEM_TICKS(20),
		.duration = MS_TO_MODEM_TICKS(1041),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1673,
	};
	dect_phy_mac_radio_token_t token;
	uint64_t root_phase = 9982680976ULL % cluster.period;
	bool received = false;
	bool shortened = false;

	mesh_test_setup();
	enable_scheduling();
	mesh.scan_phase_valid[0] = true;
	mesh.scan_phase[0] = 1763540ULL * NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ / 1000;
	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	for (int i = 0; i < 10; i++) {
		zassert_ok(mesh_scan_schedule(1665, 0, 0, false));
		uint64_t start = rx_item.sched_config.frame_time;
		uint64_t duration = rx_item.sched_config.duration;
		uint64_t distance = (root_phase + cluster.period - start % cluster.period) %
			cluster.period;
		dect_phy_mac_radio_token_t cookie;

		zassert_ok(dect_phy_mac_radio_prepare(rx_item.sched_config.radio_reservation,
			rx_item.phy_op_handle, start, duration, 1665, &cookie));
		dect_phy_mac_radio_retire(cookie);
		zassert_equal(duration, MS_TO_MODEM_TICKS(mesh.scan_duration_ms));
		zassert_equal(rx_item.sched_config.length_subslots,
			mesh.scan_duration_ms / 10 * DECT_RADIO_FRAME_SUBSLOT_COUNT);
		shortened |= duration < MS_TO_MODEM_TICKS(MESH_SCAN_MS);
		received |= distance < duration;
		release_item(&rx_item);
		dect_app_modem_time_now_fake.return_val =
			start + duration + MS_TO_MODEM_TICKS(250);
		if (received) {
			break;
		}
	}
	zassert_true(shortened, "No shortened tail scan was scheduled");
	zassert_true(received, "Root phase 425.361 ms remained uncovered");
	dect_phy_mac_mesh_stop();
	dect_phy_mac_radio_release(token);
}

ZTEST(harq_client, test_mesh_scan_phase_is_independent_per_channel)
{
	mesh_test_setup();
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	mesh.channels[1] = 1673;
	mesh.channel_count = 2;
	enable_scheduling();
	zassert_ok(mesh_scan_schedule(1665, 0, 0, false));
	uint64_t first_phase = mesh.scan_phase[0];

	zassert_true(mesh.scan_phase_valid[0]);
	zassert_false(mesh.scan_phase_valid[1]);
	release_item(&rx_item);
	zassert_ok(mesh_scan_schedule(1673, 0, 0, false));
	zassert_equal(mesh.scan_phase[0], first_phase);
	zassert_true(mesh.scan_phase_valid[1]);
	uint64_t second_phase = mesh.scan_phase[1];

	release_item(&rx_item);
	zassert_ok(mesh_scan_schedule(1665, 0, 0, false));
	zassert_equal(rx_item.sched_config.frame_time % MS_TO_MODEM_TICKS(MESH_SCAN_PERIOD_MS),
		      first_phase);
	zassert_equal(mesh.scan_phase[1], second_phase);
	zassert_equal(mesh.scans_scheduled, 3);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_scan_counts_only_route_beacons_inside_its_window)
{
	dect_phy_mac_route_info_t route = {.sink = 1, .cost = 0};

	mesh_test_setup();
	enable_scheduling();
	zassert_ok(mesh_scan_schedule(1665, 0, 0, false));
	dect_phy_mac_mesh_observe(settings.common.network_id, 1, 10, 1665,
		mesh.scan_start - 1, &route, -140, 0, 0);
	zassert_equal(mesh.scan_beacons, 0);
	dect_phy_mac_mesh_observe(settings.common.network_id, 1, 10, 1665,
		mesh.scan_start, &route, -140, 0, 0);
	zassert_equal(mesh.scan_beacons, 1);
	dect_phy_mac_mesh_observe(settings.common.network_id, 1, 10, 1665,
		mesh.scan_start + MS_TO_MODEM_TICKS(mesh.scan_duration_ms), &route, -140, 0, 0);
	zassert_equal(mesh.scan_beacons, 1);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_parent_heard_refreshes_only_the_parent_candidate)
{
	int64_t old = k_uptime_get() - 20000;

	mesh_test_setup();
	mesh.enabled = true;
	mesh.parent = 1;
	mesh.candidates[0].used = true;
	mesh.candidates[0].peer = 1;
	mesh.candidates[0].short_id = 10;
	mesh.candidates[0].seen = old;
	mesh.candidates[1].used = true;
	mesh.candidates[1].peer = 2;
	mesh.candidates[1].short_id = 11;
	mesh.candidates[1].seen = old;
	dect_phy_mac_mesh_parent_heard(12);
	zassert_equal(mesh.candidates[0].seen, old, "Another transmitter does not count");
	dect_phy_mac_mesh_parent_heard(11);
	zassert_equal(mesh.candidates[1].seen, old, "Only the parent counts");
	dect_phy_mac_mesh_parent_heard(10);
	zassert_true(mesh.candidates[0].seen > old + 19000);
	zassert_equal(mesh.candidates[1].seen, old);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_root_rediscovered_during_scan_starts_recovery_with_saved_bound)
{
	const struct dect_phy_mac_mesh_feasible bound = {
		.network = 0x12345678, .local = 3, .sink = 1, .cost = 1,
	};

	mesh_test_setup();
	zassert_ok(dect_common_settings_mesh_feasible_set(&bound));
	RESET_FAKE(settings_save_one);
	mesh.feasible = bound;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	enable_scheduling();
	mesh_run();
	zassert_true(mesh.scan_pending);
	neighbors[0].time_rcvd_mdm_ticks = mesh.scan_start;
	mesh_test_observe(0, 1, 0);
	zassert_equal(mesh.scan_beacons, 1);
	struct dect_phy_common_op_completed_params completed = {
		.handle = rx_item.phy_op_handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	release_item(&rx_item);
	mesh_scan_complete(&completed, mesh.scan_start);
	mesh.scan_ready = k_uptime_get();
	dect_app_modem_time_now_fake.return_val = mesh.scan_start +
		MS_TO_MODEM_TICKS(MESH_SCAN_MS + 250);
	mesh_run();
	zassert_false(mesh.scan_pending);
	zassert_equal(mesh.scans_completed, 1);
	zassert_equal(mesh.attempting, 1);
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.feasible.sink, 1);
	zassert_equal(mesh.feasible.cost, 1);
	zassert_equal(settings_save_one_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	zassert_true(dect_phy_mac_cluster_beacon_is_running());
}

ZTEST(harq_client, test_mesh_scan_completion_waits_for_candidate_processing)
{
	mesh_test_setup();
	enable_scheduling();
	mesh_run();
	struct dect_phy_common_op_completed_params completed = {
		.handle = rx_item.phy_op_handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};
	uint32_t scans = mesh.scans_scheduled;

	release_item(&rx_item);
	mesh_scan_complete(&completed, mesh.scan_start);
	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_equal(mesh.scans_completed, 0);
	zassert_equal(mesh.scans_scheduled, scans);
	mesh_test_observe(0, 1, 0);
	mesh.scan_ready = k_uptime_get();
	mesh_run();
	zassert_false(mesh.scan_pending);
	zassert_equal(mesh.scans_completed, 1);
	zassert_equal(mesh.scans_scheduled, scans);
	zassert_equal(mesh.attempting, 1);
}

ZTEST(harq_client, test_mesh_idle_discovery_covers_all_supported_periods_in_one_scan)
{
	static const uint32_t periods[] = {500, 1000, 1500, 2000, 4000};

	mesh_test_setup();
	enable_scheduling();
	mesh.scan_phase_valid[0] = true;
	mesh.scan_phase[0] = MS_TO_MODEM_TICKS(3900);
	zassert_ok(mesh_scan_schedule(1665, 0, 0, false));
	uint64_t start = rx_item.sched_config.frame_time;

	zassert_true(start <= dect_app_modem_time_now_fake.return_val +
		MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS + 200) +
		dect_phy_ctrl_modem_latency_for_next_op_get(false) +
		US_TO_MODEM_TICKS(settings.scheduler.scheduling_delay_us));
	zassert_equal(rx_item.sched_config.duration, MS_TO_MODEM_TICKS(4020));
	zassert_equal(mesh.scan_duration_ms, 4020);
	zassert_equal(rx_item.sched_config.length_subslots,
		      402 * DECT_RADIO_FRAME_SUBSLOT_COUNT);
	for (int i = 0; i < ARRAY_SIZE(periods); i++) {
		uint64_t period = MS_TO_MODEM_TICKS(periods[i]);
		uint64_t phase = start % period;

		for (int j = 0; j < periods[i] / 10; j++) {
			uint64_t point = MS_TO_MODEM_TICKS(j * 10ULL);
			uint64_t distance = (point + period - phase) % period;

			zassert_true(distance < rx_item.sched_config.duration,
				     "Period %u phase %d ms uncovered", periods[i], j * 10);
		}
	}
	release_item(&rx_item);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_missing_scan_completion_fails_closed)
{
	mesh_test_setup();
	mesh.scan_pending = true;
	mesh.scan_handle = 700001;
	mesh.scan_deadline = k_uptime_get() - 1;
	mesh_run();
	zassert_false(mesh.enabled);
	zassert_false(mesh.reachable);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, 1);
}

ZTEST(harq_client, test_mesh_active_keeps_mac_callbacks_after_pt_exchange)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	struct dect_phy_common_op_completed_params completed = {
		.handle = association->harq[0].harq_rx_phy_handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	mesh_test_setup();
	dect_phy_mac_harq_tx_flush(1);
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
	zassert_true(dect_phy_mac_client_association_exists(1));
}

ZTEST(harq_client, test_mesh_recovery_uses_equal_cost_alternative_without_resetting_cluster)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	const struct dect_phy_mac_mesh_feasible bound = {
		.network = 0x12345678, .local = 3, .sink = 1, .cost = 2,
	};
	struct dect_phy_mac_associate_params release = {.target_long_rd_id = 1};

	mesh_test_setup();
	mesh.feasible = bound;
	mesh_test_observe(0, 1, 0);
	mesh_test_observe(1, 1, 1);
	mesh_run();
	zassert_true(mesh.reachable);
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	zassert_ok(dect_phy_mac_client_dissociate(&neighbors[0], &release));
	zassert_false(mesh.reachable);
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED);
	mesh.candidates[0].route.cost = UINT8_MAX;
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	zassert_equal(mesh.feasible.cost, 2);
	zassert_equal(settings_save_one_fake.call_count, 0);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	zassert_true(dect_phy_mac_cluster_beacon_is_running());
}


static void mesh_auto_setup(enum dect_phy_mac_device_type type)
{
	mesh_test_setup();
	mesh.enabled = false;
	mac_device_type = type;
	beacon_stopper_work_data.cause = DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_LMS_RACH;
	enable_scheduling();
}

ZTEST(harq_client, test_mesh_auto_ft_starts_survey_with_persistent_period_and_stops_it)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_FT);
	mac_cluster_beacon_period = 1000;
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	zassert_true(mesh.reachable);
	zassert_true(mesh.auto_cluster_owned);
	zassert_true(mac_data.beacon_start_pending);
	zassert_equal(beacon_starter_work_data.cmd_params.beacon_channel, 0);
	zassert_equal(beacon_starter_work_data.cmd_params.beacon_interval_ms, 1000);
	unsigned int starts = dect_phy_ctrl_ext_command_start_fake.call_count;

	mesh_run();
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, starts);
	dect_phy_mac_mesh_stop();
	zassert_false(mesh.enabled);
	zassert_false(mesh.auto_cluster_owned);
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
	k_work_cancel(&beacon_starter_work_data.work);
	k_work_cancel(&beacon_stopper_work_data.work);
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_false(mac_data.beacon_start_pending);
}

ZTEST(harq_client, test_mesh_auto_ft_without_backend_starts_unreachable_cluster)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_FT);
	mac_backend = DECT_PHY_MAC_BACKEND_OFF;
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	zassert_true(mesh.auto_cluster_owned);
	zassert_false(mesh.reachable);
	zassert_false(mesh.scan_pending);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_pt_discovers_entire_band_without_starting_cluster)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	zassert_true(mesh.auto_band);
	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_equal(mesh.scan_channel, 1657);
	zassert_equal(mesh.scan_duration_ms, 4020);
	zassert_false(mac_data.beacon_start_pending);
	dect_phy_mac_mesh_stop();
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_LMS_RACH);
}

ZTEST(harq_client, test_mesh_target_search_scans_band_through_channel_1677)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_test_observe(0, 1, 0);
	for (uint16_t channel = 1657; channel <= 1677; channel += 2) {
		mesh_run();
		zassert_true(mesh.scan_pending);
		zassert_equal(mesh.scan_channel, channel);
		zassert_equal(mesh.scan_duration_ms, 4020);
		zassert_false(dect_phy_mac_client_association_ongoing());
		if (channel == 1677) {
			mesh_test_observe(1, 1, 1);
			neighbors[1].channel = channel;
			neighbors[1].time_rcvd_mdm_ticks =
				mesh.scan_start + MS_TO_MODEM_TICKS(4000);
			neighbors[1].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
			neighbors[1].ra_ie.repetition = 2;
			neighbors[1].ra_ie.validity = 200;
			dect_phy_mac_route_info_t route = {.sink = 1, .cost = 1};

			dect_phy_mac_mesh_observe(settings.common.network_id,
				neighbors[1].long_rd_id, neighbors[1].short_rd_id,
				channel, neighbors[1].time_rcvd_mdm_ticks, &route, -140, 0, 0);
		}
		mesh_finish_scan();
	}
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	zassert_true(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_retry_stays_on_channel_until_beacons_expire)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_common_settings_mac_nw_join_target_set(2));
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh.band_cursor = 1661;
	mesh_test_observe(1, 1, 1);
	neighbors[1].channel = 1677;
	neighbors[1].time_rcvd_mdm_ticks++;
	dect_phy_mac_route_info_t route = {.sink = 1, .cost = 1};

	dect_phy_mac_mesh_observe(settings.common.network_id, neighbors[1].long_rd_id,
		neighbors[1].short_rd_id, 1677, neighbors[1].time_rcvd_mdm_ticks, &route,
		-140, 0, 0);
	int slot = mesh.candidates[0].peer == 2 ? 0 : 1;

	mesh.candidates[slot].retry_after = k_uptime_get() + MESH_RETRY_MS;
	for (int i = 0; i < 3; i++) {
		mesh_run();
		zassert_equal(mesh.scan_channel, 1677);
		zassert_equal(mesh.band_cursor, 1661);
		zassert_false(dect_phy_mac_client_association_ongoing());
		mesh_finish_scan();
	}
	mesh.candidates[slot].seen = k_uptime_get() - MESH_CANDIDATE_LIFETIME_MS - 1;
	mesh_run();
	zassert_equal(mesh.scan_channel, 1661);
	zassert_equal(mesh.band_cursor, 1663);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_band_cursor_covers_supported_channels_and_changes_phase)
{
	static const uint16_t bands[] = {1, 2, 4, 9, 22};

	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	for (int i = 0; i < ARRAY_SIZE(bands); i++) {
		settings.common.band_nbr = bands[i];
		mesh.band_cursor = 0;
		mesh.band_phase = 100;
		mesh.band_phase_valid = true;
		uint16_t minimum = dect_common_utils_channel_min_on_band(bands[i]);
		uint16_t maximum = dect_common_utils_channel_max_on_band(bands[i]);
		uint16_t first = 0;

		for (uint16_t channel = minimum; channel <= maximum; channel++) {
			if (!dect_common_utils_channel_is_supported(bands[i], channel, true)) {
				continue;
			}
			if (!first) {
				first = channel;
			}
			zassert_equal(mesh_band_channel_next(), channel);
			zassert_equal(mesh.scan_phase[0], 100);
		}
		zassert_equal(mesh_band_channel_next(), first);
		zassert_equal(mesh.scan_phase[0], 100 + MS_TO_MODEM_TICKS(MESH_SCAN_MS / 2));
	}
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_failed_scan_admission_does_not_skip_channel)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	dect_phy_api_scheduler_list_item_alloc_rx_element_fake.custom_fake = NULL;
	mesh_run();
	zassert_false(mesh.scan_pending);
	zassert_equal(mesh.band_cursor, 0);
	enable_scheduling();
	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_equal(mesh.scan_channel, 1657);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_accepts_candidates_anywhere_on_configured_band)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh.channels[0] = 1657;
	mesh_test_observe(0, 1, 0);
	zassert_true(mesh.candidates[0].used);
	zassert_equal(mesh.candidates[0].channel, 1665);
	dect_phy_mac_route_info_t route = {.sink = 1, .cost = 0};

	dect_phy_mac_mesh_observe(settings.common.network_id, 99, 99, 1664, 10, &route, -140, 0, 0);
	zassert_false(mesh.candidates[1].used);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_invalid_band_rejected_before_callbacks)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	settings.common.band_nbr = 99;
	zassert_equal(dect_phy_mac_mesh_start_auto(NULL, 0), -EINVAL);
	zassert_false(mesh.enabled);
	zassert_equal(dect_phy_ctrl_ext_command_start_fake.call_count, 0);
}

ZTEST(harq_client, test_mesh_auto_cluster_failure_retries_after_backoff)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_FT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	k_work_cancel(&beacon_starter_work_data.work);
	dect_phy_mac_ctrl_channel_selected(-ENODATA, 0);
	zassert_false(mac_data.beacon_start_pending);
	mesh_run();
	zassert_false(mac_data.beacon_start_pending);
	mesh.cluster_retry_after = 0;
	mesh_run();
	zassert_true(mac_data.beacon_start_pending);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_stop_cancels_pending_cluster_survey)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_FT);
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 1);
	zassert_true(mac_data.beacon_start_pending);
	dect_phy_mac_mesh_stop();
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_equal(dect_phy_mac_channel_stop_fake.call_count, 1);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 1);
	zassert_false(mac_data.beacon_start_pending);
}

ZTEST(harq_client, test_mesh_auto_parent_loss_keeps_owned_cluster_running)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT_FT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_test_observe(0, 1, 0);
	mesh_run();
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);

	zassert_not_null(association);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	mesh_run();
	zassert_true(mesh.auto_cluster_owned);
	k_work_cancel(&beacon_starter_work_data.work);
	mac_data.beacon_start_pending = false;
	mac_data.beacon_tx_on_going = true;
	dect_phy_mac_cluster_beacon_is_running_fake.return_val = true;
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};

	zassert_ok(dect_phy_mac_ctrl_dissociate(&params));
	mesh_run();
	zassert_true(mesh.auto_cluster_owned);
	zassert_true(mac_data.beacon_tx_on_going);
	zassert_equal(dect_phy_mac_cluster_beacon_tx_stop_fake.call_count, 0);
	dect_phy_mac_mesh_stop();
	mesh_run();
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
}

ZTEST(harq_client, test_mesh_auto_relay_waits_for_parent_then_starts_cluster_and_tears_down_both)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT_FT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	zassert_false(mac_data.beacon_start_pending);
	struct dect_phy_common_op_completed_params completed = {
		.handle = mesh.scan_handle, .status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	release_item(&rx_item);
	mesh_scan_complete(&completed, mesh.scan_start);
	mesh.scan_ready = k_uptime_get();
	mesh_test_observe(0, 1, 0);
	mesh_run();
	zassert_true(dect_phy_mac_client_association_ongoing());
	zassert_equal(mesh.attempting, 1);
	zassert_false(mac_data.beacon_start_pending);
	struct dect_phy_mac_client_association_data *association =
		dect_phy_mac_client_association_data_get(1);

	zassert_not_null(association);
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED;
	mesh_run();
	zassert_true(mesh.reachable);
	zassert_true(mesh.auto_cluster_owned);
	zassert_true(mac_data.beacon_start_pending);
	dect_phy_mac_mesh_stop();
	zassert_false(dect_phy_mac_client_association_exists(1));
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
}

ZTEST(harq_client, test_mesh_auto_explicit_beacon_stop_prevents_automatic_restart)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_FT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	k_work_cancel(&beacon_starter_work_data.work);
	mac_data.beacon_start_pending = false;
	dect_phy_mac_mesh_cluster_stopped(true);
	mesh.cluster_retry_after = 0;
	mesh_run();
	zassert_false(mac_data.beacon_start_pending);
	zassert_false(mesh.auto_cluster_owned);
	dect_phy_mac_mesh_stop();
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_LMS_RACH);
}

ZTEST(harq_client, test_mesh_auto_failure_beacon_stop_allows_automatic_restart)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_FT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh_run();
	k_work_cancel(&beacon_starter_work_data.work);
	mac_data.beacon_start_pending = false;
	dect_phy_mac_mesh_cluster_stopped(false);
	zassert_false(mesh.auto_cluster_stopped);
	zassert_false(mesh.auto_cluster_owned);
	mesh.cluster_retry_after = 0;
	mesh_run();
	zassert_true(mac_data.beacon_start_pending);
	zassert_true(mesh.auto_cluster_owned);
	k_work_cancel(&beacon_starter_work_data.work);
	mac_data.beacon_start_pending = false;
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_stop_while_recovery_paused_does_not_resume_cluster)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT_FT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	mesh.auto_cluster_owned = true;
	mesh.recovery = MESH_RECOVERY_DISCOVERY;
	mesh.recovery_deadline = k_uptime_get() + MESH_RECOVERY_PAUSE_MS;
	dect_phy_mac_mesh_stop();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_equal(dect_phy_mac_cluster_beacon_resume_fake.call_count, 0);
	zassert_equal(beacon_stopper_work_data.cause,
		      DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
}

ZTEST(harq_client, test_mesh_auto_shell_accepts_flag_and_rejects_duplicates)
{
	char command[] = "mesh";
	char start[] = "start";
	char automatic[] = "--auto";
	char *argv[4];

	argv[0] = command;
	argv[1] = start;
	argv[2] = automatic;
	argv[3] = automatic;
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_equal(dect_test_mac_mesh_cmd(ARRAY_SIZE(argv), argv), -EINVAL);
	zassert_false(mesh.enabled);
	zassert_ok(dect_test_mac_mesh_cmd(3, argv));
	zassert_true(mesh.automatic);
	zassert_true(mesh.auto_band);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_auto_shell_explicit_channels_override_band_discovery)
{
	char args[][8] = {"mesh", "start", "-c", "1665", "--auto", "-c", "1673"};
	char *argv[ARRAY_SIZE(args)];

	for (int i = 0; i < ARRAY_SIZE(argv); i++) {
		argv[i] = args[i];
	}
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_test_mac_mesh_cmd(ARRAY_SIZE(argv), argv));
	zassert_true(mesh.automatic);
	zassert_false(mesh.auto_band);
	zassert_equal(mesh.channel_count, 2);
	zassert_equal(mesh.channels[0], 1665);
	zassert_equal(mesh.channels[1], 1673);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_shell_start_stop_and_argument_validation)
{
	char args[][8] = {"mesh", "start", "-c", "1665", "-c", "1673", "garbage", "stop"};
	char *argv[6];

	for (int i = 0; i < ARRAY_SIZE(argv); i++) {
		argv[i] = args[i];
	}
	settings.common.transmitter_id = 3;
	settings.common.band_nbr = 1;
	argv[3] = args[6];
	zassert_equal(dect_test_mac_mesh_cmd(4, argv), -EINVAL);
	zassert_equal(dect_test_mac_mesh_cmd(3, argv), -EINVAL);
	zassert_false(mesh.enabled);
	argv[3] = args[3];
	zassert_ok(dect_test_mac_mesh_cmd(ARRAY_SIZE(argv), argv));
	zassert_equal(mesh.channel_count, 2);
	zassert_equal(mesh.channels[1], 1673);
	argv[1] = args[7];
	zassert_ok(dect_test_mac_mesh_cmd(2, argv));
	zassert_false(mesh.enabled);
}

ZTEST(harq_client, test_mesh_candidate_revalidation_checks_short_id_and_channel)
{
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	neighbors[0].short_rd_id++;
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_equal(settings_save_one_fake.call_count, 0);
}

static int mesh_test_child_ids(uint32_t *ids, int max_count)
{
	zassert_true(max_count > 0);
	ids[0] = 1;
	return 1;
}

ZTEST(harq_client, test_mesh_selects_non_child_even_when_child_advertises_lower_cost)
{
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	mesh_test_observe(1, 1, 1);
	dect_phy_mac_ft_assoc_long_rd_ids_get_fake.custom_fake = mesh_test_child_ids;
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
	zassert_equal(mesh.feasible.cost, 2);
}

ZTEST(harq_client, test_mesh_scan_allocation_and_enqueue_failures_release_reservation)
{
	struct dect_phy_mac_radio_status status;

	mesh_test_setup();
	zassert_equal(mesh_scan_schedule(1665, 0, 0, false), -ENOMEM);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_false(mesh.scan_pending);
	zassert_false(mesh.scan_phase_valid[0]);
	zassert_equal(mesh.scans_scheduled, 0);
	enable_scheduling();
	dect_phy_api_scheduler_list_item_add_fake.custom_fake = NULL;
	dect_phy_api_scheduler_list_item_add_fake.return_val = NULL;
	zassert_equal(mesh_scan_schedule(1665, 0, 0, false), -EBUSY);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
	zassert_false(mesh.scan_pending);
	zassert_false(mesh.scan_phase_valid[0]);
	zassert_equal(mesh.scans_scheduled, 0);
}

ZTEST(harq_client, test_mesh_reboot_restores_bound_and_refuses_descendant_as_parent)
{
	const uint16_t channel = 1665;
	const struct dect_phy_mac_mesh_feasible bound = {
		.network = 0x12345678, .local = 3, .sink = 1, .cost = 2,
	};

	mesh_test_setup();
	mesh.enabled = false;
	zassert_ok(dect_common_settings_mesh_feasible_set(&bound));
	RESET_FAKE(settings_save_one);
	zassert_ok(dect_phy_mac_mesh_start(&channel, 1));
	zassert_equal(mesh.feasible.cost, 2);
	/* A descendant of this RD advertises more than the cost of this RD */
	mesh_test_observe(1, 1, 3);
	enable_scheduling();
	mesh_run();
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_true(mesh.scan_pending);
	zassert_equal(settings_save_one_fake.call_count, 0);
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_reject_timer_survives_beacon_updates_and_candidate_pressure)
{
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	dect_phy_mac_mesh_parent_rejected(1, DECT_PHY_MAC_ASSOCIATION_REJ_TIME_600s);
	int64_t until = mesh.candidates[0].retry_after;

	zassert_true(until >= k_uptime_get() + 599000);
	mesh_test_observe(0, 1, 0);
	zassert_equal(mesh.candidates[0].retry_after, until);
	mesh.candidates[0].seen = k_uptime_get() - MESH_CANDIDATE_LIFETIME_MS - 1;
	mesh_test_observe(1, 1, 1);
	zassert_equal(mesh.candidates[0].peer, 1);
	zassert_equal(mesh.candidates[1].peer, 2);
	enable_scheduling();
	mesh_run();
	zassert_equal(mesh.attempting, 2);
}

ZTEST(harq_client, test_mesh_discovery_cannot_overlap_own_cluster_or_release_submitted_airtime)
{
	struct dect_phy_mac_radio_window cluster = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
		.start = 1,
		.duration = MS_TO_MODEM_TICKS(1200),
		.period = MS_TO_MODEM_TICKS(2000),
		.channel = 1673,
	};
	dect_phy_mac_radio_token_t token;
	dect_phy_mac_radio_token_t cookie;
	struct dect_phy_mac_radio_status status;

	mesh_test_setup();
	enable_scheduling();
	zassert_ok(dect_phy_mac_radio_reserve(&cluster, &token));
	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_true(rx_item.sched_config.frame_time >= cluster.start + cluster.duration);
	zassert_ok(dect_phy_mac_radio_prepare(rx_item.sched_config.radio_reservation,
		rx_item.phy_op_handle, rx_item.sched_config.frame_time,
		rx_item.sched_config.duration, 1665, &cookie));
	dect_phy_mac_mesh_stop();
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 1);
	zassert_equal(status.submitted, 1);
	zassert_true(dect_phy_mac_ctrl_is_active());
	zassert_equal(dect_phy_mac_mesh_reset(), -EBUSY);
	dect_phy_mac_radio_retire(cookie);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.operations, 0);
	dect_phy_mac_radio_release(token);
}

ZTEST(harq_client, test_mesh_stop_cancels_acquisition_but_keeps_established_parent)
{
	mesh_test_setup();
	mesh_test_observe(0, 1, 0);
	enable_scheduling();
	mesh_run();
	zassert_true(dect_phy_mac_client_association_ongoing());
	dect_phy_mac_mesh_stop();
	zassert_false(dect_phy_mac_client_association_ongoing());
	zassert_false(dect_phy_mac_client_association_exists(1));
	struct dect_phy_mac_client_association_data *association = start_attempt(0);

	mesh.enabled = true;
	mesh.attempting = 1;
	dect_phy_mac_mesh_stop();
	zassert_equal(association->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_routing_parent_snapshot_excludes_acquisition_and_removed_links)
{
	uint32_t ids[DECT_PHY_MAC_MAX_NEIGBORS];
	struct dect_phy_mac_client_association_data *association = contention_setup();

	zassert_equal(dect_phy_mac_client_parent_ids_get(ids), 1);
	zassert_equal(ids[0], 1);
	zassert_true(dect_phy_mac_client_parent_matches(1, neighbors[0].short_rd_id));
	zassert_false(dect_phy_mac_client_parent_matches(1, neighbors[0].short_rd_id + 1));
	zassert_false(dect_phy_mac_client_parent_matches(2, neighbors[0].short_rd_id));
	association->state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_WAITING_ASSOCIATION_RESP;
	zassert_equal(dect_phy_mac_client_parent_ids_get(ids), 0);
	zassert_equal(dect_phy_mac_client_routed_tx(1, (const uint8_t *)"x", 1), -ENOENT);
	zassert_equal(dect_phy_mac_client_routed_tx(1, (const uint8_t *)"x",
						  DECT_PHY_MAC_DLC_MAX_SDU_LEN + 1), -EMSGSIZE);
}

ZTEST(harq_client, test_data_packet_size_checks_actual_capacity_without_length_field_wrap)
{
	dect_phy_mac_mux_header_t mux = {.mac_ext = DECT_PHY_MAC_EXT_16BIT_LEN};
	uint16_t overhead = DECT_PHY_MAC_PDU_HEADER_SIZE +
		dect_phy_mac_pdu_mux_header_length_get(&mux) + 1;
	int capacity = dect_common_utils_slots_in_bytes(7, 0);

	zassert_equal(dect_phy_mac_client_data_packet_length_get(capacity - overhead, 0), 7);
	zassert_equal(dect_phy_mac_client_data_packet_length_get(capacity - overhead + 1, 0),
		      -EMSGSIZE);
	zassert_equal(dect_phy_mac_client_data_packet_length_get(DECT_DATA_MAX_LEN, 4),
		      -EMSGSIZE);
	zassert_equal(dect_phy_mac_client_data_packet_length_get(1, 15), -EMSGSIZE);
}

ZTEST(harq_client, test_routed_parent_queues_resource_oversize_for_segmentation)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	uint8_t data[100] = {0};

	neighbors[0].ra_ie.max_rach_length = 1;
	neighbors[0].ra_ie.max_rach_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	zassert_true(dect_phy_mac_client_tx_queue_is_empty(association));
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 1);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue), sizeof(data));
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_segment_is_retained_when_allocation_fails)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];

	dect_phy_mac_client_harq_association_reset(association);
	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_true(association->dlc_pending->dlc_serv_1);
	zassert_equal(association->dlc_pending->dlc_seg_info, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
	zassert_equal(association->dlc_pending->dlc_offset, 0);
	uint16_t remaining = dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue);
	uint16_t fragment_length = association->dlc_pending->dlc_data_length;

	zassert_true(fragment_length > 0);
	zassert_equal(remaining + fragment_length, sizeof(data));
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue), remaining);
	zassert_equal(association->dlc_pending->dlc_offset, 0);
	zassert_equal(association->dlc_pending->dlc_data_length, fragment_length);
	client_dlc_flush(association);
	zassert_is_null(association->dlc_pending);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 0);
}

ZTEST(harq_client, test_parent_segment_prepares_during_current_harq_attempt)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];
	uint32_t tx = association->harq[0].harq_tx_phy_handle;
	uint32_t rx = association->harq[0].harq_rx_phy_handle;

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc_offset, 0);
	zassert_equal(association->dlc_pending->security_epoch, 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue) +
			      association->dlc_pending->dlc_data_length,
		      sizeof(data));
	zassert_equal(association->harq[0].harq_tx_phy_handle, tx);
	zassert_equal(association->harq[0].harq_rx_phy_handle, rx);
	zassert_false(k_work_delayable_is_pending(&association->dlc_work));
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

static uint16_t parent_dlc_capacity_get(struct dect_phy_mac_client_association_data *association)
{
	return client_dlc_capacity(association->target_nbr,
				   dect_phy_mac_link_mcs_get(association->target_long_rd_id,
							     association->tx_mcs));
}

/* An SDU that fills one PDU, so that DLC packing leaves nothing for a second SDU */
static uint16_t full_pdu_sdu_len(struct dect_phy_mac_client_association_data *association)
{
	return parent_dlc_capacity_get(association) - DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD;
}

static struct dect_phy_api_scheduler_list_item pipeline_tx[3];
static struct dect_phy_api_scheduler_list_item pipeline_rx[3];
static uint8_t pipeline_payload[3][DECT_DATA_MAX_LEN];
static unsigned int pipeline_tx_count;
static unsigned int pipeline_rx_count;

static void pipeline_release_all(void)
{
	for (unsigned int i = 0; i < pipeline_tx_count; i++) {
		release_item(&pipeline_tx[i]);
	}
	for (unsigned int i = 0; i < pipeline_rx_count; i++) {
		release_item(&pipeline_rx[i]);
	}
	pipeline_tx_count = 0;
	pipeline_rx_count = 0;
}

static struct dect_phy_api_scheduler_list_item *
pipeline_alloc_tx(struct dect_phy_api_scheduler_list_item_config **config)
{
	zassert_true(pipeline_tx_count < ARRAY_SIZE(pipeline_tx));
	struct dect_phy_api_scheduler_list_item *item = &pipeline_tx[pipeline_tx_count];

	memset(item, 0, sizeof(*item));
	item->sched_config.tx.encoded_payload_pdu = pipeline_payload[pipeline_tx_count++];
	*config = &item->sched_config;
	return item;
}

static struct dect_phy_api_scheduler_list_item *
pipeline_alloc_rx(struct dect_phy_api_scheduler_list_item_config **config)
{
	zassert_true(pipeline_rx_count < ARRAY_SIZE(pipeline_rx));
	struct dect_phy_api_scheduler_list_item *item = &pipeline_rx[pipeline_rx_count++];

	memset(item, 0, sizeof(*item));
	*config = &item->sched_config;
	return item;
}

static struct dect_phy_mac_client_association_data *pipeline_init(uint8_t limit)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();

	/* The PT pipelines complete exchanges only for a one-frame RA repetition */
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 18;
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(96);
	test_rand32_get_fake.return_val = 9;
	dect_phy_mac_client_harq_attempt_retire(association, false, 0);
	dect_phy_mac_harq_tx_flush(1);
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, limit, limit));
	association->harq_tx_limit = limit;
	pipeline_tx_count = 0;
	pipeline_rx_count = 0;
	enable_scheduling();
	dect_phy_api_scheduler_list_item_alloc_tx_element_fake.custom_fake = pipeline_alloc_tx;
	dect_phy_api_scheduler_list_item_alloc_rx_element_fake.custom_fake = pipeline_alloc_rx;
	return association;
}

static struct dect_phy_mac_client_association_data *pipeline_setup(uint8_t limit)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(limit);
	static const uint8_t data[1500];

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	return association;
}

ZTEST(harq_client, test_pipeline_refills_two_consecutive_rach_windows_from_small_sdus)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	static const uint8_t data[DECT_DATA_MAX_LEN];
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t minimum = beacon - MS_TO_MODEM_TICKS(4) +
			   US_TO_MODEM_TICKS(DECT_PHY_MAC_CLIENT_REFILL_SCHEDULING_DELAY_US) +
			   NRF_MODEM_DECT_LBT_PERIOD_MIN;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 18;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;
	zassert_true(dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 1) >=
		     beacon + frame);

	for (int i = 0; i < 3; i++) {
		zassert_ok(dect_phy_mac_client_routed_tx(1, data, full_pdu_sdu_len(association)));
	}
	zassert_equal(pipeline_tx_count, 0);
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);

	zassert_equal(pipeline_tx_count, 2);
	zassert_equal(pipeline_rx_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 2);
	for (int i = 0; i < 2; i++) {
		zassert_true(pipeline_tx[i].sched_config.tx.combined_tx_rx_use);
		zassert_not_equal(pipeline_tx[i].sched_config.radio_reservation, 0);
	}
	zassert_true(pipeline_tx[0].sched_config.frame_time >= minimum);
	zassert_true(pipeline_tx[0].sched_config.frame_time < beacon + frame);
	zassert_true(pipeline_tx[1].sched_config.frame_time >= beacon + frame);
	zassert_true(pipeline_tx[1].sched_config.frame_time < beacon + 2 * frame);
	zassert_true(pipeline_tx[1].sched_config.frame_time >=
		     association->harq[0].harq_timing.rx_end + NRF_MODEM_DECT_LBT_PERIOD_MIN);
	zassert_equal(association->rach_refill.scheduled, 2);
	zassert_equal(association->rach_refill.skipped, 0);
	zassert_equal(association->rach_refill.busy, 1);
	zassert_not_null(association->dlc_pending);
}

ZTEST(harq_client, test_exchange_plan_precomputes_next_rach_window)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	static const uint8_t data[DECT_DATA_MAX_LEN];
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 18;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, full_pdu_sdu_len(association)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);

	zassert_equal(pipeline_tx_count, 1);
	zassert_equal(association->rach_plan_count, 1);
	zassert_equal(association->rach_refill.plan_used, 0);
	zassert_true(association->rach_plan_slots[0].tx_start >= beacon + frame);
	zassert_true(association->rach_plan_slots[0].tx_start < beacon + 2 * frame);

	uint64_t planned = association->rach_plan_slots[0].tx_start;

	for (int i = 0; i < 2; i++) {
		zassert_ok(dect_phy_mac_client_routed_tx(1, data, full_pdu_sdu_len(association)));
	}
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(association->rach_refill.plan_used, 1);
	zassert_equal(pipeline_tx_count, 2);
	zassert_equal(pipeline_tx[1].sched_config.frame_time, planned);
}

ZTEST(harq_client, test_exchange_plan_stale_when_start_no_longer_reachable)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	static const uint8_t data[60];
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 18;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(association->rach_plan_count, 1);

	/* The planned start is no longer reachable after modem time passes it. */
	dect_app_modem_time_now_fake.return_val =
		association->rach_plan_slots[0].tx_start + frame;

	for (int i = 0; i < 2; i++) {
		zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	}
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);

	zassert_equal(association->rach_refill.plan_stale, 1);
	zassert_equal(association->rach_refill.plan_used, 0);
	zassert_equal(pipeline_tx_count, 2);
}

ZTEST(harq_client, test_exchange_plan_skips_expired_head_uses_next)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	static const uint8_t data[DECT_DATA_MAX_LEN];
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t expired_start;
	uint64_t valid_start;
	uint8_t slot_count;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 18;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, full_pdu_sdu_len(association)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(association->rach_plan_count, 1);
	zassert_equal(pipeline_tx_count, 1);

	slot_count = association->rach_plan_slots[0].slot_count;
	valid_start = association->rach_plan_slots[0].tx_start;
	expired_start = valid_start - DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	association->rach_plan_slots[0].tx_start = expired_start;
	association->rach_plan_slots[0].parent_beacon_time = beacon;
	association->rach_plan_slots[1].tx_start = valid_start;
	association->rach_plan_slots[1].slot_count = slot_count;
	association->rach_plan_slots[1].parent_beacon_time = beacon;
	association->rach_plan_count = 2;

	/* Modem time is past the first planned start but before the second. */
	dect_app_modem_time_now_fake.return_val = expired_start + MS_TO_MODEM_TICKS(1);

	for (int i = 0; i < 2; i++) {
		zassert_ok(dect_phy_mac_client_routed_tx(1, data, full_pdu_sdu_len(association)));
	}
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);

	zassert_equal(association->rach_refill.plan_stale, 1);
	zassert_equal(association->rach_refill.plan_used, 1);
	zassert_equal(pipeline_tx_count, 2);
	zassert_equal(pipeline_tx[1].sched_config.frame_time, valid_start);
}

ZTEST(harq_client, test_rach_refill_packs_second_exchange_in_same_ra_window)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	uint32_t skipped = 0;
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t first;
	uint64_t second;
	uint64_t chain;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 2;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;

	first = client_rach_tx_time_select(&neighbors[0], 3, 0, false, &skipped, NULL, NULL, 0,
					   false);
	zassert_not_equal(first, 0);
	chain = first;
	second = client_rach_tx_time_select(&neighbors[0], 3, 0, false, &skipped, NULL, &chain, 3,
					    false);
	zassert_not_equal(second, 0);
	zassert_true(second > client_harq_exchange_rx_end(&neighbors[0], first, 3, false));
	zassert_true(second < first + frame, "packed=%llu first=%llu frame=%llu", second, first,
		     frame);
	zassert_equal(association->rach_refill.packed, 1);
}

ZTEST(harq_client, test_harq_feedback_rx_follows_the_advertised_response_window)
{
	struct dect_phy_mac_nbr_info_list_item *target = &neighbors[0];
	uint64_t tx_start = MS_TO_MODEM_TICKS(100);
	uint64_t long_end;
	uint64_t short_end;

	settings.harq.harq_feedback_rx_subslot_count = 18;

	/* Unknown resource and the default window: configured count */
	memset(&target->ra_ie, 0, sizeof(target->ra_ie));
	target->ra_ie.response_win = 5;
	zassert_equal(client_harq_feedback_subslots(target), 18);
	target->ra_ie.max_rach_length = 8;
	target->ra_ie.dect_delay = 1;
	zassert_equal(client_harq_feedback_subslots(target), 8, "also in the delayed mode");
	target->ra_ie.dect_delay = 0;
	target->ra_ie.response_win = 0;
	zassert_equal(client_harq_feedback_subslots(target), 6, "minimum RX covers the response");
	target->ra_ie.response_win = 15;
	zassert_equal(client_harq_feedback_subslots(target), 18);
	zassert_equal(client_harq_feedback_subslots(NULL), 18);
	long_end = client_harq_exchange_rx_end(target, tx_start, 4, false);

	/* A shorter advertised window ends the exchange earlier, a longer one is capped */
	target->ra_ie.response_win = 5;
	zassert_equal(client_harq_feedback_subslots(target), 8);
	short_end = client_harq_exchange_rx_end(target, tx_start, 4, false);
	zassert_equal(long_end - short_end, 10 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	settings.harq.harq_feedback_rx_subslot_count = 6;
	target->ra_ie.response_win = 15;
	zassert_equal(client_harq_feedback_subslots(target), 6);
}

ZTEST(harq_client, test_short_feedback_rx_is_the_minimum_and_ends_the_exchange_earlier)
{
	struct dect_phy_mac_nbr_info_list_item *target = &neighbors[0];
	uint64_t tx_start = MS_TO_MODEM_TICKS(100);

	settings.harq.harq_feedback_rx_subslot_count = 18;
	memset(&target->ra_ie, 0, sizeof(target->ra_ie));
	target->ra_ie.max_rach_length = 8;
	target->ra_ie.response_win = 8;

	zassert_equal(client_harq_exchange_feedback_subslots(target, false), 11);
	zassert_equal(client_harq_exchange_feedback_subslots(target, true),
		      DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS);
	zassert_equal(client_harq_exchange_rx_end(target, tx_start, 4, false) -
			      client_harq_exchange_rx_end(target, tx_start, 4, true),
		      (11 - DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS) *
			      DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);

	/* A window shorter than the minimum is not made longer */
	target->ra_ie.response_win = 0;
	zassert_equal(client_harq_exchange_feedback_subslots(target, true), 6);
	settings.harq.harq_feedback_rx_subslot_count = 4;
	target->ra_ie.max_rach_length = 0;
	zassert_equal(client_harq_exchange_feedback_subslots(target, true), 4);
}

ZTEST(harq_client, test_short_feedback_rx_packs_second_exchange_into_a_long_response_window)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	bool only_short_packs = false;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	/* The response window 8 of the throughput profile */
	settings.harq.harq_feedback_rx_subslot_count = 11;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;

	/* Increase the RA window until the second exchange of 4 slots fits */
	for (uint8_t length = 14; length <= 40; length++) {
		uint64_t packed[2];

		neighbors[0].ra_ie.length = length;
		for (int short_rx = 0; short_rx < 2; short_rx++) {
			uint32_t skipped = 0;
			uint64_t first = client_rach_tx_time_select(&neighbors[0], 4, 0, false,
								    &skipped, NULL, NULL, 0, false);
			uint64_t chain = first;
			uint64_t second;

			zassert_not_equal(first, 0);
			second = client_rach_tx_time_select(&neighbors[0], 4, 0, false, &skipped,
							    NULL, &chain, 4, short_rx);
			zassert_not_equal(second, 0);
			packed[short_rx] = second < first + frame;
		}
		/* The shorter RX never makes the packing worse */
		zassert_true(packed[1] >= packed[0], "length %u", length);
		if (packed[1] && !packed[0]) {
			only_short_packs = true;
		}
	}
	zassert_true(only_short_packs, "No RA window length packs only with the short RX");
	zassert_not_null(association);
}

static void short_feedback_scenario(unsigned int sdu_count, uint8_t ft_buffer_status,
				    bool expect_short)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	static const uint8_t data[DECT_DATA_MAX_LEN];
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	const struct dect_phy_header_type2_format0_t *header;
	uint32_t subslots;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 5000;
	settings.harq.harq_feedback_rx_subslot_count = 18;
	dect_app_modem_time_now_fake.return_val = beacon - MS_TO_MODEM_TICKS(4);
	test_rand32_get_fake.return_val = 9;
	association->ft_buffer_status = ft_buffer_status;

	for (unsigned int i = 0; i < sdu_count; i++) {
		zassert_ok(dect_phy_mac_client_routed_tx(1, data, full_pdu_sdu_len(association)));
	}
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);

	zassert_true(pipeline_tx_count >= 1);
	header = (const void *)&pipeline_tx[0].sched_config.tx.phy_header;
	zassert_equal(association->harq[header->df_harq_process_number].harq_fb_short,
		      expect_short);
	subslots = (association->harq[header->df_harq_process_number].harq_timing.rx_end -
		    association->harq[header->df_harq_process_number].harq_timing.rx_start) /
		   DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	zassert_equal(subslots, expect_short ? DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS :
					       18);
}

ZTEST(harq_client, test_data_exchange_with_more_queued_data_has_the_short_feedback_rx)
{
	short_feedback_scenario(3, 0, true);
}

ZTEST(harq_client, test_last_queued_data_exchange_has_the_full_feedback_rx)
{
	short_feedback_scenario(1, 0, false);
}

ZTEST(harq_client, test_data_exchange_has_the_full_feedback_rx_when_the_ft_has_data)
{
	short_feedback_scenario(3, 1, false);
}

ZTEST(harq_client, test_rach_refill_defers_when_open_tail_cannot_fit_pdu)
{
	contention_setup();
	uint32_t skipped = 0;
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 1;
	neighbors[0].ra_ie.length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	neighbors[0].ra_ie.length = 14;
	neighbors[0].time_rcvd_mdm_ticks = beacon;
	settings.scheduler.scheduling_delay_us = 0;
	dect_app_modem_time_now_fake.return_val =
		beacon + 13 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	test_rand32_get_fake.return_val = 9;

	uint64_t selected = client_rach_tx_time_select(&neighbors[0], 3, 0, false, &skipped, NULL,
						     NULL, 0, false);

	zassert_equal(skipped, 1, "selected=%llu skipped=%u", selected, skipped);
	zassert_true(selected >= beacon + frame && selected < beacon + 2 * frame);
}

ZTEST(harq_client, test_pipeline_admits_two_complete_transactions_before_feedback)
{
	struct dect_phy_mac_client_association_data *association = pipeline_setup(2);
	const struct dect_phy_header_type2_format0_t *first =
		(const void *)&pipeline_tx[0].sched_config.tx.phy_header;
	const struct dect_phy_header_type2_format0_t *second =
		(const void *)&pipeline_tx[1].sched_config.tx.phy_header;

	zassert_equal(pipeline_tx_count, 2);
	zassert_equal(pipeline_rx_count, 0);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 2);
	zassert_equal(first->df_harq_process_number, 0);
	zassert_equal(second->df_harq_process_number, 1);
	zassert_not_equal(pipeline_tx[0].phy_op_handle, pipeline_tx[1].phy_op_handle);
	zassert_not_equal(association->harq[0].harq_rx_phy_handle,
			  association->harq[1].harq_rx_phy_handle);
	zassert_true(pipeline_tx[1].sched_config.frame_time >=
		     association->harq[0].harq_timing.rx_end);
	for (int i = 0; i < 2; i++) {
		zassert_true(pipeline_tx[i].sched_config.tx.combined_tx_rx_use);
		zassert_equal(pipeline_tx[i].sched_config.tx.combined_rx_op.handle,
			      association->harq[i].harq_rx_phy_handle);
		zassert_not_equal(pipeline_tx[i].sched_config.radio_reservation, 0);
	}
	for (int p = 0; p < 2; p++) {
		zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, p),
			      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	}
	zassert_not_null(association->dlc_pending);
	zassert_true(dect_phy_mac_client_harq_tx_busy(1));
}

ZTEST(harq_client, test_pipeline_one_process_limit_preserves_stop_and_wait)
{
	struct dect_phy_mac_client_association_data *association = pipeline_setup(1);

	/* One process is stop-and-wait: the TX and the feedback RX are scheduled separately. */
	zassert_equal(pipeline_tx_count, 1);
	zassert_equal(pipeline_rx_count, 1);
	zassert_equal(dect_phy_api_scheduler_list_item_add_fake.call_count, 2);
	zassert_false(pipeline_tx[0].sched_config.tx.combined_tx_rx_use);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_not_null(association->dlc_pending);
}

ZTEST(harq_client, test_pipeline_feedback_and_retirement_are_process_local)
{
	struct dect_phy_mac_client_association_data *association = pipeline_setup(2);
	uint32_t first_tx = association->harq[0].harq_tx_phy_handle;
	uint32_t first_rx = association->harq[0].harq_rx_phy_handle;
	uint32_t second_rx = association->harq[1].harq_rx_phy_handle;
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;

	pcc.pcc_status.handle = second_rx;
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.receiver_short_rd_id = settings.common.short_rd_id;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	pcc.short_nw_id = neighbors[0].nw_id_8lsb;
	header->format = DECT_PHY_HEADER_FORMAT_001;
	header->feedback.format1.format = 1;
	header->feedback.format1.harq_process_number0 = 1;
	header->feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_client_harq_pcc_handle(&pcc);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
		      DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, 0),
		      DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
	zassert_equal(association->harq[1].harq_rx_phy_handle, second_rx);
	zassert_true(dect_phy_mac_client_harq_rx_completed(second_rx));
	zassert_equal(association->harq[1].harq_rx_phy_handle, 0);
	zassert_equal(association->harq[0].harq_tx_phy_handle, first_tx);
	zassert_equal(association->harq[0].harq_rx_phy_handle, first_rx);
	zassert_true(dect_phy_mac_client_harq_tx_ongoing());
}

ZTEST(harq_client, test_pipeline_dataless_response_releases_the_process_before_rx_completion)
{
	struct dect_phy_mac_client_association_data *association = pipeline_setup(2);
	uint32_t rx = association->harq[1].harq_rx_phy_handle;
	struct dect_phy_common_op_pcc_rcv_params pcc = {0};
	struct dect_phy_header_type2_format0_t *header = (void *)&pcc.phy_header;
	unsigned int cancellations = nrf_modem_dect_phy_cancel_fake.call_count;

	pcc.pcc_status.handle = rx;
	pcc.pcc_status.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID;
	pcc.pcc_status.phy_type = DECT_PHY_HEADER_TYPE2;
	pcc.receiver_short_rd_id = settings.common.short_rd_id;
	pcc.transmitter_short_rd_id = neighbors[0].short_rd_id;
	pcc.short_nw_id = neighbors[0].nw_id_8lsb;
	header->format = DECT_PHY_HEADER_FORMAT_001;
	header->feedback.format1.format = 1;
	header->feedback.format1.harq_process_number0 = 1;
	header->feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_client_harq_pcc_handle(&pcc);
	/* The RX is cancelled and the process continues with the next exchange at once */
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, cancellations + 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, rx);
	zassert_not_equal(dect_phy_mac_harq_tx_process_state_get(1, 1),
			  DECT_PHY_MAC_HARQ_TX_STATE_RETX);
	zassert_true(association->harq[1].harq_rx_released,
		     "The released RX only waits for its completion");
	zassert_equal(association->harq[1].harq_rx_phy_handle, rx);
	/* A second response of the released RX is not handled again */
	pcc.pcc_status.handle = rx;
	dect_phy_mac_client_harq_pcc_handle(&pcc);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, cancellations + 1);
}

ZTEST(harq_client, test_pipeline_timeout_retries_only_its_immutable_pdu)
{
	struct dect_phy_mac_client_association_data *association = pipeline_setup(2);
	uint8_t saved[DECT_DATA_MAX_LEN];
	uint16_t length = pipeline_tx[0].sched_config.tx.encoded_payload_pdu_size;
	uint32_t old_rx = association->harq[0].harq_rx_phy_handle;
	uint32_t second_tx = association->harq[1].harq_tx_phy_handle;
	uint32_t second_rx = association->harq[1].harq_rx_phy_handle;

	memcpy(saved, pipeline_payload[0], length);
	expire(association);
	zassert_equal(pipeline_tx_count, 3);
	zassert_equal(pipeline_tx[2].sched_config.tx.encoded_payload_pdu_size, length);
	zassert_mem_equal(pipeline_payload[2], saved, length);
	zassert_equal(dect_phy_mac_harq_tx_process_count_get(1, 0), 2);
	zassert_equal(dect_phy_mac_harq_tx_process_count_get(1, 1), 1);
	zassert_equal(association->harq[1].harq_tx_phy_handle, second_tx);
	zassert_equal(association->harq[1].harq_rx_phy_handle, second_rx);
	zassert_true(pipeline_tx[2].sched_config.frame_time >=
		     association->harq[1].harq_timing.rx_end);
	zassert_false(dect_phy_mac_client_harq_rx_completed(old_rx));
}

ZTEST(harq_client, test_pipeline_release_retires_both_processes_before_peer_reuse)
{
	struct dect_phy_mac_client_association_data *association = pipeline_setup(2);
	uint32_t old_rx = association->harq[1].harq_rx_phy_handle;

	dect_phy_mac_client_harq_association_reset(association);
	client_dlc_flush(association);
	for (int p = 0; p < 2; p++) {
		zassert_equal(association->harq[p].harq_tx_phy_handle, 0);
		zassert_equal(association->harq[p].harq_rx_phy_handle, 0);
		zassert_equal(dect_phy_mac_harq_tx_process_state_get(1, p),
			      DECT_PHY_MAC_HARQ_TX_STATE_FREE);
	}
	start_attempt(0);
	zassert_false(dect_phy_mac_client_harq_rx_completed(old_rx));
	dect_phy_mac_client_harq_watchdog_worker(&association->harq[1].harq_watchdog_work.work);
	zassert_equal(dect_phy_mac_harq_tx_state_get(1), DECT_PHY_MAC_HARQ_TX_STATE_BUSY);
}

ZTEST(harq_client, test_pipeline_rx_retains_each_process_duplicate_and_feedback)
{
	struct dect_phy_header_type2_format0_t header = {0};
	dect_phy_feedback_t feedback;

	dect_phy_mac_harq_peer_reset(1);
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	header.df_harq_process_number = 1;
	dect_phy_mac_harq_rx_pcc_handle(100, 1, &header);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle(100, 11));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.harq_process_number0, 1);
	zassert_equal(feedback.format1.transmission_feedback0, 1);
	header.df_harq_process_number = 0;
	dect_phy_mac_harq_rx_pcc_handle(101, 1, &header);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle(101, 10));
	header.df_harq_process_number = 1;
	dect_phy_mac_harq_rx_pcc_handle(102, 1, &header);
	zassert_true(dect_phy_mac_harq_rx_pdc_handle_authenticated(102, 11, true));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.harq_process_number0, 0);
	zassert_equal(feedback.format1.transmission_feedback0, 1);
	zassert_true(dect_phy_mac_harq_rx_feedback_pending(1));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.harq_process_number0, 1);
	zassert_equal(feedback.format1.transmission_feedback0, 1);
	zassert_false(dect_phy_mac_harq_rx_feedback_pending(1));
	dect_phy_mac_harq_rx_pcc_handle(103, 1, &header);
	zassert_false(dect_phy_mac_harq_rx_pdc_handle_authenticated(103, 10, true));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.transmission_feedback0, 0);
	dect_phy_mac_harq_peer_reset(1);
}

ZTEST(harq_client, test_pipeline_rx_resynchronization_preserves_current_pcc_ownership)
{
	struct dect_phy_header_type2_format0_t header = {0};
	dect_phy_feedback_t feedback;

	dect_phy_mac_harq_peer_reset(1);
	zassert_ok(dect_phy_mac_harq_peer_limits_set(1, 2, 2));
	header.df_harq_process_number = 1;
	dect_phy_mac_harq_rx_pcc_handle(100, 1, &header);
	dect_phy_mac_harq_rx_reset(1);
	zassert_true(dect_phy_mac_harq_rx_is_harq(100));
	zassert_false(dect_phy_mac_harq_rx_pdc_handle(100, 11));
	dect_phy_mac_harq_rx_feedback_get(1, &feedback);
	zassert_equal(feedback.format1.format, 1);
	zassert_equal(feedback.format1.harq_process_number0, 1);
	zassert_equal(feedback.format1.transmission_feedback0, 1);
	dect_phy_mac_harq_peer_reset(1);
}

ZTEST(harq_client, test_parent_segment_wakes_on_retirement_not_ack_and_prepares_next)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];
	dect_phy_feedback_t feedback = {0};
	uint32_t rx = association->harq[0].harq_rx_phy_handle;

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	uint16_t offset = association->dlc_pending->dlc_data_length;

	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	enable_scheduling();
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
	zassert_false(k_work_delayable_is_pending(&association->dlc_work));
	unsigned int wakeups = test_work_reschedule_for_queue_fake.call_count;

	zassert_true(dect_phy_mac_client_harq_rx_completed(rx));
	zassert_equal(test_work_reschedule_for_queue_fake.call_count, wakeups + 1);
	zassert_equal(test_work_reschedule_for_queue_fake.arg1_val, &association->dlc_work);
	zassert_equal(test_work_reschedule_for_queue_fake.arg2_val.ticks, K_NO_WAIT.ticks);
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 1);
	zassert_true(dect_phy_mac_client_harq_tx_busy(1));
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc_offset, offset);
	zassert_false(k_work_delayable_is_pending(&association->dlc_work));
}

ZTEST(harq_client, test_parent_prepared_segment_waits_through_harq_timeout_retransmission)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];
	dect_phy_feedback_t feedback = {0};

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	struct dect_phy_mac_rach_tx_params *pending = association->dlc_pending;

	zassert_not_null(pending);
	enable_scheduling();
	expire(association);
	zassert_equal(tx_item.sched_config.tx.encoded_payload_pdu_size, 2);
	zassert_equal(tx_payload[0], 0);
	zassert_equal(tx_payload[1], 0x42);
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(association->dlc_pending, pending);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 1);
	zassert_false(k_work_delayable_is_pending(&association->dlc_work));
	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	unsigned int wakeups = test_work_reschedule_for_queue_fake.call_count;

	expire(association);
	zassert_equal(test_work_reschedule_for_queue_fake.call_count, wakeups + 1);
	zassert_equal(test_work_reschedule_for_queue_fake.arg1_val, &association->dlc_work);
	zassert_equal(test_work_reschedule_for_queue_fake.arg2_val.ticks, K_NO_WAIT.ticks);
	zassert_equal(dect_phy_ctrl_ext_command_stop_fake.call_count, 0);
}

ZTEST(harq_client, test_parent_queued_transaction_precedes_prepared_dlc_and_reply_poll)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];
	struct dect_phy_mac_rach_tx_params params = {.target_long_rd_id = 1};
	dect_phy_feedback_t feedback = {0};

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_equal(dect_phy_mac_client_tx_queue_add(association, &params, false), 1);
	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	enable_scheduling();
	dect_phy_mac_client_harq_occasion_worker(&association->harq_occasion_work.work);
	zassert_equal(association->tx_queue_count, 0);
	zassert_true(dect_phy_mac_client_harq_tx_busy(1));
	zassert_false(k_work_delayable_is_pending(&association->dlc_work));
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	unsigned int wakeups = test_work_reschedule_for_queue_fake.call_count;

	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	zassert_equal(test_work_reschedule_for_queue_fake.call_count, wakeups + 1);
	zassert_equal(test_work_reschedule_for_queue_fake.arg1_val, &association->dlc_work);
	zassert_equal(test_work_reschedule_for_queue_fake.arg2_val.ticks, K_NO_WAIT.ticks);
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 2);
	zassert_equal(association->reply_poll_count,
		      CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT);
}

static struct dect_phy_mac_client_association_data *parent_dlc_non_harq_setup(void)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];
	union nrf_modem_dect_phy_hdr header = {0};

	dect_phy_mac_client_harq_association_reset(association);
	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS + DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		int ret = dect_phy_mac_harq_tx_new(100 + i, data, 1, &header);

		zassert_true(ret == 0 || ret == -ENOMEM);
	}
	zassert_equal(dect_phy_mac_harq_tx_new(1, data, 1, &header), -ENOMEM);
	enable_scheduling();
	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	client_dlc_worker(&association->dlc_work.work);
	zassert_between_inclusive(association->dlc_tx_handle,
				  DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START,
				  DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_END);
	zassert_equal(tx_item.sched_config.cb_op_completed, client_dlc_tx_completed);
	return association;
}

ZTEST(harq_client, test_non_harq_fragment_waits_for_completion_before_next_occasion)
{
	struct dect_phy_mac_client_association_data *association = parent_dlc_non_harq_setup();
	struct dect_phy_mac_rach_tx_params *pending = association->dlc_pending;
	uint16_t remaining = dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue);
	uint16_t offset = pending->dlc_data_length;
	struct dect_phy_common_op_completed_params completed = {
		.handle = association->dlc_tx_handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};
	unsigned int allocations =
		dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count;

	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);
	zassert_true(k_ticks_to_ms_floor64(
			     k_work_delayable_remaining_get(&association->dlc_work)) >= 1900);
	zassert_equal(association->dlc_pending, pending);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count,
		      allocations);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue), remaining);
	client_dlc_tx_completed(&completed, 0);
	zassert_equal(k_work_delayable_remaining_get(&association->dlc_work), 0);
	completed.status = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED;
	client_dlc_tx_completed(&completed, 0);
	zassert_equal(association->dlc_tx_status, NRF_MODEM_DECT_PHY_SUCCESS);
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_equal(association->dlc_tx_handle, completed.handle);
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc_offset, offset);
	zassert_true(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue) < remaining);
	client_dlc_tx_completed(&completed, 0);
	zassert_false(association->dlc_tx_completed);
}

ZTEST(harq_client, test_non_harq_failed_completion_retries_same_fragment_with_new_handle)
{
	struct dect_phy_mac_client_association_data *association = parent_dlc_non_harq_setup();
	struct dect_phy_mac_rach_tx_params *pending = association->dlc_pending;
	uint16_t remaining = dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue);
	struct dect_phy_common_op_completed_params completed = {
		.status = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED,
	};

	for (int i = 0; i < 4; i++) {
		completed.handle = association->dlc_tx_handle;
		client_dlc_tx_completed(&completed, 0);
		client_dlc_worker(&association->dlc_work.work);
		if (i < 3) {
			zassert_equal(association->dlc_pending, pending);
			zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue),
				      remaining);
			client_dlc_worker(&association->dlc_work.work);
			zassert_not_equal(association->dlc_tx_handle, completed.handle);
		}
	}
	zassert_is_null(association->dlc_pending);
	zassert_equal(association->dlc_tx_handle, 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue), 0);
}

ZTEST(harq_client, test_non_harq_missing_completion_cancels_and_flushes_without_handle_reuse)
{
	struct dect_phy_mac_client_association_data *association = parent_dlc_non_harq_setup();
	struct dect_phy_common_op_completed_params completed = {
		.handle = association->dlc_tx_handle,
		.status = NRF_MODEM_DECT_PHY_SUCCESS,
	};
	unsigned int cancellations = nrf_modem_dect_phy_cancel_fake.call_count;

	association->dlc_tx_deadline = k_uptime_get();
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.call_count, cancellations + 1);
	zassert_equal(nrf_modem_dect_phy_cancel_fake.arg0_val, completed.handle);
	zassert_is_null(association->dlc_pending);
	zassert_equal(association->dlc_tx_handle, 0);
	client_dlc_tx_completed(&completed, 0);
	zassert_false(association->dlc_tx_completed);
}

ZTEST(harq_client, test_parent_segment_queues_are_link_local_and_teardown_flushes_one)
{
	struct dect_phy_mac_client_association_data *first = start_attempt(0);
	struct dect_phy_mac_client_association_data *second = start_attempt(1);
	static const uint8_t data[1500];

	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	zassert_ok(dect_phy_mac_client_routed_tx(2, data, sizeof(data)));
	client_dlc_worker(&first->dlc_work.work);
	client_dlc_worker(&second->dlc_work.work);
	zassert_not_null(first->dlc_pending);
	zassert_not_null(second->dlc_pending);
	uint16_t remaining = dect_phy_mac_dlc_tx_queue_byte_count(&second->dlc_queue);

	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&first->dlc_queue), 1);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&second->dlc_queue), 1);
	dect_phy_mac_client_association_abort(first);
	zassert_is_null(first->dlc_pending);
	zassert_not_null(second->dlc_pending);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&first->dlc_queue), 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&second->dlc_queue), 1);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&second->dlc_queue), remaining);
	zassert_equal(second->state, DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_ASSOCIATED);
}

ZTEST(harq_client, test_parent_queue_admission_cannot_outlive_flush_or_association)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[] = {1, 2, 3};
	uint32_t generation = association->dlc_generation;

	client_dlc_flush(association);
	zassert_equal(
		client_dlc_enqueue_wait(association, generation, data, sizeof(data), false, false),
		-ECONNRESET);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 0);
	generation = association->dlc_generation;
	zassert_ok(
		client_dlc_enqueue_wait(association, generation, data, sizeof(data), false, false));
	dect_phy_mac_client_association_abort(association);
	zassert_equal(client_dlc_enqueue_wait(association, association->dlc_generation, data,
					      sizeof(data), false, false),
		      -ECONNRESET);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 0);
}

ZTEST(harq_client, test_client_fragment_length_cannot_exceed_command_buffer)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	struct dect_phy_mac_rach_tx_params params = {
		.target_long_rd_id = 1,
		.dlc_data_length = DECT_DATA_MAX_LEN + 1,
	};

	zassert_equal(dect_phy_mac_client_rach_tx(&neighbors[0], &params), -EMSGSIZE);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 0);
	zassert_equal(dect_phy_api_scheduler_list_item_alloc_tx_element_fake.call_count, 0);
}

static void check_client_segment(bool routed, uint8_t indication)
{
	static const uint8_t bytes[] = {0, 0xff, 0x42, 0x17, 0, 0x90};
	struct dect_phy_mac_rach_tx_params params = {
		.dlc_data_length = sizeof(bytes),
		.dlc_routed = routed,
		.dlc_serv_1 = true,
		.dlc_seg_info = indication,
		.dlc_sequence = DECT_PHY_MAC_DLC_SEQUENCE_MASK,
		.dlc_offset = indication == DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT ? 0 : 47,
	};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	union nrf_modem_dect_phy_hdr header;
	sys_dlist_t sdus = SYS_DLIST_STATIC_INIT(&sdus);
	unsigned int found = 0;

	memcpy(params.tx_data_str, bytes, sizeof(bytes));
	zassert_true(dect_phy_mac_client_data_pdu_encode(&params, 0, 0, 10, &end, &header) >= 0);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + DECT_PHY_MAC_PDU_HEADER_SIZE,
		end - pdu - DECT_PHY_MAC_PDU_HEADER_SIZE, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
		dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(data->dlc_ie_type, routed ?
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING :
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
			zassert_equal(data->seg_info, indication);
			zassert_equal(data->seq_nbr, params.dlc_sequence);
			zassert_equal(data->seg_offset, params.dlc_offset);
			zassert_equal(data->data_length, sizeof(bytes));
			zassert_mem_equal(data->data, bytes, sizeof(bytes));
			found++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 1);
}

ZTEST(harq_client, test_client_encoder_roundtrips_first_and_last_routed_segments)
{
	check_client_segment(true, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
	check_client_segment(true, DECT_PHY_MAC_DLC_SI_LAST_SEGMENT);
}

ZTEST(harq_client, test_client_encoder_roundtrips_plain_middle_segment)
{
	check_client_segment(false, DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT);
}

ZTEST(harq_client, test_client_encoder_roundtrips_two_packed_segments)
{
	static const uint8_t first[] = {1, 2, 3, 4, 5};
	static const uint8_t second[] = {9, 8, 7};
	struct dect_phy_mac_rach_tx_params params = {
		.dlc_data_length = sizeof(first),
		.dlc_serv_1 = true,
		.dlc_routed = true,
		.dlc_seg_info = DECT_PHY_MAC_DLC_SI_LAST_SEGMENT,
		.dlc_sequence = 5,
		.dlc_offset = 600,
		.dlc2_data_length = sizeof(second),
		.dlc2_routed = true,
		.dlc2_seg_info = DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT,
		.dlc2_sequence = 6,
	};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	union nrf_modem_dect_phy_hdr header;
	sys_dlist_t sdus = SYS_DLIST_STATIC_INIT(&sdus);
	unsigned int found = 0;

	memcpy(params.tx_data_str, first, sizeof(first));
	memcpy(params.tx_data_str + sizeof(first), second, sizeof(second));
	zassert_equal(dect_phy_mac_client_tx_params_size(&params),
		      offsetof(struct dect_phy_mac_rach_tx_params, tx_data_str) + sizeof(first) +
			      sizeof(second));
	zassert_true(dect_phy_mac_client_data_pdu_encode(&params, 0, 0, 10, &end, &header) >= 0);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + DECT_PHY_MAC_PDU_HEADER_SIZE,
		end - pdu - DECT_PHY_MAC_PDU_HEADER_SIZE, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
		dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(data->dlc_ie_type,
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING);
			if (found == 0) {
				zassert_equal(data->seg_info, DECT_PHY_MAC_DLC_SI_LAST_SEGMENT);
				zassert_equal(data->seq_nbr, 5);
				zassert_equal(data->seg_offset, 600);
				zassert_equal(data->data_length, sizeof(first));
				zassert_mem_equal(data->data, first, sizeof(first));
			} else {
				zassert_equal(data->seg_info, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
				zassert_equal(data->seq_nbr, 6);
				zassert_equal(data->data_length, sizeof(second));
				zassert_mem_equal(data->data, second, sizeof(second));
			}
			found++;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_equal(found, 2);
}

ZTEST(harq_client, test_client_encoder_rejects_packed_data_without_first_segment)
{
	struct dect_phy_mac_rach_tx_params params = {
		.dlc_serv_1 = true,
		.dlc2_data_length = 4,
	};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	union nrf_modem_dect_phy_hdr header;

	zassert_equal(dect_phy_mac_client_data_pdu_encode(&params, 0, 0, 10, &end, &header),
		      -EINVAL);
}

ZTEST(harq_client, test_parent_dlc_packs_the_next_sdu_into_the_remaining_pdu_space)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t first[100] = {1};
	static const uint8_t second[60] = {2};

	dect_phy_mac_client_harq_association_reset(association);
	zassert_true(parent_dlc_capacity_get(association) >=
		     sizeof(first) + sizeof(second) + 2 * DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD);
	zassert_ok(client_dlc_enqueue(association, first, sizeof(first), true, false));
	zassert_ok(client_dlc_enqueue(association, second, sizeof(second), true, false));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc_data_length, sizeof(first));
	zassert_equal(association->dlc_pending->dlc_seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
	zassert_equal(association->dlc_pending->dlc2_data_length, sizeof(second));
	zassert_equal(association->dlc_pending->dlc2_seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
	zassert_true(association->dlc_pending->dlc2_routed);
	zassert_equal(association->dlc_pending->dlc2_sequence,
		      (association->dlc_pending->dlc_sequence + 1) &
			      DECT_PHY_MAC_DLC_SEQUENCE_MASK);
	zassert_mem_equal(association->dlc_pending->tx_data_str, first, sizeof(first));
	zassert_mem_equal(association->dlc_pending->tx_data_str + sizeof(first), second,
			  sizeof(second));
	zassert_equal(association->dlc_packed, 1);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 0);
	client_dlc_flush(association);
}

ZTEST(harq_client, test_parent_dlc_packing_leaves_a_lone_sdu_alone)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[100] = {1};

	dect_phy_mac_client_harq_association_reset(association);
	zassert_ok(client_dlc_enqueue(association, data, sizeof(data), true, false));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc2_data_length, 0);
	zassert_equal(association->dlc_packed, 0);
	client_dlc_flush(association);
}

ZTEST(harq_client, test_parent_dlc_packing_fills_a_pdu_with_the_start_of_the_next_sdu)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t first[100] = {1};
	static const uint8_t second[200] = {2};
	uint16_t capacity;

	dect_phy_mac_client_harq_association_reset(association);
	capacity = parent_dlc_capacity_get(association);
	zassert_ok(client_dlc_enqueue(association, first, sizeof(first), true, false));
	zassert_ok(client_dlc_enqueue(association, second, sizeof(second), true, false));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc_seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
	/* The second SDU does not fit whole, so its first segment fills the PDU */
	zassert_equal(association->dlc_pending->dlc2_seg_info, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
	zassert_true(association->dlc_pending->dlc2_data_length > 0);
	zassert_true(association->dlc_pending->dlc2_data_length < sizeof(second));
	zassert_true(association->dlc_pending->dlc_data_length +
		     association->dlc_pending->dlc2_data_length +
		     2 * DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD <= capacity);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&association->dlc_queue),
		      sizeof(second) - association->dlc_pending->dlc2_data_length);
	client_dlc_flush(association);
}

ZTEST(harq_client, test_parent_dlc_packs_the_next_sdu_behind_the_last_segment)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t big[300] = {1};
	static const uint8_t next[40] = {2};
	uint16_t head;

	dect_phy_mac_client_harq_association_reset(association);
	zassert_ok(client_dlc_enqueue(association, big, sizeof(big), true, false));
	zassert_ok(client_dlc_enqueue(association, next, sizeof(next), true, false));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	/* The head of the large SDU fills the first PDU, so nothing is packed behind it */
	zassert_equal(association->dlc_pending->dlc_seg_info, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
	zassert_equal(association->dlc_pending->dlc2_data_length, 0);
	head = association->dlc_pending->dlc_data_length;
	dect_phy_mac_mem_free(association->dlc_pending);
	association->dlc_pending = NULL;
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_equal(association->dlc_pending->dlc_seg_info, DECT_PHY_MAC_DLC_SI_LAST_SEGMENT);
	zassert_equal(association->dlc_pending->dlc_offset, head);
	zassert_equal(association->dlc_pending->dlc_data_length, sizeof(big) - head);
	zassert_equal(association->dlc_pending->dlc2_data_length, sizeof(next));
	zassert_equal(association->dlc_pending->dlc2_seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
	zassert_equal(association->dlc_packed, 1);
	client_dlc_flush(association);
}

ZTEST(harq_client, test_backend_auto_defaults_and_explicit_override_follow_device_role)
{
	zassert_equal(dect_common_settings_mac_backend_mode_get(), DECT_PHY_MAC_BACKEND_AUTO);
	zassert_false(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_FT));
	zassert_true(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_OFF));
	zassert_false(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_AUTO));
	zassert_true(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_PT_FT));
	zassert_false(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_ON));
	zassert_true(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_PT));
	zassert_false(dect_common_settings_mac_backend_get());
	zassert_ok(dect_common_settings_defaults_set());
	zassert_equal(dect_common_settings_mac_backend_mode_get(), DECT_PHY_MAC_BACKEND_AUTO);
}

static int save_backend(const char *key, const void *value, size_t length)
{
	zassert_str_equal(key, DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_BACKEND_KEY);
	zassert_equal(length, 1);
	memcpy(&saved_device_type, value, length);
	return 0;
}

ZTEST(harq_client, test_backend_persistence_and_corrupt_storage_handling)
{
	settings_save_one_fake.custom_fake = save_backend;
	for (int mode = DECT_PHY_MAC_BACKEND_OFF; mode <= DECT_PHY_MAC_BACKEND_AUTO; mode++) {
		zassert_ok(dect_common_settings_mac_backend_set(mode));
		mac_backend = DECT_PHY_MAC_BACKEND_AUTO;
		zassert_ok(dect_common_settings_handler(DECT_PHY_SETT_MAC_BACKEND_KEY,
			1, read_device_type, &saved_device_type));
		zassert_equal(dect_common_settings_mac_backend_mode_get(), mode);
	}
	uint8_t invalid = 3;

	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BACKEND_KEY,
		2, read_device_type, &invalid), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BACKEND_KEY,
		1, read_device_type, &invalid), -EINVAL);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BACKEND_KEY,
		1, read_failure, &invalid), -EIO);
	zassert_equal(dect_common_settings_handler(DECT_PHY_SETT_MAC_BACKEND_KEY,
		1, read_short, &invalid), -EIO);
	zassert_equal(dect_common_settings_mac_backend_mode_get(), DECT_PHY_MAC_BACKEND_AUTO);
}

ZTEST(harq_client, test_backend_invalid_save_failure_and_live_change_preserve_setting)
{
	zassert_equal(dect_common_settings_mac_backend_set(3), -EINVAL);
	zassert_equal(settings_save_one_fake.call_count, 0);
	settings_save_one_fake.return_val = -EIO;
	zassert_equal(dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_ON), -EIO);
	zassert_equal(dect_common_settings_mac_backend_mode_get(), DECT_PHY_MAC_BACKEND_AUTO);
	RESET_FAKE(settings_save_one);
	start_attempt(0);
	zassert_equal(dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_OFF), -EBUSY);
	zassert_equal(settings_save_one_fake.call_count, 0);
	zassert_equal(dect_common_settings_mac_backend_mode_get(), DECT_PHY_MAC_BACKEND_AUTO);
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
static const uint8_t client_security_integrity_key[16] = {1, 2, 3};
static const uint8_t client_security_cipher_key[16] = {4, 5, 6};

static void client_security_enable(void)
{
	settings.common.transmitter_id = 7;
	dect_phy_mac_security_configure(
		7, true, client_security_integrity_key, client_security_cipher_key);
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.8.4: a PT puts the HPC of a ciphered beacon of the FT into
 * the Access Token IE of its Association Request, so the test needs such a beacon first.
 */
static void client_beacon_receive(uint32_t ft_id, uint32_t hpc)
{
	const size_t header_len = 8;
	const size_t clear_len = header_len + 7;
	struct dect_phy_commmon_op_pdc_rcv_params params = {
		.data_length = clear_len + 3 + DECT_PHY_MAC_SEC_MIC_SIZE,
		.last_received_pcc_transmitter_short_rd_id = 10,
	};
	struct dect_phy_mac_sec_info info = {
		.iv_type = DECT_PHY_MAC_SEC_ONE_TIME_HPC, .hpc = hpc,
	};
	uint8_t *pdu = params.data;
	uint8_t iv[16];

	pdu[0] = (2 << 4) | DECT_PHY_MAC_HEADER_TYPE_BEACON;
	sys_put_be32(ft_id, pdu + 4);
	pdu[header_len] = 0x50;
	pdu[header_len + 1] = 5;
	zassert_ok(dect_phy_mac_sec_info_encode(pdu + header_len + 2, &info));
	pdu[clear_len] = 0xc2;
	pdu[clear_len + 1] = 0xe0;
	zassert_ok(dect_phy_mac_sec_iv(iv, ft_id, UINT32_MAX, hpc, 0));
	zassert_ok(dect_phy_mac_sec_protect(pdu, params.data_length, clear_len,
					    client_security_integrity_key,
					    client_security_cipher_key, iv));
	zassert_ok(dect_phy_mac_security_rx(&params));
}

static void secured_client_unprotect(uint8_t *pdu, size_t length, int slots, uint8_t mcs)
{
	uint8_t iv[16];
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(pdu[0] & 0xf);

	zassert_equal(length, dect_common_utils_slots_in_bytes(slots, mcs));
	zassert_equal((pdu[0] >> 4) & 3, 2);
	zassert_ok(dect_phy_mac_sec_iv(iv, 7, 1, sys_get_be32(pdu + header_len + 3),
				     sys_get_be16(pdu + 1) & 0xfff));
	zassert_ok(dect_phy_mac_sec_unprotect(
		pdu, length, header_len + 7, client_security_integrity_key,
		client_security_cipher_key, iv));
}

ZTEST(harq_client, test_secured_dlc_preparation_preserves_inflight_bytes_and_sequence)
{
	struct dect_phy_mac_client_association_data *association = contention_setup();
	static const uint8_t data[1500];
	uint8_t protected[DECT_DATA_MAX_LEN];
	dect_phy_feedback_t feedback = {0};

	dect_phy_mac_client_harq_association_reset(association);
	client_security_enable();
	enable_scheduling();
	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	client_dlc_worker(&association->dlc_work.work);
	zassert_not_null(association->dlc_pending);
	zassert_true(association->dlc_pending->dlc_offset > 0);
	zassert_equal(association->dlc_pending->security_epoch, 0);
	uint16_t length = tx_item.sched_config.tx.encoded_payload_pdu_size;
	uint16_t sequence = sys_get_be16(tx_payload + 1) & 0xfff;

	memcpy(protected, tx_payload, length);
	expire(association);
	zassert_equal(tx_item.sched_config.tx.encoded_payload_pdu_size, length);
	zassert_mem_equal(tx_payload, protected, length);
	feedback.format1.format = 1;
	feedback.format1.transmission_feedback0 = 1;
	dect_phy_mac_harq_tx_feedback_handle(1, &feedback);
	zassert_true(
		dect_phy_mac_client_harq_rx_completed(association->harq[0].harq_rx_phy_handle));
	client_dlc_worker(&association->dlc_work.work);
	zassert_equal(sys_get_be16(tx_payload + 1) & 0xfff, (sequence + 1) & 0xfff);
	zassert_true(dect_phy_mac_client_harq_tx_busy(1));
}

ZTEST(harq_client, test_secured_dlc_worker_yields_between_harq_pdus)
{
	struct dect_phy_mac_client_association_data *association = pipeline_init(2);
	static const uint8_t data[1500];

	client_security_enable();
	zassert_ok(dect_phy_mac_client_routed_tx(1, data, sizeof(data)));
	k_work_cancel_delayable(&association->dlc_work);
	client_dlc_worker(&association->dlc_work.work);

	zassert_equal(pipeline_tx_count, 1);
	zassert_is_null(association->dlc_pending);
	zassert_true(client_dlc_has_data(association));
	zassert_false(dect_phy_mac_client_harq_tx_busy(1));

	client_dlc_worker(&association->dlc_work.work);

	zassert_equal(pipeline_tx_count, 2);
	zassert_true(dect_phy_mac_client_harq_tx_busy(1));
}

ZTEST(harq_client, test_secured_rach_refill_uses_security_lead)
{
	uint64_t now = MS_TO_MODEM_TICKS(100);
	uint64_t clear_start;
	uint64_t sec_start;

	settings.scheduler.scheduling_delay_us = 5000;
	dect_app_modem_time_now_fake.return_val = now;
	clear_start = client_rach_tx_earliest_start(0, true);
	zassert_equal(clear_start,
		      now + US_TO_MODEM_TICKS(DECT_PHY_MAC_CLIENT_REFILL_SCHEDULING_DELAY_US) +
			      NRF_MODEM_DECT_LBT_PERIOD_MIN);

	client_security_enable();
	sec_start = client_rach_tx_earliest_start(0, true);
	zassert_equal(sec_start,
		      now + US_TO_MODEM_TICKS(DECT_PHY_MAC_CLIENT_REFILL_SEC_SCHEDULING_DELAY_US) +
			      NRF_MODEM_DECT_LBT_PERIOD_MIN);
}

ZTEST(harq_client, test_secured_data_sizing_and_segmentation)
{
	struct dect_phy_mac_rach_tx_params params = {
		.target_long_rd_id = 1,
		.dlc_data_length = 100,
		.dlc_serv_1 = true,
		.dlc_seg_info = DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT,
		.dlc_sequence = 13,
		.dlc_offset = 100,
	};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	union nrf_modem_dect_phy_hdr phy;
	sys_dlist_t sdus;
	bool found = false;

	memset(params.tx_data_str, 0xab, params.dlc_data_length);
	client_security_enable();
	int slots = dect_phy_mac_client_data_pdu_encode(&params, 0, 0, 10, &end, &phy);

	zassert_true(slots >= 0);
	secured_client_unprotect(pdu, end - pdu, slots, 0);
	sys_dlist_init(&sdus);
	zassert_true(dect_phy_mac_pdu_sdus_decode(pdu + 10, end - pdu - 10 - 5, &sdus));
	while (!sys_dlist_is_empty(&sdus)) {
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);

		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU) {
			zassert_equal(sdu->message.data_sdu.data_length, params.dlc_data_length);
			zassert_equal(sdu->message.data_sdu.seg_offset, params.dlc_offset);
			zassert_mem_equal(sdu->message.data_sdu.data, params.tx_data_str,
					  params.dlc_data_length);
			found = true;
		}
		dect_phy_mac_mem_free(sdu);
	}
	zassert_true(found);
}

ZTEST(harq_client, test_secured_association_keep_alive_and_release)
{
	struct dect_phy_mac_associate_params params = {.target_long_rd_id = 1};
	dect_phy_mac_association_req_t request = {
		.setup_cause = DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT,
		.flow_count = 1,
		.flow_id = DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1,
	};
	struct dect_phy_mac_nbr_info_list_item nbr = {.long_rd_id = 1, .short_rd_id = 10};
	struct dect_phy_mac_client_association_data association = {
		.target_long_rd_id = 1, .target_nbr = &nbr,
	};
	uint8_t pdu[DECT_DATA_MAX_LEN];
	uint8_t *end = pdu;
	union nrf_modem_dect_phy_hdr phy;
	int slots;

	client_security_enable();
	client_beacon_receive(1, 4000);
	slots = dect_phy_mac_client_association_req_pdu_encode(
		&params, 0, 0, 10, &end, &phy, &request, 0);
	zassert_true(slots >= 0);
	zassert_equal(pdu[13] & 0xf, DECT_PHY_MAC_SEC_RESYNC_HPC);
	secured_client_unprotect(pdu, end - pdu, slots, 0);
	zassert_equal(pdu[18] & 0x3f, DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REQ);
	end = pdu;
	slots = dect_phy_mac_client_keep_alive_pdu_encode(&association, &end, &phy);
	zassert_true(slots >= 0);
	secured_client_unprotect(pdu, end - pdu, slots, 0);
	zassert_equal(pdu[18], 0xc2);
	end = pdu;
	slots = dect_phy_mac_client_association_rel_pdu_encode(
		&params, 0, 0, 10, &end, &phy, DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION);
	zassert_true(slots >= 0);
	secured_client_unprotect(pdu, end - pdu, slots, 0);
	zassert_equal(pdu[18] & 0x3f, DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL);
}
#endif

static void parent_beacon_receive(uint64_t time, uint16_t rx_channel, uint16_t next_channel)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv = {
		.rx_channel = rx_channel,
		.last_received_pcc_transmitter_short_rd_id = 10,
		.time = time,
	};
	dect_phy_mac_type_header_t type_header = {.type = DECT_PHY_MAC_HEADER_TYPE_BEACON};
	dect_phy_mac_common_header_t common_header = {
		.type = DECT_PHY_MAC_HEADER_TYPE_BEACON,
		.transmitter_id = 1,
	};
	dect_phy_mac_sdu_t *beacon = dect_phy_mac_sdu_alloc(0);
	dect_phy_mac_sdu_t *rach = dect_phy_mac_sdu_alloc(0);
	sys_dlist_t sdus;
	uint8_t *end;

	zassert_not_null(beacon);
	zassert_not_null(rach);
	beacon->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON,
		.payload_length = next_channel ? 7 : 5,
	};
	beacon->message_type = DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON;
	beacon->message.cluster_beacon = (dect_phy_mac_cluster_beacon_t){
		.tx_pwr_bit = 1,
		.next_channel_bit = next_channel != 0,
		.next_cluster_channel = next_channel,
		.nw_beacon_period = DECT_PHY_MAC_NW_BEACON_PERIOD_50MS,
		.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS,
		.max_phy_tx_power = dect_common_utils_dbm_to_phy_tx_power(19),
	};
	rach->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_RANDOM_ACCESS_RESOURCE_IE,
		.payload_length = 8,
	};
	rach->message_type = DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE;
	rach->message.rach_ie = (dect_phy_mac_random_access_resource_ie_t){
		.sfn_included = true,
		.system_frame_number = 1,
		.length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.length = 14,
		.start_subslot = 12,
		.max_rach_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.max_rach_length = 4,
		.response_win = 15,
		.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES,
		.repetition = 2,
		.cw_min_sig = 1,
		.cw_max_sig = 7,
	};
	sys_dlist_init(&sdus);
	sys_dlist_append(&sdus, &beacon->dnode);
	sys_dlist_append(&sdus, &rach->dnode);
	end = dect_phy_mac_pdu_type_header_encode(&type_header, rcv.data);
	end = dect_phy_mac_pdu_common_header_encode(&common_header, end);
	end = dect_phy_mac_pdu_sdus_encode(end, &sdus);
	rcv.data_length = end - rcv.data;
	zassert_true(dect_phy_mac_handle(&rcv));
}

ZTEST(harq_client, test_parent_beacon_sets_tracking_to_next_period_channel)
{
	parent_beacon_receive(100 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 1667, 0);
	zassert_equal(dect_phy_mac_nbr_bg_scan_parent_channel_set_fake.call_count, 1);
	zassert_equal(dect_phy_mac_nbr_bg_scan_parent_channel_set_fake.arg0_val, 1);
	zassert_equal(dect_phy_mac_nbr_bg_scan_parent_channel_set_fake.arg1_val, 1667);
	zassert_equal(nbrs[0].channel, 1667);

	parent_beacon_receive(300 * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, 1667, 1671);
	zassert_equal(dect_phy_mac_nbr_bg_scan_parent_channel_set_fake.call_count, 2);
	zassert_equal(dect_phy_mac_nbr_bg_scan_parent_channel_set_fake.arg1_val, 1671);
	zassert_equal(nbrs[0].channel, 1667, "The cluster moves after this beacon period");
	zassert_true(nbrs[0].beacon_msg.next_channel_bit);
}


static void nwb_frame(struct dect_phy_commmon_op_pdc_rcv_params *rcv, uint32_t network_id,
		      uint32_t long_rd_id, uint16_t next_channel, uint32_t time_to_next_us,
		      uint64_t time)
{
	memset(rcv, 0, sizeof(*rcv));
	rcv->time = time;
	rcv->rx_channel = 1665;
	rcv->last_received_pcc_transmitter_short_rd_id = 300;
	rcv->last_received_pcc_short_nw_id = network_id & 0xff;
	rcv->data[0] = DECT_PHY_MAC_HEADER_TYPE_BEACON;
	sys_put_be24(network_id >> 8, rcv->data + 1);
	sys_put_be32(long_rd_id, rcv->data + 4);
	/* TS 103 636-4 V2.2.1, Table 6.4.2.2-1: network period 2000 ms (5), cluster period 2000 ms
	 * (6), no optional fields.
	 */
	rcv->data[8] = 0x48;
	rcv->data[9] = 8;
	rcv->data[10] = 0;
	rcv->data[11] = (5 << 4) | 6;
	sys_put_be16(next_channel, rcv->data + 12);
	sys_put_be32(time_to_next_us, rcv->data + 14);
	rcv->data_length = 18;
}

ZTEST(harq_client, test_network_beacon_is_stored_only_for_the_configured_network)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	uint16_t channels[DECT_PHY_MAC_NWB_CHANNELS_MAX];
	uint16_t channel;
	uint64_t time;
	uint32_t peer;

	rd_id_settings();
	/* Another network: not the 24 MSB, and not the 8 LSB that the receive filter passes */
	nwb_frame(&rcv, settings.common.network_id + 0x100, 5, 1673, 1000000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	nwb_frame(&rcv, settings.common.network_id ^ 0x1, 5, 1673, 1000000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_equal(dect_phy_mac_nwb_cluster_channels_get(channels, ARRAY_SIZE(channels),
							    k_uptime_get()), 0);
	zassert_false(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 0, &channel, &time, &peer));

	nwb_frame(&rcv, settings.common.network_id, 5, 1673, 1000000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_equal(dect_phy_mac_nwb_cluster_channels_get(channels, ARRAY_SIZE(channels),
							    k_uptime_get()), 1);
	zassert_equal(channels[0], 1673);
	zassert_true(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 0, &channel, &time, &peer));
	zassert_equal(channel, 1673);
	zassert_equal(peer, 5);
	/* The time to next is relative to the start of the received packet */
	zassert_equal(time, 1000 + US_TO_MODEM_TICKS(1000000ULL));
}

ZTEST(harq_client, test_network_beacon_target_can_be_limited_to_one_rd)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	uint16_t channel;
	uint64_t time;
	uint32_t peer;

	rd_id_settings();
	dect_phy_mac_nwb_clear();
	/* The RD 5 has the earlier Cluster Beacon, as the parent that a PT is not looking for */
	nwb_frame(&rcv, settings.common.network_id, 5, 1681, 100000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	nwb_frame(&rcv, settings.common.network_id, 6, 1691, 900000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));

	zassert_true(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 0, &channel, &time, &peer));
	zassert_equal(peer, 5, "Without a target the earliest Cluster Beacon");
	zassert_true(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 6, &channel, &time, &peer));
	zassert_equal(peer, 6);
	zassert_equal(channel, 1691);
	zassert_false(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 7, &channel, &time, &peer),
		      "No Network Beacon of the target");
}

ZTEST(harq_client, test_scanned_network_beacon_target_is_skipped_until_a_new_beacon)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	uint16_t channel;
	uint64_t time;
	uint32_t peer;

	rd_id_settings();
	dect_phy_mac_nwb_clear();
	nwb_frame(&rcv, settings.common.network_id, 5, 1681, 100000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	nwb_frame(&rcv, settings.common.network_id, 6, 1691, 900000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));

	zassert_true(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 0, &channel, &time, &peer));
	zassert_equal(peer, 5);
	dect_phy_mac_nwb_target_scanned(5);
	zassert_true(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 0, &channel, &time, &peer));
	zassert_equal(peer, 6, "The scanned cluster is passed over");
	zassert_false(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 5, &channel, &time, &peer));

	nwb_frame(&rcv, settings.common.network_id, 5, 1681, 100000, 2000);
	zassert_true(dect_phy_mac_handle(&rcv));
	zassert_true(dect_phy_mac_nwb_target_get(0, k_uptime_get(), 5, &channel, &time, &peer));
	zassert_equal(peer, 5, "A new Network Beacon makes the cluster selectable again");
}

ZTEST(harq_client, test_network_beacon_target_is_the_closest_above_the_sensitivity)
{
	const int64_t now = 1000;
	struct dect_phy_mac_nwb_beacon beacon = {
		.network_id = 0x12345678,
		.channel = 1665,
		.cluster_period_ms = 2000,
		.tx_power_dbm = 10,
	};
	uint16_t channel;
	uint64_t time;
	uint32_t peer;

	dect_phy_mac_nwb_clear();
	mac_min_sensitivity_dbm = -100;
	/* The RD 5 has the earliest Cluster Beacon and 90 dB path loss (-80 dBm at 10 dBm), the
	 * RD 6 the lowest path loss, 80 dB, the RD 7 the highest RSSI (-65 dBm) but with 23 dBm,
	 * and the RD 8 is below the minimum RX sensitivity.
	 */
	beacon.long_rd_id = 5;
	beacon.next_channel = 1681;
	beacon.time_to_next_us = 100000;
	beacon.rssi_2 = -160;
	dect_phy_mac_nwb_observe(&beacon, now);
	beacon.long_rd_id = 6;
	beacon.next_channel = 1691;
	beacon.time_to_next_us = 900000;
	beacon.rssi_2 = -140;
	dect_phy_mac_nwb_observe(&beacon, now);
	beacon.long_rd_id = 7;
	beacon.next_channel = 1693;
	beacon.time_to_next_us = 500000;
	beacon.rssi_2 = -130;
	beacon.tx_power_dbm = 23;
	dect_phy_mac_nwb_observe(&beacon, now);
	beacon.long_rd_id = 8;
	beacon.next_channel = 1697;
	beacon.time_to_next_us = 50000;
	beacon.rssi_2 = -202;
	beacon.tx_power_dbm = 0;
	dect_phy_mac_nwb_observe(&beacon, now);

	zassert_true(dect_phy_mac_nwb_target_get(0, now, 0, &channel, &time, &peer));
	zassert_equal(peer, 6, "The lowest path loss, not the earliest or the highest RSSI");
	zassert_equal(channel, 1691);
	dect_phy_mac_nwb_target_scanned(6);
	zassert_true(dect_phy_mac_nwb_target_get(0, now, 0, &channel, &time, &peer));
	zassert_equal(peer, 7, "88 dB path loss, with the highest RSSI of all");
	dect_phy_mac_nwb_target_scanned(7);
	zassert_true(dect_phy_mac_nwb_target_get(0, now, 0, &channel, &time, &peer));
	zassert_equal(peer, 5, "90 dB path loss");
	dect_phy_mac_nwb_target_scanned(5);
	zassert_false(dect_phy_mac_nwb_target_get(0, now, 0, &channel, &time, &peer),
		      "The RD below the sensitivity is skipped");
	zassert_false(dect_phy_mac_nwb_target_get(0, now, 8, &channel, &time, &peer),
		      "Also when it is the target parent");

	/* The limit is the setting: -101 dBm passes with -105 dBm */
	mac_min_sensitivity_dbm = -105;
	zassert_true(dect_phy_mac_nwb_target_get(0, now, 8, &channel, &time, &peer));
	zassert_equal(peer, 8);
	dect_phy_mac_nwb_clear();
}

ZTEST(harq_client, test_network_beacon_without_a_measured_rssi_is_not_a_target)
{
	struct dect_phy_mac_nwb_beacon beacon = {
		.long_rd_id = 5,
		.next_channel = 1681,
		.cluster_period_ms = 2000,
		.rssi_2 = NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED,
	};
	uint16_t channel;
	uint64_t time;
	uint32_t peer;

	dect_phy_mac_nwb_clear();
	dect_phy_mac_nwb_observe(&beacon, 1000);
	zassert_false(dect_phy_mac_nwb_target_get(0, 1000, 0, &channel, &time, &peer));
	dect_phy_mac_nwb_clear();
}

static void nwb_status_line(const void *context, const char *fmt, ...)
{
	char *out = (char *)context;
	size_t used = strlen(out);
	va_list args;

	va_start(args, fmt);
	vsnprintf(out + used, 1024 - used, fmt, args);
	va_end(args);
	strcat(out, "\n");
}

ZTEST(harq_client, test_network_beacon_status_shows_the_channel_and_the_table)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	static char out[1024];

	rd_id_settings();
	dect_phy_mac_nwb_clear();
	dect_phy_mac_nwb_status_print(nwb_status_line, out, k_uptime_get());
	zassert_not_null(strstr(out, "Channel: "));
	zassert_not_null(strstr(out, "Table: empty"));

	out[0] = '\0';
	nwb_frame(&rcv, settings.common.network_id, 5, 1681, 100000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	dect_phy_mac_nwb_status_print(nwb_status_line, out, k_uptime_get());
	zassert_not_null(strstr(out, "Received: 1"));
	zassert_not_null(strstr(out, "Long RD ID 5 (0x00000005): next cluster channel 1681"));
	zassert_not_null(strstr(out, "Scan tries 0 of"));
	zassert_is_null(strstr(out, "scanned"));

	out[0] = '\0';
	dect_phy_mac_nwb_target_scanned(5);
	dect_phy_mac_nwb_status_print(nwb_status_line, out, k_uptime_get());
	zassert_not_null(strstr(out, ", scanned"));
}

static bool nwb_channel_known(uint16_t channel, int64_t now_ms)
{
	uint16_t channels[DECT_PHY_MAC_NWB_CHANNELS_MAX];
	int count = dect_phy_mac_nwb_cluster_channels_get(channels, ARRAY_SIZE(channels), now_ms);

	for (int i = 0; i < count; i++) {
		if (channels[i] == channel) {
			return true;
		}
	}
	return false;
}

ZTEST(harq_client, test_network_beacon_table_keeps_the_closest_rds)
{
	const int64_t now = 1000;
	struct dect_phy_mac_nwb_beacon beacon = {.cluster_period_ms = 100};

	dect_phy_mac_nwb_clear();
	/* The table has CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_TABLE_SIZE entries (4 here) */
	for (int i = 0; i < 4; i++) {
		beacon.long_rd_id = 10 + i;
		beacon.next_channel = 1001 + i;
		beacon.rssi_2 = -160 + 20 * i;
		dect_phy_mac_nwb_observe(&beacon, now);
	}

	/* A farther RD than all of them is not stored, and an equal one neither */
	beacon.long_rd_id = 20;
	beacon.next_channel = 1101;
	beacon.rssi_2 = -180;
	dect_phy_mac_nwb_observe(&beacon, now);
	beacon.rssi_2 = -160;
	dect_phy_mac_nwb_observe(&beacon, now);
	zassert_false(nwb_channel_known(1101, now));
	zassert_true(nwb_channel_known(1001, now));

	/* A closer RD replaces the farthest one */
	beacon.rssi_2 = -150;
	dect_phy_mac_nwb_observe(&beacon, now);
	zassert_true(nwb_channel_known(1101, now));
	zassert_false(nwb_channel_known(1001, now), "The farthest was replaced");
	zassert_true(nwb_channel_known(1002, now));

	/* The same RD is updated in place, also when it became farther */
	beacon.next_channel = 1102;
	beacon.rssi_2 = -190;
	dect_phy_mac_nwb_observe(&beacon, now);
	zassert_true(nwb_channel_known(1102, now));
	zassert_false(nwb_channel_known(1101, now));

	/* An RD that was not heard lately gives its place to any new RD */
	beacon.long_rd_id = 30;
	beacon.next_channel = 1201;
	beacon.rssi_2 = -200;
	dect_phy_mac_nwb_observe(&beacon, now + 20000);
	zassert_true(nwb_channel_known(1201, now + 20000));
	dect_phy_mac_nwb_clear();
}

ZTEST(harq_client, test_mesh_scans_network_beacon_channel_then_the_announced_cluster_beacon)
{
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	struct dect_phy_mac_nwb_beacon beacon = {
		.long_rd_id = 7,
		.network_id = 0x12345678,
		.channel = 1665,
		.next_channel = 1673,
		.time_to_next_us = 1500000,
		.cluster_period_ms = 2000,
	};

	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	dect_phy_mac_nwb_channel_set(1665);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(100000ULL);
	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_equal(mesh.scan_channel, 1665, "The Network Beacon channel is scanned first");
	zassert_equal(mesh.scan_duration_ms, MESH_SCAN_FULL_MS);
	zassert_equal(mesh.scan_nwb_peer, 0);
	zassert_equal(mesh.band_cursor, 0, "The sweep did not start");
	mesh_finish_scan();

	/* A Network Beacon was heard: the Cluster Beacon at the announced time is scanned */
	beacon.rx_time = dect_app_modem_time_now_fake.return_val - MS_TO_MODEM_TICKS(300);
	dect_phy_mac_nwb_observe(&beacon, k_uptime_get());
	uint64_t announced = beacon.rx_time + US_TO_MODEM_TICKS(1500000ULL);

	mesh_run();
	zassert_true(mesh.scan_pending);
	zassert_equal(mesh.scan_channel, 1673);
	zassert_equal(mesh.scan_nwb_peer, 7);
	zassert_equal(mesh.scan_duration_ms, MESH_NWB_SCAN_MS);
	zassert_equal(mesh.scan_start, announced - MESH_NWB_LEAD_FRAMES * frame);
	zassert_equal(rx_item.sched_config.rx.filter.short_network_id,
		      settings.common.network_id & 0xff);
	mesh_finish_scan();

	/* The Cluster Beacon was not there: once more, then the sweep takes over */
	mesh_run();
	zassert_equal(mesh.scan_channel, 1673);
	zassert_equal(mesh.scan_nwb_peer, 7);
	zassert_true(mesh.scan_start > announced);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1657, "Fallback to the sweep of the band");
	zassert_equal(mesh.scan_nwb_peer, 0);
	mesh_finish_scan();
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_without_network_beacon_falls_back_to_the_sweep)
{
	mesh_auto_setup(DECT_PHY_MAC_DEVICE_TYPE_PT);
	zassert_ok(dect_phy_mac_mesh_start_auto(NULL, 0));
	dect_phy_mac_nwb_channel_set(1665);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(100000ULL);
	mesh_run();
	zassert_equal(mesh.scan_channel, 1665);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1657, "No Network Beacon: the sweep starts");
	zassert_equal(mesh.scan_duration_ms <= MESH_SCAN_FULL_MS, true);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1659);
	mesh_finish_scan();
	/* The Network Beacon channel is tried again after some time */
	mesh.nwb_scan_after = k_uptime_get() - 1;
	mesh_run();
	zassert_equal(mesh.scan_channel, 1665);
	zassert_equal(mesh.scan_duration_ms, MESH_SCAN_FULL_MS);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1661, "The sweep continues where it was");
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_target_recovery_prioritizes_network_beacon_for_60_seconds)
{
	zassert_ok(dect_common_settings_mac_nw_join_target_set(1));
	mesh_recovery_setup();
	mesh.auto_band = true;
	mesh.parent = 1;
	mesh_test_observe(0, 1, 0);
	int64_t before = k_uptime_get();

	dect_phy_mac_mesh_parent_lost(1);
	int64_t after = k_uptime_get();

	zassert_true(mesh.target_nwb_search_until >= before + 60000);
	zassert_true(mesh.target_nwb_search_until <= after + 60000);
	mesh.candidates[0].seen = k_uptime_get() - MESH_CANDIDATE_LIFETIME_MS - 1;
	dect_phy_mac_nwb_channel_set(1657);
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_IDLE);
	zassert_equal(mesh.scan_channel, 1657);
	zassert_true(mesh.last_parent_probe);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.scan_channel, 1657);
	zassert_true(mesh.last_parent_probe);
	dect_phy_mac_mesh_stop();
	dect_phy_mac_radio_release(mesh_recovery_cluster);
}

ZTEST(harq_client, test_mesh_target_recovery_uses_network_beacon_before_parent_probe)
{
	struct dect_phy_mac_nwb_beacon beacon = {
		.long_rd_id = 2,
		.network_id = 0x12345678,
		.channel = 1657,
		.next_channel = 1671,
		.time_to_next_us = 1500000,
		.cluster_period_ms = 2000,
		.rssi_2 = -120,
	};

	zassert_ok(dect_common_settings_mac_nw_join_target_set(1));
	mesh_recovery_setup();
	mesh.auto_band = true;
	mesh.parent = 1;
	mesh_test_observe(0, 1, 0);
	dect_phy_mac_mesh_parent_lost(1);
	mesh.candidates[0].seen = k_uptime_get() - MESH_CANDIDATE_LIFETIME_MS - 1;
	dect_phy_mac_nwb_channel_set(1657);
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_DISCOVERY);
	zassert_equal(mesh.scan_channel, 1657);
	zassert_equal(mesh.scan_duration_ms, MESH_SCAN_FULL_MS);
	zassert_true(mesh.last_parent_probe);
	mesh_finish_scan();

	beacon.rx_time = dect_app_modem_time_now_fake.return_val - MS_TO_MODEM_TICKS(300);
	dect_phy_mac_nwb_observe(&beacon, k_uptime_get());
	beacon.long_rd_id = 1;
	beacon.next_channel = 1669;
	beacon.rssi_2 = -140;
	dect_phy_mac_nwb_observe(&beacon, k_uptime_get());
	mesh_run();
	zassert_equal(mesh.scan_channel, 1669);
	zassert_equal(mesh.scan_nwb_peer, 1);
	zassert_equal(mesh.scan_duration_ms, MESH_NWB_SCAN_MS);
	zassert_true(mesh.last_parent_probe);
	mesh_finish_scan();

	mesh.target_nwb_search_until = k_uptime_get() - 1;
	mesh_run();
	zassert_equal(mesh.scan_channel, 1665);
	zassert_false(mesh.last_parent_probe);
	mesh_test_observe(1, 1, 1);
	mesh_finish_scan();
	mesh_run();
	zassert_equal(mesh.attempting, 0, "Other parents remain excluded");
	dect_phy_mac_mesh_stop();
}

ZTEST(harq_client, test_mesh_paused_target_recovery_uses_announced_channel_after_priority)
{
	struct dect_phy_mac_nwb_beacon beacon = {
		.long_rd_id = 1,
		.network_id = 0x12345678,
		.channel = 1657,
		.next_channel = 1669,
		.time_to_next_us = 1500000,
		.cluster_period_ms = 2000,
		.rssi_2 = -140,
	};

	zassert_ok(dect_common_settings_mac_nw_join_target_set(1));
	mesh_recovery_setup();
	mesh.auto_band = true;
	dect_phy_mac_nwb_channel_set(1657);
	beacon.rx_time = dect_app_modem_time_now_fake.return_val;
	dect_phy_mac_nwb_observe(&beacon, k_uptime_get());
	mesh.gap_scans = MESH_GAP_SWEEP_SCANS;
	mesh_run();
	zassert_equal(mesh.recovery, MESH_RECOVERY_DISCOVERY);
	zassert_equal(mesh.scan_channel, 1669);
	zassert_equal(mesh.scan_nwb_peer, 1);
	zassert_equal(mesh.scan_duration_ms, MESH_NWB_SCAN_MS);
	dect_phy_mac_mesh_stop();
}

static uint16_t survey_excluded[DECT_PHY_MAC_CHANNEL_EXCLUDED_MAX];

static int channel_start_capture(uint16_t band, const uint16_t *excluded, int count,
				 uint32_t dwell_ms, void (*completed)(int, uint16_t))
{
	memcpy(survey_excluded, excluded, count * sizeof(*excluded));
	return 0;
}

ZTEST(harq_client, test_cluster_start_listens_on_network_beacon_channel_before_the_survey)
{
	struct dect_phy_commmon_op_pdc_rcv_params rcv;
	struct dect_phy_common_op_completed_params done;

	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	settings.common.network_id = 0x12345678;
	settings.common.band_nbr = 1;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	dect_phy_mac_channel_start_fake.custom_fake = channel_start_capture;
	enable_scheduling();
	dect_phy_mac_nwb_channel_set(1657);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(10000);
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	beacon_starter_work_data.cmd_params.beacon_interval_ms = 500;
	beacon_starter_work_data.nwb_listened = false;
	beacon_starter_work_data.guard_fallback = false;
	mac_data.beacon_start_pending = true;

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 0, "Listen first");
	zassert_equal(rx_item.sched_config.channel, 1657);
	zassert_equal(rx_item.sched_config.duration, MS_TO_MODEM_TICKS(NWB_LISTEN_MS));
	zassert_equal(rx_item.sched_config.rx.filter.short_network_id,
		      settings.common.network_id & 0xff, "Only the configured network");
	zassert_equal(atomic_get(&nwb_listen_handle), rx_item.phy_op_handle);

	/* The Network Beacons of this network tell the cluster channels, and others are not used */
	nwb_frame(&rcv, settings.common.network_id, 5, 1673, 1000000, 1000);
	zassert_true(dect_phy_mac_handle(&rcv));
	nwb_frame(&rcv, settings.common.network_id, 6, 1677, 1000000, 1000);
	rcv.data[10] = 0x04;
	sys_put_be16(1669, rcv.data + 18);
	rcv.data_length = 20;
	rcv.data[9] = 10;
	zassert_true(dect_phy_mac_handle(&rcv));
	done = (struct dect_phy_common_op_completed_params){
		.handle = rx_item.phy_op_handle, .status = NRF_MODEM_DECT_PHY_SUCCESS,
	};
	release_item(&rx_item);
	nwb_listen_complete(&done, 0);
	zassert_equal(atomic_get(&nwb_listen_handle), 0);
	zassert_true(beacon_starter_work_data.nwb_listened);

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 1);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 8,
		      "Next channels 1673 and 1677, the current channel 1669 and the Network "
		      "Beacon channel, and the channels next to them");
	zassert_false(beacon_starter_work_data.nwb_listened, "Ready for the next start");
	const uint16_t expected[] = {1673, 1677, 1669, 1657, 1671, 1675, 1667, 1659};

	for (int i = 0; i < ARRAY_SIZE(expected); i++) {
		bool found = false;

		for (int j = 0; j < 8; j++) {
			found |= survey_excluded[j] == expected[i];
		}
		zassert_true(found, "Channel %u is left out", expected[i]);
	}
	mac_data.beacon_start_pending = false;
}

ZTEST(harq_client, test_cluster_survey_leaves_out_the_network_beacon_channel_with_a_fallback)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	settings.common.band_nbr = 1;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	dect_phy_mac_channel_start_fake.custom_fake = channel_start_capture;
	enable_scheduling();
	dect_phy_mac_nwb_channel_set(1657);
	dect_phy_mac_nwb_clear();
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	beacon_starter_work_data.cmd_params.beacon_interval_ms = 500;
	beacon_starter_work_data.nwb_listened = true;
	beacon_starter_work_data.nwb_fallback = false;
	beacon_starter_work_data.guard_fallback = false;
	mac_data.beacon_start_pending = true;

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 1);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 2);
	zassert_equal(survey_excluded[0], 1657, "The Network Beacon channel is left out");
	zassert_equal(survey_excluded[1], 1659, "The channel next to it is left out");
	zassert_true(beacon_starter_work_data.nwb_avoided);
	zassert_true(beacon_starter_work_data.guard_avoided);

	/* No other channel is usable: the survey runs again and may use the channel next to it */
	dect_phy_mac_ctrl_channel_selected(-ENODATA, 0);
	zassert_false(beacon_starter_work_data.guard_avoided);
	zassert_true(beacon_starter_work_data.guard_fallback);
	zassert_true(beacon_starter_work_data.nwb_avoided, "The channel itself is still left out");
	zassert_true(mac_data.beacon_start_pending, "The start goes on");
	zassert_true(beacon_starter_work_data.nwb_listened, "No second listen");

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 2);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 1);
	zassert_equal(survey_excluded[0], 1657);
	zassert_false(beacon_starter_work_data.guard_avoided);

	/* Still no channel: the survey runs again and may use the Network Beacon channel */
	dect_phy_mac_ctrl_channel_selected(-ENODATA, 0);
	zassert_false(beacon_starter_work_data.nwb_avoided);
	zassert_true(beacon_starter_work_data.nwb_fallback);
	zassert_true(mac_data.beacon_start_pending, "The start goes on");

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.call_count, 3);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 0, "Only the channels next to "
		      "the Network Beacon channel were left out, and they are allowed");
	zassert_false(beacon_starter_work_data.nwb_avoided);

	/* A failure of the last survey ends the start */
	dect_phy_mac_ctrl_channel_selected(-ENODATA, 0);
	zassert_false(mac_data.beacon_start_pending);
	beacon_starter_work_data.nwb_fallback = false;
	beacon_starter_work_data.guard_fallback = false;
}

ZTEST(harq_client, test_cluster_survey_has_no_exclusion_for_a_network_beacon_on_the_cluster_channel)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	settings.common.band_nbr = 1;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	dect_phy_mac_channel_start_fake.custom_fake = channel_start_capture;
	enable_scheduling();
	dect_phy_mac_nwb_channel_set(0);
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	beacon_starter_work_data.cmd_params.beacon_interval_ms = 500;
	beacon_starter_work_data.nwb_listened = false;
	beacon_starter_work_data.nwb_fallback = false;
	beacon_starter_work_data.guard_fallback = false;
	mac_data.beacon_start_pending = true;

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 0,
		      "The cluster channel as Network Beacon channel is not a fixed channel");
	zassert_false(beacon_starter_work_data.nwb_avoided);
	zassert_false(beacon_starter_work_data.guard_avoided);
	mac_data.beacon_start_pending = false;
}

ZTEST(harq_client, test_cluster_survey_adds_guard_channels_on_band_2)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	settings.common.band_nbr = 2;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	dect_phy_mac_channel_start_fake.custom_fake = channel_start_capture;
	enable_scheduling();
	dect_phy_mac_nwb_channel_set(1680);
	dect_phy_mac_nwb_clear();
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	beacon_starter_work_data.cmd_params.beacon_interval_ms = 500;
	beacon_starter_work_data.nwb_listened = true;
	beacon_starter_work_data.nwb_fallback = false;
	beacon_starter_work_data.guard_fallback = false;
	mac_data.beacon_start_pending = true;

	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 3,
		      "Network Beacon channel 1680 plus overlapping 1681 and adjacent 1682");
	zassert_equal(survey_excluded[0], 1680);
	zassert_equal(survey_excluded[1], 1681);
	zassert_equal(survey_excluded[2], 1682);
	zassert_true(beacon_starter_work_data.nwb_avoided);
	zassert_true(beacon_starter_work_data.guard_avoided);

	/* Fallback drops the guard channels while keeping the Network Beacon channel excluded */
	dect_phy_mac_ctrl_channel_selected(-ENODATA, 0);
	zassert_false(beacon_starter_work_data.guard_avoided);
	zassert_true(beacon_starter_work_data.guard_fallback);
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_equal(dect_phy_mac_channel_start_fake.arg2_val, 1);
	zassert_equal(survey_excluded[0], 1680);

	mac_data.beacon_start_pending = false;
	beacon_starter_work_data.nwb_fallback = false;
	beacon_starter_work_data.guard_fallback = false;
	dect_phy_mac_nwb_channel_set(UINT16_MAX);
}

ZTEST(harq_client, test_channel_guards_cover_overlapping_and_adjacent_carriers)
{
	const uint16_t band2[] = {1682, 1700};
	const uint16_t band1[] = {1657, 1677, 1667};
	uint16_t list[10] = {1700};
	int count;

	/* Band 2 has every integer channel, so +/- 1 (overlapping) and +/- 2 (adjacent) apply */
	count = dect_common_utils_channel_guards_add(2, band2, ARRAY_SIZE(band2), list, 1,
						     ARRAY_SIZE(list));
	zassert_equal(count, 7);
	zassert_equal(list[0], 1700);
	zassert_equal(list[1], 1680);
	zassert_equal(list[2], 1681);
	zassert_equal(list[3], 1683);
	zassert_equal(list[4], 1684);
	zassert_equal(list[5], 1698);
	zassert_equal(list[6], 1699);

	/* Band 1 has the odd channels only, which are two numbers apart, and no duplicates */
	count = dect_common_utils_channel_guards_add(1, band1, ARRAY_SIZE(band1), list, 0,
						     ARRAY_SIZE(list));
	zassert_equal(count, 4, "1655 and 1679 are not in the band");
	zassert_equal(list[0], 1659);
	zassert_equal(list[1], 1675);
	zassert_equal(list[2], 1665);
	zassert_equal(list[3], 1669);

	/* The list holds what fits */
	count = dect_common_utils_channel_guards_add(1, band1, ARRAY_SIZE(band1), list, 0, 3);
	zassert_equal(count, 3);
}

ZTEST(harq_client, test_cluster_stop_cancels_the_network_beacon_listen)
{
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	settings.common.band_nbr = 1;
	dect_phy_ctrl_mdm_phy_api_initialized_fake.return_val = true;
	enable_scheduling();
	dect_phy_mac_nwb_channel_set(1657);
	dect_app_modem_time_now_fake.return_val = MS_TO_MODEM_TICKS(10000);
	beacon_starter_work_data.cmd_params.beacon_channel = 0;
	beacon_starter_work_data.nwb_listened = false;
	mac_data.beacon_start_pending = true;
	dect_phy_mac_ctrl_beacon_start_work_handler(&beacon_starter_work_data.work);
	zassert_not_equal(atomic_get(&nwb_listen_handle), 0);

	uint32_t handle = rx_item.phy_op_handle;
	struct dect_phy_common_op_completed_params done = {
		.handle = handle, .status = NRF_MODEM_DECT_PHY_SUCCESS,
	};

	dect_phy_mac_ctrl_cluster_beacon_stop(DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
	dect_phy_mac_ctrl_beacon_stop_work_handler(&beacon_stopper_work_data.work);
	zassert_equal(atomic_get(&nwb_listen_handle), 0);
	release_item(&rx_item);
	/* A completion that arrives later does not restart the cluster */
	nwb_listen_complete(&done, 0);
	zassert_false(beacon_starter_work_data.nwb_listened);
}

ZTEST(harq_client, test_repeated_operation_failures_are_counted_and_logged_once)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_CLIENT_HARQ_RX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT,
	};

	for (int i = 0; i < 5; i++) {
		dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	}
	zassert_equal(harq_rx_failure_print_count, 1);
	zassert_equal(dect_phy_mac_stats_op_failures_get(DECT_PHY_MAC_STATS_OP_HARQ,
							 DECT_PHY_MAC_STATS_FAIL_OTHER), 5);
	zassert_equal(dect_phy_mac_stats_get(DECT_PHY_MAC_STATS_LOG_SUPPRESSED), 4);

	k_msleep(DECT_PHY_MAC_STATS_LOG_INTERVAL_MS + 10);
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(harq_rx_failure_print_count, 2);
	zassert_equal(suppressed_failure_line_count, 1, "The next message tells what was left out");
}

ZTEST(harq_client, test_each_operation_class_has_its_own_log_interval)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_CLIENT_HARQ_RX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_TIMEOUT,
	};
	unsigned int logs;

	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	completed.handle = DECT_PHY_MAC_BEACON_NW_TX_HANDLE;
	completed.status = DECT_SCHEDULER_DELAYED_ERROR;
	logs = log_calls;
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_true(log_calls > logs, "Another class is not held back");
	zassert_equal(dect_phy_mac_stats_op_failures_get(
			      DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX,
			      DECT_PHY_MAC_STATS_FAIL_SCHED_DELAYED), 1);
}

ZTEST(harq_client, test_cancelled_operations_are_not_failures)
{
	struct dect_phy_common_op_completed_params completed = {
		.handle = DECT_PHY_MAC_BEACON_NW_TX_HANDLE,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED,
	};

	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	completed.status = NRF_MODEM_DECT_PHY_ERR_COMBINED_OP_FAILED;
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_equal(dect_phy_mac_stats_op_failures_get(
			      DECT_PHY_MAC_STATS_OP_NETWORK_BEACON_TX,
			      DECT_PHY_MAC_STATS_FAIL_OTHER), 0);
}

ZTEST(harq_client, test_failed_harq_tx_names_the_parent)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	uint32_t tx = association->harq[0].harq_tx_phy_handle;
	struct dect_phy_common_op_completed_params completed = {
		.handle = tx,
		.status = NRF_MODEM_DECT_PHY_ERR_OP_START_TIME_LATE,
	};
	uint32_t parent = 0;

	zassert_true(dect_phy_mac_client_harq_op_peer_get(tx, &parent));
	zassert_equal(parent, association->target_long_rd_id);
	zassert_false(dect_phy_mac_client_harq_op_peer_get(DECT_PHY_MAC_BEACON_TX_HANDLE, &parent));
	zassert_false(dect_phy_mac_client_harq_op_peer_get(0, &parent));

	enable_scheduling();
	client_data_failure_line[0] = '\0';
	dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(&completed);
	zassert_not_null(strstr(client_data_failure_line, "(parent 1)"), "%s",
			 client_data_failure_line);
	zassert_equal(dect_phy_mac_stats_op_failures_get(DECT_PHY_MAC_STATS_OP_HARQ,
							 DECT_PHY_MAC_STATS_FAIL_LATE_START), 1);
}

static unsigned int printed_with_lock_held;
static unsigned int printed_lines;

static void lock_checking_print(const void *context, const char *fmt, ...)
{
	ARG_UNUSED(context);
	ARG_UNUSED(fmt);
	printed_lines++;
	if (client_lock.lock_count != 0U) {
		printed_with_lock_held++;
	}
}

ZTEST(harq_client, test_status_is_printed_after_the_client_lock_is_released)
{
	(void)start_attempt(0);
	printed_lines = 0;
	printed_with_lock_held = 0;
	dect_phy_mac_client_status_print(lock_checking_print, NULL);
	zassert_true(printed_lines > 2);
	zassert_equal(printed_with_lock_held, 0, "The shell must not be waited for under the lock");
}

/* A Resource Allocation IE like the one that the FT sends: the uplink first, then the downlink */
static dect_phy_mac_resource_alloc_ie_t sa_ie(uint8_t sfn, uint8_t period, uint8_t start_slot,
					      uint8_t ul_slots, uint8_t dl_slots, bool add)
{
	dect_phy_mac_resource_alloc_ie_t ie = {
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL,
		.add = add,
		.repeat = DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES,
		.repetition = period,
		.validity = DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT,
		.sfn_present = true,
		.sfn_value = sfn,
		.ul = {.start_subslot = start_slot * 2U, .length_in_slots = true,
		       .length = ul_slots},
		.dl = {.start_subslot = (start_slot + ul_slots) * 2U, .length_in_slots = true,
		       .length = dl_slots},
	};

	return ie;
}

ZTEST(harq_client, test_resource_allocation_ies_give_the_places_of_the_pt)
{
	struct dect_phy_mac_client_association_data *association = start_attempt(0);
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(3, 10, 1, 6, 6, false);

	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);
	zassert_equal(association->sa_place[0].first_frame, 3);
	zassert_equal(association->sa_place[0].period_frames, 10);
	zassert_equal(association->sa_place[0].start_slot, 1);
	zassert_equal(association->sa_place[0].slots, 12, "The uplink and the downlink");
	zassert_equal(association->sa_place[0].ul_slots, 6);

	/* Add 1 is an additional place, and the same place again is not added twice */
	ie = sa_ie(5, 10, 13, 4, 4, true);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 2);
	zassert_equal(association->sa_place[1].first_frame, 5);
	zassert_equal(association->sa_place[1].start_slot, 13);
	zassert_equal(association->sa_place[1].slots, 8);

	/* A downlink part before the uplink part is not used */
	ie = sa_ie(7, 10, 1, 6, 6, true);
	{
		uint16_t dl = ie.dl.start_subslot;

		ie.dl.start_subslot = ie.ul.start_subslot;
		ie.ul.start_subslot = dl;
	}
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 2);

	/* The IE with a validity or without the SFN is not used, and the Add 0 replaces */
	ie = sa_ie(7, 10, 1, 6, 6, true);
	ie.validity = 20;
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 2);
	ie = sa_ie(7, 10, 1, 6, 6, false);
	ie.sfn_present = false;
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 0, "Add 0 replaces what there was");

	/* Places of another device are not kept, and the places do not go past the frame */
	ie = sa_ie(3, 10, 1, 6, 6, false);
	dect_phy_mac_client_sa_resource_alloc_rx(2, 0, &ie);
	zassert_equal(association->sa_count, 0);

	/* A unicast PDU has only the short RD ID of the parent */
	dect_phy_mac_client_sa_resource_alloc_rx(0, association->target_nbr->short_rd_id, &ie);
	zassert_equal(association->sa_count, 1);
	dect_phy_mac_client_sa_resource_alloc_rx(0, association->target_nbr->short_rd_id + 1, &ie);
	zassert_equal(association->sa_count, 1, "Another short RD ID is not the parent");
	ie = sa_ie(3, 10, 1, 6, 6, false);
	ie.sfn_present = false;
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 0);
	ie = sa_ie(3, 10, 20, 4, 4, false);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 0);

	/* Type 00 releases all of them (clause 6.4.3.3, Table 6.4.3.3-1) */
	ie = sa_ie(3, 10, 1, 6, 6, false);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);
	ie = (dect_phy_mac_resource_alloc_ie_t){
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE,
	};
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 0);
}

static void sa_select_setup(void)
{
	(void)contention_setup();
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
	neighbors[0].ra_ie.repetition = 10;
	neighbors[0].ra_ie.validity = 93;
	neighbors[0].ra_ie.start_subslot = 2;
	neighbors[0].ra_ie.length = 22;
	neighbors[0].ra_ie.max_rach_length = 8;
	neighbors[0].ra_ie.response_win = 8;
	neighbors[0].ra_ie.cw_min_sig = 0;
	neighbors[0].ra_ie.cw_max_sig = 0;
	neighbors[0].time_rcvd_mdm_ticks = MS_TO_MODEM_TICKS(100);
	settings.scheduler.scheduling_delay_us = 0;
	test_rand32_get_fake.return_val = 0;
}

ZTEST(harq_client, test_tx_goes_in_the_place_that_comes_first)
{
	struct dect_phy_mac_client_association_data *association;
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(3, 10, 1, 4, 4, false);
	uint64_t selected;

	sa_select_setup();
	association = &client_data.associations[0];
	dect_app_modem_time_now_fake.return_val = beacon + 4 * frame;

	/* Without places: the RA of the frame 10 */
	selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);
	zassert_true(selected >= beacon + 10 * frame && selected < beacon + 11 * frame,
		     "%llu", selected);

	/* With the place: the window of the frame 13, after the guard of 2 subslots */
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);
	selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);
	zassert_equal(selected, beacon + 13 * frame + 2 * slot, "%llu", selected);

	/* A TX that is not in the window with the response goes in the RA */
	selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 5);
	zassert_true(selected >= beacon + 10 * frame && selected < beacon + 11 * frame,
		     "%llu", selected);

	/* Before the place of the frame 3, the earliest one is used, and the next ones are the
	 * second place that comes first
	 */
	ie = sa_ie(6, 10, 13, 4, 4, true);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	dect_app_modem_time_now_fake.return_val = beacon + 14 * frame;
	selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);
	zassert_equal(selected, beacon + 16 * frame + 14 * slot, "%llu", selected);

	/* The places are not limited by the RA validity: the place after the validity is used */
	dect_app_modem_time_now_fake.return_val = beacon + 95 * frame;
	selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);
	zassert_equal(selected, beacon + 96 * frame + 14 * slot, "%llu", selected);

	/* After the last frame of the places, which is 7 frames before the end of the cycle: the
	 * first window of the next cycle
	 */
	dect_app_modem_time_now_fake.return_val = beacon + 195 * frame;
	selected = dect_phy_mac_client_next_rach_tx_time_get(&neighbors[0], 3);
	zassert_equal(selected, beacon + MS_TO_MODEM_TICKS(2000) + 3 * frame + 2 * slot,
		      "%llu", selected);
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
ZTEST(harq_client, test_secured_sa_burst_capacity_horizon_and_tx)
{
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(10, 20, 1, 8, 3, false);
	struct dect_phy_mac_client_association_data *association;
	struct dect_phy_mac_rach_tx_params *params;
	int clear_cap;
	int sec_cap;

	sa_select_setup();
	association = &client_data.associations[0];
	dect_phy_mac_client_harq_association_reset(association);
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);

	/* Burst PDU capacity accounts for the 12-byte Mode 1 overhead */
	clear_cap = client_dlc_capacity(&neighbors[0], 4);
	client_security_enable();
	sec_cap = client_dlc_capacity(&neighbors[0], 4);
	zassert_equal(clear_cap - sec_cap, dect_phy_mac_security_overhead());
	zassert_equal(dect_phy_mac_security_overhead(), 12);

	/* Horizon deferral (-EAGAIN) before the 40 ms window must not burn TX sequence numbers */
	params = dect_phy_mac_mem_alloc(sizeof(*params));
	zassert_not_null(params);
	memset(params, 0, sizeof(*params));
	params->target_long_rd_id = 1;
	params->mcs = 4;
	params->dlc_data_length = 64;
	params->dlc_serv_1 = true;
	params->dlc_seg_info = DECT_PHY_MAC_DLC_SI_COMPLETE;
	params->dlc_sequence = 1;
	memset(params->tx_data_str, 0x5a, params->dlc_data_length);
	association->dlc_pending = params;
	enable_scheduling();
	dect_app_modem_time_now_fake.return_val = beacon + 2 * frame;
	zassert_equal(dect_phy_mac_client_rach_tx_send(&neighbors[0], params), -EAGAIN);
	zassert_equal(dect_phy_mac_client_rach_tx_send(&neighbors[0], params), -EAGAIN);

	/* Inside the horizon: burst TX succeeds without HARQ and starts at sequence 0 */
	dect_app_modem_time_now_fake.return_val = beacon + 8 * frame;
	zassert_ok(dect_phy_mac_client_rach_tx_send(&neighbors[0], params));
	zassert_false(dect_phy_mac_client_harq_tx_busy(1));
	zassert_equal(sys_get_be16(tx_payload + 1) & 0xfff, 0,
		      "Deferred burst retries must not advance the security sequence");
	secured_client_unprotect(tx_payload, tx_item.sched_config.tx.encoded_payload_pdu_size,
				 tx_item.sched_config.length_slots - 1, params->mcs);

	dect_phy_mac_sa_burst_set(false);
}
#endif

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS)
ZTEST(harq_client, test_sa_burst_narrow_ul_place_caps_capacity)
{
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	/* Same geometry leaf received from relay2: slot 10, 7 UL slots, 3 DL slots, every 4 */
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(1, 4, 10, 7, 3, false);
	struct dect_phy_mac_client_association_data *association;
	int expected_cap;
	int err = 0;

	sa_select_setup();
	association = &client_data.associations[0];
	dect_phy_mac_client_harq_association_reset(association);
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);

	/* 7 UL slots (14 subslots) - 3 DL gap - 4 base guard = 7 subslots -> max 3-slot PDU */
	expected_cap = dect_common_utils_slots_in_bytes(2, 4) -
		       DECT_PHY_MAC_PDU_HEADER_SIZE - dect_phy_mac_security_overhead();
	zassert_equal(client_dlc_capacity(&neighbors[0], 4), expected_cap);

	dect_app_modem_time_now_fake.return_val = beacon;
	zassert_true(client_sa_burst_time_get(association, &neighbors[0], 3 * slot, 0, &err) > 0);
	zassert_equal(err, 0);

	/* Oversized 4-slot PDU must fail with -EMSGSIZE rather than spinning forever on -EAGAIN */
	zassert_equal(client_sa_burst_time_get(association, &neighbors[0], 4 * slot, 0, &err), 0);
	zassert_equal(err, -EMSGSIZE);

	dect_phy_mac_sa_burst_set(false);
}

ZTEST(harq_client, test_sa_burst_small_sdu_uses_sa_without_harq_pipeline)
{
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(10, 20, 1, 8, 3, false);
	struct dect_phy_mac_client_association_data *association;
	uint32_t sa_before = sa_place_selections;
	uint32_t ra_before = ra_resource_selections;
	uint8_t payload[64];

	memset(payload, 0x5a, sizeof(payload));
	sa_select_setup();
	association = &client_data.associations[0];
	dect_phy_mac_client_harq_association_reset(association);
	association->harq_tx_limit = 1;
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);

	enable_scheduling();
	dect_app_modem_time_now_fake.return_val = beacon + 8 * frame;
	zassert_ok(dect_phy_mac_client_direct_tx(1, payload, sizeof(payload)));
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&association->dlc_queue), 1,
		      "SA burst small SDU must enter DLC queue when HARQ pipeline is off");
	client_dlc_worker(&association->dlc_work.work);
	zassert_false(dect_phy_mac_client_harq_tx_busy(1),
		      "SA burst small SDU must not start a HARQ transaction");
	zassert_equal(sa_place_selections, sa_before + 1,
		      "SA burst small SDU must transmit in an SA place when HARQ pipeline is off");
	zassert_equal(ra_resource_selections, ra_before,
		      "SA burst small SDU must not fall back to the RA resource");

	dect_phy_mac_radio_release(tx_item.sched_config.radio_reservation);
	k_work_cancel_delayable(&association->dlc_work);
	association->sa_burst_next = 0;
	dect_phy_mac_client_harq_association_reset(association);
	dect_phy_mac_sa_burst_set(false);
}

ZTEST(harq_client, test_sa_burst_ul_not_stalled_by_future_ra_harq)
{
	uint64_t beacon = MS_TO_MODEM_TICKS(100);
	uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(2, 4, 0, 12, 3, false);
	struct dect_phy_mac_client_association_data *association;
	uint64_t tx_time;
	int err = 0;

	sa_select_setup();
	association = &client_data.associations[0];
	dect_phy_mac_client_harq_association_reset(association);
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);
	zassert_equal(association->sa_count, 1);

	/* Pending RA Keep Alive scheduled 800 ms ahead must NOT stall an SA place 20 ms ahead */
	dect_app_modem_time_now_fake.return_val = beacon;
	association->harq[0].harq_rx_phy_handle = 1001;
	association->harq[0].harq_timing.rx_queued = true;
	association->harq[0].harq_timing.tx_start = beacon + MS_TO_MODEM_TICKS(800);
	association->harq[0].harq_timing.rx_end = beacon + MS_TO_MODEM_TICKS(808);

	tx_time = client_sa_burst_time_get(association, &neighbors[0], 2 * slot, 0, &err);
	zassert_equal(err, 0);
	zassert_true(tx_time >= beacon + 2 * frame && tx_time < beacon + 3 * frame,
		     "Expected SA burst TX in frame 2, got %llu", tx_time);

	/* Pending HARQ overlapping the start of frame 2 pushes SA TX past rx_end in frame 2 */
	association->sa_burst_next = 0;
	association->harq[0].harq_timing.tx_start = beacon + 2 * frame;
	association->harq[0].harq_timing.rx_end = beacon + 2 * frame + MS_TO_MODEM_TICKS(1);

	tx_time = client_sa_burst_time_get(association, &neighbors[0], 2 * slot, 0, &err);
	zassert_equal(err, 0);
	zassert_true(tx_time > association->harq[0].harq_timing.rx_end &&
		     tx_time < beacon + 3 * frame,
		     "Expected SA burst TX after overlapping HARQ rx_end in frame 2, got %llu",
		     tx_time);

	/* Pending HARQ covering all of frame 2 skips to the next place (frame 6) inside horizon */
	association->sa_burst_next = 0;
	dect_app_modem_time_now_fake.return_val = beacon + 2 * frame + MS_TO_MODEM_TICKS(5);
	association->harq[0].harq_timing.rx_end = beacon + 2 * frame + MS_TO_MODEM_TICKS(5);

	tx_time = client_sa_burst_time_get(association, &neighbors[0], 2 * slot, 0, &err);
	zassert_equal(err, 0);
	zassert_true(tx_time >= beacon + 6 * frame && tx_time < beacon + 7 * frame,
		     "Expected SA burst TX in frame 6 after full-place HARQ overlap, got %llu",
		     tx_time);

	dect_phy_mac_sa_burst_set(false);
}

ZTEST(harq_client, test_sa_map_busy_parents_marks_parent_ra)
{
	struct dect_phy_mac_sa_map map;
	dect_phy_mac_resource_alloc_ie_t ie = sa_ie(3, 10, 1, 4, 4, false);
	uint64_t beacon = MS_TO_MODEM_TICKS(100);

	sa_select_setup();
	settings.harq.harq_feedback_rx_subslot_count = 10;
	neighbors[0].beacon_msg.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS;
	neighbors[0].ra_ie.repeat = DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES;
	neighbors[0].ra_ie.sfn_included = true;
	neighbors[0].ra_ie.system_frame_number = 1;
	neighbors[0].ra_ie.repetition = 100;
	neighbors[0].ra_ie.validity = 93;
	neighbors[0].ra_ie.start_subslot = 2;
	neighbors[0].ra_ie.length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS;
	neighbors[0].ra_ie.length = 6;
	neighbors[0].ra_ie.dect_delay = 0;
	neighbors[0].ra_ie.response_win = 8;
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie);

	zassert_ok(dect_phy_mac_sa_map_init(&map, 100));
	zassert_ok(dect_phy_mac_client_sa_map_busy_parents(&map, beacon));
	/* Frame 1 holds the parent's RA (slots 1..6), HARQ response tail (up to slot 13), and
	 * 2-slot guard, so slots 0..15 of frame 1 are busy while slots 16..23 and frame 5 stay
	 * free (also when DECT delay is set, because HARQ responses use the fixed short delay).
	 */
	zassert_equal(map.busy[1], BIT_MASK(16), "frame 1 busy=0x%06x", map.busy[1]);
	zassert_equal(map.busy[5], 0U, "frame 5 busy=0x%06x", map.busy[5]);

	neighbors[0].ra_ie.dect_delay = 1;
	zassert_ok(dect_phy_mac_sa_map_init(&map, 100));
	zassert_ok(dect_phy_mac_client_sa_map_busy_parents(&map, beacon));
	zassert_equal(map.busy[1], BIT_MASK(16), "frame 1 busy=0x%06x", map.busy[1]);

	/* A non-sparse parent RA (repetition == 1) is not marked on every frame. */
	neighbors[0].ra_ie.repetition = 1;
	zassert_ok(dect_phy_mac_sa_map_init(&map, 100));
	zassert_ok(dect_phy_mac_client_sa_map_busy_parents(&map, beacon));
	zassert_equal(map.busy[1], 0U, "frame 1 busy=0x%06x", map.busy[1]);
}

ZTEST(harq_client, test_sa_parent_cap_get_tracks_role_and_parent_places)
{
	struct dect_phy_mac_sa_cap cap;
	dect_phy_mac_resource_alloc_ie_t ie1 = sa_ie(3, 4, 0, 17, 3, false);
	dect_phy_mac_resource_alloc_ie_t ie2 = sa_ie(2, 4, 7, 14, 3, true);
	dect_phy_mac_resource_alloc_ie_t rel = {
		.alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE,
	};
	unsigned int alloc_calls;

	sa_select_setup();
	neighbors[0].beacon_msg.cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS;

	/* Root FT or pure PT is uncapped */
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_FT;
	dect_phy_mac_client_sa_parent_cap_get(100, &cap);
	zassert_false(cap.active);

	/* Relay with an active parent but no SA places has active cap = 0 */
	mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT_FT;
	dect_phy_mac_client_sa_parent_cap_get(100, &cap);
	zassert_true(cap.active);
	zassert_equal(cap.total_slots, 0U);
	zassert_equal(cap.ul_slots, 0U);
	zassert_equal(cap.dl_slots, 0U);

	/* Two period-4 places (17+3, 14+3) in a 100-frame cycle = 925 total (775 UL, 150 DL) */
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie1);
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &ie2);
	dect_phy_mac_client_sa_parent_cap_get(100, &cap);
	zassert_true(cap.active);
	zassert_equal(cap.total_slots, 925U);
	zassert_equal(cap.ul_slots, 775U);
	zassert_equal(cap.dl_slots, 150U);

	/* Normalized when own cycle length differs (200 frames = 2x) */
	dect_phy_mac_client_sa_parent_cap_get(200, &cap);
	zassert_true(cap.active);
	zassert_equal(cap.total_slots, 1850U);
	zassert_equal(cap.ul_slots, 1550U);
	zassert_equal(cap.dl_slots, 300U);

	/* Parent release zeroes the cap and requests downstream SA re-allocation */
	alloc_calls = dect_phy_mac_cluster_beacon_sa_allocate_request_fake.call_count;
	dect_phy_mac_client_sa_resource_alloc_rx(1, 0, &rel);
	zassert_equal(dect_phy_mac_cluster_beacon_sa_allocate_request_fake.call_count,
		      alloc_calls + 1);
	dect_phy_mac_client_sa_parent_cap_get(100, &cap);
	zassert_true(cap.active);
	zassert_equal(cap.total_slots, 0U);

	/* Relay with no associated parent (acting as root/sink) is uncapped */
	client_data.associations[0].state = DECT_PHY_MAC_CLIENT_ASSOCIATION_STATE_DISASSOCIATED;
	dect_phy_mac_client_sa_parent_cap_get(100, &cap);
	zassert_false(cap.active);
}
#endif

ZTEST_SUITE(harq_client, NULL, NULL, before, after, NULL);
