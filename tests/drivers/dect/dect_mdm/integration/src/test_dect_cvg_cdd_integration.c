/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file test_dect_cvg_cdd_integration.c
 *
 * CVG/CDD integration through real stack paths: dlc_data_rx_ntf / dlc_data_tx (mock),
 * conn_mgr, IPv6 UDP sockets. Twister: unity.dect_integration_test.cvg_cdd (PT, PPP)
 * and unity.dect_integration_test.eth_sink.cvg_cdd (FT CDD server + eth sink GUA).
 */

#include <unity.h>
#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include "dect_mdm_rx_pool.h"
#include "mock_nrf_modem_dect_mac.h"
#include "test_dect_cvg_helpers.h"
#include "test_dect_utils.h"

#if defined(CONFIG_NET_L2_DECT_CVG)

#include <net/dect/dect_net_l2.h>

#include "dect_net_l2_cvg.h"
#include "dect_net_l2_cdd.h"
#include "dect_net_l2_cvg_path.h"
#include <zephyr/net/net_pkt.h>
#if defined(CONFIG_NET_L2_DECT_CVG_EP_HANDLERS)
#include <net/dect/dect_cvg_ep.h>
#include <net/dect/dect_cvg_ep_handler.h>
#endif

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
#include <6lo.h>
#endif

LOG_MODULE_REGISTER(test_dect_cvg_cdd, LOG_LEVEL_INF);

/** ETSI CVG: CDD Request EP 0x8004, one-byte Request PDU. */

extern struct net_if *test_iface;

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
/* Same child as test_dect_ft_cluster_associate_child */
static const uint32_t test_child_long_rd_id = 0xDEADBEEF;
#endif

/** Test profile used to simulate a parent response; bytes are not an Annex A vector. */
static void test_cdd_profile_fill_test_values(struct dect_cdd_ipv6_profile *profile)
{
	memset(profile, 0, sizeof(*profile));

	profile->asn = 0x01;
	profile->sink_long_rd_id = 0x12345678U;
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:db8:1::", &profile->gua.prefix),
				  "GUA");
	profile->gua.present = true;
	profile->gua.context_id = CONFIG_NET_L2_DECT_CDD_CTX_GUA;
	profile->gua.context_usage = true;
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "fdde:ad00::", &profile->ula.prefix),
				  "ULA");
	profile->ula.present = true;
	profile->ula.context_id = CONFIG_NET_L2_DECT_CDD_CTX_ULA;
	profile->ula.context_usage = true;
}

/** Build CDD Response SDU as if received from parent (FT sink or explicit profile). */
static int test_cdd_build_parent_response_sdu(struct net_if *iface, uint8_t *resp,
					      size_t resp_max)
{
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	if (iface == NULL) {
		return -EINVAL;
	}

	return dect_net_l2_cdd_build_response_sdu(iface, resp, resp_max);
#else
	struct dect_cdd_ipv6_profile profile;

	ARG_UNUSED(iface);

	test_cdd_profile_fill_test_values(&profile);
	return dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp, resp_max);
#endif
}

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
static void test_assert_cdd_content_rejected(struct net_if *iface, const uint8_t *content,
					     size_t content_len, const char *message)
{
	uint8_t sdu[512];
	int sdu_len;

	sdu_len = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_RESP, content, content_len,
					    sdu, sizeof(sdu));
	TEST_ASSERT_TRUE_MESSAGE(sdu_len > 0, "encode malformed CDD Content PDU");
	TEST_ASSERT_TRUE_MESSAGE(
		dect_net_l2_cdd_client_handle_response(iface, sdu, (size_t)sdu_len) < 0, message);
}
#endif

static void test_assert_cvg_sdu_header(const uint8_t *sdu, size_t sdu_len, uint16_t ep,
				       size_t payload_len)
{
	uint16_t got_ep;
	const uint8_t *got_payload;
	size_t got_plen;

	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cvg_decode_sdu(sdu, sdu_len, &got_ep, &got_payload,
								&got_plen),
				  "CVG SDU decode");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(ep, got_ep, "CVG EP");
	TEST_ASSERT_EQUAL_MESSAGE(payload_len, got_plen, "CVG payload len");
	TEST_ASSERT_EQUAL_MESSAGE(DECT_CVG_PDU_DATA_EP_HDR_LEN + payload_len, sdu_len,
				  "CVG SDU total len");
}

/** Assert the Annex A element bytes of the test profile (TS 103 874-3 V1.2.1, A.1 and A.2). */
static void test_assert_current_profile_encoding(const uint8_t *profile, size_t profile_len,
						 bool with_dns)
{
	static const uint8_t gua_pfx[] = { 0x20, 0x01, 0x0d, 0xb8, 0x00, 0x01, 0x00, 0x00 };
	static const uint8_t ula_pfx[] = { 0xfd, 0xde, 0xad, 0x00, 0x00, 0x00, 0x00, 0x00 };
	static const uint8_t dns_addr[] = {
		0x20, 0x01, 0x48, 0x60, 0x48, 0x60, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x88, 0x88,
	};
	size_t off = 0;

	TEST_ASSERT_TRUE_MESSAGE(profile_len >= 21U, "profile min size");
	/* Control element: type 0, version 0, RFU 0, Re-register 0. */
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(TEST_DECT_CDD_PROFILE_ELEMENT_CONTROL, profile[off++],
				       "control element");

	/* Prefix element: octet 0 is type/version/RFU/prefix type/context usage, octet 1 is
	 * context ID (high nibble) and service ID (low nibble).
	 */
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(TEST_DECT_CDD_PROFILE_ELEMENT_ADDRESS |
				       TEST_DECT_CDD_PROFILE_ADDRESS_CONTEXT,
				       profile[off++], "GUA element header");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE((uint8_t)(CONFIG_NET_L2_DECT_CDD_CTX_GUA << 4),
				       profile[off++], "GUA context ID, service ID 0");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(gua_pfx, profile + off, sizeof(gua_pfx), "GUA /64");
	off += sizeof(gua_pfx);

	TEST_ASSERT_EQUAL_HEX8_MESSAGE(TEST_DECT_CDD_PROFILE_ELEMENT_ADDRESS |
				       TEST_DECT_CDD_PROFILE_ADDRESS_CONTEXT,
				       profile[off++], "ULA element header");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE((uint8_t)(CONFIG_NET_L2_DECT_CDD_CTX_ULA << 4),
				       profile[off++], "ULA context ID, service ID 0");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(ula_pfx, profile + off, sizeof(ula_pfx), "ULA /64");
	off += sizeof(ula_pfx);

	if (with_dns) {
		/* Address element: prefix type 1, no context usage, context ID 0, service 1. */
		TEST_ASSERT_EQUAL_HEX8_MESSAGE(TEST_DECT_CDD_PROFILE_ELEMENT_ADDRESS |
					       TEST_DECT_CDD_PROFILE_ADDRESS_FULL,
					       profile[off++], "DNS element header");
		TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x01, profile[off++], "DNS context 0, service id 1");
		TEST_ASSERT_EQUAL_MEMORY_MESSAGE(dns_addr, profile + off, sizeof(dns_addr),
					       "DNS addr");
		off += sizeof(dns_addr);
	}

	TEST_ASSERT_EQUAL_MESSAGE(profile_len, off, "profile length");
}

static void test_assert_cdd_response_sdu_layout(const uint8_t *sdu, size_t sdu_len,
						  const uint8_t *profile, size_t profile_len,
						  uint32_t sink_long_rd_id,
						  uint8_t application_sequence_number)
{
	const uint8_t *content;
	size_t content_len = TEST_DECT_CDD_CONTENT_HDR_LEN +
			     TEST_DECT_CDD_DATA_ITEM_HDR_LEN + profile_len;

	test_assert_cvg_sdu_header(sdu, sdu_len, DECT_CVG_EP_CDD_RESP, content_len);
	content = sdu + DECT_CVG_PDU_DATA_EP_HDR_LEN;
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x00, content[0], "complete CDD Content PDU");
	TEST_ASSERT_EQUAL_HEX32_MESSAGE(sink_long_rd_id, sys_get_be32(content + 1U),
					"CDD Content sink Long RD ID");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(application_sequence_number, content[5],
				       "CDD application sequence number");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(1U, content[6], "one IPv6 profile data item");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(
		DECT_CVG_EP_IPV6_HC, sys_get_be16(content + TEST_DECT_CDD_CONTENT_HDR_LEN),
		"IPv6 profile data-item EP");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(
		profile_len, content[TEST_DECT_CDD_CONTENT_HDR_LEN + 2U],
		"IPv6 profile data-item length");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(profile,
					 content + TEST_DECT_CDD_CONTENT_HDR_LEN +
						 TEST_DECT_CDD_DATA_ITEM_HDR_LEN,
					 profile_len, "inner profile bytes");
}

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
static size_t test_build_ipv6_udp_datagram(uint8_t *out, size_t out_max, const char *payload)
{
	struct in6_addr src;
	struct in6_addr dst;
	struct net_ipv6_hdr *iph;
	struct net_udp_hdr *udph;
	size_t plen = strlen(payload);
	size_t total;

	TEST_ASSERT_TRUE_MESSAGE(out_max >= NET_IPV6H_LEN + NET_UDPH_LEN + plen, "buf");

	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:db8:1::1", &src), "src");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:db8:1::2", &dst), "dst");

	iph = (struct net_ipv6_hdr *)out;
	memset(iph, 0, NET_IPV6H_LEN);
	iph->vtc = 0x60;
	iph->nexthdr = IPPROTO_UDP;
	iph->hop_limit = 64;
	iph->len = htons((uint16_t)(NET_UDPH_LEN + plen));
	memcpy(iph->src, src.s6_addr, NET_IPV6_ADDR_SIZE);
	memcpy(iph->dst, dst.s6_addr, NET_IPV6_ADDR_SIZE);

	udph = (struct net_udp_hdr *)(out + NET_IPV6H_LEN);
	udph->src_port = htons(40000);
	udph->dst_port = htons(40001);
	udph->len = htons((uint16_t)(NET_UDPH_LEN + plen));
	udph->chksum = 0;
	memcpy(out + NET_IPV6H_LEN + NET_UDPH_LEN, payload, plen);

	total = NET_IPV6H_LEN + NET_UDPH_LEN + plen;
	return total;
}
#endif

/* Frame @p pkt in place as a CVG TX SDU and copy the SDU bytes into @p sdu. */
static int test_cvg_frame_tx_to_buf(struct net_if *iface, struct net_pkt *pkt, uint8_t *sdu,
				    size_t sdu_max)
{
	int len = dect_net_l2_cvg_frame_tx_pkt(iface, pkt);

	if (len < 0) {
		return len;
	}
	if ((size_t)len > sdu_max) {
		return -ENOMEM;
	}

	net_pkt_cursor_init(pkt);
	if (net_pkt_read(pkt, sdu, (size_t)len) != 0) {
		return -EIO;
	}
	return len;
}

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
static bool test_cvg_ipv6_from_hc_sdu(struct net_if *iface, const uint8_t *sdu, size_t sdu_len,
				      uint8_t *ipv6_out, size_t ipv6_max, size_t *ipv6_len_out)
{
	uint16_t ep;
	const uint8_t *hc_payload;
	size_t hc_len;
	struct net_pkt *pkt;
	size_t ip_len;

	if (dect_net_l2_cvg_decode_sdu(sdu, sdu_len, &ep, &hc_payload, &hc_len) < 0 ||
	    ep != DECT_CVG_EP_IPV6_HC) {
		return false;
	}

	pkt = net_pkt_alloc_with_buffer(iface, hc_len, AF_INET6, 0, K_NO_WAIT);
	if (pkt == NULL) {
		return false;
	}

	net_pkt_cursor_init(pkt);
	if (net_pkt_write(pkt, hc_payload, hc_len) != 0) {
		net_pkt_unref(pkt);
		return false;
	}

	if (!net_6lo_uncompress(pkt)) {
		net_pkt_unref(pkt);
		return false;
	}

	ip_len = net_pkt_get_len(pkt);
	if (ip_len > ipv6_max) {
		net_pkt_unref(pkt);
		return false;
	}

	net_pkt_cursor_init(pkt);
	if (net_pkt_read(pkt, ipv6_out, ip_len) != 0) {
		net_pkt_unref(pkt);
		return false;
	}

	*ipv6_len_out = ip_len;
	net_pkt_unref(pkt);
	return true;
}
#endif

