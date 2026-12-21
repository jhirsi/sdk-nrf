/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/sys/byteorder.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <modem/nrf_modem_lib.h>
#include <nrf_modem_at.h>
#include <dk_buttons_and_leds.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_stats.h"
#include "dect_phy_mac_sa.h"

#include "dect_common.h"
#include "dect_common_utils.h"
#include "dect_common_settings.h"

#include "dect_phy_api_scheduler.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_scan.h"
#include "dect_phy_rx.h"

#include "dect_phy_mac_cluster_beacon.h"

#include "dect_phy_mac_common.h"
#include "dect_phy_mac.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_radio.h"
#include "dect_phy_mac_channel.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_nwb.h"
#include "dect_phy_mac_security.h"

extern struct k_work_q dect_phy_ctrl_work_q;
extern struct k_sem rssi_scan_sema;

static struct dect_phy_mac_ctrl_data {
	bool beacon_tx_on_going;
	bool beacon_start_pending;

	/* Callbacks from dect_phy_ctrl */
	struct dect_phy_ctrl_ext_callbacks ext_cmd;
} mac_data;

struct dect_phy_mac_ctrl_beacon_starter_data {
	struct k_work work;
	struct dect_phy_mac_beacon_start_params cmd_params;
	uint16_t parent_channels[DECT_PHY_MAC_MAX_NEIGBORS];
	int parent_count;
	uint16_t band;
	/* The Network Beacon listen of this start is done */
	bool nwb_listened;
	/* The survey leaves out the Network Beacon channel */
	bool nwb_avoided;
	/* The survey found no other channel, so it may use the Network Beacon channel */
	bool nwb_fallback;
	/* The survey leaves out the channels next to the parents, the other clusters and the
	 * Network Beacon channel
	 */
	bool guard_avoided;
	/* The survey found no other channel, so it may use the channels next to them */
	bool guard_fallback;
};
static struct dect_phy_mac_ctrl_beacon_starter_data beacon_starter_work_data;

struct dect_phy_mac_ctrl_beacon_stopper_data {
	struct k_work work;
	enum dect_phy_mac_ctrl_beacon_stop_cause cause;
};
static struct dect_phy_mac_ctrl_beacon_stopper_data beacon_stopper_work_data;

static void dect_phy_mac_ctrl_beacon_drain_worker(struct k_work *work_item);
static K_WORK_DELAYABLE_DEFINE(beacon_drain_work, dect_phy_mac_ctrl_beacon_drain_worker);

static void dect_phy_mac_ctrl_beacon_start_retry_worker(struct k_work *work_item);
static K_WORK_DELAYABLE_DEFINE(beacon_start_retry_work,
			       dect_phy_mac_ctrl_beacon_start_retry_worker);

static void dect_phy_mac_ctrl_beacon_start_retry_worker(struct k_work *work_item)
{
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_starter_work_data.work);
}

static void dect_phy_mac_ctrl_beacon_drain_worker(struct k_work *work_item)
{
	if (mac_data.beacon_start_pending || mac_data.beacon_tx_on_going ||
	    dect_phy_mac_cluster_beacon_is_running()) {
		return;
	}
	if (dect_phy_mac_cluster_beacon_direct_active()) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_MSEC(10));
		return;
	}
	if (!dect_phy_mac_client_is_active() && !dect_phy_mac_mesh_active()) {
		dect_phy_ctrl_ext_command_stop();
	}
}

static int dect_phy_mac_ctrl_role_require(enum dect_phy_mac_device_type role)
{
	enum dect_phy_mac_device_type type = dect_common_settings_mac_device_type_get();

	if (!(type & role)) {
		dect_mac_error("MAC device type %s does not allow the %s role",
			   dect_common_settings_mac_device_type_str(type),
			   dect_common_settings_mac_device_type_str(role));
		return -EACCES;
	}
	return 0;
}

/* The longest Network Beacon period of Table 6.4.2.2-1 (TS 103 636-4 V2.2.1) and two frames,
 * so that a Network Beacon of any network period is heard.
 */
#define NWB_LISTEN_MS (4000 + 2 * DECT_RADIO_FRAME_DURATION_MS)

static uint32_t nwb_listen_handle_next = DECT_PHY_MAC_NWB_LISTEN_HANDLE_START;
static atomic_t nwb_listen_handle;

static void nwb_listen_complete(struct dect_phy_common_op_completed_params *params,
				uint64_t frame_time)
{
	ARG_UNUSED(frame_time);
	if (atomic_cas(&nwb_listen_handle, params->handle, 0)) {
		beacon_starter_work_data.nwb_listened = true;
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_starter_work_data.work);
	}
}

/* A new cluster starts by listening on the Network Beacon channel for the longest Network Beacon
 * period, to learn the cluster channels of this network before the channel survey. The scan
 * is a radio reservation, so that it does not meet the work of a parent. The received Network
 * Beacons go through the common MAC receive path to dect_phy_mac_nwb_observe().
 */
static int nwb_listen_start(uint16_t channel)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t now = dect_app_modem_time_now();
	uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
			      dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_DISCOVERY,
			  .generation = nwb_listen_handle_next},
		.start = now + MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS) +
			dect_phy_ctrl_modem_latency_for_next_op_get(false) +
			US_TO_MODEM_TICKS(settings->scheduler.scheduling_delay_us),
		.duration = MS_TO_MODEM_TICKS(NWB_LISTEN_MS),
		.channel = channel,
	};
	struct dect_phy_api_scheduler_list_item_config *conf;
	dect_phy_mac_radio_token_t token;
	int ret;

	if (margin > UINT32_MAX) {
		return -ERANGE;
	}
	window.before = margin;
	window.after = margin;
	ret = dect_phy_mac_radio_reserve_next(&window, window.start + window.duration,
					      DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS, &token);
	if (ret) {
		return ret;
	}
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	if (!item) {
		dect_phy_mac_radio_release(token);
		return -ENOMEM;
	}
	item->phy_op_handle = dect_phy_ops_handle_next(&nwb_listen_handle_next,
						       DECT_PHY_MAC_NWB_LISTEN_HANDLE_START,
						       DECT_PHY_MAC_NWB_LISTEN_HANDLE_END);
	conf->frame_time = window.start;
	conf->channel = channel;
	conf->subslot_used = true;
	conf->length_subslots = NWB_LISTEN_MS / DECT_RADIO_FRAME_DURATION_MS *
				DECT_RADIO_FRAME_SUBSLOT_COUNT;
	conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS;
	/* Only the network that is configured: the receive filter has its short network ID */
	conf->rx.network_id = settings->common.network_id;
	conf->rx.filter.is_short_network_id_used = true;
	conf->rx.filter.short_network_id = settings->common.network_id & 0xff;
	conf->rx.filter.receiver_identity = settings->common.short_rd_id;
	conf->rx.expected_rssi_level = settings->rx.expected_rssi_level;
	conf->duration = window.duration;
	conf->cb_op_completed = nwb_listen_complete;
	conf->radio_reservation = token;
	conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
	conf->cb_radio_retire = dect_phy_mac_radio_retire;
	conf->cb_radio_release = dect_phy_mac_radio_release;
	atomic_set(&nwb_listen_handle, item->phy_op_handle);
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		atomic_set(&nwb_listen_handle, 0);
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -EBUSY;
	}
	return 0;
}

