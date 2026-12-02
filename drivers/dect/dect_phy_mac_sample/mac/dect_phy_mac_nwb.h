/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_NWB_H
#define DECT_PHY_MAC_NWB_H

#include <stdbool.h>
#include <stdint.h>

#include "dect_phy_mac_sample_log.h"

/* The Network Beacon channel and the Network Beacons that this RD has received.
 *
 * ETSI TS 103 636-4 V2.2.1, clause 5.1.5: the Network Beacon can be sent on a limited set of
 * channels to reduce the search time of other RDs, and it gives the channel and the time of the
 * next Cluster Beacon. The channel of the Network Beacon is a policy of the network, which the
 * specification leaves open.
 */

/* Most distinct cluster channels that dect_phy_mac_nwb_cluster_channels_get() returns */
#define DECT_PHY_MAC_NWB_CHANNELS_MAX 16

/* A Network Beacon of another RD */
struct dect_phy_mac_nwb_beacon {
	uint32_t long_rd_id;
	uint32_t network_id;
	/* The channel where the Network Beacon was received */
	uint16_t channel;
	/* The cluster channel of the next Cluster Beacon */
	uint16_t next_channel;
	/* The current cluster channel when the Network Beacon gives it, otherwise 0 */
	uint16_t current_channel;
	/* The start of the received packet on the modem time */
	uint64_t rx_time;
	/* Time to next of the Network Beacon, relative to the start of the packet */
	uint32_t time_to_next_us;
	/* The Cluster Beacon period of the sender */
	uint32_t cluster_period_ms;
	/* RSSI-2 of the received Network Beacon in 0.5 dBm steps, or
	 * NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED
	 */
	int16_t rssi_2;
	/* The transmit power of the sender in dBm, from the PHY header of the Network Beacon.
	 * The path loss is this minus the RSSI. A full table keeps the lowest path loss, and
	 * dect_phy_mac_nwb_target_get() selects it and skips an RSSI below
	 * association.min_sensitivity_dbm.
	 */
	int8_t tx_power_dbm;
};

/* The Network Beacon channel setting of the nw_beacon.channel: DECT_NW_BEACON_CHANNEL_NOT_USED
 * takes the Kconfig value, 0 is the cluster channel, and any other value is a channel.
 */
void dect_phy_mac_nwb_channel_set(uint16_t setting);

/* The channel of the Network Beacon on the configured band, or 0 for the cluster channel */
uint16_t dect_phy_mac_nwb_channel_get(void);

/* Validity of a value of the setting on a band */
bool dect_phy_mac_nwb_channel_setting_valid(uint16_t band, uint16_t setting);

/* Stores or refreshes a Network Beacon of another RD, now_ms is the uptime. The table is
 * small. A new RD takes a free or an expired entry. Otherwise it replaces the entry with the
 * highest path loss (an RSSI that was not measured is the worst) when its own path loss is lower
 * than that, and is not stored when it is not.
 */
void dect_phy_mac_nwb_observe(const struct dect_phy_mac_nwb_beacon *beacon, int64_t now_ms);

/* The cluster channels that received Network Beacons announce, without duplicates. They are
 * the channels that a new cluster must not take. Returns the number of channels.
 */
int dect_phy_mac_nwb_cluster_channels_get(uint16_t *channels, int max_count, int64_t now_ms);

/* The Cluster Beacon to receive next, from the received Network Beacon with the lowest path
 * loss (TX power minus RSSI, so a sender that transmits with a high power is not preferred
 * only for its RSSI), and among equal ones with the earliest next Cluster Beacon not before
 * not_before. A Network Beacon with an RSSI below association.min_sensitivity_dbm or not
 * measured does not count (clause 5.1.4), and neither does one that is scanned or expired.
 * Only the Network Beacon of the RD only_rd_id counts when it is not 0. Returns false when no
 * such Network Beacon is known.
 */
bool dect_phy_mac_nwb_target_get(uint64_t not_before, int64_t now_ms, uint32_t only_rd_id,
				 uint16_t *channel, uint64_t *beacon_time, uint32_t *long_rd_id);

/* A scan of the target did not find the Cluster Beacon: the entry is dropped after two tries */
void dect_phy_mac_nwb_target_failed(uint32_t long_rd_id);

/* A scan of the target found the Cluster Beacons. The target is not selected again until a new
 * Network Beacon of the RD arrives, so that a cluster that Mesh does not use as a parent does not
 * keep the PT from the other clusters.
 */
void dect_phy_mac_nwb_target_scanned(uint32_t long_rd_id);

/* Print the Network Beacon channel and the table of the received Network Beacons */
void dect_phy_mac_nwb_status_print(dect_phy_mac_print_fn print, const void *context,
				   int64_t now_ms);

/* Forget the received Network Beacons */
void dect_phy_mac_nwb_clear(void);

/* Number of Network Beacons received since the last clear, for tests and diagnostics */
uint32_t dect_phy_mac_nwb_received_count(void);

#endif /* DECT_PHY_MAC_NWB_H */
