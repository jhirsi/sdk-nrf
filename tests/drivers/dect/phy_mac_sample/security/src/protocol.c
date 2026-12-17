/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/sys/byteorder.h>
#include <stdio.h>
#include <stdarg.h>

#include "dect_phy_common.h"
#include "dect_phy_mac_nonce.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sec.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_stats.h"

/* Only address lookup is replaced; the envelopes, counters and crypto are the live code. */
int dect_phy_mac_ft_assoc_long_rd_id_get(uint16_t short_id, uint32_t *id)
{
	if (short_id != 2) {
		return -ENOENT;
	}
	*id = 2;
	return 0;
}

int dect_phy_mac_client_parent_ids_get(uint32_t *ids)
{
	ids[0] = 2;
	return 1;
}

bool dect_phy_mac_client_parent_matches(uint32_t id, uint16_t short_id)
{
	return id == 2 && short_id == 2;
}

void dect_phy_mac_harq_tx_flush(uint32_t id)
{
	ARG_UNUSED(id);
}

void dect_phy_mac_harq_rx_reset(uint32_t id)
{
	ARG_UNUSED(id);
}

static unsigned int stale_tx_cancel_calls;
static uint32_t stale_tx_cancel_last_id;

void dect_phy_api_scheduler_th_stale_tx_cancel(uint32_t receiver_long_rd_id)
{
	stale_tx_cancel_calls++;
	stale_tx_cancel_last_id = receiver_long_rd_id;
}

static bool oldest_valid;
static uint32_t oldest_hpc;
static uint16_t oldest_sequence;

bool dect_phy_mac_harq_tx_oldest_counter(uint32_t id, uint32_t *hpc, uint16_t *sequence)
{
	ARG_UNUSED(id);
	*hpc = oldest_hpc;
	*sequence = oldest_sequence;
	return oldest_valid;
}

void dect_phy_mac_cluster_beacon_harq_tx_prepare(void)
{
}

static const struct {
	uint8_t integrity_key[16];
	uint8_t cipher_key[16];
} config = {
	.integrity_key = {1, 2, 3, 4},
	.cipher_key = {5, 6, 7, 8},
};

static void reset_security(void *fixture)
{
	ARG_UNUSED(fixture);
	oldest_valid = false;
	dect_phy_mac_security_hpc_store_set(NULL);
	dect_phy_mac_stats_reset();
	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	dect_phy_mac_security_configure(1, true, config.integrity_key, config.cipher_key);
	dect_phy_mac_security_beacon_nonce_age_set(DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS);
}

static size_t incoming(uint8_t *pdu, uint32_t hpc, uint16_t sequence, bool with_ie,
		       enum dect_phy_mac_sec_iv_type iv_type, uint8_t header_type)
{
	size_t header_len = header_type == DECT_PHY_MAC_HEADER_TYPE_PDU ? 3 :
		header_type == DECT_PHY_MAC_HEADER_TYPE_BEACON ? 8 : 11;
	size_t clear_len = header_len + (with_ie ? 7 : 0);
	size_t length = clear_len + 3 + DECT_PHY_MAC_SEC_MIC_SIZE;
	uint8_t iv[16];

	memset(pdu, 0, length);
	pdu[0] = ((with_ie ? 2 : 1) << 4) | header_type;
	if (header_type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		sys_put_be32(2, pdu + 4);
	} else {
		sys_put_be16(sequence, pdu + 1);
		if (header_type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
			sys_put_be32(1, pdu + 3);
			sys_put_be32(2, pdu + 7);
		}
	}
	if (with_ie) {
		pdu[header_len] = 0x50;
		pdu[header_len + 1] = 5;
		struct dect_phy_mac_sec_info info = {.iv_type = iv_type, .hpc = hpc};

		zassert_ok(dect_phy_mac_sec_info_encode(pdu + header_len + 2, &info));
	}
	pdu[clear_len] = 0xc2;
	pdu[clear_len + 1] = 0xe0;
	zassert_ok(dect_phy_mac_sec_iv(iv, 2,
		header_type == DECT_PHY_MAC_HEADER_TYPE_BEACON ? UINT32_MAX : 1, hpc, sequence));
	zassert_ok(dect_phy_mac_sec_protect(
		pdu, length, clear_len, config.integrity_key, config.cipher_key, iv));
	return length;
}

static int receive(const uint8_t *pdu, size_t length)
{
	struct dect_phy_commmon_op_pdc_rcv_params params = {
		.data_length = length,
		.last_received_pcc_transmitter_short_rd_id = 2,
	};

	memcpy(params.data, pdu, length);
	int ret = dect_phy_mac_security_rx(&params);

	zassert_equal(dect_phy_mac_security_rx(&params), ret, "Must authenticate only once");
	if (ret >= 0) {
		size_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(pdu[0] & 0xf);

		zassert_equal(params.data_length, header_len + 3);
		zassert_equal(params.data[header_len], 0xc2);
	}
	return ret;
}

static char status_output[2048];
static size_t status_length;

static void capture_status(const void *context, const char *fmt, ...)
{
	va_list args;

	ARG_UNUSED(context);
	va_start(args, fmt);
	int length = vsnprintf(status_output + status_length,
			       sizeof(status_output) - status_length, fmt, args);
	va_end(args);
	zassert_true(length >= 0);
	zassert_true(length + 1 < sizeof(status_output) - status_length);
	status_length += length;
	status_output[status_length++] = '\n';
	status_output[status_length] = '\0';
}

