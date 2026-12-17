/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>

#include "dect_phy_mac_sec.h"

/* NIST SP 800-38A F.5.1 and SP 800-38B examples 1 through 4. */
static const uint8_t key[] = {
	0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
	0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
};
static const uint8_t message[] = {
	0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
	0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
	0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c,
	0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
	0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4, 0x11,
	0xe5, 0xfb, 0xc1, 0x19, 0x1a, 0x0a, 0x52, 0xef,
	0xf6, 0x9f, 0x24, 0x45, 0xdf, 0x4f, 0x9b, 0x17,
	0xad, 0x2b, 0x41, 0x7b, 0xe6, 0x6c, 0x37, 0x10,
};

ZTEST(security, test_ctr_nist)
{
	static const uint8_t iv[] = {
		0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
		0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
	};
	static const uint8_t expected[] = {
		0x87, 0x4d, 0x61, 0x91, 0xb6, 0x20, 0xe3, 0x26,
		0x1b, 0xef, 0x68, 0x64, 0x99, 0x0d, 0xb6, 0xce,
		0x98, 0x06, 0xf6, 0x6b, 0x79, 0x70, 0xfd, 0xff,
		0x86, 0x17, 0x18, 0x7b, 0xb9, 0xff, 0xfd, 0xff,
		0x5a, 0xe4, 0xdf, 0x3e, 0xdb, 0xd5, 0xd3, 0x5e,
		0x5b, 0x4f, 0x09, 0x02, 0x0d, 0xb0, 0x3e, 0xab,
		0x1e, 0x03, 0x1d, 0xda, 0x2f, 0xbe, 0x03, 0xd1,
		0x79, 0x21, 0x70, 0xa0, 0xf3, 0x00, 0x9c, 0xee,
	};
	static const size_t lengths[] = {1, 15, 16, 17, 50, 64};
	uint8_t buffer[sizeof(message)];

	for (size_t i = 0; i < ARRAY_SIZE(lengths); i++) {
		memcpy(buffer, message, sizeof(buffer));
		zassert_ok(dect_phy_mac_sec_ctr(buffer, lengths[i], key, iv));
		zassert_mem_equal(buffer, expected, lengths[i]);
		zassert_ok(dect_phy_mac_sec_ctr(buffer, lengths[i], key, iv));
		zassert_mem_equal(buffer, message, sizeof(buffer));
	}
}

ZTEST(security, test_cmac_nist)
{
	static const size_t lengths[] = {0, 16, 40, 64};
	static const uint8_t expected[][16] = {
		{0xbb, 0x1d, 0x69, 0x29, 0xe9, 0x59, 0x37, 0x28,
		 0x7f, 0xa3, 0x7d, 0x12, 0x9b, 0x75, 0x67, 0x46},
		{0x07, 0x0a, 0x16, 0xb4, 0x6b, 0x4d, 0x41, 0x44,
		 0xf7, 0x9b, 0xdd, 0x9d, 0xd0, 0x4a, 0x28, 0x7c},
		{0xdf, 0xa6, 0x67, 0x47, 0xde, 0x9a, 0xe6, 0x30,
		 0x30, 0xca, 0x32, 0x61, 0x14, 0x97, 0xc8, 0x27},
		{0x51, 0xf0, 0xbe, 0xbf, 0x7e, 0x3b, 0x9d, 0x92,
		 0xfc, 0x49, 0x74, 0x17, 0x79, 0x36, 0x3c, 0xfe},
	};
	uint8_t tag[16];

	for (size_t i = 0; i < ARRAY_SIZE(lengths); i++) {
		zassert_ok(dect_phy_mac_sec_cmac(tag, message, lengths[i], key));
		zassert_mem_equal(tag, expected[i], sizeof(tag));
	}
	zassert_ok(dect_phy_mac_sec_cmac(tag, NULL, 0, key));
	zassert_mem_equal(tag, expected[0], sizeof(tag));
}

