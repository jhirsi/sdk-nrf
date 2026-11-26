/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_LINK_H
#define DECT_PHY_MAC_LINK_H

#include <stdbool.h>
#include <stdint.h>

#include "dect_phy_mac_sample_log.h"

/* Open-loop link adaptation for each peer, as in the dect_phy_raw driver:
 * - TX power: the path loss is the peer TX power in the received PHY header minus the RSSI.
 *   The TX power is set so that the peer receives at the expected RSSI, which both sides
 *   configure the same.
 * - MCS: HARQ ACKs step the MCS up and HARQ NACKs or missing feedback step it down, capped by
 *   the MCS for the SNR of the received packets of the peer.
 * The L2 maximum TX power and MCS cap both. All functions are safe to call from the modem
 * event context.
 */

struct dect_phy_mac_link_peer_info {
	uint32_t rx_age_ms;
	bool rssi_valid;
	int16_t rssi_2; /* Last RX, 0.5 dBm steps */
	bool snr_valid;
	int16_t snr_x4; /* Last valid RX, 0.25 dB steps */
	int8_t peer_tx_dbm;
};

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL)

/* Takes the RX metrics of a packet from a peer: peer_tx_dbm from the PHY header, rssi_2 in
 * 0.5 dBm and snr_x4 in 0.25 dB steps as in the PHY events.
 */
void dect_phy_mac_link_rx(uint32_t long_rd_id, int8_t peer_tx_dbm, int16_t rssi_2,
			  int16_t snr_x4);

/* Takes the HARQ result of a TX to a peer: ack false for a NACK or missing feedback. */
void dect_phy_mac_link_harq_result(uint32_t long_rd_id, bool ack);

/* TX power and MCS to use for a peer, at most the given maximum. The maximum is returned for
 * a peer without RX metrics.
 */
int8_t dect_phy_mac_link_tx_power_get(uint32_t long_rd_id, int8_t max_dbm);

/* TX power for the retx-th HARQ retransmission (1 for the first) of data to a peer: the power
 * of dect_phy_mac_link_tx_power_get() plus CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_POWER_BOOST_DB
 * for each retransmission, quantized up to a PHY power step, at most max_dbm. A peer without RX
 * metrics already gets max_dbm. retx 0 returns the power of the initial TX.
 */
int8_t dect_phy_mac_link_retx_tx_power_get(uint32_t long_rd_id, int8_t max_dbm, uint8_t retx);
uint8_t dect_phy_mac_link_mcs_get(uint32_t long_rd_id, uint8_t max_mcs);

/* Forgets a peer, for example after its association was released. */
void dect_phy_mac_link_peer_reset(uint32_t long_rd_id);

/* Returns false for a peer without RX metrics. */
bool dect_phy_mac_link_peer_info_get(uint32_t long_rd_id,
				     struct dect_phy_mac_link_peer_info *info);

void dect_phy_mac_link_status_print(dect_phy_mac_print_fn print, const void *context);

#else

static inline void dect_phy_mac_link_rx(uint32_t long_rd_id, int8_t peer_tx_dbm,
					int16_t rssi_2, int16_t snr_x4)
{
}

static inline void dect_phy_mac_link_harq_result(uint32_t long_rd_id, bool ack)
{
}

static inline int8_t dect_phy_mac_link_tx_power_get(uint32_t long_rd_id, int8_t max_dbm)
{
	return max_dbm;
}

static inline int8_t dect_phy_mac_link_retx_tx_power_get(uint32_t long_rd_id, int8_t max_dbm,
							 uint8_t retx)
{
	return max_dbm;
}

static inline uint8_t dect_phy_mac_link_mcs_get(uint32_t long_rd_id, uint8_t max_mcs)
{
	return max_mcs;
}

static inline void dect_phy_mac_link_peer_reset(uint32_t long_rd_id)
{
}

static inline bool dect_phy_mac_link_peer_info_get(uint32_t long_rd_id,
						   struct dect_phy_mac_link_peer_info *info)
{
	return false;
}

static inline void dect_phy_mac_link_status_print(dect_phy_mac_print_fn print,
						  const void *context)
{
}

#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL */

#endif /* DECT_PHY_MAC_LINK_H */
