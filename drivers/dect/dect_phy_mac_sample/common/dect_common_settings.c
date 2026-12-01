/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <zephyr/settings/settings.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/byteorder.h>
#include <nrf_modem_dect_phy.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_liveness.h"

static uint8_t mac_device_type = DECT_PHY_MAC_DEVICE_TYPE_PT;
static uint8_t mac_beacon_rx_failures = CONFIG_DECT_PHY_MAC_SAMPLE_PT_MAX_BEACON_RX_FAILURES;
static uint8_t mac_backend = DECT_PHY_MAC_BACKEND_AUTO;
static uint32_t mac_cluster_beacon_period = DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS;
static uint32_t mac_nw_join_target;
/* INT8_MAX follows the TX power maximum: set only by the networking settings */
static int8_t mac_cluster_beacon_tx_power_dbm = INT8_MAX;
static int8_t mac_cluster_max_tx_power_dbm = INT8_MAX;
static uint16_t mac_max_neighbors = DECT_PHY_MAC_FT_ASSOC_MAX_PTS;
static int8_t mac_min_sensitivity_dbm = -100;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_PT_UL_PERIOD)
#define PT_UL_PERIOD_DEFAULT CONFIG_DECT_PHY_MAC_SAMPLE_PT_UL_PERIOD
#else
#define PT_UL_PERIOD_DEFAULT 0
#endif
/* ETSI TS 103 636-4 V2.2.1, Table 6.4.3.18-1: ULPeriod code 4 is 5 minutes */
#define PT_UL_PERIOD_LOW_POWER 4
static uint8_t mac_pt_ul_period = PT_UL_PERIOD_DEFAULT;
static uint32_t mac_neighbor_inactivity_ms =
	CONFIG_DECT_PHY_MAC_SAMPLE_FT_NEIGHBOR_INACTIVITY_TIMER_MS;
static uint8_t mac_dlc_sdu_lifetime = CONFIG_DECT_PHY_MAC_SAMPLE_DLC_SDU_LIFETIME;
static uint8_t mac_dlc_release_count = CONFIG_DECT_PHY_MAC_SAMPLE_DLC_DISCARD_RELEASE_ASSOC_COUNT;
static struct dect_phy_mac_mesh_feasible mesh_feasible = {.cost = UINT8_MAX};
static bool mesh_feasible_corrupt;

static bool mesh_feasible_valid(const struct dect_phy_mac_mesh_feasible *value)
{
	return value->sink ?
		(value->local && value->local < 0xfffffffdU && value->sink < 0xfffffffdU &&
		 value->sink != value->local && value->cost && value->cost < UINT8_MAX) :
		value->cost == UINT8_MAX;
}

int dect_common_settings_mesh_feasible_get(struct dect_phy_mac_mesh_feasible *value)
{
	if (mesh_feasible_corrupt) {
		return -EBADMSG;
	}
	*value = mesh_feasible;
	return 0;
}

int dect_common_settings_mesh_feasible_set(const struct dect_phy_mac_mesh_feasible *value)
{
	uint8_t encoded[13];

	if (!mesh_feasible_valid(value)) {
		dect_mac_error("Invalid Mesh feasible route");
		return -EINVAL;
	}
	sys_put_be32(value->network, encoded);
	sys_put_be32(value->local, encoded + 4);
	sys_put_be32(value->sink, encoded + 8);
	encoded[12] = value->cost;
	int ret = settings_save_one(
		DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY,
		encoded, sizeof(encoded));

	if (ret) {
		dect_mac_error("Cannot save Mesh feasible route: %d", ret);
		return ret;
	}
	mesh_feasible = *value;
	mesh_feasible_corrupt = false;
	return 0;
}

enum dect_phy_mac_backend_mode dect_common_settings_mac_backend_mode_get(void)
{
	return mac_backend;
}

bool dect_common_settings_mac_backend_get(void)
{
	return mac_device_type != DECT_PHY_MAC_DEVICE_TYPE_PT &&
		(mac_backend == DECT_PHY_MAC_BACKEND_ON ||
		 (mac_backend == DECT_PHY_MAC_BACKEND_AUTO &&
		  mac_device_type == DECT_PHY_MAC_DEVICE_TYPE_FT));
}

