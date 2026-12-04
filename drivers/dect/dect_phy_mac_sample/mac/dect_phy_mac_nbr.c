/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "dect_phy_mac_sample_log.h"

#include "dect_common.h"
#include "dect_common_utils.h"
#include "dect_app_time.h"
#include "dect_phy_common.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_nbr_bg_scan.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_security.h"

struct dect_phy_mac_nbr_info_list_item nbrs[DECT_PHY_MAC_MAX_NEIGBORS] = {0};

K_MUTEX_DEFINE(nbr_list_mutex);

struct dect_phy_mac_nbr_info_list_item *dect_phy_mac_nbr_info_get_by_long_rd_id(uint32_t long_rd_id)
{
	struct dect_phy_mac_nbr_info_list_item *found_nbr = NULL;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		if (nbrs[i].reserved && nbrs[i].long_rd_id == long_rd_id) {
			found_nbr = &nbrs[i];
			goto exit;
		}
	}
exit:
	k_mutex_unlock(&nbr_list_mutex);
	return found_nbr;
}

static bool dect_phy_mac_nbr_info_store(struct dect_phy_mac_nbr_info_list_item list_item)
{
	bool stored = false;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		if (!nbrs[i].reserved) {
			nbrs[i] = list_item;
			nbrs[i].reserved = true;
			stored = true;
			goto exit;
		}
	}
exit:
	k_mutex_unlock(&nbr_list_mutex);
	return stored;
}

bool dect_phy_mac_nbr_info_snapshot(uint32_t id, struct dect_phy_mac_nbr_info_list_item *out)
{
	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	struct dect_phy_mac_nbr_info_list_item *item =
		dect_phy_mac_nbr_info_get_by_long_rd_id(id);

	if (item) {
		*out = *item;
	}
	k_mutex_unlock(&nbr_list_mutex);
	return item != NULL;
}

int dect_phy_mac_nbr_ids_get(uint32_t ids[DECT_PHY_MAC_MAX_NEIGBORS])
{
	int count = 0;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(nbrs); i++) {
		if (nbrs[i].reserved) {
			ids[count++] = nbrs[i].long_rd_id;
		}
	}
	k_mutex_unlock(&nbr_list_mutex);
	return count;
}

bool dect_phy_mac_nbr_info_remove_by_long_rd_id(uint32_t long_rd_id)
{
	bool removed = false;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		if (nbrs[i].long_rd_id == long_rd_id) {
			nbrs[i].reserved = false;
			removed = true;
			break;
		}
	}
	k_mutex_unlock(&nbr_list_mutex);
	return removed;
}

void dect_phy_mac_nbr_info_clear_all(void)
{
	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	memset(nbrs, 0, DECT_PHY_MAC_MAX_NEIGBORS * sizeof(struct dect_phy_mac_nbr_info_list_item));
	dect_phy_mac_security_beacons_reset();
	k_mutex_unlock(&nbr_list_mutex);
}

bool dect_phy_mac_nbr_info_store_n_update(uint64_t const *rcv_time, uint16_t channel,
					  uint32_t nw_id_24msb, uint8_t nw_id_8lsb,
					  uint32_t long_rd_id, uint16_t short_rd_id,
					  int8_t beacon_tx_power_dbm,
					  dect_phy_mac_cluster_beacon_t *beacon_msg,
					  dect_phy_mac_random_access_resource_ie_t *ra_ie,
					  bool print_update)
{
	bool done = true;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	bool beacon_time_changed = false;
#endif
	struct dect_phy_mac_nbr_info_list_item *nbr_ptr;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	nbr_ptr = dect_phy_mac_nbr_info_get_by_long_rd_id(long_rd_id);

	if (!nbr_ptr) {
		/* Insert as a new one if there is room */
		struct dect_phy_mac_nbr_info_list_item nbr_info = {
			.channel = channel,
			.time_rcvd_mdm_ticks = *rcv_time,
			.long_rd_id = long_rd_id,
			.short_rd_id = short_rd_id,
			.nw_id_24msb = nw_id_24msb,
			.nw_id_8lsb = nw_id_8lsb,
			.nw_id_32bit = ((nw_id_24msb << 8) | nw_id_8lsb),
			.beacon_tx_power_dbm = beacon_tx_power_dbm,
			.beacon_msg = *beacon_msg,
			.ra_ie = *ra_ie,
			.time_rcvd_shift_mdm_ticks = 0,
		};

		if (!dect_phy_mac_nbr_info_store(nbr_info)) {
			dect_mac_error("%s: cannot store scanning nbr result for long rd id %u",
				   (__func__), long_rd_id);
			done = false;
		} else {
			dect_mac_print(
				"Neighbor with long rd id %u (0x%08x), short rd id %u (0x%04x), "
				"channel %d, stored to nbr list.",
				long_rd_id, long_rd_id, short_rd_id, short_rd_id, channel);
		}
	} else {
		/* Already existing beacon: update */
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		uint64_t prev_time_rcvd_mdm_ticks = nbr_ptr->time_rcvd_mdm_ticks;
#endif
		int64_t time_shift_mdm_ticks =
			dect_phy_mac_cluster_beacon_rcv_time_shift_calculate(
				nbr_ptr->beacon_msg.cluster_beacon_period,
				nbr_ptr->time_rcvd_mdm_ticks,
				*rcv_time);

		if (channel) {
			nbr_ptr->channel = channel;
		}
		nbr_ptr->short_rd_id = short_rd_id;
		nbr_ptr->nw_id_24msb = nw_id_24msb;
		nbr_ptr->nw_id_8lsb = nw_id_8lsb;
		nbr_ptr->nw_id_32bit = ((nw_id_24msb << 8) | nw_id_8lsb);
		nbr_ptr->time_rcvd_mdm_ticks = *rcv_time;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		beacon_time_changed = prev_time_rcvd_mdm_ticks != *rcv_time;
#endif
		nbr_ptr->time_rcvd_shift_mdm_ticks = time_shift_mdm_ticks;
		dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(
			long_rd_id, *rcv_time, time_shift_mdm_ticks);
		nbr_ptr->beacon_tx_power_dbm = beacon_tx_power_dbm;
		nbr_ptr->beacon_msg = *beacon_msg;
		nbr_ptr->ra_ie = *ra_ie; /* Note: storing only one RA IE */

		if (print_update) {
			dect_mac_print(
				"Neighbor with long rd id %u (0x%08x), short rd id %u (0x%04x), "
				"nw (24bit MSB: %u (0x%06x), 8bit LSB: %u (0x%02x)), channel %d\n"
				"  updated with time %llu (time shift %lld mdm ticks) to nbr list.",
				long_rd_id, long_rd_id, short_rd_id, short_rd_id, nw_id_24msb,
				nw_id_24msb, nw_id_8lsb, nw_id_8lsb, nbr_ptr->channel,
				nbr_ptr->time_rcvd_mdm_ticks, time_shift_mdm_ticks);
		}
	}
	k_mutex_unlock(&nbr_list_mutex);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	/* The client lock is taken after the neighbor list lock is released: the client takes the
	 * neighbor list lock while it holds its own lock (for example when it builds a data PDU),
	 * so the opposite order here would be a deadlock.
	 */
	if (beacon_time_changed && dect_phy_mac_client_association_exists(long_rd_id)) {
		dect_phy_mac_client_parent_beacon_timing_updated(long_rd_id);
	}
#endif
	return done;
}