/**
 * Annex A + CVG SDU layout vs ETSI TS 103 874-3 (Release 1) byte layout.
 */
void test_dect_cvg_cdd_annex_a_spec_bytes(void)
{
	struct dect_cdd_ipv6_profile profile = {0};

	dect_net_l2_cvg_reset_tx_sequence();
	uint8_t profile_buf[128];
	uint8_t resp_sdu[256];
	int profile_len;
	int resp_len;
	int req_len;
	uint8_t req_sdu[16];

	test_cdd_profile_fill_test_values(&profile);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:4860:4860::8888",
						  &profile.dns[0].addr),
				  "DNS");
	profile.dns[0].service_id = 0x01;
	profile.dns_count = 1;

	profile_len = dect_net_l2_cdd_profile_encode(&profile, profile_buf, sizeof(profile_buf));
	TEST_ASSERT_TRUE_MESSAGE(profile_len > 0, "encode profile");
	test_assert_current_profile_encoding(profile_buf, (size_t)profile_len, true);

	req_len = dect_net_l2_cdd_build_request_sdu(req_sdu, sizeof(req_sdu));
	TEST_ASSERT_EQUAL_MESSAGE(DECT_CVG_PDU_DATA_EP_HDR_LEN + 1U, req_len, "CDD req len");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x02, req_sdu[0], "CDD req CVG Data EP IE");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_CDD_REQ, sys_get_be16(req_sdu + 1),
					"CDD req EP");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x00, req_sdu[DECT_CVG_PDU_DATA_EP_HDR_LEN],
				       "complete CDC request type and reserved bits");

	resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp_sdu,
								   sizeof(resp_sdu));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "CDD resp build");
	test_assert_cdd_response_sdu_layout(resp_sdu, (size_t)resp_len, profile_buf,
					    (size_t)profile_len, profile.sink_long_rd_id,
					    profile.asn);
}

#if defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_PROPRIETARY_SINK_LONG_RD)
void test_dect_cvg_cdd_proprietary_sink_long_rd_ie(void)
{
	struct dect_cdd_ipv6_profile profile = {0};
	struct dect_cdd_ipv6_profile decoded = {0};
	uint8_t profile_buf[128];
	uint8_t resp_sdu[256];
	const uint8_t *content;
	int profile_len;
	int resp_len;
	size_t item2;

	test_cdd_profile_fill_test_values(&profile);
	profile.sink_long_rd_present = true;
	profile.sink_long_rd_id = 0x12345678U;

	/* The IPv6 profile stays free of proprietary elements. */
	profile_len = dect_net_l2_cdd_profile_encode(&profile, profile_buf, sizeof(profile_buf));
	TEST_ASSERT_TRUE_MESSAGE(profile_len > 0, "profile encode");
	test_assert_current_profile_encoding(profile_buf, (size_t)profile_len, false);
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_profile_decode(profile_buf,
								     (size_t)profile_len,
								     &decoded),
				 "profile decode");
	TEST_ASSERT_FALSE_MESSAGE(decoded.sink_long_rd_present, "no sink RD in the profile");

	/* The sink Long RD ID is a second CDC data item with the Nordic EP. */
	resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp_sdu,
								   sizeof(resp_sdu));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "CDD resp build");
	content = resp_sdu + DECT_CVG_PDU_DATA_EP_HDR_LEN;
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(2U, content[6], "two CDC data items");
	item2 = TEST_DECT_CDD_CONTENT_HDR_LEN + TEST_DECT_CDD_DATA_ITEM_HDR_LEN +
		(size_t)profile_len;
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_NORDIC_CDD_SINK,
					sys_get_be16(content + item2), "Nordic data item EP");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(4U, content[item2 + 2U], "Nordic data item length");
	TEST_ASSERT_EQUAL_HEX32_MESSAGE(0x12345678U,
					sys_get_be32(content + item2 +
						     TEST_DECT_CDD_DATA_ITEM_HDR_LEN),
					"Nordic data item sink RD");
	test_assert_cvg_sdu_header(resp_sdu, (size_t)resp_len, DECT_CVG_EP_CDD_RESP,
				   item2 + TEST_DECT_CDD_DATA_ITEM_HDR_LEN + 4U);
}
#endif

/**
 * Negative wire paths and PT DNS apply + CVG fields in status info.
 */
void test_dect_cvg_cdd_negative_and_dns_apply(void)
{
	struct dect_cdd_ipv6_profile profile = {0};
	struct dect_cdd_ipv6_profile decoded = {0};
	uint8_t resp_sdu[256];
	uint8_t bad_profile[] = { 0x00, 0xc0 }; /* Control element, reserved element type 3 */
	uint8_t bad_cvg_short[] = { 0x02, 0x80, 0x02, 0x00 }; /* truncated Data EP IE */
	uint8_t bad_cvg_reserved[] = { 0x02, 0x80, 0x02, 0x10, 0x00 };
	uint8_t bad_cvg_sdu_len[] = { 0x02, 0x80, 0x02, 0x20, 0x00, 0x00, 0x02, 0x60 };
	/* Valid 636-5 header, EP 0x8002, 1-byte non-IPv6 payload → dropped on unwrap. */
	uint8_t bad_cvg[] = { 0x02, 0x80, 0x02, 0x00, 0x00, 0x00 };
	uint8_t wrong_ep_sdu[16];
	uint16_t ep;
	const uint8_t *payload;
	size_t plen;
	int resp_len;
	int wrong_req_len;

	TEST_ASSERT_TRUE_MESSAGE(dect_net_l2_cdd_profile_decode(bad_profile, sizeof(bad_profile),
								&decoded) < 0,
				 "unknown profile IE");

	/* Without GUA on wire, ULA/LL must decode by prefix range (not first-free slot). */
	memset(&profile, 0, sizeof(profile));
	memset(&decoded, 0, sizeof(decoded));
	profile.asn = 0x02;
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "fdde:ad00::", &profile.ula.prefix),
				  "ULA");
	profile.ula.present = true;
	profile.ula.context_id = CONFIG_NET_L2_DECT_CDD_CTX_ULA;
	profile.ula.context_usage = true;
#if defined(CONFIG_NET_L2_DECT_CVG_HC)
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "fe80::", &profile.link_local.prefix),
				  "LL");
	profile.link_local.present = true;
	profile.link_local.context_id = CONFIG_NET_L2_DECT_CDD_CTX_LL;
	profile.link_local.context_usage = true;
#endif
	{
		uint8_t profile_buf[64];
		int profile_len = dect_net_l2_cdd_profile_encode(&profile, profile_buf,
								 sizeof(profile_buf));

		TEST_ASSERT_TRUE_MESSAGE(profile_len > 0, "encode no-GUA profile");
		TEST_ASSERT_EQUAL_MESSAGE(0,
					  dect_net_l2_cdd_profile_decode(profile_buf,
									 (size_t)profile_len,
									 &decoded),
					  "decode no-GUA profile");
		TEST_ASSERT_FALSE_MESSAGE(decoded.gua.present, "GUA absent on wire");
		TEST_ASSERT_TRUE_MESSAGE(decoded.ula.present, "ULA present");
		TEST_ASSERT_EQUAL_MESSAGE(CONFIG_NET_L2_DECT_CDD_CTX_ULA, decoded.ula.context_id,
					  "ULA CID");
#if defined(CONFIG_NET_L2_DECT_CVG_HC)
		TEST_ASSERT_TRUE_MESSAGE(decoded.link_local.present, "LL present");
		TEST_ASSERT_EQUAL_MESSAGE(CONFIG_NET_L2_DECT_CDD_CTX_LL,
					  decoded.link_local.context_id, "LL CID");
#endif
	}
	TEST_ASSERT_TRUE_MESSAGE(
		dect_net_l2_cvg_decode_sdu(bad_cvg_short, sizeof(bad_cvg_short), &ep, &payload,
					   &plen) < 0,
		"truncated Data EP IE rejected");
	TEST_ASSERT_TRUE_MESSAGE(
		dect_net_l2_cvg_decode_sdu(bad_cvg_reserved, sizeof(bad_cvg_reserved), &ep,
					   &payload, &plen) < 0,
		"reserved Data EP bit rejected");
	TEST_ASSERT_TRUE_MESSAGE(
		dect_net_l2_cvg_decode_sdu(bad_cvg_sdu_len, sizeof(bad_cvg_sdu_len), &ep,
					   &payload, &plen) < 0,
		"mismatched Data EP SDU length rejected");

	if (test_iface != NULL) {
		struct net_pkt *bad_pkt;
		enum dect_net_l2_cvg_rx_verdict bad_verdict;

		bad_pkt = dect_mdm_rx_pkt_alloc(test_iface, sizeof(bad_cvg));
		TEST_ASSERT_NOT_NULL_MESSAGE(bad_pkt, "bad CVG pkt");
		TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(bad_pkt, bad_cvg, sizeof(bad_cvg)),
					  "bad CVG write");
		bad_verdict = dect_net_l2_cvg_recv(test_iface, bad_pkt, 0U);
		TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_HANDLED, bad_verdict,
					  "malformed CVG SDU dropped");
		net_pkt_unref(bad_pkt);
	}

	wrong_req_len = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_REQ, NULL, 0, wrong_ep_sdu,
						   sizeof(wrong_ep_sdu));
	TEST_ASSERT_TRUE_MESSAGE(wrong_req_len > 0, "encode req");

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	if (test_iface != NULL) {
		TEST_ASSERT_TRUE_MESSAGE(
			dect_net_l2_cdd_client_handle_response(test_iface, wrong_ep_sdu,
							       (size_t)wrong_req_len) < 0,
			"CDD req is not CDD resp");

		{
			struct dect_cdd_ipv6_profile valid_profile;
			uint8_t profile_buf[128];
			uint8_t content[TEST_DECT_CDD_CONTENT_HDR_LEN +
					2U * (TEST_DECT_CDD_DATA_ITEM_HDR_LEN +
					      sizeof(profile_buf)) +
					1U] = {0};
			uint8_t valid_sdu[256];
			int profile_len;
			int valid_len;

			test_cdd_profile_fill_test_values(&valid_profile);
			profile_len = dect_net_l2_cdd_profile_encode(
				&valid_profile, profile_buf, sizeof(profile_buf));
			TEST_ASSERT_TRUE_MESSAGE(profile_len > 0, "encode valid CDD profile");

			valid_len = dect_net_l2_cdd_build_response_sdu_from_profile(
				&valid_profile, valid_sdu, sizeof(valid_sdu));
			TEST_ASSERT_TRUE_MESSAGE(valid_len > 0, "build valid CDD response");
			valid_sdu[DECT_CVG_PDU_DATA_EP_HDR_LEN] = 0x80U;
			TEST_ASSERT_TRUE_MESSAGE(
				dect_net_l2_cdd_client_handle_response(
					test_iface, valid_sdu, (size_t)valid_len) < 0,
				"nonzero CDD Content type/reserved bits rejected");

			memset(content, 0, sizeof(content));
			sys_put_be32(valid_profile.sink_long_rd_id, content + 1U);
			content[6] = 1U;
			content[TEST_DECT_CDD_CONTENT_HDR_LEN] = 0x80U;
			content[TEST_DECT_CDD_CONTENT_HDR_LEN + 1U] = 0x03U;
			test_assert_cdd_content_rejected(test_iface, content,
							 TEST_DECT_CDD_CONTENT_HDR_LEN + 2U,
							 "truncated data-item header rejected");

			memset(content, 0, sizeof(content));
			sys_put_be32(valid_profile.sink_long_rd_id, content + 1U);
			content[6] = 1U;
			sys_put_be16(0x8004U, content + TEST_DECT_CDD_CONTENT_HDR_LEN);
			content[TEST_DECT_CDD_CONTENT_HDR_LEN + 2U] = 1U;
			content[TEST_DECT_CDD_CONTENT_HDR_LEN + 3U] = 0U;
			test_assert_cdd_content_rejected(
				test_iface, content,
				TEST_DECT_CDD_CONTENT_HDR_LEN +
					TEST_DECT_CDD_DATA_ITEM_HDR_LEN + 1U,
				"missing IPv6 profile data item rejected");

			memset(content, 0, sizeof(content));
			sys_put_be32(valid_profile.sink_long_rd_id, content + 1U);
			content[6] = 2U;
			for (size_t i = 0U; i < 2U; i++) {
				size_t item_off = TEST_DECT_CDD_CONTENT_HDR_LEN +
						  i * (TEST_DECT_CDD_DATA_ITEM_HDR_LEN +
						       (size_t)profile_len);

				sys_put_be16(DECT_CVG_EP_IPV6_HC, content + item_off);
				content[item_off + 2U] = (uint8_t)profile_len;
				memcpy(content + item_off + TEST_DECT_CDD_DATA_ITEM_HDR_LEN,
				       profile_buf, (size_t)profile_len);
			}
			test_assert_cdd_content_rejected(
				test_iface, content,
				TEST_DECT_CDD_CONTENT_HDR_LEN +
					2U * (TEST_DECT_CDD_DATA_ITEM_HDR_LEN +
					      (size_t)profile_len),
				"duplicate IPv6 profile data item rejected");

			content[6] = 1U;
			content[TEST_DECT_CDD_CONTENT_HDR_LEN +
				TEST_DECT_CDD_DATA_ITEM_HDR_LEN + (size_t)profile_len] = 0xFFU;
			test_assert_cdd_content_rejected(
				test_iface, content,
				TEST_DECT_CDD_CONTENT_HDR_LEN +
					TEST_DECT_CDD_DATA_ITEM_HDR_LEN + (size_t)profile_len + 1U,
				"unaccounted trailing Content PDU byte rejected");
		}
	}