int dect_common_settings_mac_backend_set(enum dect_phy_mac_backend_mode mode)
{
	if (mode != DECT_PHY_MAC_BACKEND_OFF && mode != DECT_PHY_MAC_BACKEND_ON &&
	    mode != DECT_PHY_MAC_BACKEND_AUTO) {
		dect_mac_error("Backend connection must be off, on, or auto");
		return -EINVAL;
	}
	if (mode != mac_backend && dect_phy_mac_ctrl_is_active()) {
		dect_mac_error("Stop MAC roles and traffic before changing backend connection");
		return -EBUSY;
	}
	uint8_t value = mode;
	int err = settings_save_one(DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_BACKEND_KEY,
				    &value, sizeof(value));

	if (err) {
		dect_mac_error("Cannot save MAC backend connection: %d", err);
		return err;
	}
	mac_backend = value;
	return 0;
}

uint32_t dect_common_settings_mac_cluster_beacon_period_get(void)
{
	return mac_cluster_beacon_period;
}

uint32_t dect_common_settings_mac_nw_join_target_get(void)
{
	return mac_nw_join_target;
}

int8_t dect_common_settings_mac_cluster_beacon_tx_power_get(void)
{
	int8_t power = MIN(mac_cluster_beacon_tx_power_dbm,
			   dect_common_settings_ref_get()->tx.power_dbm);
	int8_t cluster_max = dect_common_settings_mac_cluster_max_tx_power_get();

	/* TS 103 636-4 V2.2.1, clause 5.1.6 and Table 6.2.1-3b: below -12 dBm the
	 * cluster limit cannot be encoded, so the beacon PHY power conveys the limit.
	 */
	if (cluster_max < DECT_PHY_MAC_CLUSTER_MAX_TX_POWER_MIN_DBM) {
		power = MIN(power, cluster_max);
	}
	return power;
}

int8_t dect_common_settings_mac_cluster_max_tx_power_get(void)
{
	return MIN(mac_cluster_max_tx_power_dbm, dect_common_settings_ref_get()->tx.power_dbm);
}

uint16_t dect_common_settings_mac_max_neighbors_get(void)
{
	return mac_max_neighbors;
}

int8_t dect_common_settings_mac_min_sensitivity_get(void)
{
	return mac_min_sensitivity_dbm;
}

int dect_common_settings_mac_nw_join_target_set(uint32_t value)
{
	if (value >= 0xfffffffdU) {
		dect_mac_error("Invalid network join target: %u", value);
		return -EINVAL;
	}
	if (value != mac_nw_join_target && dect_phy_mac_ctrl_is_active()) {
		dect_mac_error("Stop MAC roles and traffic before changing network join target");
		return -EBUSY;
	}
	uint8_t encoded[4];

	sys_put_be32(value, encoded);
	int ret = settings_save_one(
		DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_NW_JOIN_TARGET_KEY,
		encoded, sizeof(encoded));

	if (ret) {
		dect_mac_error("Cannot save network join target: %d", ret);
		return ret;
	}
	mac_nw_join_target = value;
	return 0;
}

int dect_common_settings_mac_cluster_beacon_period_set(uint32_t value)
{
	if (!value || !dect_phy_mac_cluster_beacon_interval_valid(value)) {
		dect_mac_error("Invalid cluster beacon period: %u ms", value);
		return -EINVAL;
	}
	if (value != mac_cluster_beacon_period && dect_phy_mac_ctrl_is_active()) {
		dect_mac_error("Stop MAC roles and traffic before changing cluster beacon period");
		return -EBUSY;
	}
	uint8_t encoded[4];

	sys_put_be32(value, encoded);
	int ret = settings_save_one(
		DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY,
		encoded, sizeof(encoded));

	if (ret) {
		dect_mac_error("Cannot save cluster beacon period: %d", ret);
		return ret;
	}
	mac_cluster_beacon_period = value;
	return 0;
}

uint8_t dect_common_settings_mac_beacon_rx_failures_get(void)
{
	return mac_beacon_rx_failures;
}

