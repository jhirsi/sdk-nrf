/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file dect_net_l2_cvg.h
 * @brief DECT NR+ L2 Convergence Layer (CVG), Release 1 without DLC routing header.
 *
 * DLC SDU layout: ETSI TS 103 636-5 §6.3 Data EP IE (CVG PDU) carrying End Points
 * from the ETSI PNNS registry:
 * https://portal.etsi.org/PNNS/Protocol-Specification-Allocation/DECT-2020-NR-Endpoint-Multiplexing-Addresses
 *
 * IPv6 profile EPs (0x8002–0x8005) follow TS 103 874-3. CDD responses carry the
 * Part 5 Annex C Content PDU inside that Data EP payload; IPv6 profile bytes are
 * experimental and not verified against 874-3 Annex A.
 *
 * See @ref dect_l2_cvg_cdd for CDD profile contents. Opaque application payloads use
 * AF_PACKET and application EPs in sockaddr_ll.sll_protocol (dect_cvg_ep_is_opaque_application);
 * see @ref dect_l2_cvg_opaque_raw and include/net/dect/dect_cvg_ep.h.
 */

#ifndef DECT_NET_L2_CVG_H_
#define DECT_NET_L2_CVG_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <net/dect/dect_cvg_ep.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Legacy profile TLV header length; not used by the Annex C CDD envelope. */
#define DECT_CVG_EP_HDR_LEN       4U

/** Minimum outer CVG PDU size: §6.3.5 Data EP IE without optional SDU length. */
#define DECT_CVG_PDU_DATA_EP_HDR_LEN 5U

/**
 * @brief True if @p sdu looks like a legacy raw IPv6 datagram (no CVG EP header).
 */
bool dect_net_l2_cvg_sdu_is_raw_ipv6(const uint8_t *sdu, size_t sdu_len);

/**
 * @brief Encode the 636-5 Data EP IE header (DECT_CVG_PDU_DATA_EP_HDR_LEN bytes).
 *
 * Advances the CVG TX sequence number.
 */
void dect_net_l2_cvg_encode_hdr(uint16_t ep_id, uint8_t *hdr_out);

/**
 * @brief Encode one CVG SDU (636-5 Data EP IE + payload).
 *
 * @return Total SDU length on success, negative errno otherwise.
 */
int dect_net_l2_cvg_encode_sdu(uint16_t ep_id, const uint8_t *payload, size_t payload_len,
			       uint8_t *sdu_out, size_t sdu_out_max);

/**
 * @brief Decode CVG SDU (636-5 Data EP IE); on success @p *payload_out points into @p sdu.
 *
 * @return 0 on success, negative errno otherwise.
 */
int dect_net_l2_cvg_decode_sdu(const uint8_t *sdu, size_t sdu_len, uint16_t *ep_id_out,
			       const uint8_t **payload_out, size_t *payload_len_out);

/**
 * @brief Outer CVG header length for a decoded SDU (0 if not recognized).
 */
size_t dect_net_l2_cvg_wire_hdr_len(const uint8_t *sdu, size_t sdu_len);

/** Reset 12-bit CVG TX sequence (integration tests). */
void dect_net_l2_cvg_reset_tx_sequence(void);

/** @copydoc dect_cvg_ep_is_opaque_application */
bool dect_net_l2_cvg_ep_is_opaque_application(uint16_t ep);

#ifdef __cplusplus
}
#endif

#endif /* DECT_NET_L2_CVG_H_ */