static void status_capture(void)
{
	status_length = 0;
	status_output[0] = '\0';
	dect_phy_mac_security_status_print(capture_status, NULL);
}

ZTEST(protocol, test_security_status_peer_counters_and_resync)
{
	uint8_t pdu[64];

	status_capture();
	zassert_not_null(strstr(status_output, "MAC security:\n  Mode: Mode 1"));
	zassert_not_null(strstr(status_output, "MIC failures:"));
	zassert_not_null(strstr(status_output, "Replay drops:"));
	zassert_not_null(strstr(status_output, "Authenticated duplicates:"));
	zassert_not_null(strstr(status_output, "RX resynchronizations:"));
	zassert_not_null(strstr(status_output, "    none\n"));
	size_t length = incoming(pdu, 100, 5, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));
	status_capture();
	zassert_not_null(strstr(status_output, "Peer long RD ID 2 (0x00000002)"));
	zassert_not_null(strstr(status_output, "Shared link HPC: 100 (0x00000064)"));
	zassert_not_null(strstr(status_output, "Next TX sequence: 0"));
	zassert_not_null(strstr(status_output,
				"Last accepted RX: HPC 100 (0x00000064), sequence 5"));
	zassert_not_null(strstr(status_output, "TX resynchronization pending: no"));
	length = incoming(pdu, 100, 6, false, 0, 0);
	pdu[length - 1] ^= 1;
	zassert_equal(receive(pdu, length), -EBADMSG);
	status_capture();
	zassert_not_null(strstr(status_output, "TX resynchronization pending: yes"));
}

ZTEST(protocol, test_security_status_beacon_only_and_disabled)
{
	uint8_t pdu[64];
	size_t length = incoming(pdu, 40, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC,
				 DECT_PHY_MAC_HEADER_TYPE_BEACON);

	zassert_ok(receive(pdu, length));
	status_capture();
	zassert_not_null(strstr(status_output, "Link: not initialized (beacon-only context)"));
	zassert_not_null(strstr(status_output, "Last accepted RX: none"));
	zassert_not_null(strstr(status_output, "Last accepted beacon HPC: 40 (0x00000028)"));
	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	status_capture();
	zassert_not_null(strstr(status_output, "Mode: none (cleartext)"));
	zassert_is_null(strstr(status_output, "Peer counters"));
}

ZTEST(protocol, test_authenticated_rx_and_replay)
{
	uint8_t pdu[64];
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));
	zassert_equal(receive(pdu, length), 1);
	length = incoming(pdu, 100, 1, false, 0, 0);
	zassert_ok(receive(pdu, length));
	zassert_equal(receive(pdu, length), 1);
	length = incoming(pdu, 100, 80, false, 0, 0);
	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 100, 1, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_equal(receive(pdu, length), -EALREADY);
}

ZTEST(protocol, test_authenticated_resync_invalidates_prepared_epoch_once)
{
	uint8_t pdu[64];
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));
	uint32_t epoch = dect_phy_mac_security_epoch_get(2);

	zassert_not_equal(epoch, 0);
	zassert_equal(receive(pdu, length), 1);
	zassert_equal(dect_phy_mac_security_epoch_get(2), epoch);
	length = incoming(pdu, 50, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);
	zassert_ok(receive(pdu, length));
	zassert_not_equal(dect_phy_mac_security_epoch_get(2), epoch);
}

ZTEST(protocol, test_tampering_does_not_establish_or_advance_state)
{
	uint8_t pdu[64];
	uint8_t tampered[64];
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	for (size_t i = 0; i < length; i++) {
		memcpy(tampered, pdu, length);
		tampered[i] ^= 0x80;
		zassert_true(receive(tampered, length) < 0, "Tampering byte %zu accepted", i);
	}
	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 100, 1, false, 0, 0);
	zassert_ok(receive(pdu, length));
}

ZTEST(protocol, test_downgrade_and_mode_mismatch)
{
	uint8_t clear[] = {2, 0, 0, 0, 0, 0, 1, 0, 0, 0, 2, 0xc2};
	uint8_t pdu[64];
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_equal(receive(clear, sizeof(clear)), -EACCES);
	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	zassert_equal(receive(pdu, length), -EACCES);
}

ZTEST(protocol, test_reference_association_response_without_ie)
{
	uint8_t request[64] = {2, 0x10, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xc2};
	uint8_t *end = request + 12;

	zassert_ok(dect_phy_mac_security_tx(2, request, &end, true, false));
	uint32_t hpc = sys_get_be32(request + 14);
	uint8_t response[64];
	size_t length = incoming(response, hpc + 1, 0, false, 0, 2);
	uint8_t iv[16];

	/* A reference initial response has reset=1, seq=0 and uses request HPC + 1. */
	response[1] |= 0x10;
	zassert_ok(dect_phy_mac_sec_iv(iv, 2, 1, hpc + 1, 0));
	zassert_ok(dect_phy_mac_sec_ctr(response + 11, length - 11, config.cipher_key, iv));
	zassert_ok(dect_phy_mac_sec_protect(
		response, length, 11, config.integrity_key, config.cipher_key, iv));
	zassert_ok(receive(response, length));
}

ZTEST(protocol, test_beacon_and_unicast_state_are_separate)
{
	uint8_t pdu[64];
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 900, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 1);
	zassert_ok(receive(pdu, length));
	zassert_equal(receive(pdu, length), -EALREADY);
	length = incoming(pdu, 100, 1, false, 0, 0);
	zassert_ok(receive(pdu, length));
}

