/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_COMMON_H
#define DECT_PHY_MAC_COMMON_H

#include <zephyr/kernel.h>
#include <stdint.h>

/******************************************************************************/

struct dect_phy_mac_beacon_start_params {
	uint16_t beacon_channel;
	int8_t tx_power_dbm;
	/* Clusters Max TX Power: the unicast TX power limit in the cluster */
	int8_t cluster_max_tx_power_dbm;
	uint32_t beacon_interval_ms;
};

struct dect_phy_mac_beacon_scan_params {
	uint32_t duration_secs;
	uint32_t channel;
	int32_t expected_rssi_level;
	bool clear_nbr_cache_before_scan;
	bool suspend_scheduler;

	int8_t busy_rssi_limit;
	int8_t free_rssi_limit;
	uint16_t rssi_interval_secs;
};

struct dect_phy_mac_rach_tx_params {
	uint32_t target_long_rd_id;
	uint32_t security_epoch;
	bool get_mdm_temp;
	uint8_t mcs;
	int8_t tx_power_dbm;
	uint16_t interval_secs;

	uint16_t dlc_data_length;
	bool dlc_routed;
	bool dlc_extension;
	bool dlc_serv_1; /* DLC service type 1 header: complete SDU or segment to a parent */
	uint8_t dlc_seg_info;
	uint16_t dlc_sequence;
	uint16_t dlc_offset;
	/* Optional second DLC SDU or segment in the same PDU (PT DLC packing). Its data follows the
	 * data of the first in tx_data_str.
	 */
	uint16_t dlc2_data_length;
	bool dlc2_routed;
	bool dlc2_extension;
	uint8_t dlc2_seg_info;
	uint16_t dlc2_sequence;
	uint16_t dlc2_offset;
	char tx_data_str[DECT_DATA_MAX_LEN]; /* Note: cannot be that much on payload */
};

struct dect_phy_mac_tx_raw_params {
	uint32_t target_long_rd_id;
	uint8_t mcs;
	int8_t tx_power_dbm;
	uint16_t pdu_len;
	uint8_t pdu_data[DECT_DATA_MAX_LEN];
};

struct dect_phy_mac_ul_tx_params {
	uint32_t target_long_rd_id;
	bool get_mdm_temp;
	uint8_t mcs;
	int8_t tx_power_dbm;
	uint16_t interval_secs;

	char tx_data_str[DECT_DATA_MAX_LEN];
};

struct dect_phy_mac_associate_params {
	uint32_t target_long_rd_id;
	uint8_t mcs;
	int8_t tx_power_dbm;
};

/******************************************************************************/

#endif /* DECT_PHY_MAC_COMMON_H */
