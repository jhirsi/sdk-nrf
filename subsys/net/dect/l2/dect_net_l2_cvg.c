/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>

#include <zephyr/sys/byteorder.h>

#include "dect_net_l2_cvg.h"

/** ETSI TS 103 636-5 §6.3.2 CVG header format 1, CVG IE Type = Data EP IE (§6.3.5). */
#define DECT_CVG_IE_TYPE_DATA_EP 2U

/** CVG Ext = 00 (no length field in CVG header), MT = 0 (format 1). */
#define DECT_CVG_HDR_DATA_EP                                                     \
	((uint8_t)((0U << 6) | (0U << 5) | (DECT_CVG_IE_TYPE_DATA_EP & 0x1FU)))

/** §6.3.4 SI = 00 (complete SDU), SLI = 0 (SDU length field absent). */
#define DECT_CVG_SI_COMPLETE 0U
#define DECT_CVG_SLI_NO_SDU_LEN 0U

#define DECT_CVG_SEQ_MAX 0x0FFFU

static uint16_t cvg_tx_sequence;

void dect_net_l2_cvg_reset_tx_sequence(void)
{
	cvg_tx_sequence = 0U;
}

static uint8_t cvg_build_data_ep_ctrl0(uint16_t seq)
{
	uint8_t si_sli;

	si_sli = (uint8_t)((DECT_CVG_SI_COMPLETE << 6) | (DECT_CVG_SLI_NO_SDU_LEN << 5));
	return (uint8_t)(si_sli | ((seq >> 8) & 0x0FU));
}

static bool cvg_is_data_ep_pdu(const uint8_t *sdu, size_t sdu_len)
{
	if (sdu == NULL || sdu_len < DECT_CVG_PDU_DATA_EP_HDR_LEN) {
		return false;
	}

	if (sdu[0] != DECT_CVG_HDR_DATA_EP) {
		return false;
	}

	return true;
}

bool dect_net_l2_cvg_sdu_is_raw_ipv6(const uint8_t *sdu, size_t sdu_len)
{
	if (sdu_len < 1U) {
		return false;
	}

	/* IPv6 version nibble == 6. */
	if ((sdu[0] >> 4) != 0x6U) {
		return false;
	}

#if defined(CONFIG_NET_L2_DECT_CVG_LEGACY_RAW_IPV6)
	return true;
#else
	return false;
#endif
}

void dect_net_l2_cvg_encode_hdr(uint16_t ep_id, uint8_t *hdr_out)
{
	uint16_t seq = cvg_tx_sequence++ & DECT_CVG_SEQ_MAX;

	hdr_out[0] = DECT_CVG_HDR_DATA_EP;
	sys_put_be16(ep_id, hdr_out + 1);
	hdr_out[3] = cvg_build_data_ep_ctrl0(seq);
	hdr_out[4] = (uint8_t)(seq & 0xFFU);
}

int dect_net_l2_cvg_encode_sdu(uint16_t ep_id, const uint8_t *payload, size_t payload_len,
			       uint8_t *sdu_out, size_t sdu_out_max)
{
	size_t total = DECT_CVG_PDU_DATA_EP_HDR_LEN + payload_len;

	if (sdu_out == NULL || (payload_len > 0U && payload == NULL)) {
		return -EINVAL;
	}

	if (total > sdu_out_max || payload_len > UINT16_MAX) {
		return -ENOMEM;
	}

	dect_net_l2_cvg_encode_hdr(ep_id, sdu_out);

	if (payload_len > 0U) {
		memcpy(sdu_out + DECT_CVG_PDU_DATA_EP_HDR_LEN, payload, payload_len);
	}

	return (int)total;
}

static int cvg_decode_data_ep_pdu(const uint8_t *sdu, size_t sdu_len, uint16_t *ep_id_out,
				  const uint8_t **payload_out, size_t *payload_len_out,
				  size_t *wire_hdr_len_out)
{
	uint16_t ep;
	uint16_t declared_sdu_len = 0U;
	uint8_t si;
	uint8_t sli;
	size_t hdr_len = DECT_CVG_PDU_DATA_EP_HDR_LEN;
	size_t plen;

	if (!cvg_is_data_ep_pdu(sdu, sdu_len)) {
		return -EINVAL;
	}

	ep = sys_get_be16(sdu + 1);
	si = (sdu[3] >> 6) & 0x3U;
	sli = (sdu[3] >> 5) & 0x1U;

	if (si != DECT_CVG_SI_COMPLETE || (sdu[3] & 0x10U) != 0U) {
		return -EINVAL;
	}

	if (sli != DECT_CVG_SLI_NO_SDU_LEN) {
		if (sdu_len < hdr_len + 2U) {
			return -EINVAL;
		}
		declared_sdu_len = sys_get_be16(sdu + hdr_len);
		hdr_len += 2U;
	}

	plen = sdu_len - hdr_len;
	if (plen > UINT16_MAX || (sli != DECT_CVG_SLI_NO_SDU_LEN && plen != declared_sdu_len)) {
		return -EINVAL;
	}

	*ep_id_out = ep;
	*payload_len_out = plen;
	*payload_out = (plen > 0U) ? (sdu + hdr_len) : NULL;
	if (wire_hdr_len_out != NULL) {
		*wire_hdr_len_out = hdr_len;
	}

	return 0;
}

int dect_net_l2_cvg_decode_sdu(const uint8_t *sdu, size_t sdu_len, uint16_t *ep_id_out,
			       const uint8_t **payload_out, size_t *payload_len_out)
{
	size_t wire_hdr_len;

	if (sdu == NULL || ep_id_out == NULL || payload_out == NULL || payload_len_out == NULL) {
		return -EINVAL;
	}

	return cvg_decode_data_ep_pdu(sdu, sdu_len, ep_id_out, payload_out, payload_len_out,
				      &wire_hdr_len);
}

size_t dect_net_l2_cvg_wire_hdr_len(const uint8_t *sdu, size_t sdu_len)
{
	uint16_t ep;
	const uint8_t *payload;
	size_t plen;

	if (dect_net_l2_cvg_decode_sdu(sdu, sdu_len, &ep, &payload, &plen) < 0) {
		return 0U;
	}

	if (cvg_is_data_ep_pdu(sdu, sdu_len)) {
		uint8_t sli = (sdu[3] >> 5) & 0x1U;

		return DECT_CVG_PDU_DATA_EP_HDR_LEN + (sli ? 2U : 0U);
	}

	return 0U;
}

bool dect_net_l2_cvg_ep_is_opaque_application(uint16_t ep)
{
	return dect_cvg_ep_is_opaque_application(ep);
}