ZTEST(protocol, test_tx_envelope_and_unique_sequence)
{
	uint8_t previous[64] = {0};

	for (int i = 0; i < 2; i++) {
		uint8_t pdu[64] = {2, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xc2, 0xe0, 0};
		uint8_t *end = pdu + 14;
		uint8_t iv[16];

		zassert_ok(dect_phy_mac_security_tx(2, pdu, &end, false, false));
		zassert_equal(end - pdu, 26);
		zassert_equal(pdu[0], 0x22);
		zassert_equal(sys_get_be16(pdu + 1) & 0xfff, i);
		zassert_true(memcmp(previous, pdu, 26) != 0);
		memcpy(previous, pdu, 26);
		zassert_ok(dect_phy_mac_sec_iv(iv, 1, 2, sys_get_be32(pdu + 14), i));
		zassert_ok(dect_phy_mac_sec_unprotect(
			pdu, end - pdu, 18, config.integrity_key, config.cipher_key, iv));
		zassert_equal(pdu[18], 0xc2);
	}
}

ZTEST(protocol, test_a_held_back_tx_is_counted_with_its_reason)
{
	struct dect_phy_mac_security_tx_stamp stamp;
	uint8_t pdu[64];
	uint8_t *end;

	/* No link yet: the TX counters need entropy that this context cannot draw */
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_equal(dect_phy_mac_security_tx_prepare(2, pdu, &end, &stamp), -EAGAIN);
	zassert_equal(dect_phy_mac_stats_sec_gate_get(DECT_PHY_MAC_STATS_SEC_GATE_ENTROPY), 1);

	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx(2, pdu, &end, false, false));
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx_prepare(2, pdu, &end, &stamp));

	/* The oldest PDU in flight uses another HPC */
	oldest_valid = true;
	oldest_hpc = stamp.hpc + 1;
	oldest_sequence = 0;
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_equal(dect_phy_mac_security_tx(2, pdu, &end, false, false), -EAGAIN);
	zassert_equal(dect_phy_mac_stats_sec_gate_get(DECT_PHY_MAC_STATS_SEC_GATE_HPC), 1);
	zassert_equal(end, pdu + 6, "A held back PDU is not secured");

	/* The oldest PDU in flight is not behind the next sequence number */
	oldest_hpc = stamp.hpc;
	oldest_sequence = stamp.tx_sequence;
	zassert_equal(dect_phy_mac_security_tx(2, pdu, &end, false, false), -EAGAIN);
	zassert_equal(dect_phy_mac_stats_sec_gate_get(DECT_PHY_MAC_STATS_SEC_GATE_WINDOW), 1);
	zassert_not_null(strstr(dect_phy_mac_stats_sec_gate_last_name(), "replay window"));

	/* An association response is never held back by the PDUs in flight */
	oldest_hpc = stamp.hpc + 1;
	zassert_ok(dect_phy_mac_security_tx(2, pdu, &end, false, true));
}

/* ETSI TS 103 636-4 V2.2.1, clause 5.8.4: the PT puts the HPC of the ciphered beacon into the
 * Access Token IE of its Association Request.
 */
ZTEST(protocol, test_pt_takes_beacon_nonce_from_beacon_hpc)
{
	uint8_t pdu[64];
	uint32_t nonce;
	size_t length = incoming(pdu, 4000, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 1);

	zassert_false(dect_phy_mac_security_beacon_nonce_get(2, &nonce));
	zassert_ok(receive(pdu, length));
	zassert_true(dect_phy_mac_security_beacon_nonce_get(2, &nonce));
	zassert_equal(nonce, 4000);
	length = incoming(pdu, 4003, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 1);
	zassert_ok(receive(pdu, length));
	zassert_true(dect_phy_mac_security_beacon_nonce_get(2, &nonce));
	zassert_equal(nonce, 4003);
	zassert_false(dect_phy_mac_security_beacon_nonce_get(3, &nonce));
}

/* The PT retires the link state of a parent when it starts an association, just before it builds
 * the Association Request with the Beacon Nonce of the latest beacon of that parent.
 */
ZTEST(protocol, test_retiring_a_peer_keeps_its_beacon_nonce)
{
	uint8_t pdu[64];
	uint32_t nonce;
	size_t length = incoming(pdu, 5000, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 1);

	zassert_ok(receive(pdu, length));
	dect_phy_mac_security_peer_retire(2);
	zassert_true(dect_phy_mac_security_beacon_nonce_get(2, &nonce));
	zassert_equal(nonce, 5000);

	/* The beacon HPC check still rejects an older beacon, and a newer one is accepted */
	length = incoming(pdu, 4999, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 1);
	zassert_equal(receive(pdu, length), -EALREADY);
	length = incoming(pdu, 5001, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 1);
	zassert_ok(receive(pdu, length));
	zassert_true(dect_phy_mac_security_beacon_nonce_get(2, &nonce));
	zassert_equal(nonce, 5001);

	/* A peer without a beacon is retired completely */
	dect_phy_mac_security_peer_retire(3);
	zassert_false(dect_phy_mac_security_beacon_nonce_get(3, &nonce));
}

/* Clause 5.8.4: the HPC of the Association Request is the Association Nonce, which the PT
 * checks in the Association Response.
 */