int dect_common_settings_mac_beacon_rx_failures_set(unsigned int value)
{
	if (value > UINT8_MAX) {
		dect_mac_error("MAC beacon RX failure threshold must be 0..255");
		return -EINVAL;
	}
	uint8_t stored = value;
	int err = settings_save_one(
		DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY,
		&stored, sizeof(stored));

	if (err) {
		dect_mac_error("Cannot save MAC beacon RX failure threshold: %d", err);
		return err;
	}
	mac_beacon_rx_failures = stored;
	dect_mac_print("MAC beacon RX failure threshold set to %u (0 disables)", stored);
	return 0;
}

enum dect_phy_mac_device_type dect_common_settings_mac_device_type_get(void)
{
	return mac_device_type;
}

const char *dect_common_settings_mac_device_type_str(enum dect_phy_mac_device_type type)
{
	switch (type) {
	case DECT_PHY_MAC_DEVICE_TYPE_PT:
		return "PT";
	case DECT_PHY_MAC_DEVICE_TYPE_FT:
		return "FT";
	case DECT_PHY_MAC_DEVICE_TYPE_PT_FT:
		return "PT-FT";
	default:
		return "invalid";
	}
}

int dect_common_settings_mac_device_type_set(enum dect_phy_mac_device_type type)
{
	uint8_t value = type;
	int err;

	if (type != DECT_PHY_MAC_DEVICE_TYPE_PT && type != DECT_PHY_MAC_DEVICE_TYPE_FT &&
	    type != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		dect_mac_error("Invalid MAC device type: %d", type);
		return -EINVAL;
	}
	if (type != mac_device_type && dect_phy_mac_ctrl_is_active()) {
		dect_mac_error("Stop MAC roles and traffic before changing device type");
		return -EBUSY;
	}
	err = settings_save_one(DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY,
				&value, sizeof(value));
	if (err) {
		dect_mac_error("Cannot save MAC device type: %d", err);
		return err;
	}
	mac_device_type = value;
	dect_mac_print("MAC device type set to %s", dect_common_settings_mac_device_type_str(type));
	return 0;
}

static const struct dect_phy_settings_common_tx phy_tx_common_settings = {
	.power_dbm = DECT_PHY_SETT_DEFAULT_TX_POWER_DBM,
	.mcs = DECT_PHY_SETT_DEFAULT_TX_MCS,
};

static const struct dect_phy_settings_common_rx phy_rx_common_settings = {
	.expected_rssi_level = DECT_PHY_SETT_DEFAULT_RX_EXPECTED_RSSI_LEVEL,
};

static const struct dect_phy_settings_harq phy_harq_common_settings = {
	.mdm_init_harq_expiry_time_us = 2500000,
	.mdm_init_harq_process_count = DECT_PHY_SETT_MDM_HARQ_RX_PROCESS_COUNT,
	.harq_feedback_rx_delay_subslot_count = 4,
	.harq_feedback_rx_subslot_count = 18,
	.harq_feedback_tx_delay_subslot_count = 4,
};

static const struct dect_phy_settings_scheduler phy_scheduler_common_settings = {
	.scheduling_delay_us = DECT_PHY_API_SCHEDULER_OFFSET_US,
};

static const struct dect_phy_settings_rssi_scan phy_rssi_scan_settings_data = {
	.result_verdict_type = DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_ALL,
	.time_per_channel_ms =
		(DECT_PHY_SETT_DEFAULT_BEACON_TX_INTERVAL_SECS * 1000) + 10,
	.type_subslots_params.scan_suitable_percent = DECT_PHY_SETT_DEFAULT_SCAN_SUITABLE_PERCENT,

	.busy_threshold = DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MAX,
	.free_threshold = DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MIN,
};

static const struct dect_phy_settings_common phy_common_settings_data = {
	.network_id = DECT_PHY_DEFAULT_NETWORK_ID,
	.transmitter_id = DECT_PHY_DEFAULT_TRANSMITTER_LONG_RD_ID,
	.band_nbr = 1,
	.activate_at_startup = true,
	.startup_radio_mode = NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY,
};
static const struct dect_phy_settings_certification phy_certification_common_settings = {
	.tx_cw_ctrl_on = false,
	.tx_cw_ctrl_channel = 1665,
	.tx_cw_ctrl_pwr_dbm = DECT_PHY_SETT_DEFAULT_TX_POWER_DBM,
	.tx_stf_cover_seq_on = true,
	.rx_stf_cover_seq_on = true,
	.network_id_validation_on = true,
};

