/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_CAPTURE_H
#define DECT_PHY_MAC_CAPTURE_H

#include <stdint.h>

#include <nrf_modem_dect_phy.h>

/* MAC capture for Wireshark.
 *
 * Copies the PHY header and MAC PDU of every received and transmitted DECT NR+ frame to a UART
 * as framed binary records. The host script nrf/scripts/dect_mac_capture/dect_mac_capture.py
 * converts the records to a pcap file for the Wireshark dect_nr and dect_nr_tap dissectors.
 *
 * The functions are safe to call from the modem event context. They never wait: when the
 * capture buffer is full, the frame is dropped and counted, and the count is reported to the
 * host in the next record.
 */

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE)

/** Valid or invalid PCC (PHY header) of a received frame. The PDC follows in a separate event. */
void dect_phy_mac_capture_rx_pcc(const struct nrf_modem_dect_phy_pcc_event *evt);

/** PDC (MAC PDU) of a received frame. It completes the pending PCC with the same transaction. */
void dect_phy_mac_capture_rx_pdc(const struct nrf_modem_dect_phy_pdc_event *evt);

/** PCC CRC failure. Captured without PHY header and MAC PDU. */
void dect_phy_mac_capture_rx_pcc_crc_fail(
	const struct nrf_modem_dect_phy_pcc_crc_failure_event *evt);

/** PDC CRC failure. Captured with the PHY header of the pending PCC but without MAC PDU. */
void dect_phy_mac_capture_rx_pdc_crc_fail(
	const struct nrf_modem_dect_phy_pdc_crc_failure_event *evt);

/** Transmission handed to the modem. Captured at submission, not at the end of the air time. */
void dect_phy_mac_capture_tx(const struct nrf_modem_dect_phy_tx_params *tx);

/** HARQ response handed to the modem with nrf_modem_dect_phy_tx_harq(). The modem sets the ACK or
 *  NACK of the feedback from the PDC reception result of the frame that it answers. The capture
 *  holds the response until that result is known from the RX events, and captures it with the
 *  ACK or NACK set. The hold ends after 50 ms, and the response is captured as given.
 */
void dect_phy_mac_capture_tx_harq(const struct nrf_modem_dect_phy_tx_params *tx);

#else

static inline void dect_phy_mac_capture_rx_pcc(const struct nrf_modem_dect_phy_pcc_event *evt)
{
}

static inline void dect_phy_mac_capture_rx_pdc(const struct nrf_modem_dect_phy_pdc_event *evt)
{
}

static inline void dect_phy_mac_capture_rx_pcc_crc_fail(
	const struct nrf_modem_dect_phy_pcc_crc_failure_event *evt)
{
}

static inline void dect_phy_mac_capture_rx_pdc_crc_fail(
	const struct nrf_modem_dect_phy_pdc_crc_failure_event *evt)
{
}

static inline void dect_phy_mac_capture_tx(const struct nrf_modem_dect_phy_tx_params *tx)
{
}

static inline void dect_phy_mac_capture_tx_harq(const struct nrf_modem_dect_phy_tx_params *tx)
{
}

#endif /* CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE */

#endif /* DECT_PHY_MAC_CAPTURE_H */