ZTEST(protocol, test_association_request_hpc_is_association_nonce)
{
	uint8_t pdu[64] = {2, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xc2, 0xe0, 0};
	uint8_t *end = pdu + 14;

	zassert_false(dect_phy_mac_security_association_nonce_valid(2, 0));
	zassert_ok(dect_phy_mac_security_tx(2, pdu, &end, true, false));
	uint32_t hpc = sys_get_be32(pdu + 14);

	zassert_true(dect_phy_mac_security_association_nonce_valid(2, hpc));
	zassert_false(dect_phy_mac_security_association_nonce_valid(2, hpc + 1));
	zassert_false(dect_phy_mac_security_association_nonce_valid(3, hpc));

	/* A later request replaces the nonce */
	uint8_t second[64] = {2, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xc2, 0xe0, 0};

	end = second + 14;
	zassert_ok(dect_phy_mac_security_tx(2, second, &end, true, false));
	zassert_not_equal(sys_get_be32(second + 14), hpc);
	zassert_true(dect_phy_mac_security_association_nonce_valid(2, sys_get_be32(second + 14)));
	zassert_false(dect_phy_mac_security_association_nonce_valid(2, hpc));
}

/* Clause 5.8.5: the FT answers with the HPC of the Security Info IE of the request as the
 * Association Nonce, which security removes from the data.
 */
ZTEST(protocol, test_rx_exports_security_info_hpc)
{
	struct dect_phy_commmon_op_pdc_rcv_params params = {
		.last_received_pcc_transmitter_short_rd_id = 2,
	};

	params.data_length = incoming(params.data, 700, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC,
				      DECT_PHY_MAC_HEADER_TYPE_UNICAST);
	zassert_ok(dect_phy_mac_security_rx(&params));
	zassert_true(params.security_info_present);
	zassert_equal(params.security_info_hpc, 700);

	struct dect_phy_commmon_op_pdc_rcv_params plain = {
		.last_received_pcc_transmitter_short_rd_id = 2,
	};

	plain.data_length = incoming(plain.data, 700, 1, false, 0, 0);
	zassert_true(dect_phy_mac_security_rx(&plain) >= 0);
	zassert_false(plain.security_info_present);
}

static uint32_t beacons_send(int count)
{
	uint32_t last = 0;

	for (int i = 0; i < count; i++) {
		uint8_t pdu[64] = {1, 0x12, 0x34, 0x56, 0, 0, 0, 1, 0xc2, 0xe0, 0};
		uint8_t *end = pdu + 11;

		zassert_ok(dect_phy_mac_security_tx(UINT32_MAX, pdu, &end, false, false));
		last = sys_get_be32(pdu + 11);
	}
	return last;
}

/* Clause 5.8.5: the FT accepts a Beacon Nonce only for a beacon that it sent. NOTE 1 leaves the
 * number of earlier values to implementation, which this sample limits by their age.
 */
ZTEST(protocol, test_ft_accepts_only_its_recent_beacon_nonces)
{
	dect_phy_mac_security_beacon_nonce_age_set(300);
	zassert_false(dect_phy_mac_security_beacon_nonce_valid(0));

	uint32_t first = beacons_send(1);

	k_sleep(K_MSEC(200));
	uint32_t second = beacons_send(1);

	zassert_equal(second, first + 1, "Beacon HPC increases");
	zassert_true(dect_phy_mac_security_beacon_nonce_valid(first));
	zassert_true(dect_phy_mac_security_beacon_nonce_valid(second));
	zassert_false(dect_phy_mac_security_beacon_nonce_valid(second + 1),
		      "A nonce that the FT has not used");
	zassert_false(dect_phy_mac_security_beacon_nonce_valid(first - 1));
	k_sleep(K_MSEC(200));
	zassert_false(dect_phy_mac_security_beacon_nonce_valid(first), "400 ms is too old");
	zassert_true(dect_phy_mac_security_beacon_nonce_valid(second));
	k_sleep(K_MSEC(200));
	zassert_false(dect_phy_mac_security_beacon_nonce_valid(second),
		      "No beacons for longer than the age");
}

/* The window works with a nonce counter that wraps and with more steps than marks */
ZTEST(protocol, test_nonce_window_follows_the_age)
{
	static struct dect_phy_mac_nonce_window window;
	const uint32_t base = UINT32_MAX - 10;

	dect_phy_mac_nonce_window_reset(&window);
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, base, 0, 1000));
	for (uint32_t i = 0; i < 1000; i++) {
		dect_phy_mac_nonce_window_issue(&window, base + i, i * 10, 1000);
	}
	zassert_true(dect_phy_mac_nonce_window_accepts(&window, base + 999, 10000, 1000));
	zassert_true(dect_phy_mac_nonce_window_accepts(&window, base + 950, 10000, 1000));
	zassert_true(dect_phy_mac_nonce_window_accepts(&window, base + 920, 10000, 1000));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, base + 880, 10000, 1000));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, base + 100, 10000, 1000));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, base + 1000, 10000, 1000));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, base - 1, 10000, 1000));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, base + 999, 12000, 1000));
	/* The age of an FT with a long beacon period covers two periods */
	zassert_equal(dect_phy_mac_nonce_age_ms(32000), 65000);
	zassert_equal(dect_phy_mac_nonce_age_ms(10), DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS);
}