ZTEST(security, test_iv_and_security_info)
{
	static const uint8_t expected_iv[] = {
		1, 2, 3, 4, 0xff, 0xff, 0xff, 0xff,
		0x11, 0x22, 0x33, 0x44, 0xab, 0xc0, 0, 0,
	};
	uint8_t iv[16];
	uint8_t encoded[5];
	struct dect_phy_mac_sec_info decoded;
	struct dect_phy_mac_sec_info info = {
		.key_index = 3, .iv_type = DECT_PHY_MAC_SEC_HPC_REQUEST, .hpc = 0x11223344,
	};
	static const uint8_t expected_info[] = {0x32, 0x11, 0x22, 0x33, 0x44};

	zassert_ok(dect_phy_mac_sec_iv(iv, 0x01020304, UINT32_MAX, info.hpc, 0xabc));
	zassert_mem_equal(iv, expected_iv, sizeof(iv));
	zassert_ok(dect_phy_mac_sec_info_encode(encoded, &info));
	zassert_mem_equal(encoded, expected_info, sizeof(encoded));
	zassert_ok(dect_phy_mac_sec_info_decode(encoded, &decoded));
	zassert_equal(decoded.key_index, info.key_index);
	zassert_equal(decoded.iv_type, info.iv_type);
	zassert_equal(decoded.hpc, info.hpc);
	zassert_equal(dect_phy_mac_sec_iv(iv, 1, 2, 3, 4096), -EINVAL);
	for (int value = 0; value < 256; value++) {
		encoded[0] = value;
		zassert_equal(dect_phy_mac_sec_info_decode(encoded, &decoded),
			      (value < 64 && (value & 15) <= 2) ? 0 : -EINVAL);
	}
}

/* Synthetic unicast PDU, independently computed with OpenSSL CMAC and AES-128-CTR. */
static const uint8_t secured[] = {
	0x22, 0x0a, 0xbc, 0x55, 0x66, 0x77, 0x88, 0x01, 0x02, 0x03,
	0x04, 0x50, 0x05, 0x02, 0x11, 0x22, 0x33, 0x44, 0x61, 0x1a,
	0xaa, 0xec, 0x55, 0x15, 0x07, 0x88, 0x22, 0x18, 0xf5, 0x9c,
	0x50, 0x2b, 0xbc, 0xc6, 0xd9, 0x13, 0x24, 0xfe, 0x16, 0x0d,
	0xeb, 0xbc, 0xae, 0x14, 0x8b, 0xbf, 0xbf, 0xe0, 0x91, 0x71,
};
static const uint8_t cipher_key[] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
};

ZTEST(security, test_secured_pdu_known_answer_and_tampering)
{
	uint8_t pdu[sizeof(secured)] = {
		0x22, 0x0a, 0xbc, 0x55, 0x66, 0x77, 0x88, 0x01, 0x02, 0x03,
		0x04, 0x50, 0x05, 0x02, 0x11, 0x22, 0x33, 0x44, 0xc2, 0x40, 0x18,
	};
	uint8_t original[sizeof(pdu)];
	uint8_t iv[16];
	static const uint8_t mic[] = {0xb4, 0xfa, 0xc5, 0x71, 0x92};

	memcpy(original, pdu, sizeof(pdu));
	zassert_ok(dect_phy_mac_sec_iv(iv, 0x01020304, 0x55667788, 0x11223344, 0xabc));
	zassert_ok(dect_phy_mac_sec_protect(pdu, sizeof(pdu), 18, key, cipher_key, iv));
	zassert_mem_equal(pdu, secured, sizeof(pdu));
	zassert_ok(dect_phy_mac_sec_unprotect(pdu, sizeof(pdu), 18, key, cipher_key, iv));
	zassert_mem_equal(pdu, original, sizeof(pdu) - sizeof(mic));
	zassert_mem_equal(pdu + sizeof(pdu) - sizeof(mic), mic, sizeof(mic));
	for (size_t i = 0; i < sizeof(pdu); i++) {
		memcpy(pdu, secured, sizeof(pdu));
		pdu[i] ^= 1;
		memcpy(original, pdu, sizeof(pdu));
		zassert_equal(dect_phy_mac_sec_unprotect(pdu, sizeof(pdu), 18,
							key, cipher_key, iv), -EBADMSG);
		zassert_mem_equal(pdu, original, sizeof(pdu), "Unauthenticated plaintext exposed");
	}
}