#endif
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	if (test_iface != NULL) {
		TEST_ASSERT_EQUAL_MESSAGE(
			-EINVAL,
			dect_net_l2_cdd_server_handle_request(test_iface, wrong_ep_sdu,
							      (size_t)wrong_req_len,
							      resp_sdu, sizeof(resp_sdu)),
			"empty CDD Request PDU rejected");
	}
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT) && defined(CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS)
	if (test_iface != NULL) {
		struct dect_status_info status = {0};

		test_cdd_profile_fill_test_values(&profile);
		TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:4860:4860::8888",
							  &profile.dns[0].addr),
					  "DNS");
		profile.dns[0].service_id = 0x01;
		profile.dns_count = 1;

		resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp_sdu,
									   sizeof(resp_sdu));
		TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "CDD resp");
		TEST_ASSERT_EQUAL_MESSAGE(0,
					  dect_net_l2_cdd_client_handle_response(
						  test_iface, resp_sdu, (size_t)resp_len),
					  "handle + DNS apply");
		TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
					  "status get");
		TEST_ASSERT_EQUAL_MESSAGE(IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC),
					  status.cvg.hc_ready, "hc_ready in status");
		TEST_ASSERT_EQUAL_MESSAGE(1, status.cvg.cdd_dns_count, "cdd_dns_count");
	}
#endif
}

/**
 * Built-in CVG RX security (MTU bound, malformed CVG drop, IPv6 unwrap check, profile cap).
 */
void test_dect_cvg_rx_security_defaults(void)
{
	static const uint8_t lab_payload[] = "legacy_non_cvg";
	uint8_t junk_payload[] = { 0xde, 0xad, 0xbe, 0xef };
	uint8_t sdu[64];
	uint8_t oversize_buf[DECT_L2_SDU_MAX + 1];
	struct net_pkt *pkt;
	enum dect_net_l2_cvg_rx_verdict verdict;
	int sdu_len;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");

	/* Non-CVG lab traffic must not be dropped by CVG decode heuristics. */
	pkt = dect_mdm_rx_pkt_alloc(test_iface, sizeof(lab_payload));
	TEST_ASSERT_NOT_NULL_MESSAGE(pkt, "lab pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(pkt, lab_payload, sizeof(lab_payload)),
				  "lab write");
	verdict = dect_net_l2_cvg_recv(test_iface, pkt, 0U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_CONTINUE, verdict, "non-CVG legacy continues");
	net_pkt_unref(pkt);

	/* EP 0x8002 with non-IPv6 payload is dropped after unwrap check. */
	sdu_len = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_IPV6_FULL, junk_payload,
					     sizeof(junk_payload), sdu, sizeof(sdu));
	TEST_ASSERT_TRUE_MESSAGE(sdu_len > 0, "junk IPv6-full SDU");
	pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)sdu_len);
	TEST_ASSERT_NOT_NULL_MESSAGE(pkt, "junk pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(pkt, sdu, (size_t)sdu_len), "junk write");
	verdict = dect_net_l2_cvg_recv(test_iface, pkt, 0U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_HANDLED, verdict, "non-IPv6 0x8002 dropped");
	net_pkt_unref(pkt);

	/* SDU length above DECT_L2_SDU_MAX is dropped on CVG path. */
	memset(oversize_buf, 0x44, sizeof(oversize_buf));
	pkt = dect_mdm_rx_pkt_alloc(test_iface, sizeof(oversize_buf));
	TEST_ASSERT_NOT_NULL_MESSAGE(pkt, "oversize pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(pkt, oversize_buf, sizeof(oversize_buf)),
				  "oversize write");
	verdict = dect_net_l2_cvg_recv(test_iface, pkt, 0U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_HANDLED, verdict, "SDU > MTU dropped");
	net_pkt_unref(pkt);

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	{
		const size_t big = (size_t)CONFIG_NET_L2_DECT_CDD_PROFILE_MAX_LEN + 1U;
		uint8_t content[TEST_DECT_CDD_CONTENT_HDR_LEN +
				TEST_DECT_CDD_DATA_ITEM_HDR_LEN + big];
		uint8_t profile_sdu[DECT_CVG_PDU_DATA_EP_HDR_LEN + sizeof(content)];
		int outer_len;

		memset(content, 0, sizeof(content));
		sys_put_be32(1U, content + 1U);
		content[6] = 1U;
		sys_put_be16(DECT_CVG_EP_IPV6_HC,
			     content + TEST_DECT_CDD_CONTENT_HDR_LEN);
		content[TEST_DECT_CDD_CONTENT_HDR_LEN + 2U] = (uint8_t)big;

		outer_len = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_RESP, content,
						       sizeof(content),
						       profile_sdu, sizeof(profile_sdu));
		TEST_ASSERT_TRUE_MESSAGE(outer_len > 0, "encode oversize CDD resp");

		TEST_ASSERT_TRUE_MESSAGE(
			dect_net_l2_cdd_client_handle_response(test_iface, profile_sdu,
							       (size_t)outer_len) == -EMSGSIZE,
			"CDD profile over max len rejected");
	}
#endif
}

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
/**
 * FT: CDD Request from a long RD ID that is not an associated child must be ignored.
 */
void test_dect_cvg_ft_cdd_wrong_child_peer(void)
{
	uint8_t req[32];
	int req_len;
	int baseline_tx;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");

	req_len = dect_net_l2_cdd_build_request_sdu(req, sizeof(req));
	TEST_ASSERT_TRUE_MESSAGE(req_len > 0, "CDD request build");

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;

	{
		struct net_pkt *pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)req_len);

		TEST_ASSERT_NOT_NULL_MESSAGE(pkt, "CDD req pkt");
		TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(pkt, req, (size_t)req_len), "req write");
		TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_HANDLED,
					  dect_net_l2_cvg_recv(test_iface, pkt, 0x11111111U),
					  "wrong child peer dropped");
		net_pkt_unref(pkt);
	}

	TEST_ASSERT_EQUAL_MESSAGE(baseline_tx, mock_nrf_modem_dect_dlc_data_tx_call_count,
				  "no CDD response TX for wrong child");
}
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
/**
 * PT: CDD Response from a non-parent long RD ID must not install contexts.
 */
void test_dect_cvg_pt_cdd_wrong_parent_peer(void)
{
	struct dect_cdd_ipv6_profile profile = {0};
	struct dect_status_info status = {0};
	uint8_t resp_sdu[256];
	uint32_t parent_long_rd_id;
	int resp_len;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status), "status");
	TEST_ASSERT_TRUE_MESSAGE(status.parent_count >= 1U, "parent association");
	parent_long_rd_id = status.parent_associations[0].long_rd_id;

	dect_net_l2_cvg_hc_ready_set(test_iface, false);

	test_cdd_profile_fill_test_values(&profile);
	resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp_sdu,
								   sizeof(resp_sdu));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "CDD resp build");

	{
		struct net_pkt *pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)resp_len);

		TEST_ASSERT_NOT_NULL_MESSAGE(pkt, "CDD resp pkt");
		TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(pkt, resp_sdu, (size_t)resp_len),
					  "resp write");
		TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_HANDLED,
					  dect_net_l2_cvg_recv(test_iface, pkt,
							       parent_long_rd_id ^ 0x55555555U),
					  "wrong parent CDD dropped");
		net_pkt_unref(pkt);
	}

	memset(&status, 0, sizeof(status));
	TEST_ASSERT_EQUAL_MESSAGE(
		0, test_dect_status_info_get(test_iface, &status), "status after");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.hc_ready, "hc_ready after spoof CDD");
}
#endif

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
/**
 * Install CDD contexts, compress IPv6 UDP on TX (EP 0x8003), uncompress on RX path.
 */
