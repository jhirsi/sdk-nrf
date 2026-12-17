/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <ocrypto_aes_cmac.h>
#include <ocrypto_aes_ctr.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "dect_phy_mac_sec.h"

int dect_phy_mac_sec_tx_next(struct dect_phy_mac_sec_link *link, bool restart,
			    uint16_t *sequence, struct dect_phy_mac_sec_info *info)
{
	if (!link || !sequence || !info || !link->initialized) {
		return -EINVAL;
	}
	uint16_t next = restart ? 0 : link->tx_sequence;
	bool resync = restart || link->resync_needed;

	if ((next == 0 || resync) && link->hpc == UINT32_MAX) {
		return -EOVERFLOW;
	}
	if (next == 0 || resync) {
		link->hpc++;
	}
	*sequence = next;
	link->tx_sequence = (next + 1) & 0xfff;
	*info = (struct dect_phy_mac_sec_info){
		.iv_type = resync ? DECT_PHY_MAC_SEC_RESYNC_HPC : DECT_PHY_MAC_SEC_ONE_TIME_HPC,
		.hpc = link->hpc,
	};
	link->resync_needed = false;
	return 0;
}

int dect_phy_mac_sec_rx_hpc(const struct dect_phy_mac_sec_link *link, uint16_t sequence,
			   bool reset, uint32_t *hpc)
{
	if (!link || !hpc || !link->initialized || sequence > 0xfff) {
		return -EINVAL;
	}
	if (link->rx_valid && sequence == link->rx_sequence) {
		*hpc = link->rx_hpc;
		return 0;
	}
	bool increment = (reset && sequence == 0) ||
		(link->rx_valid && link->rx_sequence > sequence &&
		 link->rx_sequence - sequence > 200);

	if (increment && link->hpc == UINT32_MAX) {
		return -EOVERFLOW;
	}
	*hpc = link->hpc + increment;
	return 0;
}

int dect_phy_mac_sec_rx_accept(struct dect_phy_mac_sec_link *state, uint32_t hpc,
			      uint16_t sequence, bool reset,
			      const struct dect_phy_mac_sec_info *info)
{
	if (!state || sequence > 0xfff ||
	    (!state->initialized && (!info || info->iv_type != DECT_PHY_MAC_SEC_RESYNC_HPC))) {
		return -EINVAL;
	}
	struct dect_phy_mac_sec_link updated = *state;
	struct dect_phy_mac_sec_link *link = &updated;
	bool resync = info && info->iv_type == DECT_PHY_MAC_SEC_RESYNC_HPC;
	bool new_epoch = !link->rx_valid || hpc != link->rx_hpc;

	if (!resync) {
		uint32_t expected_hpc = link->rx_valid ? link->rx_hpc : link->hpc;

		if (hpc < expected_hpc || hpc - expected_hpc > DECT_PHY_MAC_SEC_MAX_HPC_ADVANCE) {
			return -EALREADY;
		}
	}
	if (!new_epoch) {
		if (sequence <= link->rx_sequence) {
			unsigned int age = link->rx_sequence - sequence;

			if (age >= DECT_PHY_MAC_SEC_REPLAY_WINDOW) {
				return -EALREADY;
			}
			if (link->rx_seen & (UINT64_C(1) << age)) {
				return 1;
			}
			link->rx_seen |= UINT64_C(1) << age;
		} else {
			unsigned int advance = sequence - link->rx_sequence;

			link->rx_seen = advance >= DECT_PHY_MAC_SEC_REPLAY_WINDOW ? 1 :
				(link->rx_seen << advance) | 1;
		}
	} else {
		link->rx_seen = 1;
	}
	if (resync) {
		link->hpc = hpc;
		link->initialized = true;
	} else if (hpc > link->hpc) {
		link->hpc = hpc;
	} else if ((reset && sequence == 0) ||
		   (link->rx_valid && link->rx_sequence > sequence &&
		    link->rx_sequence - sequence > 200)) {
		if (link->hpc == UINT32_MAX) {
			return -EOVERFLOW;
		}
		link->hpc++;
	}
	if (new_epoch || sequence > link->rx_sequence) {
		link->rx_sequence = sequence;
	}
	link->rx_hpc = hpc;
	link->rx_valid = true;
	if (info && info->iv_type == DECT_PHY_MAC_SEC_HPC_REQUEST) {
		link->resync_needed = true;
	}
	*state = updated;
	return 0;
}

