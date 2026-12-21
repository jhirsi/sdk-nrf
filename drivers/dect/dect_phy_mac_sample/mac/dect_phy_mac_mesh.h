/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_MESH_H
#define DECT_PHY_MAC_MESH_H

#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sample_log.h"

struct dect_mesh_status;

#define DECT_PHY_MAC_MESH_MAX_CHANNELS 4

int dect_phy_mac_mesh_start(const uint16_t *channels, uint8_t count);
int dect_phy_mac_mesh_start_auto(const uint16_t *channels, uint8_t count);
int dect_phy_mac_mesh_settings_set(bool enabled);
void dect_phy_mac_mesh_stop(void);
/* Notifies Mesh that the cluster beacon stopped. An explicit user stop abandons recovery and
 * prevents automatic restart; a failure stop (such as a failed parent mode update) clears
 * ownership and schedules a retry.
 */
void dect_phy_mac_mesh_cluster_stopped(bool explicit_stop);
int dect_phy_mac_mesh_reset(void);
bool dect_phy_mac_mesh_active(void);
bool dect_phy_mac_mesh_stopping(void);
void dect_phy_mac_mesh_status_print(dect_phy_mac_print_fn print, const void *context);
void dect_phy_mac_mesh_status_get(struct dect_mesh_status *status);
bool dect_phy_mac_mesh_route_get(dect_phy_mac_route_info_t *info);
/* ASN advertised in the local Route Info IE; 0 when no CDC is held. */
void dect_phy_mac_mesh_application_sequence_set(uint8_t application_sequence);
/* Latest live Route Info IE received from a neighbor. */
bool dect_phy_mac_mesh_neighbor_route_get(uint32_t peer, dect_phy_mac_route_info_t *route);
bool dect_phy_mac_mesh_parent_route_usable(uint32_t peer);
/* Wakes the Mesh evaluation after a parent association is created. */
void dect_phy_mac_mesh_parent_associated(uint32_t peer);
void dect_phy_mac_mesh_parent_lost(uint32_t peer);
void dect_phy_mac_mesh_parent_rejected(uint32_t peer, uint8_t reject_time);
/* RSSI uses PHY half-dBm units; min_quality is the beacon's two-bit coded value. */
/* Any PDU of the associated parent proves that the parent and its route are alive, also while
 * the radio is too busy with data to hear its Cluster Beacon. Without this, a relay under load
 * declared its route lost after three missed beacon periods and advertised cost 255 to its
 * children, which then dropped their data.
 */
void dect_phy_mac_mesh_parent_heard(uint16_t short_id);
void dect_phy_mac_mesh_observe(uint32_t network, uint32_t peer, uint16_t short_id,
			       uint16_t channel, uint64_t time,
			       const dect_phy_mac_route_info_t *info,
			       int16_t rssi_2, uint8_t min_quality, int8_t tx_power_dbm);

#endif /* DECT_PHY_MAC_MESH_H */