void test_dect_cvg_hc_data_transfer_roundtrip(void)
{
	static const char payload[] = "hc-xfer";
	uint8_t ipv6[128];
	uint8_t tx_sdu[256];
	uint8_t rx_ipv6[128];
	uint8_t rx_sdu[256];
	size_t ip_len;
	size_t rx_ip_len;
	struct dect_cdd_ipv6_profile profile = {0};
	struct net_pkt *tx_pkt;
	struct net_pkt *rx_pkt;
	enum dect_net_l2_cvg_rx_verdict verdict;
	int tx_len;
	uint16_t ep;
	const uint8_t *hc_pl;
	size_t hc_plen;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "iface");

	test_cdd_profile_fill_test_values(&profile);
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_apply_hc_contexts(test_iface, &profile),
				  "HC contexts");
	dect_net_l2_cvg_hc_ready_set(test_iface, true);

	ip_len = test_build_ipv6_udp_datagram(ipv6, sizeof(ipv6), payload);

	tx_pkt = net_pkt_alloc_with_buffer(test_iface, ip_len, AF_INET6, 0, K_NO_WAIT);
	TEST_ASSERT_NOT_NULL_MESSAGE(tx_pkt, "tx pkt");
	net_pkt_cursor_init(tx_pkt);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(tx_pkt, ipv6, ip_len), "tx write");
	net_pkt_set_family(tx_pkt, AF_INET6);

	tx_len = test_cvg_frame_tx_to_buf(test_iface, tx_pkt, tx_sdu, sizeof(tx_sdu));
	TEST_ASSERT_TRUE_MESSAGE(tx_len > (int)DECT_CVG_PDU_DATA_EP_HDR_LEN, "TX SDU");
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cvg_decode_sdu(tx_sdu, (size_t)tx_len, &ep, &hc_pl,
								&hc_plen),
				  "decode TX SDU");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_IPV6_HC, ep, "TX must be EP 0x8003 HC");
	TEST_ASSERT_TRUE_MESSAGE(hc_plen < ip_len, "HC smaller than full IPv6");

	TEST_ASSERT_TRUE_MESSAGE(test_cvg_ipv6_from_hc_sdu(test_iface, tx_sdu, (size_t)tx_len,
							     rx_ipv6, sizeof(rx_ipv6),
							     &rx_ip_len),
				 "decompress TX SDU");
	TEST_ASSERT_EQUAL_MESSAGE(ip_len, rx_ip_len, "round-trip IP len");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(ipv6, rx_ipv6, ip_len, "round-trip IPv6 bytes");

	memcpy(rx_sdu, tx_sdu, (size_t)tx_len);
	rx_pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)tx_len);
	TEST_ASSERT_NOT_NULL_MESSAGE(rx_pkt, "rx pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(rx_pkt, rx_sdu, (size_t)tx_len), "rx write");
	verdict = dect_net_l2_cvg_recv(test_iface, rx_pkt, 0x01020304U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_CONTINUE, verdict, "HC RX unwrap");
	TEST_ASSERT_EQUAL_MESSAGE(ip_len, net_pkt_get_len(rx_pkt), "RX pkt IPv6 len");
	net_pkt_cursor_init(rx_pkt);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_read(rx_pkt, rx_ipv6, ip_len), "read RX IPv6");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(ipv6, rx_ipv6, ip_len, "cvg_recv IPv6 payload");

	net_pkt_unref(tx_pkt);
	net_pkt_unref(rx_pkt);
}

#if defined(CONFIG_DECT_MDM_RX_PRIVATE_POOL)
/**
 * HC RX with modem-private RX pool: SDU buffer sized to compressed length only.
 * Full IPv6 after 6Lo uncompress must fit (cvg_hc_rx_install_uncompressed); old code
 * returned ENOBUFS on real PT/FT with dect_rx_pool.conf.
 */
void test_dect_cvg_hc_rx_private_pool_enobufs_regression(void)
{
	static char payload[120];
	struct dect_cdd_ipv6_profile profile = {0};
	uint8_t ipv6[256];
	uint8_t tx_sdu[256];
	uint8_t rx_ipv6[256];
	uint8_t rx_sdu[256];
	size_t ip_len;
	struct net_pkt *tx_pkt;
	struct net_pkt *rx_pkt;
	enum dect_net_l2_cvg_rx_verdict verdict;
	int tx_len;
	uint16_t ep;
	const uint8_t *hc_pl;
	size_t hc_plen;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "iface");

	memset(payload, 'X', sizeof(payload) - 1U);
	payload[sizeof(payload) - 1U] = '\0';

	test_cdd_profile_fill_test_values(&profile);
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_apply_hc_contexts(test_iface, &profile),
				  "HC contexts");
	dect_net_l2_cvg_hc_ready_set(test_iface, true);

	ip_len = test_build_ipv6_udp_datagram(ipv6, sizeof(ipv6), payload);
	TEST_ASSERT_TRUE_MESSAGE(ip_len > CONFIG_DECT_MDM_RX_PRIVATE_BUF_SIZE,
				 "IPv6 larger than private RX frag");

	tx_pkt = net_pkt_alloc_with_buffer(test_iface, ip_len, AF_INET6, 0, K_NO_WAIT);
	TEST_ASSERT_NOT_NULL_MESSAGE(tx_pkt, "tx pkt");
	net_pkt_cursor_init(tx_pkt);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(tx_pkt, ipv6, ip_len), "tx write");
	net_pkt_set_family(tx_pkt, AF_INET6);

	tx_len = test_cvg_frame_tx_to_buf(test_iface, tx_pkt, tx_sdu, sizeof(tx_sdu));
	TEST_ASSERT_TRUE_MESSAGE(tx_len > (int)DECT_CVG_PDU_DATA_EP_HDR_LEN, "TX SDU");
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cvg_decode_sdu(tx_sdu, (size_t)tx_len, &ep, &hc_pl,
								&hc_plen),
				  "decode TX SDU");
	TEST_ASSERT_TRUE_MESSAGE(hc_plen < ip_len, "HC smaller than IPv6");
	TEST_ASSERT_TRUE_MESSAGE(ip_len > (size_t)CONFIG_DECT_MDM_RX_PRIVATE_BUF_SIZE,
				 "IPv6 larger than one private RX fragment");

	memcpy(rx_sdu, tx_sdu, (size_t)tx_len);
	rx_pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)tx_len);
	TEST_ASSERT_NOT_NULL_MESSAGE(rx_pkt, "tight modem rx pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(rx_pkt, rx_sdu, (size_t)tx_len), "rx write");

	verdict = dect_net_l2_cvg_recv(test_iface, rx_pkt, 0x01020304U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_CONTINUE, verdict, "HC RX expand");
	TEST_ASSERT_EQUAL_MESSAGE(ip_len, net_pkt_get_len(rx_pkt), "expanded IPv6 len");
	net_pkt_cursor_init(rx_pkt);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_read(rx_pkt, rx_ipv6, ip_len), "read RX IPv6");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(ipv6, rx_ipv6, ip_len, "HC RX payload");

	net_pkt_unref(tx_pkt);
	net_pkt_unref(rx_pkt);
}
#else
void test_dect_cvg_hc_rx_private_pool_enobufs_regression(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_DECT_MDM_RX_PRIVATE_POOL not enabled");
}
#endif

#else
void test_dect_cvg_hc_data_transfer_roundtrip(void)
{
	TEST_IGNORE_MESSAGE("6Lo HC not enabled");
}

void test_dect_cvg_hc_rx_private_pool_enobufs_regression(void)
{
	TEST_IGNORE_MESSAGE("6Lo HC not enabled");
}
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT) && !defined(CONFIG_NET_L2_DECT_CDD_SERVER) && \
	defined(CONFIG_NET_L2_DECT_CVG_HC)
/**
 * PT image (CDD client, no server / no INCLUDE_LL_CONTEXT): apply CDD with ULA+LL only.
 */
void test_dect_cvg_pt_cdd_no_gua_ula_ll_client_apply(void)
{
	struct dect_cdd_ipv6_profile profile = {0};
	struct dect_cdd_ipv6_profile decoded = {0};
	struct dect_status_info status = {0};
	uint8_t profile_buf[64];
	uint8_t resp_sdu[256];
	int profile_len;
	int resp_len;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "iface");

	memset(&profile, 0, sizeof(profile));
	profile.asn = 0x02;
	profile.sink_long_rd_id = 0x12345678U;
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "fdde:ad00::", &profile.ula.prefix),
				  "ULA");
	profile.ula.present = true;
	profile.ula.context_id = CONFIG_NET_L2_DECT_CDD_CTX_ULA;
	profile.ula.context_usage = true;
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "fe80::", &profile.link_local.prefix),
				  "LL");
	profile.link_local.present = true;
	profile.link_local.context_id = CONFIG_NET_L2_DECT_CDD_CTX_LL;
	profile.link_local.context_usage = true;
	profile_len = dect_net_l2_cdd_profile_encode(&profile, profile_buf, sizeof(profile_buf));
	TEST_ASSERT_TRUE_MESSAGE(profile_len > 0, "encode PT no-GUA profile");
	TEST_ASSERT_EQUAL_MESSAGE(0,
				  dect_net_l2_cdd_profile_decode(profile_buf, (size_t)profile_len,
								 &decoded),
				  "decode PT no-GUA profile");
	TEST_ASSERT_FALSE_MESSAGE(decoded.gua.present, "no GUA");
	TEST_ASSERT_TRUE_MESSAGE(decoded.ula.present, "ULA");
	TEST_ASSERT_TRUE_MESSAGE(decoded.link_local.present, "LL CID3");
	TEST_ASSERT_EQUAL_MESSAGE(CONFIG_NET_L2_DECT_CDD_CTX_LL, decoded.link_local.context_id,
				  "LL context id");

	resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp_sdu,
								   sizeof(resp_sdu));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "CDD resp SDU");
	TEST_ASSERT_EQUAL_MESSAGE(0,
				  dect_net_l2_cdd_client_handle_response(test_iface, resp_sdu,
									 (size_t)resp_len),
				  "PT client apply CDD");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status), "status");
	TEST_ASSERT_TRUE_MESSAGE(status.cvg.hc_ready, "hc_ready");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.cdd_6lo_gua.present, "status no GUA");
	TEST_ASSERT_TRUE_MESSAGE(status.cvg.cdd_6lo_ula.present, "status ULA");
	TEST_ASSERT_TRUE_MESSAGE(status.cvg.cdd_6lo_ll.present, "status LL");
	TEST_ASSERT_EQUAL_MESSAGE(CONFIG_NET_L2_DECT_CDD_CTX_LL, status.cvg.cdd_6lo_ll.context_id,
				  "status LL CID");
}
#else
void test_dect_cvg_pt_cdd_no_gua_ula_ll_client_apply(void)
{
	TEST_IGNORE_MESSAGE("PT-only CDD client test (SERVER disabled)");
}
#endif

/**
 * Exercise CVG/CDD wire helpers (profile + EP encode/decode) in the integration binary for
 * coverage of pure format paths not always hit by stack flow alone.
 */