/* The 32-bit offsets of the marks are rebased in a window that is used for a long time */
ZTEST(protocol, test_nonce_window_survives_a_rebase_of_its_offsets)
{
	static struct dect_phy_mac_nonce_window window;
	const uint32_t age_ms = 5000;
	const int64_t start_ms = 1000;
	int64_t now_ms = start_ms;
	uint32_t nonce = 100;

	dect_phy_mac_nonce_window_reset(&window);
	/* One nonce each second for more than 2^31 ms */
	while (now_ms - start_ms <= (int64_t)INT32_MAX + 10000) {
		dect_phy_mac_nonce_window_issue(&window, nonce++, now_ms, age_ms);
		now_ms += 1000;
	}
	zassert_true(window.base_ms > start_ms, "The offsets were rebased");
	zassert_true(now_ms - window.base_ms < INT32_MAX);
	now_ms -= 1000;
	zassert_true(dect_phy_mac_nonce_window_accepts(&window, nonce - 1, now_ms, age_ms));
	zassert_true(dect_phy_mac_nonce_window_accepts(&window, nonce - 3, now_ms, age_ms));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, nonce - 20, now_ms, age_ms));
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, nonce - 1,
						      now_ms + 20000, age_ms));

	/* An idle window forgets its nonces, also when the time is far later */
	dect_phy_mac_nonce_window_issue(&window, nonce, now_ms + 60000, age_ms);
	zassert_false(dect_phy_mac_nonce_window_accepts(&window, nonce - 1,
						      now_ms + 60000, age_ms));
	zassert_true(dect_phy_mac_nonce_window_accepts(&window, nonce, now_ms + 60000, age_ms));
}

/* A unicast PDU from RD 2 with Resynchronizing HPC and an Access Token IE (clause 6.4.3.19) */
static size_t incoming_token(uint8_t *pdu, uint32_t hpc, uint16_t sequence, uint32_t nonce)
{
	const size_t header_len = 11;
	const size_t clear_len = header_len + 7;
	const size_t length = clear_len + 2 + DECT_PHY_MAC_ACCESS_TOKEN_LEN +
			      DECT_PHY_MAC_SEC_MIC_SIZE;
	struct dect_phy_mac_sec_info info = {.iv_type = DECT_PHY_MAC_SEC_RESYNC_HPC, .hpc = hpc};
	uint8_t iv[16];

	memset(pdu, 0, length);
	pdu[0] = (2 << 4) | DECT_PHY_MAC_HEADER_TYPE_UNICAST;
	sys_put_be16(BIT(12) | sequence, pdu + 1);
	sys_put_be32(1, pdu + 3);
	sys_put_be32(2, pdu + 7);
	pdu[header_len] = 0x50;
	pdu[header_len + 1] = 5;
	zassert_ok(dect_phy_mac_sec_info_encode(pdu + header_len + 2, &info));
	pdu[clear_len] = 0x5d;
	pdu[clear_len + 1] = DECT_PHY_MAC_ACCESS_TOKEN_LEN;
	sys_put_be32(nonce, pdu + clear_len + 2);
	zassert_ok(dect_phy_mac_sec_iv(iv, 2, 1, hpc, sequence));
	zassert_ok(dect_phy_mac_sec_protect(pdu, length, clear_len, config.integrity_key,
					    config.cipher_key, iv));
	return length;
}

static int receive_token(uint8_t *pdu, size_t length)
{
	struct dect_phy_commmon_op_pdc_rcv_params params = {
		.data_length = length,
		.last_received_pcc_transmitter_short_rd_id = 2,
	};

	memcpy(params.data, pdu, length);
	return dect_phy_mac_security_rx(&params);
}

/* Clauses 5.8.4 and 5.8.5: an Association Request is fresh only with a recent Beacon Nonce, and a
 * captured request cannot be used again, also not after the PT was released.
 */
ZTEST(protocol, test_ft_drops_replayed_association_request)
{
	uint8_t pdu[64];
	uint32_t latest = beacons_send(3);
	size_t length = incoming_token(pdu, 500, 0, latest);

	zassert_ok(receive_token(pdu, length));
	zassert_equal(receive_token(pdu, length), -EALREADY, "Same request");

	/* A new request in the same beacon period has a higher HPC */
	length = incoming_token(pdu, 501, 0, latest);
	zassert_ok(receive_token(pdu, length));

	/* An older beacon is still accepted, but not after a request with a newer one */
	length = incoming_token(pdu, 900, 0, latest - 1);
	zassert_equal(receive_token(pdu, length), -EALREADY);

	/* The HPC of a PT that has just booted is lower, and the newer beacon proves it is fresh */
	latest = beacons_send(1);
	length = incoming_token(pdu, 10, 0, latest);
	zassert_ok(receive_token(pdu, length));

	/* The record outlives the association */
	uint8_t captured[64];
	size_t captured_length = incoming_token(captured, 11, 0, latest);

	zassert_ok(receive_token(captured, captured_length));
	dect_phy_mac_security_peer_retire(2);
	zassert_equal(receive_token(captured, captured_length), -EALREADY);
}

ZTEST(protocol, test_ft_drops_association_request_of_old_beacon)
{
	uint8_t pdu[64];

	dect_phy_mac_security_beacon_nonce_age_set(300);
	uint32_t first = beacons_send(1);

	zassert_ok(receive_token(pdu, incoming_token(pdu, 500, 0, first)));
	k_sleep(K_MSEC(200));
	beacons_send(1);
	k_sleep(K_MSEC(200));
	zassert_equal(receive_token(pdu, incoming_token(pdu, 501, 0, first)), -EALREADY,
		      "The beacon is too old");
	zassert_equal(receive_token(pdu, incoming_token(pdu, 502, 0, first + 1000)), -EALREADY,
		      "A nonce that the FT never used");
}

/* Clause 5.8.4: the PT accepts a response only with its request HPC as the Association Nonce,
 * once.
 */