static void nwb_listen_cancel(void)
{
	uint32_t handle = atomic_set(&nwb_listen_handle, 0);

	if (handle) {
		dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(handle);
		(void)nrf_modem_dect_phy_cancel(handle);
	}
}

static void dect_phy_mac_ctrl_channel_selected(int status, uint16_t channel)
{
	struct dect_phy_mac_beacon_start_params params = beacon_starter_work_data.cmd_params;
	uint16_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	int count = dect_phy_mac_client_parent_channels_get(parents);

	if (!status && dect_common_settings_ref_get()->common.band_nbr !=
		       beacon_starter_work_data.band) {
		dect_mac_warn("Configured band changed during survey; restart channel selection");
		status = -ESTALE;
	}
	if (!status && dect_phy_mac_client_association_ongoing()) {
		dect_mac_warn("Parent association changed during survey; restart when complete");
		status = -EBUSY;
	}
	if (!status && (count != beacon_starter_work_data.parent_count ||
		       memcmp(parents, beacon_starter_work_data.parent_channels,
			      count * sizeof(*parents)))) {
		dect_mac_warn("Parent carriers changed during survey; restart channel selection");
		status = -ESTALE;
	}
	if (status == -ENODATA && beacon_starter_work_data.guard_avoided) {
		dect_mac_print("No usable cluster channel besides the channels next to the "
			       "parents, the other clusters and the Network Beacon channel; "
			       "allow them");
		beacon_starter_work_data.guard_avoided = false;
		beacon_starter_work_data.guard_fallback = true;
		/* The Network Beacons are in the table already */
		beacon_starter_work_data.nwb_listened = true;
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_starter_work_data.work);
		return;
	}
	if (status == -ENODATA && beacon_starter_work_data.nwb_avoided) {
		dect_mac_print("No usable cluster channel besides the Network Beacon channel; "
			       "allow it");
		beacon_starter_work_data.nwb_avoided = false;
		beacon_starter_work_data.nwb_fallback = true;
		/* The Network Beacons are in the table already */
		beacon_starter_work_data.nwb_listened = true;
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_starter_work_data.work);
		return;
	}
	if (!status) {
		params.beacon_channel = channel;
		status = dect_phy_mac_cluster_beacon_tx_start(&params);
	}
	if (status) {
		mac_data.beacon_start_pending = false;
		dect_mac_warn("Cluster channel selection/start failed: %d", status);
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_NO_WAIT);
		return;
	}
	mac_data.beacon_tx_on_going = true;
	mac_data.beacon_start_pending = false;
	dect_phy_mac_client_cluster_state_changed();
	dect_mac_print("Channel %u was chosen for the beacon.", channel);
	dect_mac_print("Beacon TX started.");
#if defined(CONFIG_DK_LIBRARY)
	dk_set_led_on(DECT_BEACON_ON_STATUS_LED);
#endif
}

