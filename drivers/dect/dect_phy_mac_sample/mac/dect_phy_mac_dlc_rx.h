/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_DLC_RX_H
#define DECT_PHY_MAC_DLC_RX_H

#include "dect_phy_mac_dlc.h"
#include "dect_phy_mac_sample_log.h"

/* Fixed slots (CONFIG_DECT_PHY_MAC_SAMPLE_DLC_RX_CONTEXTS) cap concurrent
 * reassembly. Completed SDUs are released after handoff; incomplete SDUs use
 * DLC_RX_TIMEOUT_MS. When the table is full, the oldest completed slot may still
 * be reclaimed under load.
 */
#define DECT_PHY_MAC_DLC_RX_CONTEXTS CONFIG_DECT_PHY_MAC_SAMPLE_DLC_RX_CONTEXTS
#define DECT_PHY_MAC_DLC_RX_TIMEOUT_MS CONFIG_DECT_PHY_MAC_SAMPLE_DLC_RX_TIMEOUT_MS

struct dect_phy_mac_dlc_rx_result {
	uint32_t peer;
	uint16_t length;
	bool routed;
	bool extension;
	uint8_t data[DECT_PHY_MAC_DLC_MAX_SDU_LEN];
};

/* Validates the current network and associated transmitter before retaining data.
 * Returns 1 with a complete SDU, 0 for pending/duplicate data, or negative errno.
 * The caller owns result; no RX lock remains held when this function returns.
 * Only service 1 is accepted. Service 0 stays on the existing receive path.
 */
int dect_phy_mac_dlc_rx_receive(const dect_phy_mac_type_header_t *type,
			      const dect_phy_mac_common_header_t *common,
			      uint16_t short_id, uint8_t short_network, uint8_t flow,
			      const dect_phy_mac_data_sdu_t *segment,
			      struct dect_phy_mac_dlc_rx_result *result);

/* Same as dect_phy_mac_dlc_rx_receive, but allocates *result_out from the MAC heap only when a
 * complete SDU is ready, sized to the actual SDU length. The caller frees *result_out when the
 * return value is 1.
 */
int dect_phy_mac_dlc_rx_receive_alloc(const dect_phy_mac_type_header_t *type,
				      const dect_phy_mac_common_header_t *common,
				      uint16_t short_id, uint8_t short_network, uint8_t flow,
				      const dect_phy_mac_data_sdu_t *segment,
				      struct dect_phy_mac_dlc_rx_result **result_out);

void dect_phy_mac_dlc_rx_peer_reset(uint32_t peer);

/* Drop the reassembly slot after the complete SDU has been handed to routing/L2. */
void dect_phy_mac_dlc_rx_release(uint32_t peer, uint8_t flow, uint16_t sequence, uint8_t type);

/* Also run automatically by delayed work while records exist. */
void dect_phy_mac_dlc_rx_expire(void);

/* Monotonic clock, weak to permit deterministic native timeout tests. */
int64_t dect_phy_mac_dlc_rx_time_get(void);

/* Shell output only: live slot counts plus compact failure counters. */
void dect_phy_mac_dlc_rx_status_print(dect_phy_mac_print_fn print, const void *context);

#endif /* DECT_PHY_MAC_DLC_RX_H */
