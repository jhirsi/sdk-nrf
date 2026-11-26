/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef TEST_DECT_CVG_HELPERS_H_
#define TEST_DECT_CVG_HELPERS_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#if defined(CONFIG_NET_L2_DECT_CVG)

#include <zephyr/sys/byteorder.h>

#include "dect_net_l2_cvg.h"

/** TS 103 874-3 V1.2.1 Annex A: element type in the two most significant bits of octet 0. */
#define TEST_DECT_CDD_PROFILE_ELEMENT_CONTROL 0x00U
#define TEST_DECT_CDD_PROFILE_ELEMENT_ADDRESS 0x40U
/** Address element octet 0 flags: prefix type 1 (128-bit address) and context usage. */
#define TEST_DECT_CDD_PROFILE_ADDRESS_FULL    0x02U
#define TEST_DECT_CDD_PROFILE_ADDRESS_CONTEXT 0x01U
/** Part 5 Annex C CDD Content and CDD data-item header lengths. */
#define TEST_DECT_CDD_CONTENT_HDR_LEN 7U
#define TEST_DECT_CDD_DATA_ITEM_HDR_LEN 3U

static inline bool test_cvg_sdu_ep_id(const uint8_t *sdu, size_t len, uint16_t *ep_out)
{
	const uint8_t *payload;
	size_t plen;

	if (sdu == NULL || ep_out == NULL) {
		return false;
	}

	if (dect_net_l2_cvg_decode_sdu(sdu, len, ep_out, &payload, &plen) == 0) {
		return true;
	}

	return false;
}

/** Outer CVG payload (after 636-5 Data EP IE); false if decode fails. */
static inline bool test_cvg_sdu_payload(const uint8_t *sdu, size_t len,
					  const uint8_t **payload_out, size_t *plen_out)
{
	uint16_t ep;
	const uint8_t *payload;
	size_t plen;

	if (dect_net_l2_cvg_decode_sdu(sdu, len, &ep, &payload, &plen) != 0) {
		return false;
	}

	*payload_out = payload;
	*plen_out = plen;
	return true;
}

#endif /* CONFIG_NET_L2_DECT_CVG */

#endif /* TEST_DECT_CVG_HELPERS_H_ */