static void dect_phy_mac_ctrl_beacon_start_work_handler(struct k_work *work_item)
{
	struct dect_phy_mac_ctrl_beacon_starter_data *data =
		CONTAINER_OF(work_item, struct dect_phy_mac_ctrl_beacon_starter_data, work);
	int ret = 0;
	int chosen_channel;
	char started_string[255] = "Beacon startup failed.";

	if (!dect_phy_ctrl_mdm_phy_api_initialized()) {
		dect_mac_error("(%s) Phy api not initialized", (__func__));
		mac_data.beacon_start_pending = false;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_NO_WAIT);
		return;
	}
	if (dect_phy_mac_cluster_beacon_direct_active()) {
		dect_mac_error(
			"Wait for accepted cluster operations to complete before restarting");
		mac_data.beacon_start_pending = false;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_NO_WAIT);
		return;
	}

	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	if (dect_phy_mac_client_association_ongoing()) {
		dect_mac_warn("Wait for parent association before planning the own cluster");
		mac_data.beacon_start_pending = false;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_NO_WAIT);
		return;
	}
	/* A radio operation of the old parent cannot overlap the cluster, so the start waits
	 * for the Association Release TX that the device scheduled when it left the parent.
	 */
	uint32_t release_wait_ms = dect_phy_mac_client_release_tx_wait_ms();

	if (release_wait_ms) {
		dect_mac_print("Wait %u ms for the Association Release TX before planning the own "
			       "cluster", release_wait_ms);
		k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &beacon_start_retry_work,
					  K_MSEC(release_wait_ms));
		return;
	}
	if (!data->cmd_params.beacon_channel) {
		if (dect_phy_ctrl_rx_is_ongoing()) {
			dect_mac_warn("Stop standalone RX/beacon scan before cluster channel selection");
			dect_phy_mac_ctrl_channel_selected(-EBUSY, 0);
			return;
		}
		ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
		if (ret) {
			dect_phy_mac_ctrl_channel_selected(ret, 0);
			return;
		}
		/* With a fixed Network Beacon channel, listen there first. The Network Beacons of
		 * the network tell which channels its clusters use.
		 */
		uint16_t nwb_channel = dect_phy_mac_nwb_channel_get();
		uint16_t parent_channels[DECT_PHY_MAC_MAX_NEIGBORS];

		if (nwb_channel && !data->nwb_listened &&
		    dect_phy_mac_client_parent_channels_get(parent_channels) > 0) {
			/* The parent tracking repeats every Cluster Beacon period, so a listen of
			 * the longest Network Beacon period never fits. The Network Beacons that
			 * were heard during the discovery of the parent stay in the table.
			 */
			dect_mac_print("Parent tracking leaves no time to listen for Network "
				       "Beacons.");
		} else if (nwb_channel && !data->nwb_listened) {
			dect_phy_mac_nwb_clear();
			ret = nwb_listen_start(nwb_channel);
			if (!ret) {
				dect_mac_print("Listening for Network Beacons on channel %u for "
					       "%u ms.", nwb_channel, NWB_LISTEN_MS);
				return;
			}
			dect_mac_warn("Cannot listen for Network Beacons: %d", ret);
		}
		data->nwb_listened = false;
		data->band = current_settings->common.band_nbr;
		data->parent_count =
			dect_phy_mac_client_parent_channels_get(data->parent_channels);
		/* The survey leaves out the channels of the other clusters of this network and
		 * of the parents. The parent list alone is checked for a change.
		 */
		uint16_t excluded[DECT_PHY_MAC_CHANNEL_EXCLUDED_MAX];
		uint16_t centres[DECT_PHY_MAC_MAX_NEIGBORS + DECT_PHY_MAC_NWB_CHANNELS_MAX + 1];
		int centre_count;
		int excluded_count = data->parent_count;

		memcpy(excluded, data->parent_channels,
		       data->parent_count * sizeof(*excluded));
		excluded_count += dect_phy_mac_nwb_cluster_channels_get(
			excluded + excluded_count, DECT_PHY_MAC_NWB_CHANNELS_MAX, k_uptime_get());
		if (excluded_count > data->parent_count) {
			dect_mac_print("Channels of the clusters of this network are left out: %d",
				       excluded_count - data->parent_count);
		}
		/* The parents and the other clusters, and the Network Beacon channel below, are
		 * the centres of the guard channels.
		 */
		centre_count = excluded_count;
		memcpy(centres, excluded, centre_count * sizeof(*centres));

		/* The Network Beacons of the other FTs of this network use the fixed channel
		 * without knowing the random access of this cluster, so a cluster on that
		 * channel gets their beacons into its random access. The survey leaves the
		 * channel out and takes it only when no other channel is usable.
		 */
		data->nwb_avoided = false;
		if (nwb_channel && !data->nwb_fallback) {
			bool listed = false;

			for (int i = 0; i < excluded_count; i++) {
				listed |= excluded[i] == nwb_channel;
			}
			if (!listed) {
				excluded[excluded_count++] = nwb_channel;
				data->nwb_avoided = true;
				dect_mac_print("Network Beacon channel %u is left out, unless no "
					       "other channel is usable", nwb_channel);
			}
		}
		if (nwb_channel) {
			centres[centre_count++] = nwb_channel;
		}

		/* A transmitter on an overlapping (+/- 1) or adjacent (+/- 2) carrier leaks into
		 * the channel of a cluster or a Network Beacon, so the survey leaves those guard
		 * channels out and takes them only when no other channel is usable.
		 */
		data->guard_avoided = false;
		if (!data->guard_fallback) {
			int before = excluded_count;

			excluded_count = dect_common_utils_channel_guards_add(
				data->band, centres, centre_count, excluded, excluded_count,
				ARRAY_SIZE(excluded));
			if (excluded_count > before) {
				data->guard_avoided = true;
				dect_mac_print("Channels next to the parents, the other clusters "
					       "and the Network Beacon channel are left out, "
					       "unless no other channel is usable: %d",
					       excluded_count - before);
			}
		}

		/* A beacon period plus one frame always covers a beacon of a nearby cluster
		 * that uses the same period; a shorter window can miss it and pick its channel.
		 */
		uint32_t beacon_interval_ms = data->cmd_params.beacon_interval_ms ?
			data->cmd_params.beacon_interval_ms :
			DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS;

		ret = dect_phy_mac_channel_start(data->band, excluded, excluded_count,
						beacon_interval_ms + DECT_RADIO_FRAME_DURATION_MS,
						dect_phy_mac_ctrl_channel_selected);
		if (ret) {
			dect_phy_mac_ctrl_channel_selected(ret, 0);
		} else {
			dect_mac_print("RSSI scan started.");
		}
		return;
	}
	if (dect_phy_mac_mesh_active() ||
	    (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT &&
	     dect_phy_mac_client_is_active())) {
		/* Preserve discovery and parent tracking; cluster LMS still checks the carrier. */
		chosen_channel = data->cmd_params.beacon_channel;
		dect_mac_print("Using explicit cluster channel %d with admitted LMS",
			       chosen_channel);
		goto channel_selected;
	}

	struct dect_phy_rssi_scan_params rssi_scan_params = {
		.result_verdict_type = DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT,
		.type_subslots_params.scan_suitable_percent =
			current_settings->rssi_scan.type_subslots_params.scan_suitable_percent,
		.type_subslots_params.detail_print = false,
		.channel = data->cmd_params.beacon_channel,
		.scan_time_ms = current_settings->rssi_scan.time_per_channel_ms,
		.busy_rssi_limit = current_settings->rssi_scan.busy_threshold,
		.free_rssi_limit = current_settings->rssi_scan.free_threshold,
		.stop_on_1st_free_channel = false,
		.dont_stop_on_this_channel = 0,
		.dont_stop_on_nbr_channels = true,
		.suspend_scheduler = true,
		.only_allowed_channels = true,
	};

	ret = dect_phy_ctrl_rssi_scan_start(&rssi_scan_params, NULL);
	if (ret) {
		dect_mac_error("Cannot start rssi scan, err %d", ret);
		goto err_exit;
	}
	dect_mac_print("RSSI scan started.");

	ret = k_sem_take(&rssi_scan_sema, K_SECONDS(120));
	if (ret) {
		dect_mac_error("(%s): No response for RSSI scan or RSSI scan failed.", (__func__));
		goto err_exit;
	}
	chosen_channel = dect_phy_ctrl_rssi_scan_results_print_and_best_channel_get(false);
	if (chosen_channel <= 0) {
		sprintf(started_string, "No channel found for beacon.");
		goto err_exit;
	}

channel_selected:
	sprintf(started_string, "Channel %d was chosen for the beacon.", chosen_channel);

	struct dect_phy_mac_beacon_start_params start_params = data->cmd_params;

	__ASSERT_NO_MSG(chosen_channel != 0);

	start_params.beacon_channel = chosen_channel;

	ret = dect_phy_mac_cluster_beacon_tx_start(&start_params);
	if (ret) {
		sprintf(started_string, "Failed to start beacon TX: err %d", ret);
		goto err_exit;
	} else {
		mac_data.beacon_tx_on_going = true;
		mac_data.beacon_start_pending = false;
		dect_phy_mac_client_cluster_state_changed();
		dect_mac_print("%s", started_string);
		dect_mac_print("Beacon TX started.");
#if defined(CONFIG_DK_LIBRARY)
		dk_set_led_on(DECT_BEACON_ON_STATUS_LED);
#endif
	}
	return;
err_exit:
	mac_data.beacon_start_pending = false;
	mac_data.beacon_tx_on_going = false;
	dect_mac_print("%s", started_string);
	dect_mac_print("Beacon TX couldn't be started.");
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_NO_WAIT);
}