ZTEST(security, test_invalid_arguments)
{
	uint8_t buffer[50] = {0};
	uint8_t iv[16] = {0};
	uint8_t tag[16];

	zassert_equal(dect_phy_mac_sec_ctr(NULL, 1, key, iv), -EINVAL);
	zassert_equal(dect_phy_mac_sec_ctr(buffer, 0, key, iv), -EINVAL);
	zassert_equal(dect_phy_mac_sec_cmac(tag, NULL, 1, key), -EINVAL);
	for (size_t length = 0; length <= 6; length++) {
		zassert_equal(dect_phy_mac_sec_protect(buffer, length, 1, key, key, iv), -EINVAL);
		zassert_equal(dect_phy_mac_sec_unprotect(buffer, length, 1, key, key, iv),
			      -EINVAL);
	}
	zassert_equal(dect_phy_mac_sec_protect(buffer, sizeof(buffer), SIZE_MAX, key, key, iv),
		      -EINVAL);
	zassert_equal(dect_phy_mac_sec_unprotect(buffer, sizeof(buffer), 0, key, key, iv),
		      -EINVAL);
}

ZTEST(security, test_wrong_keys_and_iv)
{
	uint8_t pdu[sizeof(secured)];
	uint8_t wrong_key[16] = {0};
	uint8_t iv[16];

	zassert_ok(dect_phy_mac_sec_iv(iv, 0x01020304, 0x55667788, 0x11223344, 0xabc));
	memcpy(pdu, secured, sizeof(pdu));
	zassert_equal(dect_phy_mac_sec_unprotect(pdu, sizeof(pdu), 18, wrong_key,
						cipher_key, iv), -EBADMSG);
	zassert_mem_equal(pdu, secured, sizeof(pdu));
	zassert_equal(dect_phy_mac_sec_unprotect(pdu, sizeof(pdu), 18, key, wrong_key, iv),
		      -EBADMSG);
	zassert_mem_equal(pdu, secured, sizeof(pdu));
	for (size_t i = 0; i < sizeof(iv); i++) {
		iv[i] ^= 1;
		zassert_equal(dect_phy_mac_sec_unprotect(pdu, sizeof(pdu), 18, key, cipher_key, iv),
			      -EBADMSG);
		zassert_mem_equal(pdu, secured, sizeof(pdu));
		iv[i] ^= 1;
	}
}

ZTEST(security, test_header_boundaries_and_lengths)
{
	static const size_t clear_lengths[] = {3, 7, 8, 11, 10, 14, 15, 18};
	static const size_t lengths[] = {17, 50, 200, 700};
	uint8_t pdu[700];
	uint8_t original[700];
	uint8_t iv[16];

	for (size_t i = 0; i < ARRAY_SIZE(clear_lengths); i++) {
		for (size_t j = 0; j < ARRAY_SIZE(lengths); j++) {
			if (clear_lengths[i] >= lengths[j] - DECT_PHY_MAC_SEC_MIC_SIZE) {
				continue;
			}
			for (size_t k = 0; k < lengths[j]; k++) {
				original[k] = (uint8_t)k;
			}
			memcpy(pdu, original, lengths[j]);
			zassert_ok(dect_phy_mac_sec_iv(iv, 1, 2, i, j));
			zassert_ok(dect_phy_mac_sec_protect(pdu, lengths[j], clear_lengths[i],
							   key, cipher_key, iv));
			zassert_mem_equal(pdu, original, clear_lengths[i]);
			zassert_ok(dect_phy_mac_sec_unprotect(pdu, lengths[j], clear_lengths[i],
							     key, cipher_key, iv));
			zassert_mem_equal(pdu, original, lengths[j] - DECT_PHY_MAC_SEC_MIC_SIZE);
		}
	}
}