void test_dect_cvg_cdd_wire_profile_helpers(void)
{
	uint8_t payload[] = { 0x01, 0x02, 0x03 };
	uint8_t sdu[64];
	uint8_t buf[128];
	struct dect_cdd_ipv6_profile in = {0};
	struct dect_cdd_ipv6_profile out = {0};
	uint16_t ep;
	const uint8_t *out_payload;
	size_t out_len;
	int ret;
	int len;

	ret = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_REQ, payload, sizeof(payload),
					 sdu, sizeof(sdu));
	TEST_ASSERT_TRUE_MESSAGE(ret > 0, "CVG encode");
	ret = dect_net_l2_cvg_decode_sdu(sdu, (size_t)ret, &ep, &out_payload, &out_len);
	TEST_ASSERT_EQUAL_MESSAGE(0, ret, "CVG decode");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_CDD_REQ, ep, "EP");

	TEST_ASSERT_TRUE_MESSAGE(dect_net_l2_cvg_sdu_is_raw_ipv6(payload, 0) == false,
				 "empty not raw IPv6");
	payload[0] = 0x60;
	TEST_ASSERT_TRUE_MESSAGE(dect_net_l2_cvg_sdu_is_raw_ipv6(payload, sizeof(payload)),
				 "0x60 detect");

	test_cdd_profile_fill_test_values(&in);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:4860:4860::8888",
						  &in.dns[0].addr),
				  "DNS pton");
	in.dns[0].service_id = 0x01;
	in.dns_count = 1;

	len = dect_net_l2_cdd_profile_encode(&in, buf, sizeof(buf));
	TEST_ASSERT_TRUE_MESSAGE(len > 0, "profile encode");
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_profile_decode(buf, (size_t)len, &out),
				  "profile decode ok");
	TEST_ASSERT_TRUE_MESSAGE(out.gua.present && out.ula.present, "prefix IEs");
	TEST_ASSERT_EQUAL_MESSAGE(1, out.dns_count, "DNS IE decoded");
	dect_net_l2_cdd_profile_log(&out);

	{
		/* Annex A elements built by hand: Control (Re-register set), a prefix without
		 * context usage, a prefix with context ID 5, a DNS address and an application
		 * server address that must be skipped.
		 */
		const uint8_t annex_a[] = {
			0x01,
			0x40, 0x00, 0x20, 0x01, 0x0d, 0xb8, 0x00, 0x02, 0x00, 0x00,
			0x41, 0x50, 0xfd, 0xde, 0xad, 0x00, 0x00, 0x00, 0x00, 0x00,
			0x42, 0x01, 0x20, 0x01, 0x48, 0x60, 0x48, 0x60, 0x00, 0x00,
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x88, 0x88,
			0x42, 0x02, 0x20, 0x01, 0x0d, 0xb8, 0x00, 0x00, 0x00, 0x00,
			0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
		};
		struct in6_addr gua;

		memset(&out, 0, sizeof(out));
		TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_profile_decode(annex_a,
									     sizeof(annex_a), &out),
					  "Annex A profile decode");
		TEST_ASSERT_TRUE_MESSAGE(out.reregister, "Re-register");
		TEST_ASSERT_TRUE_MESSAGE(out.gua.present, "GUA prefix");
		TEST_ASSERT_FALSE_MESSAGE(out.gua.context_usage, "GUA without context usage");
		TEST_ASSERT_EQUAL_MESSAGE(0, out.gua.context_id, "GUA context ID 0");
		TEST_ASSERT_EQUAL_MESSAGE(0, net_addr_pton(AF_INET6, "2001:db8:2::", &gua), "pton");
		TEST_ASSERT_EQUAL_MEMORY_MESSAGE(gua.s6_addr, out.gua.prefix.s6_addr,
						 sizeof(gua.s6_addr), "GUA value");
		TEST_ASSERT_TRUE_MESSAGE(out.ula.present && out.ula.context_usage, "ULA context");
		TEST_ASSERT_EQUAL_MESSAGE(5, out.ula.context_id, "ULA context ID 5");
		TEST_ASSERT_EQUAL_MESSAGE(1, out.dns_count, "only the DNS service is kept");
		TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x88, out.dns[0].addr.s6_addr[15], "DNS value");
		TEST_ASSERT_TRUE_MESSAGE(
			dect_net_l2_cdd_profile_decode(&annex_a[1], sizeof(annex_a) - 1U, &out) < 0,
			"profile without Control element rejected");
	}

	len = dect_net_l2_cdd_build_request_sdu(sdu, sizeof(sdu));
	TEST_ASSERT_TRUE_MESSAGE(len > 0, "CDD req build");
	TEST_ASSERT_EQUAL_MESSAGE(DECT_CVG_PDU_DATA_EP_HDR_LEN + 1U, len,
				  "CDD request PDU length");
	TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x00, sdu[DECT_CVG_PDU_DATA_EP_HDR_LEN],
				       "complete CDC request");
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	if (test_iface != NULL) {
		struct dect_cdd_ipv6_profile collected = {0};
		uint8_t resp[256];
		int req_len = len;

		TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_server_collect_profile(test_iface,
										   &collected),
					  "server collect profile");
		if (collected.gua.present) {
			TEST_ASSERT_EQUAL_MESSAGE(IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC),
						  collected.gua.context_usage,
						  "server GUA context_usage matches CVG_HC");
			if (!IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC)) {
				TEST_ASSERT_EQUAL_MESSAGE(0, collected.gua.context_id,
							  "server GUA CID 0 when HC disabled");
			}
		}
		if (collected.ula.present) {
			TEST_ASSERT_EQUAL_MESSAGE(IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC),
						  collected.ula.context_usage,
						  "server ULA context_usage matches CVG_HC");
			if (!IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC)) {
				TEST_ASSERT_EQUAL_MESSAGE(0, collected.ula.context_id,
							  "server ULA CID 0 when HC disabled");
			}
		}
		len = dect_net_l2_cdd_build_response_sdu(test_iface, buf, sizeof(buf));
		TEST_ASSERT_TRUE_MESSAGE(len > 0, "CDD resp build from iface");
		TEST_ASSERT_TRUE_MESSAGE(
			dect_net_l2_cdd_server_handle_request(test_iface, sdu, (size_t)req_len,
							      resp, sizeof(resp)) > 0,
			"server handle CDD request");
		{
			uint8_t unsupported_payload = 0x01;
			uint8_t unsupported_req[DECT_CVG_PDU_DATA_EP_HDR_LEN + 1U];
			int unsupported_len = dect_net_l2_cvg_encode_sdu(
				DECT_CVG_EP_CDD_REQ, &unsupported_payload,
				sizeof(unsupported_payload), unsupported_req,
				sizeof(unsupported_req));

			TEST_ASSERT_TRUE_MESSAGE(unsupported_len > 0, "unsupported request encode");
			TEST_ASSERT_EQUAL_MESSAGE(
				-EINVAL,
				dect_net_l2_cdd_server_handle_request(
					test_iface, unsupported_req, (size_t)unsupported_len,
					resp, sizeof(resp)),
				"unsupported CDD Request type rejected");
		}
	}
	len = dect_net_l2_cdd_build_response_sdu_from_profile(&in, buf, sizeof(buf));
	TEST_ASSERT_TRUE_MESSAGE(len > 0, "CDD resp from profile");
#endif
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	if (test_iface != NULL) {
		len = dect_net_l2_cdd_build_response_sdu_from_profile(&in, buf, sizeof(buf));
		TEST_ASSERT_EQUAL_MESSAGE(0,
					  dect_net_l2_cdd_client_handle_response(
						test_iface,
						buf,
						(size_t)len),
					  "client handle CDD response");
		TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cdd_apply_hc_contexts(test_iface, &in),
					  "apply 6Lo HC contexts");
	}
#endif

	TEST_ASSERT_EQUAL_MESSAGE(-EINVAL,
				  dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_REQ, payload,
							     sizeof(payload), NULL, sizeof(sdu)),
				  "encode NULL out");
	TEST_ASSERT_EQUAL_MESSAGE(-EINVAL, dect_net_l2_cvg_decode_sdu(sdu, sizeof(sdu), NULL,
								      &out_payload, &out_len),
				  "decode NULL ep");
}

/**
 * Relay: answer a child's CDD Request with the CDC received from the parent, unchanged,
 * ETSI TS 103 636-5 V2.2.1, Annex C.2.2.2.
 */
void test_dect_cvg_cdd_relay_cdc_cache(void)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	struct dect_cdd_ipv6_profile profile;
	uint8_t unsupported_payload = 0x01;
	uint8_t req[DECT_CVG_PDU_DATA_EP_HDR_LEN + 1U];
	uint8_t parent_resp[256];
	uint8_t relay_resp[256];
	const uint8_t *parent_cdc;
	const uint8_t *relay_cdc;
	size_t parent_cdc_len;
	size_t relay_cdc_len;
	uint16_t parent_ep;
	uint16_t relay_ep;
	uint32_t sink;
	uint8_t asn;
	int parent_len;
	int relay_len;
	int req_len;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	dect_net_l2_cdd_cdc_clear();
	TEST_ASSERT_FALSE_MESSAGE(dect_net_l2_cdd_cdc_metadata_get(&sink, &asn), "no CDC cached");
	TEST_ASSERT_EQUAL_HEX32_MESSAGE(0, sink, "no cached sink");
	TEST_ASSERT_EQUAL_MESSAGE(0, asn, "no cached ASN");

	req_len = dect_net_l2_cdd_build_request_sdu(req, sizeof(req));
	TEST_ASSERT_TRUE_MESSAGE(req_len > 0, "CDD Request build");
	TEST_ASSERT_EQUAL_MESSAGE(-ENOENT,
				  dect_net_l2_cdd_relay_handle_request(req, (size_t)req_len,
								       relay_resp,
								       sizeof(relay_resp)),
				  "relay without a CDC must not answer");

	test_cdd_profile_fill_test_values(&profile);
	profile.asn = 0x2a;
	parent_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, parent_resp,
								     sizeof(parent_resp));
	TEST_ASSERT_TRUE_MESSAGE(parent_len > 0, "parent CDD Response build");
	TEST_ASSERT_EQUAL_MESSAGE(0,
				  dect_net_l2_cdd_client_handle_response(test_iface, parent_resp,
									 (size_t)parent_len),
				  "client handle parent CDD Response");
	TEST_ASSERT_TRUE_MESSAGE(dect_net_l2_cdd_cdc_metadata_get(&sink, &asn), "CDC cached");
	TEST_ASSERT_EQUAL_HEX32_MESSAGE(profile.sink_long_rd_id, sink, "cached sink");
	TEST_ASSERT_EQUAL_MESSAGE(0x2a, asn, "cached ASN");

	relay_len = dect_net_l2_cdd_relay_handle_request(req, (size_t)req_len, relay_resp,
							 sizeof(relay_resp));
	TEST_ASSERT_EQUAL_MESSAGE(parent_len, relay_len, "relay CDD Response length");
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cvg_decode_sdu(parent_resp, (size_t)parent_len,
								&parent_ep, &parent_cdc,
								&parent_cdc_len),
				  "decode parent CDD Response");
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cvg_decode_sdu(relay_resp, (size_t)relay_len,
								&relay_ep, &relay_cdc,
								&relay_cdc_len),
				  "decode relay CDD Response");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_CDD_RESP, relay_ep, "relay response EP");
	TEST_ASSERT_EQUAL_MESSAGE(parent_cdc_len, relay_cdc_len, "relay CDC length");
	TEST_ASSERT_EQUAL_MEMORY_MESSAGE(parent_cdc, relay_cdc, parent_cdc_len,
					 "relay must forward the parent's CDC unchanged");

	req_len = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_REQ, &unsupported_payload,
					     sizeof(unsupported_payload), req, sizeof(req));
	TEST_ASSERT_TRUE_MESSAGE(req_len > 0, "unsupported request encode");
	TEST_ASSERT_EQUAL_MESSAGE(-EINVAL,
				  dect_net_l2_cdd_relay_handle_request(req, (size_t)req_len,
								       relay_resp,
								       sizeof(relay_resp)),
				  "unsupported CDD Request type rejected");

	dect_net_l2_cdd_cdc_clear();
#else
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CDD_CLIENT not enabled");
#endif
}

/**
 * CVG RX/TX helpers on net_pkt (IPv6 full EP and frame_tx_pkt with HC ready).
 */