int8_t dect_phy_mac_nbr_cluster_max_tx_power_get(uint32_t long_rd_id, int8_t max_dbm)
{
	struct dect_phy_mac_nbr_info_list_item *nbr;
	int8_t cluster_max_dbm = max_dbm;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	nbr = dect_phy_mac_nbr_info_get_by_long_rd_id(long_rd_id);
	if (nbr) {
		/* TS 103 636-4 V2.2.1, clause 5.1.6: the Clusters Max TX Power of the beacon,
		 * or without it the Transmit Power of the beacon PHY header, is the maximum
		 * for unicast in the cluster. Table 6.2.1-3b codes below 0100 are reserved.
		 */
		cluster_max_dbm =
			(nbr->beacon_msg.tx_pwr_bit &&
			 nbr->beacon_msg.max_phy_tx_power >=
				 DECT_PHY_MAC_CLUSTER_MAX_TX_POWER_MIN_CODE) ?
				dect_common_utils_phy_tx_power_to_dbm(
					nbr->beacon_msg.max_phy_tx_power) :
				nbr->beacon_tx_power_dbm;
	}
	k_mutex_unlock(&nbr_list_mutex);
	return MIN(cluster_max_dbm, max_dbm);
}

void dect_phy_mac_nbr_status_print(dect_phy_mac_print_fn print, const void *context)
{
	uint64_t time_now = dect_app_modem_time_now();
	bool any = false;

	print(context, "Other neighbors:");
	for (int i = 0; i < DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		struct dect_phy_mac_nbr_info_list_item nbr;

		/* Do not acquire client_lock while holding nbr_list_mutex. */
		k_mutex_lock(&nbr_list_mutex, K_FOREVER);
		nbr = nbrs[i];
		k_mutex_unlock(&nbr_list_mutex);
		if (nbr.reserved && !dect_phy_mac_client_association_exists(nbr.long_rd_id) &&
		    !dect_phy_mac_ft_assoc_pt_is_associated(nbr.long_rd_id)) {
			int64_t time_from_last_received_ms = MODEM_TICKS_TO_MS(
					time_now - nbr.time_rcvd_mdm_ticks);

			any = true;
			print(context, "  Neighbor long RD ID %u (0x%08x): short RD ID %u, "
				   "channel %u, network %u, last seen %lld ms ago",
				   nbr.long_rd_id, nbr.long_rd_id, nbr.short_rd_id,
				   nbr.channel, nbr.nw_id_32bit, time_from_last_received_ms);
		}
	}
	if (!any) {
		print(context, "  none");
	}
}

bool dect_phy_mac_nbr_is_in_channel(uint16_t channel)
{
	bool return_value = false;

	k_mutex_lock(&nbr_list_mutex, K_FOREVER);
	for (int i = 0; i < DECT_PHY_MAC_MAX_NEIGBORS; i++) {
		if (nbrs[i].reserved == true && channel == nbrs[i].channel) {
			return_value = true;
			break;
		}
	}

	k_mutex_unlock(&nbr_list_mutex);
	return return_value;
}