/* RFC 4493 section 4 subkeys for the SP 800-38B key, and the same CMAC examples. */
ZTEST(security, test_keyed_rfc4493_and_nist)
{
	static const uint8_t k1[] = {
		0xfb, 0xee, 0xd6, 0x18, 0x35, 0x71, 0x33, 0x66,
		0x7c, 0x85, 0xe0, 0x8f, 0x72, 0x36, 0xa8, 0xde,
	};
	static const uint8_t k2[] = {
		0xf7, 0xdd, 0xac, 0x30, 0x6a, 0xe2, 0x66, 0xcc,
		0xf9, 0x0b, 0xc1, 0x1e, 0xe4, 0x6d, 0x51, 0x3b,
	};
	static const uint8_t iv[] = {
		0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
		0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
	};
	static const size_t lengths[] = {0, 16, 40, 64};
	static struct dect_phy_mac_sec_keys keys;
	uint8_t expected[sizeof(message)];
	uint8_t buffer[sizeof(message)];
	uint8_t tag[16];
	uint8_t reference[16];

	zassert_ok(dect_phy_mac_sec_keys_init(&keys, key, key));
	zassert_mem_equal(keys.k1, k1, sizeof(k1));
	zassert_mem_equal(keys.k2, k2, sizeof(k2));
	for (size_t i = 0; i < ARRAY_SIZE(lengths); i++) {
		zassert_ok(dect_phy_mac_sec_cmac(reference, message, lengths[i], key));
		zassert_ok(dect_phy_mac_sec_keyed_cmac(tag, message, lengths[i], &keys));
		zassert_mem_equal(tag, reference, sizeof(tag));
	}
	zassert_ok(dect_phy_mac_sec_keyed_cmac(tag, NULL, 0, &keys));
	zassert_ok(dect_phy_mac_sec_cmac(reference, NULL, 0, key));
	zassert_mem_equal(tag, reference, sizeof(tag));
	memcpy(expected, message, sizeof(expected));
	zassert_ok(dect_phy_mac_sec_ctr(expected, sizeof(expected), key, iv));
	memcpy(buffer, message, sizeof(buffer));
	zassert_ok(dect_phy_mac_sec_keyed_ctr(buffer, sizeof(buffer), &keys, iv));
	zassert_mem_equal(buffer, expected, sizeof(buffer));
}