void test_dect_cvg_pkt_recv_and_build_tx_sdu(void)
{
	static const uint8_t ipv6_min[40] = {
		0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x11, 0x11,
	};
	uint8_t sdu[128];
	uint8_t tx_sdu[256];
	struct net_pkt *rx_pkt;
	struct net_pkt *tx_pkt;
	int sdu_len;
	int tx_len;
	enum dect_net_l2_cvg_rx_verdict verdict;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	if (!net_if_is_up(test_iface)) {
		net_if_up(test_iface);
	}

	sdu_len = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_IPV6_FULL, ipv6_min, sizeof(ipv6_min),
					     sdu, sizeof(sdu));
	TEST_ASSERT_TRUE_MESSAGE(sdu_len > 0, "IPv6 full CVG SDU");

	rx_pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)sdu_len);
	TEST_ASSERT_NOT_NULL_MESSAGE(rx_pkt, "RX pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(rx_pkt, sdu, (size_t)sdu_len), "RX write");
	TEST_ASSERT_EQUAL_MESSAGE((size_t)sdu_len, net_pkt_get_len(rx_pkt), "RX len");

	verdict = dect_net_l2_cvg_recv(test_iface, rx_pkt, 0x01020304U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_CONTINUE, verdict, "IPv6 full -> continue");
	{
		uint8_t vtc;

		net_pkt_cursor_init(rx_pkt);
		TEST_ASSERT_EQUAL_MESSAGE(
			0, net_pkt_read(rx_pkt, &vtc, 1), "read IPv6 after unwrap");
		TEST_ASSERT_EQUAL_MESSAGE(0x60, vtc & 0xf0, "IPv6 version after CVG unwrap");
	}

	tx_pkt = net_pkt_alloc_with_buffer(test_iface, sizeof(ipv6_min), AF_INET6, 0, K_NO_WAIT);
	TEST_ASSERT_NOT_NULL_MESSAGE(tx_pkt, "TX pkt");
	net_pkt_cursor_init(tx_pkt);
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(tx_pkt, ipv6_min, sizeof(ipv6_min)),
				  "TX write");
	TEST_ASSERT_EQUAL_MESSAGE(sizeof(ipv6_min), net_pkt_get_len(tx_pkt), "TX len");
	net_pkt_set_family(tx_pkt, AF_INET6);

	dect_net_l2_cvg_hc_ready_set(test_iface, true);
	tx_len = test_cvg_frame_tx_to_buf(test_iface, tx_pkt, tx_sdu, sizeof(tx_sdu));
	TEST_ASSERT_TRUE_MESSAGE(tx_len > (int)DECT_CVG_PDU_DATA_EP_HDR_LEN, "frame_tx_pkt");

	net_pkt_unref(rx_pkt);
	net_pkt_unref(tx_pkt);
}

/**
 * FT (cluster + child): inject CDD Request from child; stack must answer 0x8005 on DLC TX.
 */
void test_dect_cvg_ft_cdd_server_tx_on_request(void)
{
#if !defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	TEST_IGNORE_MESSAGE("CDD server not enabled");
#else
	uint8_t req[32];
	uint8_t inject_req[32];
	int req_len;
	int baseline_tx;
	uint16_t ep;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_NOT_NULL_MESSAGE(mock_ntf_callbacks.dlc_data_rx_ntf,
				     "dlc_data_rx_ntf registered");

	req_len = dect_net_l2_cdd_build_request_sdu(req, sizeof(req));
	TEST_ASSERT_TRUE_MESSAGE(req_len > 0, "CDD request SDU build");

	memcpy(inject_req, req, req_len);

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;

	struct nrf_modem_dect_dlc_data_rx_ntf_cb_params rx_params = {
		.flow_id = 1,
		.long_rd_id = test_child_long_rd_id,
		.data = inject_req,
		.data_len = (uint16_t)req_len,
	};

	mock_ntf_callbacks.dlc_data_rx_ntf(&rx_params);
	k_sleep(K_MSEC(300));

	TEST_ASSERT_TRUE_MESSAGE(mock_nrf_modem_dect_dlc_data_tx_call_count > baseline_tx,
				 "CDD response should trigger dlc_data_tx");
	TEST_ASSERT_TRUE_MESSAGE(test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data,
						    mock_last_dlc_data_tx_len, &ep),
				 "TX SDU should be CVG framed");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_CDD_RESP, ep,
					  "CDD response EP 0x8005");
	TEST_ASSERT_EQUAL_MESSAGE(test_child_long_rd_id, mock_last_dlc_data_tx_long_rd_id,
				  "CDD response targets requesting child");

	{
		const uint8_t *tx = mock_last_dlc_data_tx_data;
		size_t tx_len = mock_last_dlc_data_tx_len;
		const uint8_t *outer_payload;
		size_t outer_plen;
		const uint8_t *inner_profile;

		TEST_ASSERT_EQUAL_MESSAGE(
			0, dect_net_l2_cvg_decode_sdu(tx, tx_len, &ep, &outer_payload, &outer_plen),
			"decode CDD resp SDU");
		test_assert_cvg_sdu_header(tx, tx_len, DECT_CVG_EP_CDD_RESP, outer_plen);
		TEST_ASSERT_TRUE_MESSAGE(
			outer_payload != NULL &&
				outer_plen >= TEST_DECT_CDD_CONTENT_HDR_LEN +
						      TEST_DECT_CDD_DATA_ITEM_HDR_LEN + 1U,
			"complete CDD Content PDU");
		TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x00, outer_payload[0], "complete CDD Content PDU");
		TEST_ASSERT_TRUE_MESSAGE(sys_get_be32(outer_payload + 1U) != 0U,
					 "CDD sink Long RD ID");
		const bool nordic_item =
			IS_ENABLED(CONFIG_NET_L2_DECT_CDD_INCLUDE_PROPRIETARY_SINK_LONG_RD);

		TEST_ASSERT_EQUAL_HEX8_MESSAGE(nordic_item ? 2U : 1U, outer_payload[6],
					       "data items");
		TEST_ASSERT_EQUAL_HEX16_MESSAGE(
			DECT_CVG_EP_IPV6_HC,
			sys_get_be16(outer_payload + TEST_DECT_CDD_CONTENT_HDR_LEN),
			"FT IPv6 profile data-item EP");
		TEST_ASSERT_EQUAL_MESSAGE(
			outer_plen,
			(size_t)TEST_DECT_CDD_CONTENT_HDR_LEN + TEST_DECT_CDD_DATA_ITEM_HDR_LEN +
				outer_payload[TEST_DECT_CDD_CONTENT_HDR_LEN + 2U] +
				(nordic_item ? TEST_DECT_CDD_DATA_ITEM_HDR_LEN + 4U : 0U),
			"CDD data-item length");
		inner_profile = outer_payload + TEST_DECT_CDD_CONTENT_HDR_LEN +
				TEST_DECT_CDD_DATA_ITEM_HDR_LEN;
		TEST_ASSERT_EQUAL_HEX8_MESSAGE(TEST_DECT_CDD_PROFILE_ELEMENT_CONTROL,
					       inner_profile[0], "profile control element");
		TEST_ASSERT_EQUAL_HEX8_MESSAGE(
			TEST_DECT_CDD_PROFILE_ELEMENT_ADDRESS |
			(IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC) ?
			 TEST_DECT_CDD_PROFILE_ADDRESS_CONTEXT : 0U),
			inner_profile[1], "profile first address element");
	}
#endif
}

/**
 * PT (after conn_mgr parent associate): delayed work should have sent CDD Request.
 * Scans the last DLC TX captured by the mock (real stack TX path).
 */
void test_dect_cvg_pt_cdd_request_after_parent_connect(void)
{
	uint16_t ep;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");

	/* conn_mgr + association + delayed CDD client work (100 ms) */
	bool saw_cdd_req = false;
	int64_t deadline = k_uptime_get() + 800;

	while (k_uptime_get() < deadline) {
		if (mock_last_dlc_data_tx_len >= (int)DECT_CVG_PDU_DATA_EP_HDR_LEN &&
		    test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data, mock_last_dlc_data_tx_len,
				       &ep) &&
		    ep == DECT_CVG_EP_CDD_REQ) {
			saw_cdd_req = true;
			break;
		}
		k_sleep(K_MSEC(50));
	}

	TEST_ASSERT_TRUE_MESSAGE(saw_cdd_req,
				 "PT should send CDD request 0x8004 after parent associate");
	TEST_ASSERT_EQUAL_MESSAGE(0, mock_inject_cdd_request_tx_error,
				  "initial CDD request TX error should be retried");
}

/**
 * PT: a CDD Request that gets no response is sent again before the legacy fallback, as the
 * parent may not have registered the PT yet when the first request arrives.
 */
void test_dect_cvg_pt_cdd_request_repeated_without_response(void)
{
	uint32_t parent_long_rd_id;
	struct dect_status_info status;
	int64_t deadline = k_uptime_get() + 1200;
	int requests = 0;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status), "status get");
	TEST_ASSERT_TRUE_MESSAGE(status.parent_count >= 1, "PT needs parent");
	parent_long_rd_id = status.parent_associations[0].long_rd_id;

	mock_dlc_data_tx_history_reset();
	while (requests < 2 && k_uptime_get() < deadline) {
		requests = 0;
		for (int i = 0; i < mock_dlc_data_tx_history_count; i++) {
			uint16_t ep;

			if (mock_dlc_data_tx_history[i].long_rd_id == parent_long_rd_id &&
			    test_cvg_sdu_ep_id(mock_dlc_data_tx_history[i].data,
					       mock_dlc_data_tx_history[i].len, &ep) &&
			    ep == DECT_CVG_EP_CDD_REQ) {
				requests++;
			}
		}
		k_sleep(K_MSEC(50));
	}
	TEST_ASSERT_GREATER_OR_EQUAL_MESSAGE(2, requests,
					     "CDD request should be repeated without a response");
}

/**
 * PT: inject CDD Response from parent, then IPv6 UDP sendto parent — DLC TX must use CVG
 * (0x8002 full IPv6 or 0x8003 HC), not bare IPv6 at byte 0.
 */
void test_dect_cvg_pt_ipv6_udp_tx_cvg_framed(void)
{
	uint8_t resp[512];
	int resp_len;
	uint32_t parent_long_rd_id;
	struct dect_status_info status;
	int sockfd;
	int ret;
	int baseline_tx;
	uint16_t ep;
	static const char payload[] = "cvg-udp-tx";

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status get");
	TEST_ASSERT_TRUE_MESSAGE(status.parent_count >= 1, "PT needs parent");
	parent_long_rd_id = status.parent_associations[0].long_rd_id;

	resp_len = test_cdd_build_parent_response_sdu(test_iface, resp, sizeof(resp));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "build CDD response (test inject)");

	TEST_ASSERT_NOT_NULL_MESSAGE(mock_ntf_callbacks.dlc_data_rx_ntf,
				     "dlc_data_rx_ntf");

	struct nrf_modem_dect_dlc_data_rx_ntf_cb_params rx_params = {
		.flow_id = 1,
		.long_rd_id = parent_long_rd_id,
		.data = resp,
		.data_len = (uint16_t)resp_len,
	};

	mock_ntf_callbacks.dlc_data_rx_ntf(&rx_params);
	k_sleep(K_MSEC(200));

	sockfd = zsock_socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
	TEST_ASSERT_TRUE_MESSAGE(sockfd >= 0, "IPv6 UDP socket");

	struct sockaddr_in6 dst = {0};

	dst.sin6_family = AF_INET6;
	dst.sin6_port = htons(12345);
	/* Parent link-local fe80:: + IID from long RD id (stack convention under test) */
	dst.sin6_addr.s6_addr[0] = 0xfe;
	dst.sin6_addr.s6_addr[1] = 0x80;
	dst.sin6_addr.s6_addr[12] = (parent_long_rd_id >> 24) & 0xff;
	dst.sin6_addr.s6_addr[13] = (parent_long_rd_id >> 16) & 0xff;
	dst.sin6_addr.s6_addr[14] = (parent_long_rd_id >> 8) & 0xff;
	dst.sin6_addr.s6_addr[15] = parent_long_rd_id & 0xff;

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;

	ret = zsock_sendto(sockfd, payload, sizeof(payload), 0,
			   (struct sockaddr *)&dst, sizeof(dst));
	TEST_ASSERT_EQUAL_MESSAGE((int)sizeof(payload), ret, "sendto");
	k_sleep(K_MSEC(300));

	TEST_ASSERT_TRUE_MESSAGE(mock_nrf_modem_dect_dlc_data_tx_call_count > baseline_tx,
				 "dlc_data_tx after UDP send");
	TEST_ASSERT_NOT_EQUAL_MESSAGE(0x60, mock_last_dlc_data_tx_data[0] & 0xf0,
				      "SDU must not be raw IPv6 at offset 0");
	TEST_ASSERT_TRUE_MESSAGE(test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data,
						    mock_last_dlc_data_tx_len, &ep),
				 "TX must be CVG EP header");