static void dect_phy_mac_ctrl_th_phy_api_direct_pdc_rx_cb(
	struct dect_phy_commmon_op_pdc_rcv_params *params);

bool dect_phy_mac_ctrl_cluster_is_active(void)
{
	return mac_data.beacon_start_pending || mac_data.beacon_tx_on_going ||
		dect_phy_mac_channel_active() || dect_phy_mac_cluster_beacon_is_running();
}

int dect_phy_mac_ctrl_cluster_beacon_start(struct dect_phy_mac_beacon_start_params *params)
{
	if (!params || !dect_phy_mac_cluster_beacon_interval_valid(params->beacon_interval_ms)) {
		return -EINVAL;
	}
	int ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_FT);

	if (ret) {
		return ret;
	}
	if (!params->beacon_channel && dect_phy_ctrl_rx_is_ongoing()) {
		dect_mac_error("Stop standalone RX/beacon scan before cluster channel selection");
		return -EBUSY;
	}
	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT &&
	    dect_phy_mac_client_association_ongoing()) {
		dect_mac_error("Wait for parent association before planning the own cluster");
		return -EBUSY;
	}

	if (mac_data.beacon_tx_on_going || mac_data.beacon_start_pending ||
	    dect_phy_mac_channel_active()) {
		dect_mac_error("Beacon already started");
		return -EALREADY;
	}

	mac_data.ext_cmd.direct_rssi_cb = dect_phy_mac_ctrl_cluster_beacon_phy_api_direct_rssi_cb;
	mac_data.ext_cmd.direct_pdc_rcv_cb = dect_phy_mac_ctrl_th_phy_api_direct_pdc_rx_cb;
	mac_data.ext_cmd.direct_op_complete_cb =
		dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	mac_data.ext_cmd.direct_pcc_rcv_cb = dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb;
#endif
	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		return ret;
	}

	beacon_starter_work_data.cmd_params = *params;
	beacon_starter_work_data.nwb_listened = false;
	beacon_starter_work_data.nwb_avoided = false;
	beacon_starter_work_data.nwb_fallback = false;
	beacon_starter_work_data.guard_avoided = false;
	beacon_starter_work_data.guard_fallback = false;
	if (!beacon_starter_work_data.cmd_params.beacon_interval_ms) {
		beacon_starter_work_data.cmd_params.beacon_interval_ms =
			dect_common_settings_mac_cluster_beacon_period_get();
	}
	mac_data.beacon_start_pending = true;
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_starter_work_data.work);

	return 0;
}

/**************************************************************************************************/

const char *dect_phy_mac_ctrl_beacon_stop_cause_to_string(int type, char *out_str_buff)
{
	struct mapping_tbl_item const mapping_table[] = {
		{DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED, "User Initiated"},
		{DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_LMS_BEACON_TX,
			"LMS resulted BUSY on beacon tx"},
		{DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_LMS_RACH, "LMS resulted BUSY on RACH"},
		{DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_PARENT_MODE_CHANGE,
			"Parent operating-mode update failed"},
		{-1, NULL}};

	return dect_common_utils_map_to_string(mapping_table, type, out_str_buff);
}

static void dect_phy_mac_ctrl_beacon_stop_work_handler(struct k_work *work_item)
{
	struct dect_phy_mac_ctrl_beacon_stopper_data *data =
		CONTAINER_OF(work_item, struct dect_phy_mac_ctrl_beacon_stopper_data, work);
	char tmp_str[128] = {0};

	dect_phy_mac_channel_stop();
	nwb_listen_cancel();
	k_work_cancel_delayable(&beacon_start_retry_work);
	mac_data.beacon_start_pending = false;
	dect_phy_mac_cluster_beacon_tx_stop();
	mac_data.beacon_tx_on_going = false;
	dect_phy_mac_mesh_cluster_stopped(
		data->cause == DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
	dect_phy_mac_client_cluster_state_changed();
	dect_phy_mac_ctrl_ul_tx_stop();
	if (!dect_phy_mac_mesh_active() &&
	    !dect_phy_mac_client_is_active() && !dect_phy_mac_cluster_beacon_direct_active()) {
		mac_data.ext_cmd.direct_pdc_rcv_cb = NULL;
		mac_data.ext_cmd.direct_cancel_cb = NULL;
		mac_data.ext_cmd.direct_pcc_rcv_cb = NULL;
		mac_data.ext_cmd.direct_op_complete_cb = NULL;
		dect_phy_ctrl_ext_command_stop();
	} else if (dect_phy_mac_cluster_beacon_direct_active()) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &beacon_drain_work, K_MSEC(10));
	}
#if defined(CONFIG_DK_LIBRARY)
	dk_set_led_off(DECT_BEACON_ON_STATUS_LED);
#endif
	if (data->cause == DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED) {
		dect_mac_print("Beacon TX stopped by user.");
	} else {
		dect_mac_warn("Beacon TX stopped, cause: %s.",
			dect_phy_mac_ctrl_beacon_stop_cause_to_string(data->cause, tmp_str));
	}
}

void dect_phy_mac_ctrl_cluster_beacon_stop(enum dect_phy_mac_ctrl_beacon_stop_cause cause)
{
	beacon_stopper_work_data.cause = cause;
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &beacon_stopper_work_data.work);
}

/**************************************************************************************************/

int dect_phy_mac_ctrl_beacon_scan_start(struct dect_phy_mac_beacon_scan_params *params)
{
	int ret = 0;
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	struct dect_phy_rx_cmd_params rx_params = {
		.handle = DECT_PHY_COMMON_RX_CMD_HANDLE,
		.channel = params->channel,
		.network_id = 0,
		.duration_secs = params->duration_secs,
		.suspend_scheduler = params->suspend_scheduler,
		.expected_rssi_level = params->expected_rssi_level,
		.busy_rssi_limit = params->busy_rssi_limit,
		.free_rssi_limit = params->free_rssi_limit,
		.rssi_interval_secs = params->rssi_interval_secs,
		.ch_acc_use_all_channels = false,
	};

	if (params->clear_nbr_cache_before_scan) {
		dect_phy_mac_nbr_info_clear_all();
	}

	/* Set filter. Broadcast Beacons (with type 1) are always passing filter. */
	rx_params.filter.is_short_network_id_used = true;
	rx_params.filter.short_network_id = (uint8_t)(current_settings->common.network_id & 0xFF);
	rx_params.filter.receiver_identity = current_settings->common.transmitter_id;

	ret = dect_phy_ctrl_rx_start(&rx_params, false);
	if (ret) {
		dect_mac_error("Cannot start RX, err %d", ret);
	}

	return ret;
}