int dect_phy_mac_sec_iv(uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE], uint32_t transmitter,
		       uint32_t receiver, uint32_t hpc, uint16_t sequence)
{
	if (!iv || sequence > 0xfff) {
		return -EINVAL;
	}
	sys_put_be32(transmitter, iv);
	sys_put_be32(receiver, iv + 4);
	sys_put_be32(hpc, iv + 8);
	sys_put_be32((uint32_t)sequence << 20, iv + 12);
	return 0;
}

int dect_phy_mac_sec_info_encode(uint8_t data[DECT_PHY_MAC_SEC_INFO_SIZE],
				const struct dect_phy_mac_sec_info *info)
{
	if (!data || !info || info->key_index > 3 ||
	    info->iv_type < DECT_PHY_MAC_SEC_ONE_TIME_HPC ||
	    info->iv_type > DECT_PHY_MAC_SEC_HPC_REQUEST) {
		return -EINVAL;
	}
	data[0] = (info->key_index << 4) | info->iv_type;
	sys_put_be32(info->hpc, data + 1);
	return 0;
}

int dect_phy_mac_sec_info_decode(const uint8_t data[DECT_PHY_MAC_SEC_INFO_SIZE],
				struct dect_phy_mac_sec_info *info)
{
	if (!data || !info || (data[0] >> 6) != 0 ||
	    (data[0] & 0xf) > DECT_PHY_MAC_SEC_HPC_REQUEST) {
		return -EINVAL;
	}
	info->key_index = (data[0] >> 4) & 3;
	info->iv_type = data[0] & 0xf;
	info->hpc = sys_get_be32(data + 1);
	return 0;
}

int dect_phy_mac_sec_ctr(uint8_t *data, size_t length,
			const uint8_t key[DECT_PHY_MAC_SEC_KEY_SIZE],
			const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE])
{
	if (!data || !key || !iv || !length || length > UINT16_MAX) {
		return -EINVAL;
	}
	ocrypto_aes_ctr_encrypt(data, data, length, key, DECT_PHY_MAC_SEC_KEY_SIZE, iv);
	return 0;
}

int dect_phy_mac_sec_cmac(uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE], const uint8_t *data,
			 size_t length, const uint8_t key[DECT_PHY_MAC_SEC_KEY_SIZE])
{
	if (!tag || !key || (!data && length) || length > UINT16_MAX) {
		return -EINVAL;
	}
	ocrypto_aes_cmac_authenticate(tag, DECT_PHY_MAC_SEC_TAG_SIZE, data, length, key,
				      DECT_PHY_MAC_SEC_KEY_SIZE);
	return 0;
}

static bool pdu_valid(const uint8_t *pdu, size_t length, size_t clear_length,
		      const void *integrity_key, const void *cipher_key, const uint8_t *iv)
{
	return pdu && integrity_key && cipher_key && iv && length <= UINT16_MAX &&
	       length > DECT_PHY_MAC_SEC_MIC_SIZE && clear_length > 0 &&
	       clear_length < length - DECT_PHY_MAC_SEC_MIC_SIZE;
}

static bool mic_matches(const uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE], const uint8_t *mic)
{
	volatile uint8_t difference = 0;

	for (size_t i = 0; i < DECT_PHY_MAC_SEC_MIC_SIZE; i++) {
		difference |= tag[i] ^ mic[i];
	}
	return !difference;
}

int dect_phy_mac_sec_protect(uint8_t *pdu, size_t length, size_t clear_length,
			    const uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			    const uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			    const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE])
{
	uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE];

	if (!pdu_valid(pdu, length, clear_length, integrity_key, cipher_key, iv)) {
		return -EINVAL;
	}
	ocrypto_aes_cmac_authenticate(tag, sizeof(tag), pdu, length - DECT_PHY_MAC_SEC_MIC_SIZE,
				      integrity_key, DECT_PHY_MAC_SEC_KEY_SIZE);
	memcpy(pdu + length - DECT_PHY_MAC_SEC_MIC_SIZE, tag, DECT_PHY_MAC_SEC_MIC_SIZE);
	ocrypto_aes_ctr_encrypt(pdu + clear_length, pdu + clear_length, length - clear_length,
			       cipher_key, DECT_PHY_MAC_SEC_KEY_SIZE, iv);
	return 0;
}