ZTEST(protocol, test_pt_accepts_association_response_once)
{
	uint8_t request[64] = {2, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xc2, 0xe0, 0};
	uint8_t *end = request + 14;
	uint8_t pdu[64];

	zassert_ok(dect_phy_mac_security_tx(2, request, &end, true, false));
	uint32_t nonce = sys_get_be32(request + 14);
	size_t length = incoming_token(pdu, 40, 0, nonce + 1);

	zassert_equal(receive_token(pdu, length), -EALREADY, "Wrong Association Nonce");
	length = incoming_token(pdu, 41, 0, nonce);
	zassert_ok(receive_token(pdu, length));
	zassert_equal(receive_token(pdu, length), -EALREADY, "Replayed response");
}

ZTEST(protocol, test_shared_hpc_wrap_and_exhaustion)
{
	struct dect_phy_mac_sec_link link = {.initialized = true, .hpc = 10};
	struct dect_phy_mac_sec_info info;
	uint16_t sequence;

	for (int i = 0; i <= 4096; i++) {
		zassert_ok(dect_phy_mac_sec_tx_next(&link, false, &sequence, &info));
		zassert_equal(sequence, i & 0xfff);
		zassert_equal(info.hpc, i < 4096 ? 11 : 12);
	}
	link.hpc = UINT32_MAX;
	link.tx_sequence = 0;
	zassert_equal(dect_phy_mac_sec_tx_next(&link, false, &sequence, &info), -EOVERFLOW);
	zassert_equal(link.tx_sequence, 0);
}

ZTEST(protocol, test_authenticated_resynchronization_matches_reference)
{
	uint8_t pdu[64];
	size_t length = incoming(pdu, 100, 5, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 50, 6, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 2);
	zassert_equal(receive(pdu, length), -EALREADY);
	length = incoming(pdu, 50, 6, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);
	zassert_ok(receive(pdu, length), "Reference may randomize a lower recovery HPC");
	length = incoming(pdu, 50, 7, false, 0, 0);
	zassert_ok(receive(pdu, length));
}

ZTEST(protocol, test_prepared_tx_is_latest_until_next_tx)
{
	struct dect_phy_mac_security_tx_stamp stamp;
	struct dect_phy_mac_security_tx_stamp other;
	uint8_t pdu[64] = {0, 0, 0, 0xc2, 0xe0, 0};
	uint8_t *end = pdu + 6;
	uint8_t iv[16];

	/* No link yet: preparing neither draws entropy nor starts a resynchronization */
	zassert_equal(dect_phy_mac_security_tx_prepare(2, pdu, &end, &stamp), -EAGAIN);
	zassert_equal(end, pdu + 6);
	zassert_equal(pdu[0], 0);
	zassert_ok(dect_phy_mac_security_tx(2, pdu, &end, false, false));

	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx_prepare(2, pdu, &end, &stamp));
	zassert_equal(end - pdu, 18);
	zassert_equal(sys_get_be16(pdu + 1) & 0xfff, 1);
	zassert_equal(stamp.tx_sequence, 2);
	zassert_equal(stamp.hpc, sys_get_be32(pdu + 6));
	zassert_equal(stamp.epoch, dect_phy_mac_security_epoch_get(2));
	zassert_true(dect_phy_mac_security_tx_is_latest(2, &stamp));
	zassert_false(dect_phy_mac_security_tx_is_latest(3, &stamp));
	zassert_false(dect_phy_mac_security_tx_is_latest(2, NULL));
	zassert_ok(dect_phy_mac_sec_iv(iv, 1, 2, stamp.hpc, 1));
	zassert_ok(dect_phy_mac_sec_unprotect(
		pdu, end - pdu, 10, config.integrity_key, config.cipher_key, iv));
	zassert_equal(pdu[10], 0xc2);

	/* TX to another peer keeps it, the next TX to the peer supersedes it */
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx(3, pdu, &end, false, false));
	zassert_true(dect_phy_mac_security_tx_is_latest(2, &stamp));
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx(2, pdu, &end, false, false));
	zassert_equal(sys_get_be16(pdu + 1) & 0xfff, 2);
	zassert_false(dect_phy_mac_security_tx_is_latest(2, &stamp));

	/* A newer prepared PDU supersedes the older one */
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx_prepare(2, pdu, &end, &stamp));
	memcpy(pdu, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = pdu + 6;
	zassert_ok(dect_phy_mac_security_tx_prepare(2, pdu, &end, &other));
	zassert_false(dect_phy_mac_security_tx_is_latest(2, &stamp));
	zassert_true(dect_phy_mac_security_tx_is_latest(2, &other));
	zassert_equal(dect_phy_mac_security_tx_prepare(2, pdu, &end, NULL), -EINVAL);
}