#if defined(CONFIG_NET_L2_DECT_CVG_HC)
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_IPV6_HC, ep,
					"PT UDP TX must use EP 0x8003 after CDD");
	{
		uint8_t ip_buf[256];
		size_t ip_len;

		TEST_ASSERT_TRUE_MESSAGE(
			test_cvg_ipv6_from_hc_sdu(test_iface, mock_last_dlc_data_tx_data,
						  mock_last_dlc_data_tx_len, ip_buf,
						  sizeof(ip_buf), &ip_len),
			"decompress PT TX SDU");
		TEST_ASSERT_TRUE_MESSAGE(ip_len >= NET_IPV6H_LEN + NET_UDPH_LEN + strlen(payload),
					 "decompressed len");
		TEST_ASSERT_EQUAL_MEMORY_MESSAGE(payload,
						 ip_buf + NET_IPV6H_LEN + NET_UDPH_LEN,
						 strlen(payload),
						 "UDP payload in decompressed datagram");
	}
#else
	TEST_ASSERT_TRUE_MESSAGE(ep == DECT_CVG_EP_IPV6_FULL || ep == DECT_CVG_EP_IPV6_HC,
				 "IPv6 user traffic EP 0x8002 or 0x8003");
#endif

	zsock_close(sockfd);
}

/**
 * PT: when the parent's CDD Response clears Context Usage on all prefixes (FT built with
 * CONFIG_NET_L2_DECT_CVG_HC=n), an HC-capable PT must keep user TX on EP 0x8002 (full IPv6)
 * without triggering legacy raw fallback, and re-enable EP 0x8003 if a later ASN enables HC.
 */
void test_dect_cvg_pt_cdd_no_hc_tx_full_ipv6(void)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	struct dect_cdd_ipv6_profile profile;
	struct dect_status_info status;
	uint8_t resp[512];
	int resp_len;
	uint32_t parent_long_rd_id;
	int sockfd;
	int ret;
	int baseline_tx;
	uint16_t ep;
	static const char payload_no_hc[] = "cvg-no-hc";
	static const char payload_hc[] = "cvg-re-hc";

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status get");
	TEST_ASSERT_TRUE_MESSAGE(status.parent_count >= 1, "PT needs parent");
	parent_long_rd_id = status.parent_associations[0].long_rd_id;

	test_cdd_profile_fill_test_values(&profile);
	profile.asn = 0x31;
	profile.gua.context_usage = false;
	profile.gua.context_id = 0U;
	profile.ula.context_usage = false;
	profile.ula.context_id = 0U;
	profile.link_local.present = false;
	resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp, sizeof(resp));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "build no-HC CDD response");

	struct nrf_modem_dect_dlc_data_rx_ntf_cb_params rx_params = {
		.flow_id = 1,
		.long_rd_id = parent_long_rd_id,
		.data = resp,
		.data_len = (uint16_t)resp_len,
	};

	mock_ntf_callbacks.dlc_data_rx_ntf(&rx_params);
	k_sleep(K_MSEC(200));

	memset(&status, 0, sizeof(status));
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status after no-HC CDD");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.hc_ready, "hc_ready must be false when FT clears HC");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.cdd_fallback, "valid no-HC CDD must not fall back");
	TEST_ASSERT_EQUAL_MESSAGE(0x31, status.cvg.cdd_profile_asn, "no-HC ASN recorded");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.cdd_6lo_gua.present, "GUA 6Lo ctx absent");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.cdd_6lo_ula.present, "ULA 6Lo ctx absent");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.cdd_6lo_ll.present, "LL 6Lo ctx absent");

	/* Duplicate broadcast with the same ASN keeps the negotiated no-HC state. */
	mock_ntf_callbacks.dlc_data_rx_ntf(&rx_params);
	k_sleep(K_MSEC(100));
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status after duplicate no-HC CDD");
	TEST_ASSERT_FALSE_MESSAGE(status.cvg.hc_ready, "hc_ready stays false after duplicate ASN");

	sockfd = zsock_socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
	TEST_ASSERT_TRUE_MESSAGE(sockfd >= 0, "IPv6 UDP socket");

	struct sockaddr_in6 dst = {0};

	dst.sin6_family = AF_INET6;
	dst.sin6_port = htons(12346);
	dst.sin6_addr.s6_addr[0] = 0xfe;
	dst.sin6_addr.s6_addr[1] = 0x80;
	dst.sin6_addr.s6_addr[12] = (parent_long_rd_id >> 24) & 0xff;
	dst.sin6_addr.s6_addr[13] = (parent_long_rd_id >> 16) & 0xff;
	dst.sin6_addr.s6_addr[14] = (parent_long_rd_id >> 8) & 0xff;
	dst.sin6_addr.s6_addr[15] = parent_long_rd_id & 0xff;

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;
	ret = zsock_sendto(sockfd, payload_no_hc, sizeof(payload_no_hc), 0,
			   (struct sockaddr *)&dst, sizeof(dst));
	TEST_ASSERT_EQUAL_MESSAGE((int)sizeof(payload_no_hc), ret, "sendto no-HC");
	k_sleep(K_MSEC(300));

	TEST_ASSERT_TRUE_MESSAGE(mock_nrf_modem_dect_dlc_data_tx_call_count > baseline_tx,
				 "dlc_data_tx after no-HC UDP send");
	TEST_ASSERT_TRUE_MESSAGE(test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data,
						    mock_last_dlc_data_tx_len, &ep),
				 "TX must remain CVG framed");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_IPV6_FULL, ep,
					"PT TX must use EP 0x8002 when CDD disables HC");

	/* A later ASN advertising Context Usage = 1 re-enables EP 0x8003 on HC builds. */
	test_cdd_profile_fill_test_values(&profile);
	profile.asn = 0x32;
	resp_len = dect_net_l2_cdd_build_response_sdu_from_profile(&profile, resp, sizeof(resp));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "build re-enabled HC CDD response");
	rx_params.data = resp;
	rx_params.data_len = (uint16_t)resp_len;
	mock_ntf_callbacks.dlc_data_rx_ntf(&rx_params);
	k_sleep(K_MSEC(200));

	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status after HC re-enable");
	TEST_ASSERT_EQUAL_MESSAGE(IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC), status.cvg.hc_ready,
				  "hc_ready matches local CVG_HC after ASN enables HC");

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;
	ret = zsock_sendto(sockfd, payload_hc, sizeof(payload_hc), 0,
			   (struct sockaddr *)&dst, sizeof(dst));
	TEST_ASSERT_EQUAL_MESSAGE((int)sizeof(payload_hc), ret, "sendto after HC re-enable");
	k_sleep(K_MSEC(300));

	TEST_ASSERT_TRUE_MESSAGE(mock_nrf_modem_dect_dlc_data_tx_call_count > baseline_tx,
				 "dlc_data_tx after HC re-enable");
	TEST_ASSERT_TRUE_MESSAGE(test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data,
						    mock_last_dlc_data_tx_len, &ep),
				 "TX must be CVG framed after HC re-enable");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC) ?
					DECT_CVG_EP_IPV6_HC : DECT_CVG_EP_IPV6_FULL,
					ep, "TX EP matches negotiated HC state");

	zsock_close(sockfd);
#else
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CDD_CLIENT not enabled");
#endif
}

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
static int test_cdd_requests_to(uint32_t long_rd_id, int after_call)
{
	int count = 0;
	uint16_t ep;

	for (int i = 0; i < mock_dlc_data_tx_history_count; i++) {
		const struct mock_dlc_data_tx_entry *e = &mock_dlc_data_tx_history[i];

		if (e->call_index > after_call && e->long_rd_id == long_rd_id &&
		    test_cvg_sdu_ep_id(e->data, e->len, &ep) && ep == DECT_CVG_EP_CDD_REQ) {
			count++;
		}
	}

	return count;
}
#endif

/**
 * PT: a changed ASN in the parent's Route Info IE triggers a CDD Request; ASN 0, the
 * cached CDC and other peers do not, ETSI TS 103 636-5 V2.2.1, Annex C.2.1.2.
 * Runs after test_dect_cvg_pt_ipv6_udp_tx_cvg_framed cached the parent's CDC.
 */
void test_dect_cvg_pt_cdd_refresh_on_route_info(void)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	struct dect_route_info route_info = {0};
	struct dect_status_info status;
	const uint8_t *payload;
	uint32_t parent_long_rd_id;
	uint8_t resp[512];
	uint32_t sink;
	uint8_t asn;
	uint8_t new_asn;
	size_t plen;
	uint16_t ep;
	int baseline_tx;
	int resp_len;
	int64_t deadline;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status get");
	TEST_ASSERT_TRUE_MESSAGE(status.parent_count >= 1, "PT needs parent");
	parent_long_rd_id = status.parent_associations[0].long_rd_id;
	TEST_ASSERT_TRUE_MESSAGE(dect_net_l2_cdd_cdc_metadata_get(&sink, &asn),
				 "CDC cached from parent");
	new_asn = asn + 1U;
	if (new_asn == 0U) {
		new_asn = 1U;
	}

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;
	route_info.sink_address = sink;
	route_info.application_sequence_number = 0U;
	dect_net_l2_parent_route_info_changed(test_iface, parent_long_rd_id, &route_info);
	route_info.application_sequence_number = asn;
	dect_net_l2_parent_route_info_changed(test_iface, parent_long_rd_id, &route_info);
	route_info.application_sequence_number = new_asn;
	dect_net_l2_parent_route_info_changed(test_iface, parent_long_rd_id + 1U, &route_info);
	k_sleep(K_MSEC(300));
	TEST_ASSERT_EQUAL_MESSAGE(0, test_cdd_requests_to(parent_long_rd_id, baseline_tx),
				  "ASN 0, the cached CDC or another peer must not request CDD");

	dect_net_l2_parent_route_info_changed(test_iface, parent_long_rd_id, &route_info);
	deadline = k_uptime_get() + 800;
	while (test_cdd_requests_to(parent_long_rd_id, baseline_tx) == 0 &&
	       k_uptime_get() < deadline) {
		k_sleep(K_MSEC(20));
	}
	TEST_ASSERT_EQUAL_MESSAGE(1, test_cdd_requests_to(parent_long_rd_id, baseline_tx),
				  "a new ASN must request CDD from the parent");

	resp_len = test_cdd_build_parent_response_sdu(test_iface, resp, sizeof(resp));
	TEST_ASSERT_TRUE_MESSAGE(resp_len > 0, "build CDD response (test inject)");
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_net_l2_cvg_decode_sdu(resp, (size_t)resp_len, &ep,
								&payload, &plen),
				  "decode CDD response");
	TEST_ASSERT_TRUE_MESSAGE(plen > 5U, "CDD Content PDU length");
	/* Same profile with the new ASN; the sink must match the Route Info IE. */
	resp[payload - resp + 5] = new_asn;
	sys_put_be32(sink, resp + (payload - resp) + 1);

	struct nrf_modem_dect_dlc_data_rx_ntf_cb_params rx_params = {
		.flow_id = 1,
		.long_rd_id = parent_long_rd_id,
		.data = resp,
		.data_len = (uint16_t)resp_len,
	};

	mock_ntf_callbacks.dlc_data_rx_ntf(&rx_params);
	k_sleep(K_MSEC(200));
	TEST_ASSERT_TRUE_MESSAGE(dect_net_l2_cdd_cdc_metadata_get(&sink, &asn),
				 "refreshed CDC cached");
	TEST_ASSERT_EQUAL_MESSAGE(new_asn, asn, "refreshed CDC ASN");