static const struct dect_phy_settings phy_settings_data_defaults = {
	.common = phy_common_settings_data,
	.scheduler = phy_scheduler_common_settings,
	.rssi_scan = phy_rssi_scan_settings_data,
	.harq = phy_harq_common_settings,
	.tx = phy_tx_common_settings,
	.rx = phy_rx_common_settings,
	.cert = phy_certification_common_settings,
	.rach = {
		.start_subslot = DECT_PHY_MAC_CLUSTER_BEACON_RA_START_SUBSLOT,
		.length_slots = DECT_PHY_MAC_CLUSTER_BEACON_RA_LENGTH_SLOTS,
		.max_transmission_length_slots = 4,
		.response_window_length = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN,
		.cw_min_sig = 1,
		.cw_max_sig = 7,
		.repetition = DECT_PHY_MAC_CLUSTER_BEACON_RA_REPETITION,
		.fill_percentage = 50,
	},
};
static struct dect_phy_settings phy_settings_data = phy_settings_data_defaults;

void dect_common_settings_l2_apply(const struct dect_phy_settings *runtime_settings,
				 enum dect_phy_mac_device_type role, uint8_t failures,
				 uint32_t period_ms, uint32_t target, int8_t beacon_tx_power_dbm,
				 int8_t cluster_max_tx_power_dbm, uint16_t max_neighbors,
				 int8_t min_sensitivity_dbm)
{
	phy_settings_data = *runtime_settings;
	mac_device_type = role;
	mac_beacon_rx_failures = failures;
	mac_cluster_beacon_period = period_ms;
	mac_nw_join_target = target;
	mac_cluster_beacon_tx_power_dbm = beacon_tx_power_dbm;
	mac_cluster_max_tx_power_dbm = cluster_max_tx_power_dbm;
	mac_max_neighbors = max_neighbors;
	mac_min_sensitivity_dbm = min_sensitivity_dbm;
}

/**************************************************************************************************/

int dect_common_settings_write(struct dect_phy_settings *dect_common_sett)
{
	if (dect_phy_mac_mesh_active() &&
	    (dect_common_sett->common.network_id != phy_settings_data.common.network_id ||
	     dect_common_sett->common.transmitter_id != phy_settings_data.common.transmitter_id ||
	     dect_common_sett->common.band_nbr != phy_settings_data.common.band_nbr)) {
		dect_mac_error("Stop Mesh before changing network, RD ID or band");
		return -EBUSY;
	}
	int ret = settings_save_one(DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_COMMON_CONFIG_KEY,
				    dect_common_sett, sizeof(struct dect_phy_settings));
	uint16_t orig_short_rd_id = phy_settings_data.common.short_rd_id;

	if (ret) {
		dect_mac_error("Cannot save dect common settings, err: %d", ret);
		return ret;
	}

	phy_settings_data = *dect_common_sett;

	/* Short RD ID is generated at boot but we store it in settings */
	phy_settings_data.common.short_rd_id = orig_short_rd_id;
	dect_mac_print("dect common settings saved");

	return ret;
}

void dect_common_settings_dlc_apply(uint8_t sdu_lifetime, uint8_t release_count)
{
	mac_dlc_sdu_lifetime = sdu_lifetime;
	mac_dlc_release_count = release_count;
}

void dect_common_settings_mac_neighbor_inactivity_apply(uint32_t timer_ms)
{
	mac_neighbor_inactivity_ms = timer_ms;
}

void dect_common_settings_mac_pt_ul_period_apply(bool low_power)
{
	mac_pt_ul_period = low_power ? MAX(PT_UL_PERIOD_DEFAULT, PT_UL_PERIOD_LOW_POWER) :
				       PT_UL_PERIOD_DEFAULT;
}

uint8_t dect_common_settings_mac_pt_ul_period_get(void)
{
	return mac_pt_ul_period;
}

uint32_t dect_common_settings_mac_neighbor_inactivity_get(void)
{
	return mac_neighbor_inactivity_ms;
}

uint32_t dect_common_settings_dlc_release_window_ms_get(void)
{
	return dect_phy_mac_liveness_release_window_ms(mac_dlc_sdu_lifetime, mac_dlc_release_count);
}