int dect_phy_mac_sec_unprotect(uint8_t *pdu, size_t length, size_t clear_length,
			      const uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			      const uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			      const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE])
{
	uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE];

	if (!pdu_valid(pdu, length, clear_length, integrity_key, cipher_key, iv)) {
		return -EINVAL;
	}
	ocrypto_aes_ctr_encrypt(pdu + clear_length, pdu + clear_length, length - clear_length,
			       cipher_key, DECT_PHY_MAC_SEC_KEY_SIZE, iv);
	ocrypto_aes_cmac_authenticate(tag, sizeof(tag), pdu, length - DECT_PHY_MAC_SEC_MIC_SIZE,
				      integrity_key, DECT_PHY_MAC_SEC_KEY_SIZE);
	if (!mic_matches(tag, pdu + length - DECT_PHY_MAC_SEC_MIC_SIZE)) {
		ocrypto_aes_ctr_encrypt(pdu + clear_length, pdu + clear_length,
				       length - clear_length, cipher_key,
				       DECT_PHY_MAC_SEC_KEY_SIZE, iv);
		return -EBADMSG;
	}
	return 0;
}

/* ECB contexts hold only the key schedule, so shared read-only use is safe. */
static void block_encrypt(const ocrypto_aes_ecb_ctx *ctx, uint8_t block[16])
{
	ocrypto_aes_ecb_update_enc((ocrypto_aes_ecb_ctx *)ctx, block, block, 16);
}

/* RFC 4493 subkey: doubling in GF(2^128) */
static void cmac_subkey(uint8_t out[16], const uint8_t in[16])
{
	uint8_t msb = in[0] & 0x80;

	for (int i = 0; i < 15; i++) {
		out[i] = (in[i] << 1) | (in[i + 1] >> 7);
	}
	out[15] = (in[15] << 1) ^ (msb ? 0x87 : 0);
}

int dect_phy_mac_sec_keys_init(struct dect_phy_mac_sec_keys *keys,
			      const uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			      const uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE])
{
	uint8_t l[16] = {0};

	if (!keys || !integrity_key || !cipher_key) {
		return -EINVAL;
	}
	ocrypto_aes_ecb_init_enc(&keys->integrity, integrity_key, DECT_PHY_MAC_SEC_KEY_SIZE);
	ocrypto_aes_ecb_init_enc(&keys->cipher, cipher_key, DECT_PHY_MAC_SEC_KEY_SIZE);
	block_encrypt(&keys->integrity, l);
	cmac_subkey(keys->k1, l);
	cmac_subkey(keys->k2, keys->k1);
	return 0;
}

/* XORs 16 bytes using 32-bit unaligned accesses (safe on arbitrary PDU offsets). */
static inline void xor_block16(uint8_t *dst, const uint8_t *src)
{
	for (size_t i = 0; i < 16; i += sizeof(uint32_t)) {
		uint32_t a = UNALIGNED_GET((const uint32_t *)(dst + i));
		uint32_t b = UNALIGNED_GET((const uint32_t *)(src + i));

		UNALIGNED_PUT(a ^ b, (uint32_t *)(dst + i));
	}
}

static inline void ctr_inc128(uint8_t counter[16])
{
	uint32_t low = sys_get_be32(counter + 12) + 1U;

	sys_put_be32(low, counter + 12);
	if (low) {
		return;
	}
	for (int i = 11; i >= 0; i--) {
		if (++counter[i]) {
			break;
		}
	}
}

#define KEYED_CTR_BATCH_BLOCKS 8U