#else
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CDD_CLIENT not enabled");
#endif
}

/**
 * FT: with broadcast interval enabled, expect unsolicited CDD Response to child.
 * Runs after test_dect_cvg_ft_cdd_server_tx_on_request while child is still associated.
 */
void test_dect_cvg_ft_server_broadcast_cdd(void)
{
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER) && (CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL > 0)
	uint16_t ep;
	int baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;
	bool saw_bcast = false;
	int64_t deadline;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");

	deadline = k_uptime_get() +
		   (1000 * CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL) + 500;

	while (k_uptime_get() < deadline) {
		if (mock_last_dlc_data_tx_len >= (int)DECT_CVG_PDU_DATA_EP_HDR_LEN &&
		    mock_last_dlc_data_tx_long_rd_id == test_child_long_rd_id &&
		    test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data, mock_last_dlc_data_tx_len,
				       &ep) &&
		    ep == DECT_CVG_EP_CDD_RESP &&
		    mock_nrf_modem_dect_dlc_data_tx_call_count > baseline_tx) {
			saw_bcast = true;
			break;
		}
		k_sleep(K_MSEC(100));
	}

	TEST_ASSERT_TRUE_MESSAGE(saw_bcast,
				 "FT should broadcast CDD Response 0x8005 to child on interval");
#else
	TEST_IGNORE_MESSAGE("CDD server broadcast not enabled in Kconfig");
#endif
}

/**
 * PT: no CDD Response before timeout → fallback sends raw IPv6 (0x60) on DLC TX.
 * Runs after connect + CDD request test, before test_dect_cvg_pt_ipv6_udp_tx_cvg_framed.
 */
void test_dect_cvg_pt_fallback_raw_ipv6_tx(void)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	uint32_t parent_long_rd_id;
	struct dect_status_info status;
	int sockfd;
	int ret;
	int baseline_tx;
	static const char payload[] = "cvg-fallback";

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");
	TEST_ASSERT_EQUAL_MESSAGE(0, test_dect_status_info_get(test_iface, &status),
				  "status get");
	TEST_ASSERT_TRUE_MESSAGE(status.parent_count >= 1, "PT needs parent");
	parent_long_rd_id = status.parent_associations[0].long_rd_id;

	/* Wait past CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT after associate */
	k_sleep(K_SECONDS(CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT + 1));

	sockfd = zsock_socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
	TEST_ASSERT_TRUE_MESSAGE(sockfd >= 0, "IPv6 UDP socket");

	struct sockaddr_in6 dst = {0};

	dst.sin6_family = AF_INET6;
	dst.sin6_port = htons(54321);
	dst.sin6_addr.s6_addr[0] = 0xfe;
	dst.sin6_addr.s6_addr[1] = 0x80;
	dst.sin6_addr.s6_addr[12] = (parent_long_rd_id >> 24) & 0xff;
	dst.sin6_addr.s6_addr[13] = (parent_long_rd_id >> 16) & 0xff;
	dst.sin6_addr.s6_addr[14] = (parent_long_rd_id >> 8) & 0xff;
	dst.sin6_addr.s6_addr[15] = parent_long_rd_id & 0xff;

	baseline_tx = mock_nrf_modem_dect_dlc_data_tx_call_count;

	ret = zsock_sendto(sockfd, payload, sizeof(payload), 0,
			   (struct sockaddr *)&dst, sizeof(dst));
	TEST_ASSERT_EQUAL_MESSAGE((int)sizeof(payload), ret, "sendto");
	k_sleep(K_MSEC(300));

	TEST_ASSERT_TRUE_MESSAGE(mock_nrf_modem_dect_dlc_data_tx_call_count > baseline_tx,
				 "dlc_data_tx after fallback UDP send");
	TEST_ASSERT_EQUAL_MESSAGE(0x60, mock_last_dlc_data_tx_data[0] & 0xf0,
				  "Fallback must TX legacy raw IPv6 at SDU start");

	zsock_close(sockfd);
#else
	TEST_IGNORE_MESSAGE("CDD client not enabled");
#endif
}

#if defined(CONFIG_NET_L2_DECT_CVG_EP_HANDLERS)

#define TEST_CVG_HANDLER_EP 0xA00EU

static uint32_t test_cvg_handler_peer;
static uint16_t test_cvg_handler_ep;
static uint8_t test_cvg_handler_payload[32];
static size_t test_cvg_handler_len;

static enum dect_cvg_ep_rx_result test_cvg_handler_rx_cb(struct net_if *iface,
							uint32_t peer_long_rd_id, uint16_t ep,
							const uint8_t *payload,
							size_t payload_len, void *user_data)
{
	ARG_UNUSED(iface);
	ARG_UNUSED(user_data);

	test_cvg_handler_peer = peer_long_rd_id;
	test_cvg_handler_ep = ep;
	test_cvg_handler_len = MIN(payload_len, sizeof(test_cvg_handler_payload));
	memcpy(test_cvg_handler_payload, payload, test_cvg_handler_len);
	return DECT_CVG_EP_RX_HANDLED;
}

void test_dect_cvg_ep_handler_exclusive_rx(void)
{
	static const uint8_t app_payload[] = "handler_exclusive";
	const struct dect_cvg_ep_handler handler = {
		.ep = TEST_CVG_HANDLER_EP,
		.rx = test_cvg_handler_rx_cb,
	};
	uint8_t sdu[64];
	struct net_pkt *pkt;
	enum dect_net_l2_cvg_rx_verdict verdict;
	int sdu_len;

	TEST_ASSERT_NOT_NULL_MESSAGE(test_iface, "test_iface");

	test_cvg_handler_len = 0U;
	TEST_ASSERT_EQUAL_MESSAGE(0, dect_cvg_ep_handler_register(&handler), "register");
	TEST_ASSERT_EQUAL_MESSAGE(-EEXIST, dect_cvg_ep_handler_register(&handler),
				  "duplicate register");

	const struct dect_cvg_ep_handler bad_stack = {
		.ep = DECT_CVG_EP_IPV6_FULL,
		.rx = test_cvg_handler_rx_cb,
	};
	TEST_ASSERT_EQUAL_MESSAGE(-EINVAL, dect_cvg_ep_handler_register(&bad_stack),
				  "stack EP rejected");

	sdu_len = dect_net_l2_cvg_encode_sdu(TEST_CVG_HANDLER_EP, app_payload, sizeof(app_payload),
					     sdu, sizeof(sdu));
	TEST_ASSERT_TRUE_MESSAGE(sdu_len > 0, "encode SDU");

	pkt = dect_mdm_rx_pkt_alloc(test_iface, (size_t)sdu_len);
	TEST_ASSERT_NOT_NULL_MESSAGE(pkt, "rx pkt");
	TEST_ASSERT_EQUAL_MESSAGE(0, net_pkt_write(pkt, sdu, (size_t)sdu_len), "write SDU");

	verdict = dect_net_l2_cvg_recv(test_iface, pkt, 0x42424242U);
	TEST_ASSERT_EQUAL_MESSAGE(DECT_NET_L2_CVG_RX_HANDLED, verdict, "handler consumes");
	net_pkt_unref(pkt);

	TEST_ASSERT_EQUAL_MESSAGE(0x42424242U, test_cvg_handler_peer, "peer");
	TEST_ASSERT_EQUAL_MESSAGE(TEST_CVG_HANDLER_EP, test_cvg_handler_ep, "ep");
	TEST_ASSERT_EQUAL_MESSAGE(sizeof(app_payload), test_cvg_handler_len, "len");
	TEST_ASSERT_EQUAL_MEMORY(app_payload, test_cvg_handler_payload, sizeof(app_payload));

	TEST_ASSERT_EQUAL_MESSAGE(0, dect_cvg_ep_handler_unregister(TEST_CVG_HANDLER_EP),
				  "unregister");
}

void test_dect_cvg_ep_send_framed_opaque(void)
{
	static const uint8_t app_payload[] = "cvg_ep_send";
	const uint32_t dst = 0x01020304U;
	int ret;
	uint16_t ep;

	ret = dect_cvg_ep_send(test_iface, dst, DECT_CVG_EP_NORDIC_OPAQUE_DEFAULT, app_payload,
			       sizeof(app_payload));
	TEST_ASSERT_TRUE_MESSAGE(ret > 0, "dect_cvg_ep_send");
	TEST_ASSERT_EQUAL_MESSAGE((size_t)ret, mock_last_dlc_data_tx_len, "tx len");
	TEST_ASSERT_EQUAL_MESSAGE(dst, mock_last_dlc_data_tx_long_rd_id, "dst rd id");
	TEST_ASSERT_TRUE_MESSAGE(
		test_cvg_sdu_ep_id(mock_last_dlc_data_tx_data, mock_last_dlc_data_tx_len, &ep),
		"CVG header");
	TEST_ASSERT_EQUAL_HEX16_MESSAGE(DECT_CVG_EP_NORDIC_OPAQUE_DEFAULT, ep, "tx ep");
}

#else

void test_dect_cvg_ep_handler_exclusive_rx(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG_EP_HANDLERS not enabled");
}

void test_dect_cvg_ep_send_framed_opaque(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG_EP_HANDLERS not enabled");
}

#endif /* CONFIG_NET_L2_DECT_CVG_EP_HANDLERS */

#else

void test_dect_cvg_cdd_wire_profile_helpers(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_cdd_relay_cdc_cache(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_cdd_refresh_on_route_info(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_cdd_annex_a_spec_bytes(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_cdd_proprietary_sink_long_rd_ie(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_cdd_negative_and_dns_apply(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_rx_security_defaults(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_ft_cdd_wrong_child_peer(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_cdd_wrong_parent_peer(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_hc_data_transfer_roundtrip(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_hc_rx_private_pool_enobufs_regression(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_cdd_no_gua_ula_ll_client_apply(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pkt_recv_and_build_tx_sdu(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_ft_cdd_server_tx_on_request(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_cdd_request_after_parent_connect(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_cdd_request_repeated_without_response(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_ipv6_udp_tx_cvg_framed(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_cdd_no_hc_tx_full_ipv6(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_ft_server_broadcast_cdd(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

void test_dect_cvg_pt_fallback_raw_ipv6_tx(void)
{
	TEST_IGNORE_MESSAGE("CONFIG_NET_L2_DECT_CVG not enabled");
}

#endif