int dect_common_settings_defaults_set(void)
{
	int ret = dect_common_settings_mac_device_type_set(DECT_PHY_MAC_DEVICE_TYPE_PT);

	if (ret) {
		return ret;
	}
	ret = dect_common_settings_mac_beacon_rx_failures_set(
		CONFIG_DECT_PHY_MAC_SAMPLE_PT_MAX_BEACON_RX_FAILURES);
	if (ret) {
		return ret;
	}
	ret = dect_common_settings_mac_backend_set(DECT_PHY_MAC_BACKEND_AUTO);
	if (ret) {
		return ret;
	}
	ret = dect_common_settings_mac_cluster_beacon_period_set(
		DECT_PHY_MAC_CLUSTER_BEACON_INTERVAL_MS);
	if (ret) {
		return ret;
	}
	ret = dect_common_settings_mac_nw_join_target_set(0);
	if (ret) {
		return ret;
	}
	ret = settings_save_one(DECT_PHY_SETT_TREE_KEY "/" DECT_PHY_SETT_COMMON_CONFIG_KEY,
				    &phy_settings_data_defaults, sizeof(struct dect_phy_settings));
	uint16_t orig_short_rd_id = phy_settings_data.common.short_rd_id;

	if (ret) {
		dect_mac_error("Cannot set dect default settings, err: %d", ret);
		return ret;
	}
	memcpy(&phy_settings_data, &phy_settings_data_defaults, sizeof(struct dect_phy_settings));

	/* Short RD ID is generated at boot but we store it in settings */
	phy_settings_data.common.short_rd_id = orig_short_rd_id;

	dect_mac_print("Default settings set.");

	return ret;
}

int dect_common_settings_read(struct dect_phy_settings *dect_common_sett)
{
	memcpy(dect_common_sett, &phy_settings_data, sizeof(struct dect_phy_settings));
	return 0;
}

struct dect_phy_settings *dect_common_settings_ref_get(void)
{
	return &phy_settings_data;
}

