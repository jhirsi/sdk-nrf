/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_CAPABILITY_H
#define DECT_PHY_MAC_CAPABILITY_H

#include <zephyr/sys/dlist.h>

#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sample_log.h"

/* RD Capability Max MCS: highest coded value, and the value without the modem capability */
#define DECT_PHY_MAC_RD_CAPA_MAX_MCS_MAX 11
#define DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT 4
/* Coded RD Power Class and RX Gain of the RD Capability IE when the modem band info is unknown:
 * power class IV, the lowest maximum TX power, and the reference sensitivity of 0 dB.
 */
#define DECT_PHY_MAC_RD_CAPA_POWER_CLASS_DEFAULT 3
#define DECT_PHY_MAC_RD_CAPA_RX_GAIN_DEFAULT 5

int dect_phy_mac_capability_sdu_append(sys_dlist_t *sdus);
/* Prints the RD Capability IE of a peer on two lines that start with the indent */
void dect_phy_mac_capability_print(dect_phy_mac_print_fn print, const void *context,
				   const char *indent,
				   const dect_phy_mac_rd_capability_ie_t *capability);
/* Appends an Association Control IE (TS 103 636-4 V2.2.1, clause 6.4.3.18) to the SDU list */
int dect_phy_mac_association_control_sdu_append(
	sys_dlist_t *sdus, const dect_phy_mac_association_control_ie_t *control);
/* Appends an Access Token IE (clause 6.4.3.19) with the nonce to the SDU list */
int dect_phy_mac_access_token_sdu_append(sys_dlist_t *sdus, uint32_t nonce);
bool dect_phy_mac_capability_supports_dlc_service_1(
	const dect_phy_mac_rd_capability_ie_t *capability);
uint8_t dect_phy_mac_capability_local_harq_limit(void);
uint8_t dect_phy_mac_capability_peer_harq_limit(const dect_phy_mac_rd_capability_ie_t *peer);

#endif /* DECT_PHY_MAC_CAPABILITY_H */