ZTEST(protocol, test_prepared_tx_superseded_by_rx_resync_and_disable)
{
	struct dect_phy_mac_security_tx_stamp stamp;
	uint8_t pdu[64];
	uint8_t tx[64] = {0, 0, 0, 0xc2, 0xe0, 0};
	uint8_t *end = tx + 6;
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));
	zassert_ok(dect_phy_mac_security_tx_prepare(2, tx, &end, &stamp));
	zassert_true(dect_phy_mac_security_tx_is_latest(2, &stamp));

	/* RX within the HPC keeps it, a peer sequence wrap raises the shared HPC */
	length = incoming(pdu, stamp.hpc, 300, false, 0, 0);
	zassert_ok(receive(pdu, length));
	zassert_true(dect_phy_mac_security_tx_is_latest(2, &stamp));
	length = incoming(pdu, stamp.hpc + 1, 5, false, 0, 0);
	zassert_ok(receive(pdu, length));
	zassert_false(dect_phy_mac_security_tx_is_latest(2, &stamp));

	/* A failed RX requests a resynchronization, which only a normal TX starts */
	memcpy(tx, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = tx + 6;
	zassert_ok(dect_phy_mac_security_tx_prepare(2, tx, &end, &stamp));
	length = incoming(pdu, stamp.hpc, 6, false, 0, 0);
	pdu[length - 1] ^= 1;
	zassert_equal(receive(pdu, length), -EBADMSG);
	zassert_false(dect_phy_mac_security_tx_is_latest(2, &stamp));
	memcpy(tx, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = tx + 6;
	zassert_equal(dect_phy_mac_security_tx_prepare(2, tx, &end, &stamp), -EAGAIN);
	zassert_equal(end, tx + 6);
	zassert_ok(dect_phy_mac_security_tx(2, tx, &end, false, false));
	zassert_equal(tx[1] & 0x10, 0x10, "Normal TX resynchronizes");

	memcpy(tx, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = tx + 6;
	zassert_ok(dect_phy_mac_security_tx_prepare(2, tx, &end, &stamp));
	zassert_true(dect_phy_mac_security_tx_is_latest(2, &stamp));
	dect_phy_mac_security_peer_retire(2);
	zassert_false(dect_phy_mac_security_tx_is_latest(2, &stamp));

	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	memcpy(tx, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = tx + 6;
	zassert_equal(dect_phy_mac_security_tx_prepare(2, tx, &end, &stamp), -ENOTSUP);
	zassert_equal(end, tx + 6);
	zassert_false(dect_phy_mac_security_tx_is_latest(2, &stamp));
}

ZTEST(protocol, test_burst_mode_survives_dropped_pdus_and_multi_wrap_outage)
{
	uint8_t pdu[64];
	uint8_t tx[64];
	uint8_t *end;
	size_t length = incoming(pdu, 100, 0, true, DECT_PHY_MAC_SEC_RESYNC_HPC, 2);

	zassert_ok(receive(pdu, length));

	/* Normal ONE_TIME_HPC burst PDUs with drops inside the same HPC */
	length = incoming(pdu, 100, 1, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 100, 21, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));

	/* Outage crossing a single 12-bit sequence wrap (seq drops by > 200) */
	length = incoming(pdu, 101, 10, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));

	/* Multi-wrap outage (> 4096 PDUs lost, sequence does not appear to drop) */
	length = incoming(pdu, 104, 50, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 104, 51, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));

	/* A lost RESYNC_HPC burst PDU still heals on the following ONE_TIME_HPC PDU */
	length = incoming(pdu, 105, 52, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));
	length = incoming(pdu, 104, 51, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_equal(receive(pdu, length), -EALREADY);

	/* Shared counter drain check while a HARQ control PDU is in flight */
	memcpy(tx, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
	end = tx + 6;
	zassert_ok(dect_phy_mac_security_tx(2, tx, &end, false, false));
	uint32_t tx_hpc = sys_get_be32(tx + 6);

	oldest_valid = true;
	oldest_hpc = tx_hpc;
	oldest_sequence = 0;
	zassert_false(dect_phy_mac_security_tx_draining(2));
	for (int i = 1; i < DECT_PHY_MAC_SEC_REPLAY_WINDOW; i++) {
		memcpy(tx, (uint8_t[]){0, 0, 0, 0xc2, 0xe0, 0}, 6);
		end = tx + 6;
		zassert_ok(dect_phy_mac_security_tx(2, tx, &end, false, false));
	}
	zassert_true(dect_phy_mac_security_tx_draining(2),
		     "Burst TX must pause before pushing an in-flight HARQ PDU out of the window");
	oldest_valid = false;
	zassert_false(dect_phy_mac_security_tx_draining(2));
}

/* A stale ONE_TIME_HPC burst PDU from a previous random HPC epoch must not advance rx_hpc
 * past the newly negotiated link HPC and lock out subsequent valid PDUs.
 */
ZTEST(protocol, test_stale_old_epoch_one_time_hpc_does_not_poison_reassociation)
{
	uint8_t request[64] = {2, 0x10, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xc2, 0xe0, 0};
	uint8_t *end = request + 14;
	uint8_t pdu[64];
	size_t length;

	stale_tx_cancel_calls = 0;
	stale_tx_cancel_last_id = 0;

	/* Start a fresh association (RESYNC_HPC) and check stale TX cancellation is triggered. */
	zassert_ok(dect_phy_mac_security_tx(2, request, &end, true, false));
	uint32_t req_hpc = sys_get_be32(request + 14);
	uint32_t stale_hpc = req_hpc + DECT_PHY_MAC_SEC_MAX_HPC_ADVANCE + 100000U;

	if (stale_hpc < req_hpc) {
		stale_hpc = req_hpc - DECT_PHY_MAC_SEC_MAX_HPC_ADVANCE - 100000U;
	}
	zassert_equal(stale_tx_cancel_calls, 1);
	zassert_equal(stale_tx_cancel_last_id, 2);

	/* Even before Association Response arrives (rx_valid false), reject an old-epoch PDU. */
	length = incoming(pdu, stale_hpc, 7, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_equal(receive(pdu, length), -EALREADY);

	/* Accept the valid Association Response (req_hpc + 1, seq 0, reset 1). */
	length = incoming(pdu, req_hpc + 1, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 2);
	{
		uint8_t iv[16];

		zassert_ok(dect_phy_mac_sec_iv(iv, 2, 1, req_hpc + 1, 0));
		zassert_ok(dect_phy_mac_sec_unprotect(pdu, length, 18, config.integrity_key,
						      config.cipher_key, iv));
		pdu[1] |= 0x10;
		zassert_ok(dect_phy_mac_sec_protect(pdu, length, 18, config.integrity_key,
						    config.cipher_key, iv));
	}
	zassert_ok(receive(pdu, length));

	/* A stale pre-scheduled SA DL PDU from the old epoch is rejected without poisoning. */
	length = incoming(pdu, stale_hpc, 8, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_equal(receive(pdu, length), -EALREADY);

	/* Normal PDUs of the new association continue to be accepted. */
	length = incoming(pdu, req_hpc + 1, 1, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC, 0);
	zassert_ok(receive(pdu, length));

	/* Peer retirement also requests cancellation of stale scheduled TXs. */
	dect_phy_mac_security_peer_retire(2);
	zassert_equal(stale_tx_cancel_calls, 2);
	zassert_equal(stale_tx_cancel_last_id, 2);
}

static uint8_t mock_hpc_buf[64];
static size_t mock_hpc_len;
static bool mock_hpc_valid;
static unsigned int mock_hpc_saves;

static int mock_hpc_load(void *buf, size_t len)
{
	if (!mock_hpc_valid || len != mock_hpc_len) {
		return -ENOENT;
	}
	memcpy(buf, mock_hpc_buf, len);
	return 0;
}

static int mock_hpc_save(const void *buf, size_t len)
{
	if (len > sizeof(mock_hpc_buf)) {
		return -ENOMEM;
	}
	memcpy(mock_hpc_buf, buf, len);
	mock_hpc_len = len;
	mock_hpc_valid = true;
	mock_hpc_saves++;
	return 0;
}

static const struct dect_phy_mac_security_hpc_store mock_hpc_store = {
	.load = mock_hpc_load,
	.save = mock_hpc_save,
};

static uint32_t send_beacon(void)
{
	uint8_t pdu[64] = {DECT_PHY_MAC_HEADER_TYPE_BEACON, 0, 0, 0, 0, 0, 0, 1, 0xaa};
	uint8_t *end = pdu + 9;

	zassert_ok(dect_phy_mac_security_tx(UINT32_MAX, pdu, &end, false, false));
	return sys_get_be32(pdu + 11);
}

static uint32_t send_assoc_request(uint32_t receiver)
{
	uint8_t pdu[64] = {DECT_PHY_MAC_HEADER_TYPE_UNICAST, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0xbb};
	uint8_t *end = pdu + 13;

	zassert_ok(dect_phy_mac_security_tx(receiver, pdu, &end, true, false));
	return sys_get_be32(pdu + 14);
}

ZTEST(protocol, test_persistent_hpc_monotonic_across_reboot)
{
	uint8_t alt_key[16] = {9, 9, 9, 9};

	mock_hpc_valid = false;
	mock_hpc_len = 0;
	mock_hpc_saves = 0;
	dect_phy_mac_security_hpc_store_set(&mock_hpc_store);

	/* First boot with fresh store reserves block [0, 4096). */
	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	dect_phy_mac_security_configure(1, true, config.integrity_key, config.cipher_key);
	zassert_equal(mock_hpc_saves, 1);

	uint32_t b1 = send_beacon();
	uint32_t l1 = send_assoc_request(2);

	zassert_equal(b1, 1);
	zassert_equal(l1, 1);

	/* Simulate reboot with unchanged ID and keys: both counters jump past previous block. */
	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	dect_phy_mac_security_configure(1, true, config.integrity_key, config.cipher_key);
	zassert_equal(mock_hpc_saves, 2);

	uint32_t b2 = send_beacon();
	uint32_t l2 = send_assoc_request(2);

	zassert_true(b2 > b1);
	zassert_true(l2 > l1);
	zassert_equal(b2, 4097);
	zassert_equal(l2, 4097);

	/* A peer that saw b1 before the FT reboot accepts b2 without replay rejection. */
	uint8_t rx_pdu[64];
	size_t rx_len = incoming(rx_pdu, b1, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC,
				 DECT_PHY_MAC_HEADER_TYPE_BEACON);

	zassert_ok(receive(rx_pdu, rx_len));
	rx_len = incoming(rx_pdu, b2, 0, true, DECT_PHY_MAC_SEC_ONE_TIME_HPC,
			  DECT_PHY_MAC_HEADER_TYPE_BEACON);
	zassert_ok(receive(rx_pdu, rx_len));

	/* Crossing the half-block refill threshold schedules an async save in k_sys_work_q. */
	uint32_t last_b = b2;

	for (int i = 0; i < 2048; i++) {
		last_b = send_beacon();
	}
	k_sleep(K_MSEC(50));
	zassert_equal(mock_hpc_saves, 3);

	/* Next reboot starts strictly above last_b. */
	dect_phy_mac_security_configure(1, false, config.integrity_key, config.cipher_key);
	dect_phy_mac_security_configure(1, true, config.integrity_key, config.cipher_key);
	uint32_t b3 = send_beacon();

	zassert_true(b3 > last_b);

	/* Changing keys resets the persisted HPC floor. */
	dect_phy_mac_security_configure(1, true, alt_key, config.cipher_key);
	zassert_equal(send_beacon(), 1);
	zassert_equal(send_assoc_request(2), 1);

	dect_phy_mac_security_hpc_store_set(NULL);
}

ZTEST_SUITE(protocol, NULL, NULL, reset_security, NULL, NULL);