static int dect_common_settings_handler(const char *key, size_t len, settings_read_cb read_cb,
					void *cb_arg)
{
	int ret = 0;

	if (strcmp(key, DECT_PHY_SETT_MAC_NW_JOIN_TARGET_KEY) == 0) {
		uint8_t encoded[4];

		if (len != sizeof(encoded)) {
			dect_mac_error("Invalid network join target setting length: %zu", len);
			return -EINVAL;
		}
		ret = read_cb(cb_arg, encoded, sizeof(encoded));
		if (ret != sizeof(encoded)) {
			dect_mac_error("Cannot read network join target setting: %d", ret);
			return ret < 0 ? ret : -EINVAL;
		}
		uint32_t value = sys_get_be32(encoded);

		if (value >= 0xfffffffdU) {
			dect_mac_error("Invalid stored network join target: %u", value);
			return -EINVAL;
		}
		mac_nw_join_target = value;
		return 0;
	}
	if (strcmp(key, DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY) == 0) {
		uint8_t encoded[4];

		if (len != sizeof(encoded)) {
			dect_mac_error("Invalid cluster beacon period setting length: %zu", len);
			return -EINVAL;
		}
		ret = read_cb(cb_arg, encoded, sizeof(encoded));
		if (ret != sizeof(encoded)) {
			dect_mac_error("Cannot read cluster beacon period: %d", ret);
			return ret < 0 ? ret : -EIO;
		}
		uint32_t value = sys_get_be32(encoded);

		if (!value || !dect_phy_mac_cluster_beacon_interval_valid(value)) {
			dect_mac_error("Invalid stored cluster beacon period: %u ms", value);
			return -EINVAL;
		}
		mac_cluster_beacon_period = value;
		return 0;
	}
	if (strcmp(key, DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY) == 0) {
		uint8_t encoded[13];

		mesh_feasible_corrupt = true;
		if (len != sizeof(encoded)) {
			dect_mac_error("Invalid Mesh feasible route length: %zu", len);
			return -EINVAL;
		}
		ret = read_cb(cb_arg, encoded, sizeof(encoded));
		if (ret != sizeof(encoded)) {
			dect_mac_error("Cannot read Mesh feasible route: %d", ret);
			return ret < 0 ? ret : -EIO;
		}
		struct dect_phy_mac_mesh_feasible value = {
			.network = sys_get_be32(encoded),
			.local = sys_get_be32(encoded + 4),
			.sink = sys_get_be32(encoded + 8),
			.cost = encoded[12],
		};

		if (!mesh_feasible_valid(&value)) {
			dect_mac_error("Invalid stored Mesh feasible route");
			return -EINVAL;
		}
		mesh_feasible = value;
		mesh_feasible_corrupt = false;
		return 0;
	}
	if (strcmp(key, DECT_PHY_SETT_MAC_BACKEND_KEY) == 0) {
		uint8_t value;

		if (len != sizeof(value)) {
			dect_mac_error("Invalid MAC backend setting length: %zu", len);
			return -EINVAL;
		}
		ret = read_cb(cb_arg, &value, sizeof(value));
		if (ret != sizeof(value)) {
			dect_mac_error("Cannot read MAC backend setting: %d", ret);
			return ret < 0 ? ret : -EIO;
		}
		if (value > DECT_PHY_MAC_BACKEND_AUTO) {
			dect_mac_error("Invalid stored MAC backend setting: %u", value);
			return -EINVAL;
		}
		mac_backend = value;
		return 0;
	}
	if (strcmp(key, DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY) == 0) {
		uint8_t value;

		if (len != sizeof(value)) {
			dect_mac_error("Invalid MAC beacon RX failure threshold length: %zu", len);
			return -EINVAL;
		}
		ret = read_cb(cb_arg, &value, sizeof(value));
		if (ret != sizeof(value)) {
			dect_mac_error("Cannot read MAC beacon RX failure threshold: %d", ret);
			return ret < 0 ? ret : -EIO;
		}
		mac_beacon_rx_failures = value;
		return 0;
	}
	if (strcmp(key, DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY) == 0) {
		uint8_t value;

		if (len != sizeof(value)) {
			dect_mac_error("Invalid MAC device type setting length: %zu", len);
			return -EINVAL;
		}
		ret = read_cb(cb_arg, &value, sizeof(value));
		if (ret != sizeof(value)) {
			dect_mac_error("Cannot read MAC device type: %d", ret);
			return ret < 0 ? ret : -EIO;
		}
		if (value != DECT_PHY_MAC_DEVICE_TYPE_PT && value != DECT_PHY_MAC_DEVICE_TYPE_FT &&
		    value != DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
			dect_mac_error("Invalid stored MAC device type: %u", value);
			return -EINVAL;
		}
		mac_device_type = value;
		return 0;
	}
	if (strcmp(key, DECT_PHY_SETT_COMMON_CONFIG_KEY) == 0) {
		ret = read_cb(cb_arg, &phy_settings_data, sizeof(phy_settings_data));
		if (ret < 0) {
			printk("Failed to read dect phy_settings_data, error: %d", ret);
			return ret;
		}
		return 0;
	}
	return -ENOENT;
}

static struct settings_handler cfg = {.name = DECT_PHY_SETT_TREE_KEY,
				      .h_set = dect_common_settings_handler};

int dect_common_settings_init(void)
{
	static bool initialized;
	int ret = 0;

	if (initialized) {
		return 0;
	}
	/* Set the initial defaults from the code: */
	phy_settings_data.common = phy_common_settings_data;

	/* MAC spec: 4.2.3.3: short rd id is in range of 0x0001-0xFFFE */
	phy_settings_data.common.short_rd_id = (sys_rand16_get() % 0xFFFE) + 1;

	phy_settings_data.scheduler = phy_scheduler_common_settings;
	phy_settings_data.rssi_scan = phy_rssi_scan_settings_data;

	ret = settings_subsys_init();
	if (ret) {
		printk("(%s): failed to initialize settings subsystem, error: %d", (__func__), ret);
		return ret;
	}
	ret = settings_register(&cfg);
	if (ret) {
		printk("Cannot register settings handler %d", ret);
		return ret;
	}
	ret = settings_load_subtree(DECT_PHY_SETT_TREE_KEY);
	if (ret) {
		printk("(%s): cannot load settings %d", (__func__), ret);
		return ret;
	}
	initialized = true;
	return 0;
}

SYS_INIT(dect_common_settings_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