void dect_phy_mac_ctrl_beacon_scan_stop(void)
{
	if (!dect_phy_ctrl_rx_is_ongoing()) {
		dect_mac_print("Beacon scan not on going.");
		return;
	}

	dect_phy_ctrl_rx_stop();
	dect_mac_print("Beacon scan stopped.");
}

/**************************************************************************************************/

int dect_phy_mac_ctrl_associate(struct dect_phy_mac_associate_params *params)
{
	bool command_was_running = dect_phy_ctrl_ext_command_is_running();
	struct dect_phy_mac_nbr_info_list_item *scan_info =
		dect_phy_mac_nbr_info_get_by_long_rd_id(params->target_long_rd_id);
	int ret;

	ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT);
	if (ret) {
		return ret;
	}
	if (!scan_info) {
		dect_mac_error("Beacon with long RD ID %u has not been seen in scan results",
			   params->target_long_rd_id);
		return -EINVAL;
	}

	if (dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT &&
	    scan_info->nw_id_32bit != dect_common_settings_ref_get()->common.network_id) {
		dect_mac_error("PT-FT parent must belong to the configured network");
		return -EINVAL;
	}

	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		return ret;
	}

	enum nrf_modem_dect_phy_radio_mode radio_mode;

	ret = dect_phy_ctrl_current_radio_mode_get(&radio_mode);
	if (!ret && radio_mode == NRF_MODEM_DECT_PHY_RADIO_MODE_NON_LBT_WITH_STANDBY) {
		char tmp_str[128] = {0};

		dect_common_utils_radio_mode_to_string(radio_mode, tmp_str);

		/* We need to disable LBT */
		dect_mac_warn("Associate req to RA resource requires LBT to be used, continue -- "
			  "but current radio mode is %s and operation will fail in modem.",
				tmp_str);
	}

	ret = dect_phy_mac_client_associate(scan_info, params);
	if (ret) {
		dect_mac_error("Cannot start client_associate: %d", ret);
		if (!command_was_running) {
			dect_phy_ctrl_ext_command_stop();
		}
	}

	return ret;
}

/**************************************************************************************************/

static void dect_phy_mac_ctrl_ul_tx_peer_stop(uint32_t long_rd_id);

int dect_phy_mac_ctrl_dissociate(struct dect_phy_mac_associate_params *params)
{
	bool command_was_running = dect_phy_ctrl_ext_command_is_running();
	bool parent = dect_phy_mac_client_association_exists(params->target_long_rd_id);
	bool child = dect_phy_mac_ft_assoc_pt_is_associated(params->target_long_rd_id);
	struct dect_phy_mac_nbr_info_list_item *scan_info;
	int ret;

	if (parent && child) {
		dect_mac_error("Ambiguous RD ID %u: both parent and child association",
			   params->target_long_rd_id);
		return -ENOTUNIQ;
	}
	if (!parent && !child) {
		dect_mac_error("Unknown association RD ID %u", params->target_long_rd_id);
		return -ENOENT;
	}
	if (child) {
		if (!dect_phy_mac_cluster_beacon_is_running()) {
			return -ESHUTDOWN;
		}
		ret = dect_phy_mac_ft_assoc_release_start(
			params->target_long_rd_id, params->mcs, params->tx_power_dbm);
		if (!ret) {
			dect_phy_mac_ctrl_ul_tx_peer_stop(params->target_long_rd_id);
		}
		return ret;
	}
	scan_info = dect_phy_mac_nbr_info_get_by_long_rd_id(params->target_long_rd_id);
	if (!scan_info) {
		dect_mac_error("Beacon with long RD ID %u has not been seen in scan results",
			   params->target_long_rd_id);
		return -EINVAL;
	}

	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		return ret;
	}

	enum nrf_modem_dect_phy_radio_mode radio_mode;

	ret = dect_phy_ctrl_current_radio_mode_get(&radio_mode);
	if (!ret && radio_mode == NRF_MODEM_DECT_PHY_RADIO_MODE_NON_LBT_WITH_STANDBY) {
		char tmp_str[128] = {0};

		dect_common_utils_radio_mode_to_string(radio_mode, tmp_str);

		/* We need to disable LBT */
		dect_mac_warn("Associate req to RA resource requires LBT to be used, continue -- "
			  "but current radio mode is %s and operation will fail in modem.",
				tmp_str);
	}

	ret = dect_phy_mac_client_dissociate(scan_info, params);
	if (ret) {
		dect_mac_error("Cannot start client_dissociate: %d", ret);
		if (!command_was_running) {
			dect_phy_ctrl_ext_command_stop();
		}
	}

	return ret;
}

/**************************************************************************************************/

int dect_phy_mac_ctrl_rach_tx_start(struct dect_phy_mac_rach_tx_params *params)
{
	bool command_was_running = dect_phy_ctrl_ext_command_is_running();
	struct dect_phy_mac_nbr_info_list_item *scan_info =
		dect_phy_mac_nbr_info_get_by_long_rd_id(params->target_long_rd_id);
	int ret;

	ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT);
	if (ret) {
		return ret;
	}
	if (!scan_info) {
		dect_mac_error("Beacon with long RD ID %u has not been seen in scan results",
			   params->target_long_rd_id);
		return -EINVAL;
	}

	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		return ret;
	}

	enum nrf_modem_dect_phy_radio_mode radio_mode;

	ret = dect_phy_ctrl_current_radio_mode_get(&radio_mode);
	if (!ret && radio_mode == NRF_MODEM_DECT_PHY_RADIO_MODE_NON_LBT_WITH_STANDBY) {
		char tmp_str[128] = {0};

		dect_common_utils_radio_mode_to_string(radio_mode, tmp_str);

		/* We need to disable LBT */
		dect_mac_warn("Associate req to RA resource requires LBT to be used, continue -- "
			  "but current radio mode is %s and operation will fail in modem.",
				tmp_str);
	}

	ret = dect_phy_mac_client_rach_tx_start(scan_info, params);
	if (ret) {
		dect_mac_error("Cannot start client_rach_tx: %d", ret);
		if (!command_was_running) {
			dect_phy_ctrl_ext_command_stop();
		}
	}

	return ret;
}

static int ctrl_parent_data_tx(uint32_t id, const uint8_t *data, uint16_t length,
			       bool routed, bool extension)
{
	bool command_was_running = dect_phy_ctrl_ext_command_is_running();
	int ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT);

	if (ret) {
		return ret;
	}
	/* A previous completed exchange may have unregistered the MAC callbacks. */
	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		return ret;
	}
	ret = extension ? dect_phy_mac_client_extension_tx(id, data, length) :
	      routed ? dect_phy_mac_client_routed_tx(id, data, length) :
		       dect_phy_mac_client_direct_tx(id, data, length);
	if (ret && !command_was_running) {
		dect_phy_ctrl_ext_command_stop();
	}
	return ret;
}

