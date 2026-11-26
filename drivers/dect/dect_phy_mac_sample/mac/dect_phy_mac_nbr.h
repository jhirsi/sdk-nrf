/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_NBR_H
#define DECT_PHY_MAC_NBR_H

#include <zephyr/kernel.h>

#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sample_log.h"

#define DECT_PHY_MAC_MAX_NEIGBORS 16
/* Parent associations and their background scans; parent ID snapshots use MAX_NEIGBORS. */
#define DECT_PHY_MAC_MAX_PARENTS CONFIG_DECT_PHY_MAC_SAMPLE_MAX_PARENTS

/* Populated from cluster beacons & */
struct dect_phy_mac_nbr_info_list_item {
	bool reserved;

	uint16_t channel;

	uint32_t long_rd_id;
	uint16_t short_rd_id;

	uint32_t nw_id_24msb;
	uint8_t nw_id_8lsb;
	uint32_t nw_id_32bit;

	uint64_t time_rcvd_mdm_ticks;
	int64_t time_rcvd_shift_mdm_ticks;

	int8_t beacon_tx_power_dbm; /* Transmit Power of the beacon PHY header */
	dect_phy_mac_cluster_beacon_t beacon_msg;
	dect_phy_mac_random_access_resource_ie_t ra_ie; /* Supporting only one RA IE */
};

struct dect_phy_mac_nbr_info_list_item *
dect_phy_mac_nbr_info_get_by_long_rd_id(uint32_t long_rd_id);
bool dect_phy_mac_nbr_info_snapshot(uint32_t id, struct dect_phy_mac_nbr_info_list_item *out);
int dect_phy_mac_nbr_ids_get(uint32_t ids[DECT_PHY_MAC_MAX_NEIGBORS]);

bool dect_phy_mac_nbr_info_remove_by_long_rd_id(uint32_t long_rd_id);
void dect_phy_mac_nbr_info_clear_all(void);

bool dect_phy_mac_nbr_info_store_n_update(uint64_t const *rcv_time, uint16_t channel,
					  uint32_t nw_id_24msb, uint8_t nw_id_8lsb,
					  uint32_t long_rd_id, uint16_t short_rd_id,
					  int8_t beacon_tx_power_dbm,
					  dect_phy_mac_cluster_beacon_t *beacon_msg,
					  dect_phy_mac_random_access_resource_ie_t *ra_ie,
					  bool print_update);

/* The unicast TX power limit in the cluster of an FT, at most max_dbm */
int8_t dect_phy_mac_nbr_cluster_max_tx_power_get(uint32_t long_rd_id, int8_t max_dbm);

bool dect_phy_mac_nbr_is_in_channel(uint16_t channel);

void dect_phy_mac_nbr_status_print(dect_phy_mac_print_fn print, const void *context);

#endif /* DECT_PHY_MAC_NBR_H */