/* The keyed functions must match the one-shot ocrypto functions for every length. */
ZTEST(security, test_keyed_matches_one_shot)
{
	static const uint8_t ivs[][16] = {
		{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0xab, 0xc0, 0, 0},
		{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xfe},
		{0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
		 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
	};
	static struct dect_phy_mac_sec_keys keys;
	static uint8_t source[700];
	static uint8_t reference[700];
	static uint8_t keyed[700];
	uint8_t reference_tag[16];
	uint8_t keyed_tag[16];

	for (size_t i = 0; i < sizeof(source); i++) {
		source[i] = (uint8_t)(i * 37 + 11);
	}
	zassert_ok(dect_phy_mac_sec_keys_init(&keys, key, cipher_key));
	for (size_t length = 0; length <= sizeof(source); length++) {
		if (length > 80 && length % 61 && length != sizeof(source)) {
			continue;
		}
		zassert_ok(dect_phy_mac_sec_cmac(reference_tag, source, length, key));
		zassert_ok(dect_phy_mac_sec_keyed_cmac(keyed_tag, source, length, &keys));
		zassert_mem_equal(keyed_tag, reference_tag, sizeof(keyed_tag), "CMAC %zu", length);
		if (!length) {
			continue;
		}
		for (size_t i = 0; i < ARRAY_SIZE(ivs); i++) {
			memcpy(reference, source, length);
			memcpy(keyed, source, length);
			zassert_ok(dect_phy_mac_sec_ctr(reference, length, cipher_key, ivs[i]));
			zassert_ok(dect_phy_mac_sec_keyed_ctr(keyed, length, &keys, ivs[i]));
			zassert_mem_equal(keyed, reference, length, "CTR %zu IV %zu", length, i);
		}
		if (length <= DECT_PHY_MAC_SEC_MIC_SIZE + 3) {
			continue;
		}
		memcpy(reference, source, length);
		memcpy(keyed, source, length);
		zassert_ok(dect_phy_mac_sec_protect(reference, length, 3, key, cipher_key,
						   ivs[0]));
		zassert_ok(dect_phy_mac_sec_keyed_protect(keyed, length, 3, &keys, ivs[0]));
		zassert_mem_equal(keyed, reference, length, "protect %zu", length);
		zassert_ok(dect_phy_mac_sec_keyed_unprotect(keyed, length, 3, &keys, ivs[0]));
		zassert_mem_equal(keyed, source, length - DECT_PHY_MAC_SEC_MIC_SIZE);
	}
}

ZTEST(security, test_keyed_known_answer_tampering_and_arguments)
{
	static struct dect_phy_mac_sec_keys keys;
	static struct dect_phy_mac_sec_keys wrong;
	uint8_t pdu[sizeof(secured)] = {
		0x22, 0x0a, 0xbc, 0x55, 0x66, 0x77, 0x88, 0x01, 0x02, 0x03,
		0x04, 0x50, 0x05, 0x02, 0x11, 0x22, 0x33, 0x44, 0xc2, 0x40, 0x18,
	};
	uint8_t original[sizeof(pdu)];
	uint8_t zero[16] = {0};
	uint8_t tag[16];
	uint8_t iv[16];

	zassert_ok(dect_phy_mac_sec_keys_init(&keys, key, cipher_key));
	zassert_ok(dect_phy_mac_sec_keys_init(&wrong, key, zero));
	zassert_ok(dect_phy_mac_sec_iv(iv, 0x01020304, 0x55667788, 0x11223344, 0xabc));
	zassert_ok(dect_phy_mac_sec_keyed_protect(pdu, sizeof(pdu), 18, &keys, iv));
	zassert_mem_equal(pdu, secured, sizeof(pdu));
	zassert_equal(dect_phy_mac_sec_keyed_unprotect(pdu, sizeof(pdu), 18, &wrong, iv),
		      -EBADMSG);
	zassert_mem_equal(pdu, secured, sizeof(pdu), "Unauthenticated plaintext exposed");
	for (size_t i = 0; i < sizeof(pdu); i++) {
		memcpy(pdu, secured, sizeof(pdu));
		pdu[i] ^= 1;
		memcpy(original, pdu, sizeof(pdu));
		zassert_equal(dect_phy_mac_sec_keyed_unprotect(pdu, sizeof(pdu), 18, &keys, iv),
			      -EBADMSG);
		zassert_mem_equal(pdu, original, sizeof(pdu), "Unauthenticated plaintext exposed");
	}
	zassert_equal(dect_phy_mac_sec_keys_init(NULL, key, key), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keys_init(&wrong, NULL, key), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keys_init(&wrong, key, NULL), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keyed_ctr(NULL, 1, &keys, iv), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keyed_ctr(pdu, 0, &keys, iv), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keyed_ctr(pdu, 1, NULL, iv), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keyed_cmac(tag, NULL, 1, &keys), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keyed_cmac(tag, pdu, 1, NULL), -EINVAL);
	for (size_t length = 0; length <= 6; length++) {
		zassert_equal(dect_phy_mac_sec_keyed_protect(pdu, length, 1, &keys, iv), -EINVAL);
		zassert_equal(dect_phy_mac_sec_keyed_unprotect(pdu, length, 1, &keys, iv),
			      -EINVAL);
	}
	zassert_equal(dect_phy_mac_sec_keyed_protect(pdu, sizeof(pdu), 18, NULL, iv), -EINVAL);
	zassert_equal(dect_phy_mac_sec_keyed_unprotect(pdu, sizeof(pdu), 0, &keys, iv),
		      -EINVAL);
}

ZTEST_SUITE(security, NULL, NULL, NULL, NULL, NULL);
