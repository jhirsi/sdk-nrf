/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file dect_net_l2_cdd.h
 * @brief Configuration Data Distribution (CDD) for DECT NR+ L2.
 */

#ifndef DECT_NET_L2_CDD_H_
#define DECT_NET_L2_CDD_H_

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <zephyr/net/net_ip.h>

#ifndef CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS
#define CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS 2
#endif

struct net_if;

#ifdef __cplusplus
extern "C" {
#endif

/** IPv6 Address element carrying a /64 prefix (TS 103 874-3 V1.2.1, Annex A.2). */
struct dect_cdd_ipv6_prefix_item {
	bool present;
	struct in6_addr prefix;
	/** Header compression context ID; 0 on the wire when @a context_usage is false. */
	uint8_t context_id;
	/** Context usage: the prefix is used as a header compression context. */
	bool context_usage;
};

/** IPv6 Address element carrying a full address and service ID (e.g. DNS = 0x1). */
struct dect_cdd_ipv6_service_addr {
	struct in6_addr addr;
	uint8_t service_id;
};

/**
 * Parsed or built IPv6 profile (EP 0x8003 CDC data item payload), encoded as the IPv6
 * Control element and IPv6 Address elements of ETSI TS 103 874-3 V1.2.1, Annex A.
 *
 * @a asn is the Application Sequence Number of the CDC (ETSI TS 103 636-5 V2.2.1,
 * Annex C), which is not part of the profile payload. It is 1…255. The FT increments it
 * when the published profile changes (sink GUA add/change/remove, DNS set, etc.) so PTs
 * re-apply 6Lo contexts.
 */
struct dect_cdd_ipv6_profile {
	uint8_t asn;
	/** Control element Re-register bit: refresh IPv6 connections on an ASN change. */
	bool reregister;
	struct dect_cdd_ipv6_prefix_item gua;
	struct dect_cdd_ipv6_prefix_item ula;
	struct dect_cdd_ipv6_prefix_item link_local;
	uint8_t dns_count;
	struct dect_cdd_ipv6_service_addr dns[CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS];
	/**
	 * Sink Long RD ID for IID construction on the PT. The PT takes it from the CDC
	 * Sink Addr field. The FT sends it in an additional Nordic CDC data item when
	 * CONFIG_NET_L2_DECT_CDD_INCLUDE_PROPRIETARY_SINK_LONG_RD is enabled.
	 */
	bool sink_long_rd_present;
	uint32_t sink_long_rd_id;
	/** PT: 6Lo contexts from prefix IEs were installed. */
	bool hc_contexts_applied;
};

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
/**
 * @brief PT: derive and install IPv6 addresses from CDD prefixes + sink Long RD ID.
 *
 * Requires parent association (parent long RD ID) and profile GUA or ULA prefix.
 */
int dect_net_l2_cdd_client_apply_addressing_from_profile(
	struct net_if *dect_iface, const struct dect_cdd_ipv6_profile *profile);
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT) &&                                                      \
	defined(CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER)
void dect_net_l2_cdd_client_parent_default_router_refresh(struct net_if *dect_iface);
void dect_net_l2_cdd_client_parent_default_router_clear(struct net_if *dect_iface);
#endif

/**
 * @brief Log parsed CDD profile at INF (prefixes, DNS, ASN).
 */
void dect_net_l2_cdd_profile_log(const struct dect_cdd_ipv6_profile *profile);

/**
 * @brief Encode the IPv6 profile elements (EP 0x8003 data-item payload).
 */
int dect_net_l2_cdd_profile_encode(const struct dect_cdd_ipv6_profile *profile,
				   uint8_t *buf, size_t buf_max);

/**
 * @brief Decode the IPv6 profile elements. Fails without an IPv6 Control element.
 */
int dect_net_l2_cdd_profile_decode(const uint8_t *buf, size_t len,
				   struct dect_cdd_ipv6_profile *profile);

/**
 * @brief Build full CDD Response SDU (EP 0x8005) for the FT/sink role.
 */
int dect_net_l2_cdd_build_response_sdu(struct net_if *dect_iface,
				       uint8_t *sdu_out, size_t sdu_out_max);

/**
 * @brief Build a CDD Request SDU (EP 0x8004, complete-content request value 0x00).
 */
int dect_net_l2_cdd_build_request_sdu(uint8_t *sdu_out, size_t sdu_out_max);

/**
 * @brief Handle received CDD Response SDU on PT: parse, log, apply 6Lo contexts only.
 */
int dect_net_l2_cdd_client_handle_response(struct net_if *dect_iface,
					   const uint8_t *sdu, size_t sdu_len);

/**
 * @brief Handle received CDD Request on FT: build and return response SDU length.
 */
int dect_net_l2_cdd_server_handle_request(struct net_if *dect_iface,
					  const uint8_t *req_sdu, size_t req_len,
					  uint8_t *resp_sdu_out, size_t resp_out_max);

/**
 * @brief Install 6Lo contexts from prefix IEs (does not change interface addresses).
 */
int dect_net_l2_cdd_apply_hc_contexts(struct net_if *iface,
				      const struct dect_cdd_ipv6_profile *profile);

/** Clear cached CDD 6Lo context snapshot on @p iface (association removed). */
void dect_net_l2_cdd_6lo_context_cache_clear(struct net_if *iface);

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
/** Forget the CDC cached from the parent. */
void dect_net_l2_cdd_cdc_clear(void);

/**
 * @brief Sink and ASN of the CDC cached from the parent.
 *
 * @return true if a CDC is cached. Outputs are 0 when none is cached.
 */
bool dect_net_l2_cdd_cdc_metadata_get(uint32_t *sink_long_rd_id,
				      uint8_t *application_sequence_number);

/**
 * @brief Build a CDD Response SDU (EP 0x8005) from the cached CDC.
 *
 * @return SDU length, -ENOENT if no CDC is cached, or another negative errno.
 */
int dect_net_l2_cdd_cdc_response_build(uint8_t *sdu_out, size_t sdu_out_max);

/**
 * @brief Answer a child's CDD Request from the cached CDC (relay role).
 *
 * @return Response SDU length, -ENOENT if no CDC is cached, or another negative errno.
 */
int dect_net_l2_cdd_relay_handle_request(const uint8_t *req_sdu, size_t req_len,
					 uint8_t *resp_sdu_out, size_t resp_out_max);
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
/** ASN of the local CDD server profile (never 0). */
uint8_t dect_net_l2_cdd_server_profile_asn_get(void);

/**
 * @brief Fill profile from sink GUA, ULA Kconfig, and DNS (RA-first).
 */
int dect_net_l2_cdd_server_collect_profile(struct net_if *dect_iface,
					   struct dect_cdd_ipv6_profile *profile);

/** Install local 6Lo contexts from the same profile sent in CDD (FT RX/TX EP 0x8003). */
void dect_net_l2_cdd_server_sync_local_hc_contexts(struct net_if *dect_iface);

/** Bump profile ASN, refresh local 6Lo contexts, and broadcast CDD to children (if any). */
void dect_net_l2_cdd_server_profile_revision_notify(struct net_if *dect_iface);
#endif

/** Build CDD Response from an explicit profile (tests / debug). */
int dect_net_l2_cdd_build_response_sdu_from_profile(const struct dect_cdd_ipv6_profile *profile,
						    uint8_t *sdu_out, size_t sdu_out_max);

#ifdef __cplusplus
}
#endif

#endif /* DECT_NET_L2_CDD_H_ */