int dect_phy_mac_ctrl_routed_tx(uint32_t id, const uint8_t *data, uint16_t length)
{
	return ctrl_parent_data_tx(id, data, length, true, false);
}

int dect_phy_mac_ctrl_direct_tx(uint32_t id, const uint8_t *data, uint16_t length)
{
	return ctrl_parent_data_tx(id, data, length, false, false);
}

int dect_phy_mac_ctrl_extension_tx(uint32_t id, const uint8_t *data, uint16_t length)
{
	return ctrl_parent_data_tx(id, data, length, false, true);
}

int dect_phy_mac_ctrl_callbacks_start(void)
{
	return dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
}

void dect_phy_mac_ctrl_callbacks_stop_if_idle(void)
{
	if (!mac_data.beacon_start_pending && !mac_data.beacon_tx_on_going &&
	    !dect_phy_mac_mesh_active() && !dect_phy_mac_client_is_active() &&
	    !dect_phy_mac_cluster_beacon_is_running() &&
	    !dect_phy_mac_cluster_beacon_direct_active() && !dect_phy_mac_channel_active() &&
	    !dect_phy_ctrl_rx_is_ongoing()) {
		dect_phy_ctrl_ext_command_stop();
	}
}

int dect_phy_mac_ctrl_rach_tx_stop(void)
{
	dect_mac_client_rach_tx_stop();

	/* Data in HARQ is retransmitted until ACK or the retransmission limit */
	if (!dect_phy_mac_mesh_active() &&
	    !dect_phy_mac_client_is_active() && !dect_phy_mac_cluster_beacon_is_running()) {
		dect_phy_ctrl_ext_command_stop();
	}
	return 0;
}

int dect_phy_mac_ctrl_tx_raw(struct dect_phy_mac_tx_raw_params *params)
{
	bool command_was_running = dect_phy_ctrl_ext_command_is_running();
	struct dect_phy_mac_nbr_info_list_item *scan_info =
		dect_phy_mac_nbr_info_get_by_long_rd_id(params->target_long_rd_id);
	int ret;

	ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT);
	if (ret) {
		return ret;
	}
	if (!scan_info) {
		dect_mac_error("Beacon with long RD ID %u has not been seen in scan results",
			   params->target_long_rd_id);
		return -EINVAL;
	}

	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		return ret;
	}

	enum nrf_modem_dect_phy_radio_mode radio_mode;

	ret = dect_phy_ctrl_current_radio_mode_get(&radio_mode);
	if (!ret && radio_mode == NRF_MODEM_DECT_PHY_RADIO_MODE_NON_LBT_WITH_STANDBY) {
		char tmp_str[128] = {0};

		dect_common_utils_radio_mode_to_string(radio_mode, tmp_str);

		dect_mac_warn("Raw MAC PDU TX on RA resource requires LBT; current radio mode is %s.",
			  tmp_str);
	}

	ret = dect_phy_mac_client_tx_raw(scan_info, params);
	if (ret) {
		dect_mac_error("Cannot TX raw MAC PDU: %d", ret);
		if (!command_was_running) {
			dect_phy_ctrl_ext_command_stop();
		}
	}

	return ret;
}

/**************************************************************************************************/

static void dect_phy_mac_ctrl_ul_tx_worker(struct k_work *work_item);

static K_WORK_DELAYABLE_DEFINE(ul_tx_work, dect_phy_mac_ctrl_ul_tx_worker);
static struct dect_phy_mac_ul_tx_params ul_tx_work_params;
static bool ul_tx_work_active;

bool dect_phy_mac_ctrl_is_active(void)
{
	struct dect_phy_mac_radio_status radio;

	dect_phy_mac_radio_status_get(&radio);
	return mac_data.beacon_tx_on_going || mac_data.beacon_start_pending ||
	       dect_phy_mac_mesh_active() ||
	       dect_phy_mac_channel_active() || dect_phy_mac_cluster_beacon_is_running() ||
	       dect_phy_mac_client_is_active() || dect_phy_ctrl_ext_command_is_running() ||
	       dect_phy_ctrl_rx_is_ongoing() || radio.reservations || radio.operations ||
	       k_work_busy_get(&ul_tx_work.work) != 0;
}

static int dect_phy_mac_ctrl_ul_tx_queue(struct dect_phy_mac_ul_tx_params *params)
{
	uint16_t data_len;
	int max_data_len;
	int ret;

	ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_FT);
	if (ret) {
		return ret;
	}
	if (params->get_mdm_temp) {
		char data_str[DECT_DATA_MAX_LEN];
		int mdm_temperature = dect_phy_ctrl_modem_temperature_get();

		strcpy(data_str, params->tx_data_str);
		if (mdm_temperature == NRF_MODEM_DECT_PHY_TEMP_NOT_MEASURED) {
			ret = snprintf(params->tx_data_str, sizeof(params->tx_data_str),
				       "{\"data\":\"%s\",\"m_tmp\":\"N/A\"}", data_str);
		} else {
			ret = snprintf(params->tx_data_str, sizeof(params->tx_data_str),
				       "{\"data\":\"%s\",\"m_tmp\":\"%d\"}", data_str,
				       mdm_temperature);
		}
		if (ret < 0 || ret >= sizeof(params->tx_data_str)) {
			dect_mac_error(
				"Data too long to be encoded into JSON with modem temperature");
			return -EMSGSIZE;
		}
	}
	data_len = strlen(params->tx_data_str) + 1;

	if (!dect_phy_mac_cluster_beacon_is_running()) {
		dect_mac_error("Cluster beacon is not running");
		return -EINVAL;
	}
	if (!dect_phy_mac_ft_assoc_pt_is_associated(params->target_long_rd_id)) {
		dect_mac_error("PT with long RD ID %u is not associated",
			       params->target_long_rd_id);
		return -ENOENT;
	}

	max_data_len = dect_phy_mac_ft_assoc_max_sdu_len_get(
		DECT_PHY_MAC_CLUSTER_BEACON_TX_DATA_MAX_SLOTS,
		DECT_PHY_MAC_PDU_HEADER_SIZE + dect_phy_mac_security_overhead(),
		params->mcs);
	if (max_data_len <= 0) {
		dect_mac_error("No usable data capacity with MCS %d", params->mcs);
		return -EMSGSIZE;
	}

	ret = dect_phy_mac_ft_assoc_tx_data_add(params->target_long_rd_id,
						(const uint8_t *)params->tx_data_str, data_len,
						params->mcs, params->tx_power_dbm);
	if (ret == -ENOBUFS) {
		dect_mac_error("TX queue for PT %u is full", params->target_long_rd_id);
	} else if (ret) {
		dect_mac_error("Cannot queue data for PT %u: %d", params->target_long_rd_id, ret);
	} else if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
	}
	return ret;
}