static void keyed_ctr(uint8_t *data, size_t length, const struct dect_phy_mac_sec_keys *keys,
		      const uint8_t iv[16])
{
	uint8_t counter[16];
	uint8_t stream[KEYED_CTR_BATCH_BLOCKS * 16U];

	memcpy(counter, iv, sizeof(counter));
	while (length) {
		size_t blocks = MIN(DIV_ROUND_UP(length, 16U), (size_t)KEYED_CTR_BATCH_BLOCKS);
		size_t batch_bytes = blocks * 16U;

		for (size_t b = 0; b < blocks; b++) {
			memcpy(stream + b * 16U, counter, 16U);
			ctr_inc128(counter);
		}
		ocrypto_aes_ecb_update_enc((ocrypto_aes_ecb_ctx *)&keys->cipher,
					   stream, stream, batch_bytes);
		size_t full_blocks = MIN(length / 16U, blocks);

		for (size_t b = 0; b < full_blocks; b++) {
			xor_block16(data + b * 16U, stream + b * 16U);
		}
		size_t done = full_blocks * 16U;
		size_t rem = MIN(length - done, batch_bytes - done);

		for (size_t i = 0; i < rem; i++) {
			data[done + i] ^= stream[done + i];
		}
		data += done + rem;
		length -= done + rem;
	}
}

static void keyed_cmac(uint8_t tag[16], const uint8_t *data, size_t length,
		       const struct dect_phy_mac_sec_keys *keys)
{
	uint8_t x[16] = {0};

	while (length > sizeof(x)) {
		xor_block16(x, data);
		block_encrypt(&keys->integrity, x);
		data += sizeof(x);
		length -= sizeof(x);
	}
	/* A complete last block uses K1; a padded or empty one uses K2. */
	const uint8_t *subkey = length == sizeof(x) ? keys->k1 : keys->k2;

	for (size_t i = 0; i < sizeof(x); i++) {
		x[i] ^= subkey[i] ^ (i < length ? data[i] : (i == length ? 0x80 : 0));
	}
	block_encrypt(&keys->integrity, x);
	memcpy(tag, x, sizeof(x));
}

int dect_phy_mac_sec_keyed_ctr(uint8_t *data, size_t length,
			      const struct dect_phy_mac_sec_keys *keys,
			      const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE])
{
	if (!data || !keys || !iv || !length || length > UINT16_MAX) {
		return -EINVAL;
	}
	keyed_ctr(data, length, keys, iv);
	return 0;
}

int dect_phy_mac_sec_keyed_cmac(uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE], const uint8_t *data,
			       size_t length, const struct dect_phy_mac_sec_keys *keys)
{
	if (!tag || !keys || (!data && length) || length > UINT16_MAX) {
		return -EINVAL;
	}
	keyed_cmac(tag, data, length, keys);
	return 0;
}

int dect_phy_mac_sec_keyed_protect(uint8_t *pdu, size_t length, size_t clear_length,
				  const struct dect_phy_mac_sec_keys *keys,
				  const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE])
{
	uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE];

	if (!pdu_valid(pdu, length, clear_length, keys, keys, iv)) {
		return -EINVAL;
	}
	keyed_cmac(tag, pdu, length - DECT_PHY_MAC_SEC_MIC_SIZE, keys);
	memcpy(pdu + length - DECT_PHY_MAC_SEC_MIC_SIZE, tag, DECT_PHY_MAC_SEC_MIC_SIZE);
	keyed_ctr(pdu + clear_length, length - clear_length, keys, iv);
	return 0;
}

int dect_phy_mac_sec_keyed_unprotect(uint8_t *pdu, size_t length, size_t clear_length,
				    const struct dect_phy_mac_sec_keys *keys,
				    const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE])
{
	uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE];

	if (!pdu_valid(pdu, length, clear_length, keys, keys, iv)) {
		return -EINVAL;
	}
	keyed_ctr(pdu + clear_length, length - clear_length, keys, iv);
	keyed_cmac(tag, pdu, length - DECT_PHY_MAC_SEC_MIC_SIZE, keys);
	if (!mic_matches(tag, pdu + length - DECT_PHY_MAC_SEC_MIC_SIZE)) {
		keyed_ctr(pdu + clear_length, length - clear_length, keys, iv);
		return -EBADMSG;
	}
	return 0;
}
