/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SEC_H
#define DECT_PHY_MAC_SEC_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define DECT_PHY_MAC_SEC_KEY_SIZE 16
#define DECT_PHY_MAC_SEC_IV_SIZE 16
#define DECT_PHY_MAC_SEC_TAG_SIZE 16
#define DECT_PHY_MAC_SEC_MIC_SIZE 5
#define DECT_PHY_MAC_SEC_INFO_SIZE 5
#define DECT_PHY_MAC_SEC_REPLAY_WINDOW 64
/* Maximum forward HPC jump accepted on a non-resynchronizing PDU (4096 sequence wraps = 16M
 * lost PDUs). Rejects stale ONE_TIME_HPC PDUs from a previous random HPC epoch without blocking
 * multi-wrap burst outages.
 */
#define DECT_PHY_MAC_SEC_MAX_HPC_ADVANCE 4096U

enum dect_phy_mac_sec_iv_type {
	DECT_PHY_MAC_SEC_ONE_TIME_HPC,
	DECT_PHY_MAC_SEC_RESYNC_HPC,
	DECT_PHY_MAC_SEC_HPC_REQUEST,
};

struct dect_phy_mac_sec_info {
	uint8_t key_index;
	enum dect_phy_mac_sec_iv_type iv_type;
	uint32_t hpc;
};

struct dect_phy_mac_sec_link {
	uint32_t hpc;
	uint32_t rx_hpc;
	uint64_t rx_seen;
	uint16_t tx_sequence;
	uint16_t rx_sequence;
	bool initialized;
	bool rx_valid;
	bool resync_needed;
};

int dect_phy_mac_sec_tx_next(struct dect_phy_mac_sec_link *link, bool restart,
			    uint16_t *sequence, struct dect_phy_mac_sec_info *info);
int dect_phy_mac_sec_rx_hpc(const struct dect_phy_mac_sec_link *link, uint16_t sequence,
			   bool reset, uint32_t *hpc);
/* Call only after authentication. Returns 1 for an authenticated duplicate. */
int dect_phy_mac_sec_rx_accept(struct dect_phy_mac_sec_link *link, uint32_t hpc,
			      uint16_t sequence, bool reset,
			      const struct dect_phy_mac_sec_info *info);

int dect_phy_mac_sec_iv(uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE], uint32_t transmitter,
		       uint32_t receiver, uint32_t hpc, uint16_t sequence);
int dect_phy_mac_sec_info_encode(uint8_t data[DECT_PHY_MAC_SEC_INFO_SIZE],
				const struct dect_phy_mac_sec_info *info);
int dect_phy_mac_sec_info_decode(const uint8_t data[DECT_PHY_MAC_SEC_INFO_SIZE],
				struct dect_phy_mac_sec_info *info);
int dect_phy_mac_sec_ctr(uint8_t *data, size_t length,
			const uint8_t key[DECT_PHY_MAC_SEC_KEY_SIZE],
			const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE]);
int dect_phy_mac_sec_cmac(uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE], const uint8_t *data,
			 size_t length, const uint8_t key[DECT_PHY_MAC_SEC_KEY_SIZE]);

/* Length includes the reserved MIC; clear_length includes any Security Info MUX/IE. */
int dect_phy_mac_sec_protect(uint8_t *pdu, size_t length, size_t clear_length,
			    const uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			    const uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			    const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE]);
/* On authentication failure, restore ciphertext and return -EBADMSG. */
int dect_phy_mac_sec_unprotect(uint8_t *pdu, size_t length, size_t clear_length,
			      const uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			      const uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			      const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE]);

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO)
#include <ocrypto_aes_ecb.h>

/* Expanded key schedules and CMAC subkeys, computed once per key change. The keyed functions
 * below give the same results as the one-shot functions above without per-PDU key expansion.
 * They only read the keys, so contexts may share them.
 */
struct dect_phy_mac_sec_keys {
	ocrypto_aes_ecb_ctx integrity;
	ocrypto_aes_ecb_ctx cipher;
	uint8_t k1[DECT_PHY_MAC_SEC_TAG_SIZE];
	uint8_t k2[DECT_PHY_MAC_SEC_TAG_SIZE];
};

int dect_phy_mac_sec_keys_init(struct dect_phy_mac_sec_keys *keys,
			      const uint8_t integrity_key[DECT_PHY_MAC_SEC_KEY_SIZE],
			      const uint8_t cipher_key[DECT_PHY_MAC_SEC_KEY_SIZE]);
int dect_phy_mac_sec_keyed_ctr(uint8_t *data, size_t length,
			      const struct dect_phy_mac_sec_keys *keys,
			      const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE]);
int dect_phy_mac_sec_keyed_cmac(uint8_t tag[DECT_PHY_MAC_SEC_TAG_SIZE], const uint8_t *data,
			       size_t length, const struct dect_phy_mac_sec_keys *keys);
int dect_phy_mac_sec_keyed_protect(uint8_t *pdu, size_t length, size_t clear_length,
				  const struct dect_phy_mac_sec_keys *keys,
				  const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE]);
int dect_phy_mac_sec_keyed_unprotect(uint8_t *pdu, size_t length, size_t clear_length,
				    const struct dect_phy_mac_sec_keys *keys,
				    const uint8_t iv[DECT_PHY_MAC_SEC_IV_SIZE]);
#endif

#endif