static void dect_phy_mac_ctrl_ul_tx_worker(struct k_work *work_item)
{
	struct dect_phy_mac_ul_tx_params params = ul_tx_work_params;
	int ret;

	if (!ul_tx_work_active) {
		return;
	}
	ret = dect_phy_mac_ctrl_ul_tx_queue(&params);
	if (ret == -EINVAL || ret == -ENOENT || ret == -EMSGSIZE || ret == -EACCES ||
	    ret == -ESHUTDOWN) {
		dect_mac_warn("Periodic ul_tx to PT %u stopped", params.target_long_rd_id);
		ul_tx_work_active = false;
		return;
	}
	if (!ret) {
		dect_mac_print("Periodic ul_tx: data %s queued to PT %u", params.tx_data_str,
			   params.target_long_rd_id);
	}
	if (ul_tx_work_active) {
		k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &ul_tx_work,
					  K_SECONDS(ul_tx_work_params.interval_secs));
	}
}

int dect_phy_mac_ctrl_ul_tx(struct dect_phy_mac_ul_tx_params *params)
{
	struct dect_phy_mac_ul_tx_params tx_params = *params;
	struct k_work_sync sync;
	int ret;

	ul_tx_work_active = false;
	k_work_cancel_delayable_sync(&ul_tx_work, &sync);

	ret = dect_phy_mac_ctrl_ul_tx_queue(&tx_params);
	if (ret || params->interval_secs == 0) {
		return ret;
	}

	ul_tx_work_params = *params;
	ul_tx_work_active = true;
	k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &ul_tx_work,
				  K_SECONDS(params->interval_secs));
	return 0;
}

void dect_phy_mac_ctrl_ul_tx_stop(void)
{
	struct k_work_sync sync;

	ul_tx_work_active = false;
	k_work_cancel_delayable_sync(&ul_tx_work, &sync);
}

static void dect_phy_mac_ctrl_ul_tx_peer_stop(uint32_t long_rd_id)
{
	if (ul_tx_work_params.target_long_rd_id == long_rd_id) {
		dect_phy_mac_ctrl_ul_tx_stop();
	}
}

/**************************************************************************************************/

void dect_phy_mac_ctrl_paging_handle(uint32_t ft_long_rd_id)
{
	bool command_was_running = dect_phy_ctrl_ext_command_is_running();
	int ret;

	ret = dect_phy_mac_ctrl_role_require(DECT_PHY_MAC_DEVICE_TYPE_PT);
	if (ret) {
		return;
	}
	ret = dect_phy_ctrl_ext_command_start(mac_data.ext_cmd);
	if (ret) {
		dect_mac_error("(%s): Cannot respond to paging: %d", (__func__), ret);
		return;
	}

	ret = dect_phy_mac_client_paging_handle(ft_long_rd_id);
	if (ret) {
		dect_mac_warn("Cannot respond to paging from FT %u: %d", ft_long_rd_id, ret);
		if (!command_was_running) {
			dect_phy_ctrl_ext_command_stop();
		}
	}
}

/**************************************************************************************************/

static void dect_phy_mac_ctrl_th_phy_api_direct_pdc_rx_cb(
	struct dect_phy_commmon_op_pdc_rcv_params *params)
{
	dect_phy_mac_direct_pdc_handle(params);
}

void dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb(
	struct dect_phy_common_op_completed_params *params)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	bool harq_rx_completed = false;

	dect_phy_mac_client_harq_op_completed(params);
#endif

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (DECT_PHY_MAC_SA_DL_TX_HANDLE_IN_RANGE(params->handle)) {
		dect_phy_mac_sa_burst_stat_add(params->status == NRF_MODEM_DECT_PHY_SUCCESS ?
					       DECT_PHY_MAC_SA_STAT_FT_DL_TX_DONE :
					       DECT_PHY_MAC_SA_STAT_FT_DL_TX_FAILED, 1);
	} else if (DECT_PHY_MAC_SA_DL_RX_HANDLE_IN_RANGE(params->handle)) {
		dect_phy_mac_sa_burst_stat_add(params->status == NRF_MODEM_DECT_PHY_SUCCESS ?
					       DECT_PHY_MAC_SA_STAT_PT_DL_RX_DONE :
					       DECT_PHY_MAC_SA_STAT_PT_DL_RX_FAILED, 1);
	}
#endif

	if (params->status != NRF_MODEM_DECT_PHY_SUCCESS) {
		char tmp_str[128] = {0};
		char peer_str[24] = "";
		uint32_t suppressed = 0;
		uint32_t peer;

		if (params->status == NRF_MODEM_DECT_PHY_ERR_OP_CANCELED) {
			/* Intentionally cancelled - do not print PHY_ERR_OP_CANCELED */
			goto specific_handles;
		}
		if (params->status == NRF_MODEM_DECT_PHY_ERR_COMBINED_OP_FAILED) {
			/* The failure of the paired TX, for example LBT busy, is already printed */
			goto specific_handles;
		}
		(void)dect_phy_mac_stats_op_failed(params->handle, params->status);
		if (dect_phy_mac_cluster_beacon_ra_rx_failure_is_reported(params->handle)) {
			goto specific_handles;
		}
		if (!dect_phy_mac_stats_log_allowed(
			    DECT_PHY_MAC_STATS_LOG_OP_BASE +
				    dect_phy_mac_stats_op_class_get(params->handle),
			    &suppressed)) {
			goto specific_handles;
		}
		if (suppressed) {
			dect_mac_warn("%s: %u similar failures were not logged",
				      dect_phy_mac_stats_handle_name(params->handle), suppressed);
		}
		if (dect_phy_mac_client_harq_op_peer_get(params->handle, &peer)) {
			snprintk(peer_str, sizeof(peer_str), " (parent %u)", peer);
		}

		dect_common_utils_modem_phy_err_to_string(params->status, params->temperature,
							  tmp_str);
		if (params->handle == DECT_PHY_MAC_BEACON_TX_HANDLE) {
			dect_mac_error("%s: cannot TX beacon: %s", __func__, tmp_str);
		} else if (params->handle == DECT_PHY_MAC_BEACON_NW_TX_HANDLE) {
			dect_mac_warn("%s: cannot TX Network Beacon: %s", __func__, tmp_str);
		} else if (dect_phy_mac_client_harq_phy_op_is_tx(params->handle) ||
			   params->handle == DECT_PHY_MAC_CLIENT_RA_TX_HANDLE ||
			   params->handle == DECT_PHY_MAC_CLIENT_RA_TX_CONTINUOUS_HANDLE) {
			if (params->status == NRF_MODEM_DECT_PHY_ERR_LBT_CHANNEL_BUSY) {
				dect_mac_warn("%s: cannot TX client data due to LBT, "
					  "channel was busy%s",
					  __func__, peer_str);
			} else {
				dect_mac_error("%s: cannot TX client data%s: %s", __func__,
					       peer_str, tmp_str);
			}
		} else if (params->handle == DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN) {
			dect_mac_warn("%s: client associated bg scan failed: %s", __func__,
				      tmp_str);
		} else if (params->handle == DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE) {
			/* TODO: Only logs the scan failure; does not gate beacon TX or RA
			 * announcements. See DESIGN_mac.rst, Open questions:
			 * bounded LMS failure handling.
			 */
			dect_mac_warn("%s: cannot start LMS RSSI scan: %s", __func__, tmp_str);
		} else if (DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(params->handle)) {
			dect_mac_warn("%s: cannot start RA RX: %s, handle %d",
				__func__, tmp_str, params->handle);
		} else if (params->handle == DECT_PHY_MAC_BEACON_TX_DATA_HANDLE) {
			dect_mac_warn("%s: cannot TX data to PT: %s", __func__, tmp_str);
		} else if (params->handle == DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE) {
			dect_mac_warn("%s: cannot TX Keep Alive: %s", __func__, tmp_str);
		} else if (DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(params->handle)) {
			dect_mac_warn("%s: cannot TX HARQ response to PT: %s", __func__, tmp_str);
		} else if (params->handle == DECT_PHY_MAC_CLIENT_HARQ_RETX_TX_HANDLE) {
			dect_mac_warn("%s: cannot TX HARQ retransmission: %s", __func__, tmp_str);
		} else if (dect_phy_mac_client_harq_phy_op_is_rx(params->handle) ||
			   params->handle == DECT_PHY_MAC_CLIENT_HARQ_RX_HANDLE) {
			dect_mac_warn("%s: cannot RX HARQ response%s: %s", __func__, peer_str,
				      tmp_str);
		} else {
			dect_mac_error("%s: %s operation (handle %d) failed with status: %s",
				       __func__, dect_phy_mac_stats_handle_name(params->handle),
				       params->handle, tmp_str);
		}
	} else {
		if (dect_phy_mac_client_harq_phy_op_is_tx(params->handle) ||
		    params->handle == DECT_PHY_MAC_CLIENT_RA_TX_HANDLE ||
		    params->handle == DECT_PHY_MAC_CLIENT_RA_TX_CONTINUOUS_HANDLE) {
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
				dect_mac_print("Client data TX completed.");
			}
		} else if (params->handle == DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE) {
			dect_mac_print("TX for Association Request completed.");
		} else if (params->handle == DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE) {
			dect_mac_print("RX for Association Response completed.");
		} else if (DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_IN_RANGE(params->handle)) {
			dect_mac_print("Parent association operation %u completed.",
				       params->handle);
		} else if (params->handle == DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE) {
			dect_mac_print("Beacon TX for Association Resp completed.");
		} else if (params->handle == DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE) {
			dect_mac_print("TX for Association Release completed.");
		} else if (params->handle == DECT_PHY_MAC_BEACON_TX_DATA_HANDLE) {
			dect_mac_print("Beacon TX for data to PT completed.");
		} else if (params->handle == DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE) {
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
				dect_mac_print("TX for Keep Alive completed.");
			}
		} else if (params->handle == DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE) {
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
				dect_mac_print("RX for Keep Alive response completed.");
			}
		} else if (params->handle == DECT_PHY_MAC_CLIENT_HARQ_RETX_TX_HANDLE) {
			dect_mac_print("HARQ retransmission TX completed.");
		}
	}

specific_handles:
	dect_phy_mac_client_association_op_completed(params);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (params->status != NRF_MODEM_DECT_PHY_SUCCESS) {
		dect_phy_mac_client_harq_tx_op_failed(params->handle);
	}
	harq_rx_completed = dect_phy_mac_client_harq_rx_completed(params->handle);
#endif
	if (!dect_phy_mac_mesh_active() &&
	    !dect_phy_mac_cluster_beacon_is_running() && !dect_phy_mac_client_harq_tx_ongoing() &&
	    !dect_phy_mac_cluster_beacon_direct_active() &&
	    (dect_common_settings_mac_device_type_get() != DECT_PHY_MAC_DEVICE_TYPE_PT_FT ||
	     !dect_phy_mac_client_is_active()) &&
	    !dect_phy_mac_client_association_ongoing() &&
	    !dect_phy_mac_client_rach_tx_ongoing() &&
	   (params->handle == DECT_PHY_MAC_CLIENT_RA_TX_HANDLE ||
	    params->handle == DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE ||
	    DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_IN_RANGE(params->handle) ||
	    params->handle == DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE ||
	    params->handle == DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	    || harq_rx_completed
#endif
	    )) {
		dect_phy_ctrl_ext_command_stop();
	}

	/* In any case, let's update SFN for a next round in a scheduler */
	if (params->handle == DECT_PHY_MAC_BEACON_TX_HANDLE) {
		dect_phy_mac_cluster_beacon_update();
	}
}

/**************************************************************************************************/

static int dect_phy_mac_ctrl_init(void)
{
	memset(&mac_data, 0, sizeof(struct dect_phy_mac_ctrl_data));

	/* Register for modem and other needed callbacks served by dect_phy_ctrl */
	mac_data.ext_cmd.direct_pcc_rcv_cb = NULL;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	mac_data.ext_cmd.pcc_rcv_cb = dect_phy_mac_client_harq_pcc_handle;
#else
	mac_data.ext_cmd.pcc_rcv_cb = NULL;
#endif
	mac_data.ext_cmd.direct_pdc_rcv_cb = NULL;
	mac_data.ext_cmd.pdc_rcv_cb = NULL;
	mac_data.ext_cmd.op_complete_cb = dect_phy_mac_ctrl_th_phy_api_mdm_op_complete_cb;
	mac_data.ext_cmd.sett_changed_cb = NULL;
	mac_data.ext_cmd.channel_has_nbr_cb = NULL; /* MAC got its own dedicated for this */

	k_work_init(&beacon_starter_work_data.work, dect_phy_mac_ctrl_beacon_start_work_handler);
	k_work_init(&beacon_stopper_work_data.work, dect_phy_mac_ctrl_beacon_stop_work_handler);

	return 0;
}

SYS_INIT(dect_phy_mac_ctrl_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
