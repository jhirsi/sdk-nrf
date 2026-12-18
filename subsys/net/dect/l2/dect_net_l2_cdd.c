/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_if.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#if defined(CONFIG_DNS_RESOLVER)
#include <zephyr/net/dns_resolve.h>
#endif

#if defined(CONFIG_NET_6LO_CONTEXT)
#include <6lo.h>
#include "icmpv6.h"
#endif

#include "dect_net_l2_cdd.h"
#include "dect_net_l2_cvg.h"
#include "dect_net_l2_cvg_path.h"
#include "dect_net_l2_ipv6.h"
#include "dect_net_l2_sink.h"

#include <net/dect/dect_net_l2.h>
#include <net/dect/dect_utils.h>

LOG_MODULE_REGISTER(net_l2_dect_cdd, CONFIG_NET_L2_DECT_CDD_LOG_LEVEL);

/*
 * IPv6 profile elements (EP 0x8003 CDC data item payload), ETSI TS 103 874-3 V1.2.1,
 * Annex A. The fields of each element are packed from the most significant bit of the
 * octet in the order of the Annex A tables.
 *
 * IPv6 Control element (Table A-1), 1 octet: element type (2 bits, 0), element version
 * (2 bits, 0), RFU (3 bits), Re-register (1 bit).
 *
 * IPv6 Address element (Table A-2): octet 0 is element type (2 bits, 1), element version
 * (2 bits, 0), RFU (2 bits), prefix type (1 bit) and context usage (1 bit); octet 1 is
 * context ID (4 bits) and service ID (4 bits); then a 64-bit prefix (prefix type 0) or a
 * 128-bit address (prefix type 1).
 *
 * Annex A.2 states element lengths of 9 and 18 octets, but the field table gives a 2-octet
 * header, so a prefix element is 10 octets and an address element is 18 octets.
 */
#define DECT_CDD_A_ELEMENT_TYPE_SHIFT      6U
#define DECT_CDD_A_ELEMENT_VERSION_SHIFT   4U
#define DECT_CDD_A_ELEMENT_VERSION_MASK    0x3U
#define DECT_CDD_A_ELEMENT_TYPE_CONTROL    0U
#define DECT_CDD_A_ELEMENT_TYPE_ADDRESS    1U
#define DECT_CDD_A_CONTROL_LEN             1U
#define DECT_CDD_A_CONTROL_REREGISTER      BIT(0)
#define DECT_CDD_A_ADDRESS_PREFIX_TYPE_128 BIT(1)
#define DECT_CDD_A_ADDRESS_CONTEXT_USAGE   BIT(0)
#define DECT_CDD_A_ADDRESS_CONTEXT_SHIFT   4U
#define DECT_CDD_A_ADDRESS_SERVICE_MASK    0x0FU
#define DECT_CDD_A_ADDRESS_HDR_LEN         2U
#define DECT_CDD_A_PREFIX64_LEN            8U
#define DECT_CDD_A_SERVICE_DNS             0x01U

/*
 * Nordic company-specific CDC data item (EP DECT_CVG_EP_NORDIC_CDD_SINK): the sink Long RD
 * ID as 4 octets, big endian. Receivers that do not know the EP skip the data item
 * (ETSI TS 103 636-5 V2.2.1, Table C.3.2-3: payload format is management entity specific).
 */
#define DECT_CDD_NORDIC_SINK_LEN 4U

#define DECT_CDD_CONTENT_HDR_LEN 7U
#define DECT_CDD_DATA_ITEM_HDR_LEN 3U

static void profile_clear(struct dect_cdd_ipv6_profile *profile)
{
	memset(profile, 0, sizeof(*profile));
}

static bool profile_has_hc_contexts(const struct dect_cdd_ipv6_profile *profile)
{
	return (profile->gua.present && profile->gua.context_usage) ||
	       (profile->ula.present && profile->ula.context_usage) ||
	       (profile->link_local.present && profile->link_local.context_usage);
}

static int control_write(uint8_t *buf, size_t max, size_t *off,
			 const struct dect_cdd_ipv6_profile *profile)
{
	if (*off + DECT_CDD_A_CONTROL_LEN > max) {
		return -ENOMEM;
	}

	buf[(*off)++] = (uint8_t)((DECT_CDD_A_ELEMENT_TYPE_CONTROL <<
				   DECT_CDD_A_ELEMENT_TYPE_SHIFT) |
				  (profile->reregister ? DECT_CDD_A_CONTROL_REREGISTER : 0U));

	return 0;
}

static int prefix64_write(uint8_t *buf, size_t max, size_t *off,
			  const struct dect_cdd_ipv6_prefix_item *item)
{
	if (*off + DECT_CDD_A_ADDRESS_HDR_LEN + DECT_CDD_A_PREFIX64_LEN > max) {
		return -ENOMEM;
	}

	buf[(*off)++] = (uint8_t)((DECT_CDD_A_ELEMENT_TYPE_ADDRESS <<
				   DECT_CDD_A_ELEMENT_TYPE_SHIFT) |
				  (item->context_usage ? DECT_CDD_A_ADDRESS_CONTEXT_USAGE : 0U));
	/* The context ID is 0 when the element is not used in header compression. */
	buf[(*off)++] = item->context_usage ?
		(uint8_t)((item->context_id & 0x0FU) << DECT_CDD_A_ADDRESS_CONTEXT_SHIFT) : 0U;
	memcpy(buf + *off, item->prefix.s6_addr, DECT_CDD_A_PREFIX64_LEN);
	*off += DECT_CDD_A_PREFIX64_LEN;

	return 0;
}

static int addr_write(uint8_t *buf, size_t max, size_t *off,
		      const struct dect_cdd_ipv6_service_addr *item)
{
	if (*off + DECT_CDD_A_ADDRESS_HDR_LEN + NET_IPV6_ADDR_SIZE > max) {
		return -ENOMEM;
	}

	buf[(*off)++] = (uint8_t)((DECT_CDD_A_ELEMENT_TYPE_ADDRESS <<
				   DECT_CDD_A_ELEMENT_TYPE_SHIFT) |
				  DECT_CDD_A_ADDRESS_PREFIX_TYPE_128);
	buf[(*off)++] = item->service_id & DECT_CDD_A_ADDRESS_SERVICE_MASK;
	memcpy(buf + *off, item->addr.s6_addr, NET_IPV6_ADDR_SIZE);
	*off += NET_IPV6_ADDR_SIZE;

	return 0;
}

int dect_net_l2_cdd_profile_encode(const struct dect_cdd_ipv6_profile *profile,
				   uint8_t *buf, size_t buf_max)
{
	size_t off = 0;
	int ret;

	if (profile == NULL || buf == NULL || buf_max < 1U) {
		return -EINVAL;
	}

	/* The IPv6 Control element is mandatory (Annex A.1). */
	ret = control_write(buf, buf_max, &off, profile);
	if (ret < 0) {
		return ret;
	}

	if (profile->gua.present) {
		ret = prefix64_write(buf, buf_max, &off, &profile->gua);
		if (ret < 0) {
			return ret;
		}
	}

	if (profile->ula.present) {
		ret = prefix64_write(buf, buf_max, &off, &profile->ula);
		if (ret < 0) {
			return ret;
		}
	}

	if (profile->link_local.present) {
		ret = prefix64_write(buf, buf_max, &off, &profile->link_local);
		if (ret < 0) {
			return ret;
		}
	}

	for (uint8_t i = 0; i < profile->dns_count; i++) {
		ret = addr_write(buf, buf_max, &off, &profile->dns[i]);
		if (ret < 0) {
			return ret;
		}
	}

	return (int)off;
}

/** Map an Annex A prefix element to a profile slot by the address range of its prefix. */
static int profile_prefix_assign(struct dect_cdd_ipv6_profile *profile,
				 const struct dect_cdd_ipv6_prefix_item *item)
{
	struct dect_cdd_ipv6_prefix_item *slot;

	if (item->prefix.s6_addr[0] == 0xfeU && (item->prefix.s6_addr[1] & 0xc0U) == 0x80U) {
#if defined(CONFIG_NET_L2_DECT_CVG_HC)
		slot = &profile->link_local;
#else
		return 0;
#endif
	} else if ((item->prefix.s6_addr[0] & 0xfeU) == 0xfcU) {
		slot = &profile->ula;
	} else {
		slot = &profile->gua;
	}

	if (slot->present) {
		LOG_WRN("CDD profile: duplicate prefix element (context id %u)",
			item->context_id);
	}

	*slot = *item;
	return 0;
}

/** Read one Address element (Annex A.2); @p hdr is its first octet, already consumed. */
static int address_element_read(struct dect_cdd_ipv6_profile *profile, uint8_t hdr,
				const uint8_t *buf, size_t len, size_t *off)
{
	const bool full = (hdr & DECT_CDD_A_ADDRESS_PREFIX_TYPE_128) != 0U;
	const size_t addr_len = full ? NET_IPV6_ADDR_SIZE : DECT_CDD_A_PREFIX64_LEN;
	uint8_t second;

	if (*off + 1U + addr_len > len) {
		return -EINVAL;
	}
	second = buf[(*off)++];

	if (!full) {
		struct dect_cdd_ipv6_prefix_item item = {0};

		item.context_usage = (hdr & DECT_CDD_A_ADDRESS_CONTEXT_USAGE) != 0U;
		item.context_id = item.context_usage ?
			(uint8_t)(second >> DECT_CDD_A_ADDRESS_CONTEXT_SHIFT) : 0U;
		memcpy(item.prefix.s6_addr, buf + *off, DECT_CDD_A_PREFIX64_LEN);
		item.present = true;
		*off += addr_len;

		return profile_prefix_assign(profile, &item);
	}

	/* Only DNS servers are used; other services are skipped. Header compression contexts
	 * for full addresses are not supported.
	 */
	if ((second & DECT_CDD_A_ADDRESS_SERVICE_MASK) == DECT_CDD_A_SERVICE_DNS) {
		if (profile->dns_count >= CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS) {
			return -E2BIG;
		}
		profile->dns[profile->dns_count].service_id = DECT_CDD_A_SERVICE_DNS;
		memcpy(profile->dns[profile->dns_count].addr.s6_addr, buf + *off, addr_len);
		profile->dns_count++;
	}
	*off += addr_len;

	return 0;
}

int dect_net_l2_cdd_profile_decode(const uint8_t *buf, size_t len,
				   struct dect_cdd_ipv6_profile *profile)
{
	size_t off = 0;
	bool control_seen = false;
	int ret;

	if (buf == NULL || profile == NULL || len < 1U) {
		return -EINVAL;
	}

	profile_clear(profile);

	while (off < len) {
		uint8_t hdr = buf[off++];

		/* The length of an element of another version or type is unknown, so it
		 * cannot be skipped.
		 */
		if (((hdr >> DECT_CDD_A_ELEMENT_VERSION_SHIFT) &
		     DECT_CDD_A_ELEMENT_VERSION_MASK) != 0U) {
			return -EINVAL;
		}

		switch (hdr >> DECT_CDD_A_ELEMENT_TYPE_SHIFT) {
		case DECT_CDD_A_ELEMENT_TYPE_CONTROL:
			if (control_seen) {
				return -EINVAL;
			}
			control_seen = true;
			profile->reregister = (hdr & DECT_CDD_A_CONTROL_REREGISTER) != 0U;
			break;
		case DECT_CDD_A_ELEMENT_TYPE_ADDRESS:
			ret = address_element_read(profile, hdr, buf, len, &off);
			if (ret < 0) {
				return ret;
			}
			break;
		default:
			return -EINVAL;
		}
	}

	return control_seen ? 0 : -EINVAL;
}

void dect_net_l2_cdd_profile_log(const struct dect_cdd_ipv6_profile *profile)
{
	char addr_str[NET_IPV6_ADDR_LEN];

	if (profile == NULL) {
		return;
	}

	LOG_INF("CDD IPv6 profile: ASN=%u hc_applied=%d",
		profile->asn, profile->hc_contexts_applied);

	if (profile->gua.present) {
		net_addr_ntop(AF_INET6, &profile->gua.prefix, addr_str, sizeof(addr_str));
		LOG_INF("  GUA /64 prefix %s (ctx id %u usage %d)", addr_str,
			profile->gua.context_id, profile->gua.context_usage);
	}

	if (profile->ula.present) {
		net_addr_ntop(AF_INET6, &profile->ula.prefix, addr_str, sizeof(addr_str));
		LOG_INF("  ULA /64 prefix %s (ctx id %u usage %d)", addr_str,
			profile->ula.context_id, profile->ula.context_usage);
	}

	if (profile->link_local.present) {
		net_addr_ntop(AF_INET6, &profile->link_local.prefix, addr_str, sizeof(addr_str));
		LOG_INF("  LL /64 prefix %s (ctx id %u usage %d)", addr_str,
			profile->link_local.context_id, profile->link_local.context_usage);
	}

	for (uint8_t i = 0; i < profile->dns_count; i++) {
		net_addr_ntop(AF_INET6, &profile->dns[i].addr, addr_str, sizeof(addr_str));
		LOG_INF("  Service 0x%02x address %s", profile->dns[i].service_id, addr_str);
	}

	if (profile->sink_long_rd_present) {
		LOG_INF("  Sink long RD ID 0x%08x", profile->sink_long_rd_id);
	}
}

#if defined(CONFIG_NET_6LO_CONTEXT) && \
	(defined(CONFIG_NET_L2_DECT_CDD_CLIENT) || defined(CONFIG_NET_L2_DECT_CDD_SERVER))
static void cdd_install_one_context(struct net_if *iface,
				    const struct dect_cdd_ipv6_prefix_item *item)
{
	struct net_icmpv6_nd_opt_6co context = {0};

	if (!item->present || !item->context_usage) {
		return;
	}

	context.context_len = 64U;
	context.flag = (uint8_t)((1U << 4) | (item->context_id & 0x0FU));
	context.lifetime = sys_cpu_to_be16(
		(uint16_t)MIN(CONFIG_NET_L2_DECT_CDD_6CO_LIFETIME, 65535));
	memcpy(context.prefix, item->prefix.s6_addr, sizeof(context.prefix));

	net_6lo_set_context(iface, &context);
}
#endif

#if defined(CONFIG_NET_6LO_CONTEXT) && \
	(defined(CONFIG_NET_L2_DECT_CDD_CLIENT) || defined(CONFIG_NET_L2_DECT_CDD_SERVER))
static void cdd_6lo_ctx_status_copy(struct dect_cdd_6lo_ctx_status *dst,
				    const struct dect_cdd_ipv6_prefix_item *src)
{
	if (dst == NULL || src == NULL || !src->present || !src->context_usage) {
		if (dst != NULL) {
			dst->present = false;
		}
		return;
	}

	dst->present = true;
	dst->context_id = src->context_id;
	dst->prefix = src->prefix;
}

static void cdd_6lo_context_cache_store(struct net_if *iface,
					const struct dect_cdd_ipv6_profile *profile)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	if (ctx == NULL || profile == NULL) {
		return;
	}

	cdd_6lo_ctx_status_copy(&ctx->cvg_cdd_6lo_gua, &profile->gua);
	cdd_6lo_ctx_status_copy(&ctx->cvg_cdd_6lo_ula, &profile->ula);
	cdd_6lo_ctx_status_copy(&ctx->cvg_cdd_6lo_ll, &profile->link_local);
	ctx->cvg_cdd_profile_asn = profile->asn;
}
#endif

void dect_net_l2_cdd_6lo_context_cache_clear(struct net_if *iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	if (ctx == NULL) {
		return;
	}

	memset(&ctx->cvg_cdd_6lo_gua, 0, sizeof(ctx->cvg_cdd_6lo_gua));
	memset(&ctx->cvg_cdd_6lo_ula, 0, sizeof(ctx->cvg_cdd_6lo_ula));
	memset(&ctx->cvg_cdd_6lo_ll, 0, sizeof(ctx->cvg_cdd_6lo_ll));
}

int dect_net_l2_cdd_apply_hc_contexts(struct net_if *iface,
				      const struct dect_cdd_ipv6_profile *profile)
{
#if !defined(CONFIG_NET_6LO_CONTEXT) || \
	(!defined(CONFIG_NET_L2_DECT_CDD_CLIENT) && !defined(CONFIG_NET_L2_DECT_CDD_SERVER))
	ARG_UNUSED(iface);
	ARG_UNUSED(profile);

	return -ENOTSUP;
#else
	if (iface == NULL || profile == NULL) {
		return -EINVAL;
	}

	cdd_install_one_context(iface, &profile->gua);
	cdd_install_one_context(iface, &profile->ula);
	cdd_install_one_context(iface, &profile->link_local);
	cdd_6lo_context_cache_store(iface, profile);

	return 0;
#endif
}

static int build_response_from_profile(const struct dect_cdd_ipv6_profile *profile,
				       uint8_t *sdu_out, size_t sdu_out_max)
{
	uint8_t profile_buf[128];
	uint8_t content[DECT_CDD_CONTENT_HDR_LEN + DECT_CDD_DATA_ITEM_HDR_LEN +
			sizeof(profile_buf) +
			DECT_CDD_DATA_ITEM_HDR_LEN + DECT_CDD_NORDIC_SINK_LEN];
	int profile_len;
	size_t content_len;
	int ret;

	if (profile == NULL || sdu_out == NULL || profile->sink_long_rd_id == 0U ||
	    profile->sink_long_rd_id >= DECT_NET_L2_LONG_RD_ID_BACKEND) {
		return -EINVAL;
	}

	profile_len = dect_net_l2_cdd_profile_encode(profile, profile_buf, sizeof(profile_buf));
	if (profile_len < 0) {
		return profile_len;
	}
	if (profile_len > UINT8_MAX) {
		return -EMSGSIZE;
	}

	content[0] = 0U;
	sys_put_be32(profile->sink_long_rd_id, content + 1U);
	content[5] = profile->asn;
	content[6] = 1U;
	sys_put_be16(DECT_CVG_EP_IPV6_HC, content + DECT_CDD_CONTENT_HDR_LEN);
	content[DECT_CDD_CONTENT_HDR_LEN + 2U] = (uint8_t)profile_len;
	memcpy(content + DECT_CDD_CONTENT_HDR_LEN + DECT_CDD_DATA_ITEM_HDR_LEN,
	       profile_buf, (size_t)profile_len);
	content_len = DECT_CDD_CONTENT_HDR_LEN + DECT_CDD_DATA_ITEM_HDR_LEN +
		      (size_t)profile_len;

#if defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_PROPRIETARY_SINK_LONG_RD)
	if (profile->sink_long_rd_present) {
		sys_put_be16(DECT_CVG_EP_NORDIC_CDD_SINK, content + content_len);
		content[content_len + 2U] = DECT_CDD_NORDIC_SINK_LEN;
		sys_put_be32(profile->sink_long_rd_id,
			     content + content_len + DECT_CDD_DATA_ITEM_HDR_LEN);
		content_len += DECT_CDD_DATA_ITEM_HDR_LEN + DECT_CDD_NORDIC_SINK_LEN;
		content[6] = 2U;
	}
#endif

	ret = dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_RESP, content, content_len,
					 sdu_out, sdu_out_max);
	return ret;
}

int dect_net_l2_cdd_build_request_sdu(uint8_t *sdu_out, size_t sdu_out_max)
{
	const uint8_t request_pdu = 0U;

	return dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_REQ, &request_pdu,
					  sizeof(request_pdu), sdu_out, sdu_out_max);
}

#if defined(CONFIG_DNS_RESOLVER) && \
	(defined(CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS) || \
	 (defined(CONFIG_NET_L2_DECT_CDD_SERVER) && defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_DNS)))
static bool dns_addr_skip(const struct in6_addr *addr)
{
	if (net_ipv6_is_addr_mcast((struct net_in6_addr *)addr) ||
	    net_ipv6_is_addr_loopback((struct net_in6_addr *)addr)) {
		return true;
	}

	/* fe80::/10 link-local */
	if (addr->s6_addr[0] == 0xfeU && (addr->s6_addr[1] & 0xc0U) == 0x80U) {
		return true;
	}

	return false;
}
#endif

#if defined(CONFIG_DNS_RESOLVER)

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS)
static int cdd_apply_dns_from_profile(struct net_if *iface,
				      const struct dect_cdd_ipv6_profile *profile)
{
	struct dns_resolve_context *ctx = dns_resolve_get_default();
	struct net_sockaddr_in6 sin6[CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS];
	const struct net_sockaddr *sa_ptrs[CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS + 1];
	size_t n = 0;
	struct dect_net_l2_context *l2_ctx;

	if (iface == NULL || profile == NULL || ctx == NULL) {
		return -EINVAL;
	}

	for (uint8_t i = 0; i < profile->dns_count &&
			    n < CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS; i++) {
		if (profile->dns[i].service_id != DECT_CDD_A_SERVICE_DNS) {
			continue;
		}

		if (dns_addr_skip((const struct in6_addr *)&profile->dns[i].addr)) {
			continue;
		}

		memset(&sin6[n], 0, sizeof(sin6[n]));
		sin6[n].sin6_family = AF_INET6;
		sin6[n].sin6_port = net_htons(53);
		memcpy(&sin6[n].sin6_addr, profile->dns[i].addr.s6_addr,
		       sizeof(sin6[n].sin6_addr));
		sa_ptrs[n] = (const struct net_sockaddr *)&sin6[n];
		n++;
	}

	l2_ctx = net_if_l2_data(iface);
	if (l2_ctx != NULL) {
		l2_ctx->cvg_cdd_dns_count = (uint8_t)n;
	}

	/* No DNS in the profile (for example sink down): keep the resolver as it is. */
	if (n == 0U) {
		return 0;
	}

	sa_ptrs[n] = NULL;

	/* Global resolver binding (same as CONFIG_DNS_SERVER*), not tied to if_index. */
	return dns_resolve_reconfigure(ctx, NULL, sa_ptrs, DNS_SOURCE_MANUAL);
}
#endif /* CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS */

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER) && defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_DNS)
static bool dns_server_already(const struct in6_addr *addr,
			       const struct in6_addr *list, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (memcmp(addr, &list[i], sizeof(*addr)) == 0) {
			return true;
		}
	}

	return false;
}

static int dns_collect_pass(struct dns_resolve_context *ctx,
			    enum dns_server_source want_source,
			    bool require_source_match,
			    struct in6_addr *out, size_t *count, size_t max)
{
	struct net_sockaddr *sa;

	for (int i = 0; i < DNS_RESOLVER_MAX_POLL && *count < max; i++) {
		sa = &ctx->servers[i].dns_server;

		if (sa->sa_family != NET_AF_INET6) {
			continue;
		}

		if (ctx->servers[i].is_mdns || ctx->servers[i].is_llmnr) {
			continue;
		}

		if (require_source_match && ctx->servers[i].source != want_source) {
			continue;
		}

		struct net_sockaddr_in6 *sin6 = net_sin6(sa);
		struct in6_addr *a = (struct in6_addr *)&sin6->sin6_addr;

		if (dns_addr_skip(a)) {
			continue;
		}

		if (dns_server_already(a, out, *count)) {
			continue;
		}

		memcpy(&out[*count], &sin6->sin6_addr, sizeof(out[*count]));
		(*count)++;
	}

	return 0;
}

static int dect_net_l2_cdd_dns_collect(struct in6_addr *out, size_t *count_out, size_t max)
{
	struct dns_resolve_context *ctx = dns_resolve_get_default();
	size_t count = 0;
	int ret;

	if (out == NULL || count_out == NULL || max == 0U) {
		return -EINVAL;
	}

	k_mutex_lock(&ctx->lock, K_FOREVER);

	ret = dns_collect_pass(ctx, DNS_SOURCE_IPV6_RA, true, out, &count, max);
	if (ret == 0 && count == 0U) {
		ret = dns_collect_pass(ctx, DNS_SOURCE_IPV6_RA, false, out, &count, max);
	}

	k_mutex_unlock(&ctx->lock);

	*count_out = count;
	return ret;
}
#endif /* CONFIG_NET_L2_DECT_CDD_SERVER && CONFIG_NET_L2_DECT_CDD_INCLUDE_DNS */

#endif /* CONFIG_DNS_RESOLVER */

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT) &&                                                      \
	defined(CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER)
static struct net_if_router *cdd_pt_def_router;

void dect_net_l2_cdd_client_parent_default_router_clear(struct net_if *dect_iface)
{
	ARG_UNUSED(dect_iface);

	if (cdd_pt_def_router != NULL) {
		(void)net_if_ipv6_router_rm(cdd_pt_def_router);
		cdd_pt_def_router = NULL;
	}
}

void dect_net_l2_cdd_client_parent_default_router_refresh(struct net_if *dect_iface)
{
	struct net_in6_addr parent;

	if (dect_iface == NULL) {
		return;
	}

	if (!dect_net_l2_parent_ipv6_addr_get(&parent)) {
		dect_net_l2_cdd_client_parent_default_router_clear(dect_iface);
		return;
	}

	/* Keep the existing entry so a CDD refresh does not flap the default route. */
	if (cdd_pt_def_router != NULL && cdd_pt_def_router->is_used &&
	    net_ipv6_addr_cmp(&cdd_pt_def_router->address.in6_addr, &parent)) {
		return;
	}

	dect_net_l2_cdd_client_parent_default_router_clear(dect_iface);

	cdd_pt_def_router = net_if_ipv6_router_add(dect_iface, &parent, true, 65535U);
	if (cdd_pt_def_router == NULL) {
		char addr[NET_IPV6_ADDR_LEN];

		(void)net_addr_ntop(AF_INET6, &parent, addr, sizeof(addr));
		LOG_WRN("PT default router add failed for parent %s", addr);
	} else {
		char addr[NET_IPV6_ADDR_LEN];

		(void)net_addr_ntop(AF_INET6, &parent, addr, sizeof(addr));
		LOG_INF("PT default IPv6 router on DECT: parent %s", addr);
	}
}
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
#define DECT_CDD_PROFILE_ASN_MIN 1U

static uint8_t cdd_server_profile_asn = DECT_CDD_PROFILE_ASN_MIN;

static void cdd_server_profile_asn_increment(void)
{
	cdd_server_profile_asn++;
	if (cdd_server_profile_asn == 0U) {
		cdd_server_profile_asn = DECT_CDD_PROFILE_ASN_MIN;
	}
}

void dect_net_l2_cdd_server_profile_revision_notify(struct net_if *dect_iface)
{
	if (dect_iface == NULL) {
		return;
	}

	cdd_server_profile_asn_increment();
	LOG_INF("CDD profile ASN -> %u (sink/profile revision)", cdd_server_profile_asn);
	dect_net_l2_cdd_server_sync_local_hc_contexts(dect_iface);
	dect_net_l2_cdd_server_schedule_broadcast_immediate(dect_iface);
}

static void gua_prefix_from_sink(struct dect_cdd_ipv6_prefix_item *gua)
{
	struct dect_net_l2_sink_ipv6_prefix sink_pfx;

	if (!IS_ENABLED(CONFIG_NET_L2_DECT_CDD_INCLUDE_GUA_PREFIX)) {
		return;
	}

	if (!dect_net_l2_sink_ipv6_prefix_get(&sink_pfx)) {
		return;
	}

	memcpy(gua->prefix.s6_addr, sink_pfx.prefix.s6_addr, DECT_CDD_A_PREFIX64_LEN);
	memset(gua->prefix.s6_addr + DECT_CDD_A_PREFIX64_LEN, 0,
	       NET_IPV6_ADDR_SIZE - DECT_CDD_A_PREFIX64_LEN);
	/* ETSI TS 103 874-3 V1.2.1, Annex A.2 Table A-2: set Context Usage only when HC is on. */
	gua->context_usage = IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC);
	gua->context_id = gua->context_usage ? (uint8_t)CONFIG_NET_L2_DECT_CDD_CTX_GUA : 0U;
	gua->present = true;
}

int dect_net_l2_cdd_server_collect_profile(struct net_if *dect_iface,
					   struct dect_cdd_ipv6_profile *profile)
{
	struct net_in6_addr ula_base;
	struct dect_net_l2_context *ctx;

	if (dect_iface == NULL || profile == NULL) {
		return -EINVAL;
	}

	ctx = net_if_l2_data(dect_iface);
	if (ctx == NULL || ctx->transmitter_long_rd_id == 0U ||
	    ctx->transmitter_long_rd_id >= DECT_NET_L2_LONG_RD_ID_BACKEND) {
		return -EINVAL;
	}

	profile_clear(profile);
	profile->asn = cdd_server_profile_asn;
	profile->sink_long_rd_id = ctx->transmitter_long_rd_id;

	gua_prefix_from_sink(&profile->gua);

#if defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_PROPRIETARY_SINK_LONG_RD)
	profile->sink_long_rd_present = true;
#endif

#if defined(CONFIG_NET_L2_DECT_ULA) && defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_ULA_PREFIX)
	if (dect_net_l2_ipv6_ula_base_prefix_get(&ula_base)) {
		memcpy(profile->ula.prefix.s6_addr, ula_base.s6_addr, NET_IPV6_ADDR_SIZE);
		profile->ula.context_usage = IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC);
		profile->ula.context_id = profile->ula.context_usage ?
			(uint8_t)CONFIG_NET_L2_DECT_CDD_CTX_ULA : 0U;
		profile->ula.present = true;
	}
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_LL_CONTEXT)
	{
		struct in6_addr ll_pfx;

		memset(&ll_pfx, 0, sizeof(ll_pfx));
		ll_pfx.s6_addr[0] = 0xfeU;
		ll_pfx.s6_addr[1] = 0x80U;
		memcpy(profile->link_local.prefix.s6_addr, ll_pfx.s6_addr, NET_IPV6_ADDR_SIZE);
		profile->link_local.context_id = (uint8_t)CONFIG_NET_L2_DECT_CDD_CTX_LL;
		profile->link_local.context_usage = true;
		profile->link_local.present = true;
	}
#endif

#if (defined(CONFIG_DNS_RESOLVER) || defined(CONFIG_DECT_NR_RPC_SERVER_REMOTE_SINK)) && \
	defined(CONFIG_NET_L2_DECT_CDD_INCLUDE_DNS)
	{
		struct in6_addr dns_addrs[CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS];
		size_t dns_n = 0;

		dns_n = dect_net_l2_sink_remote_dns_get(dns_addrs, ARRAY_SIZE(dns_addrs));
#if defined(CONFIG_DNS_RESOLVER)
		if (dns_n == 0U) {
			(void)dect_net_l2_cdd_dns_collect(dns_addrs, &dns_n, ARRAY_SIZE(dns_addrs));
		}
#endif

		for (size_t i = 0;
		     i < dns_n && profile->dns_count < CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS;
		     i++) {
			/* No sink GUA means the uplink is down: global DNS is unreachable. */
			if (!profile->gua.present && net_ipv6_is_global_addr(&dns_addrs[i])) {
				continue;
			}
			profile->dns[profile->dns_count].service_id = DECT_CDD_A_SERVICE_DNS;
			memcpy(&profile->dns[profile->dns_count].addr, &dns_addrs[i],
			       sizeof(profile->dns[profile->dns_count].addr));
			profile->dns_count++;
		}
	}
#endif

	return 0;
}

void dect_net_l2_cdd_server_sync_local_hc_contexts(struct net_if *dect_iface)
{
	struct dect_cdd_ipv6_profile profile;

	if (dect_iface == NULL) {
		return;
	}

	if (dect_net_l2_cdd_server_collect_profile(dect_iface, &profile) < 0) {
		return;
	}

#if defined(CONFIG_NET_6LO_CONTEXT) && defined(CONFIG_NET_L2_DECT_CVG_HC)
	if (dect_net_l2_cdd_apply_hc_contexts(dect_iface, &profile) == 0) {
		dect_net_l2_cvg_hc_ready_set(dect_iface, profile_has_hc_contexts(&profile));
	}
#else
	dect_net_l2_cvg_hc_ready_set(dect_iface, false);
	ARG_UNUSED(profile);
#endif
}
#endif /* CONFIG_NET_L2_DECT_CDD_SERVER */

int dect_net_l2_cdd_build_response_sdu(struct net_if *dect_iface,
				       uint8_t *sdu_out, size_t sdu_out_max)
{
#if !defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	ARG_UNUSED(dect_iface);
	ARG_UNUSED(sdu_out);
	ARG_UNUSED(sdu_out_max);

	return -ENOTSUP;
#else
	static uint8_t logged_asn;
	struct dect_cdd_ipv6_profile profile;
	int ret;

	ret = dect_net_l2_cdd_server_collect_profile(dect_iface, &profile);
	if (ret < 0) {
		LOG_WRN("CDD server profile collect failed (%d)", ret);
		return ret;
	}

	if (profile.asn != logged_asn) {
		dect_net_l2_cdd_profile_log(&profile);
		logged_asn = profile.asn;
	}
	dect_net_l2_cdd_server_sync_local_hc_contexts(dect_iface);

	return build_response_from_profile(&profile, sdu_out, sdu_out_max);
#endif
}

static int cdd_request_validate(const uint8_t *req_sdu, size_t req_len)
{
	uint16_t ep;
	const uint8_t *payload;
	size_t plen;
	int ret;

	ret = dect_net_l2_cvg_decode_sdu(req_sdu, req_len, &ep, &payload, &plen);
	if (ret < 0) {
		return ret;
	}

	if (ep != DECT_CVG_EP_CDD_REQ || payload == NULL || plen != 1U || payload[0] != 0U) {
		return -EINVAL;
	}

	return 0;
}

int dect_net_l2_cdd_server_handle_request(struct net_if *dect_iface,
					  const uint8_t *req_sdu, size_t req_len,
					  uint8_t *resp_sdu_out, size_t resp_out_max)
{
	int ret;

	if (dect_iface == NULL || req_sdu == NULL || resp_sdu_out == NULL) {
		return -EINVAL;
	}

	ret = cdd_request_validate(req_sdu, req_len);
	if (ret < 0) {
		return ret;
	}

	return dect_net_l2_cdd_build_response_sdu(dect_iface, resp_sdu_out, resp_out_max);
}

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
/* Latest CDC received from the parent, kept so that a relay can answer its own children
 * (ETSI TS 103 636-5 V2.2.1, Annex C.2.2.2 and C.2.3.1). The sink and ASN identify the CDC
 * (Annex C.1).
 */
static struct {
	struct k_spinlock lock;
	bool valid;
	uint32_t sink_long_rd_id;
	uint8_t application_sequence_number;
	uint16_t len;
	uint8_t content[DECT_CDD_CONTENT_HDR_LEN + DECT_CDD_DATA_ITEM_HDR_LEN +
			CONFIG_NET_L2_DECT_CDD_PROFILE_MAX_LEN];
} cdd_cdc;

static void cdd_cdc_store(const uint8_t *content, size_t len, uint32_t sink_long_rd_id,
			  uint8_t application_sequence_number)
{
	k_spinlock_key_t key;

	if (len > sizeof(cdd_cdc.content)) {
		LOG_WRN("CDC of %zu bytes not cached for children (max %zu)", len,
			sizeof(cdd_cdc.content));
		dect_net_l2_cdd_cdc_clear();
		return;
	}

	key = k_spin_lock(&cdd_cdc.lock);
	memcpy(cdd_cdc.content, content, len);
	cdd_cdc.len = (uint16_t)len;
	cdd_cdc.sink_long_rd_id = sink_long_rd_id;
	cdd_cdc.application_sequence_number = application_sequence_number;
	cdd_cdc.valid = true;
	k_spin_unlock(&cdd_cdc.lock, key);
}

void dect_net_l2_cdd_cdc_clear(void)
{
	k_spinlock_key_t key = k_spin_lock(&cdd_cdc.lock);

	cdd_cdc.valid = false;
	cdd_cdc.len = 0U;
	cdd_cdc.sink_long_rd_id = 0U;
	cdd_cdc.application_sequence_number = 0U;
	k_spin_unlock(&cdd_cdc.lock, key);
}

bool dect_net_l2_cdd_cdc_metadata_get(uint32_t *sink_long_rd_id,
				      uint8_t *application_sequence_number)
{
	k_spinlock_key_t key = k_spin_lock(&cdd_cdc.lock);
	bool valid = cdd_cdc.valid;

	if (sink_long_rd_id != NULL) {
		*sink_long_rd_id = valid ? cdd_cdc.sink_long_rd_id : 0U;
	}
	if (application_sequence_number != NULL) {
		*application_sequence_number = valid ? cdd_cdc.application_sequence_number : 0U;
	}
	k_spin_unlock(&cdd_cdc.lock, key);

	return valid;
}

int dect_net_l2_cdd_cdc_response_build(uint8_t *sdu_out, size_t sdu_out_max)
{
	k_spinlock_key_t key;
	int ret;

	if (sdu_out == NULL) {
		return -EINVAL;
	}

	key = k_spin_lock(&cdd_cdc.lock);
	ret = cdd_cdc.valid ?
		dect_net_l2_cvg_encode_sdu(DECT_CVG_EP_CDD_RESP, cdd_cdc.content, cdd_cdc.len,
					   sdu_out, sdu_out_max) :
		-ENOENT;
	k_spin_unlock(&cdd_cdc.lock, key);

	return ret;
}

int dect_net_l2_cdd_relay_handle_request(const uint8_t *req_sdu, size_t req_len,
					 uint8_t *resp_sdu_out, size_t resp_out_max)
{
	int ret;

	if (req_sdu == NULL || resp_sdu_out == NULL) {
		return -EINVAL;
	}

	ret = cdd_request_validate(req_sdu, req_len);
	if (ret < 0) {
		return ret;
	}

	return dect_net_l2_cdd_cdc_response_build(resp_sdu_out, resp_out_max);
}
#endif /* CONFIG_NET_L2_DECT_CDD_CLIENT */

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
uint8_t dect_net_l2_cdd_server_profile_asn_get(void)
{
	return cdd_server_profile_asn;
}
#endif

/* Sink and ASN of the last CDD Response applied without errors (0: none). */
static uint8_t cdd_client_applied_asn;
static uint32_t cdd_client_applied_sink;

int dect_net_l2_cdd_client_handle_response(struct net_if *dect_iface,
					   const uint8_t *sdu, size_t sdu_len)
{
	uint16_t ep;
	const uint8_t *payload;
	const uint8_t *profile_payload = NULL;
	size_t plen;
	size_t profile_len = 0U;
	size_t off = DECT_CDD_CONTENT_HDR_LEN;
	uint32_t sink_long_rd_id;
	uint8_t application_sequence_number;
	uint8_t item_count;
	struct dect_cdd_ipv6_profile profile;
	int ret;

	if (dect_iface == NULL || sdu == NULL) {
		return -EINVAL;
	}

	ret = dect_net_l2_cvg_decode_sdu(sdu, sdu_len, &ep, &payload, &plen);
	if (ret < 0) {
		return ret;
	}

	if (ep != DECT_CVG_EP_CDD_RESP) {
		return -EINVAL;
	}

	if (payload == NULL || plen < DECT_CDD_CONTENT_HDR_LEN) {
		return -EINVAL;
	}

	if (payload[0] != 0U) {
		return -EINVAL;
	}

	sink_long_rd_id = sys_get_be32(payload + 1U);
	if (sink_long_rd_id == 0U || sink_long_rd_id >= DECT_NET_L2_LONG_RD_ID_BACKEND) {
		return -EINVAL;
	}

	application_sequence_number = payload[5];
	item_count = payload[6];
	if (item_count == 0U) {
		return -EINVAL;
	}

	for (uint8_t i = 0U; i < item_count; i++) {
		uint16_t item_ep;
		size_t item_len;

		if (plen - off < DECT_CDD_DATA_ITEM_HDR_LEN) {
			return -EINVAL;
		}
		item_ep = sys_get_be16(payload + off);
		item_len = payload[off + 2U];
		off += DECT_CDD_DATA_ITEM_HDR_LEN;
		if (plen - off < item_len) {
			return -EINVAL;
		}
		/* Other data items, including the Nordic sink Long RD ID item, are skipped. */
		if (item_ep == DECT_CVG_EP_IPV6_HC) {
			if (profile_payload != NULL) {
				return -EINVAL;
			}
			profile_payload = payload + off;
			profile_len = item_len;
		}
		off += item_len;
	}
	if (off != plen || profile_payload == NULL) {
		return -EINVAL;
	}
	if (profile_len > CONFIG_NET_L2_DECT_CDD_PROFILE_MAX_LEN) {
		return -EMSGSIZE;
	}

	ret = dect_net_l2_cdd_profile_decode(profile_payload, profile_len, &profile);
	if (ret < 0) {
		LOG_WRN("CDD Response profile decode failed (%d)", ret);
		return ret;
	}
	profile.asn = application_sequence_number;
	profile.sink_long_rd_present = true;
	profile.sink_long_rd_id = sink_long_rd_id;

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	cdd_cdc_store(payload, plen, sink_long_rd_id, application_sequence_number);
#endif

	{
		struct dect_net_l2_context *ctx = net_if_l2_data(dect_iface);

		/* A CDC is identified by its sink and ASN, ETSI TS 103 636-5 V2.2.1 Annex C.1. */
		if (ctx != NULL && ctx->cvg_cdd_received && profile.asn != 0U &&
		    ctx->cvg_cdd_profile_asn == profile.asn &&
		    cdd_client_applied_asn == profile.asn &&
		    cdd_client_applied_sink == sink_long_rd_id) {
			LOG_DBG("CDD Response ASN %u unchanged, already applied", profile.asn);
			return 0;
		}
	}

	{
		struct dect_net_l2_context *ctx = net_if_l2_data(dect_iface);
		bool has_hc = profile_has_hc_contexts(&profile);

		if (IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC) && has_hc) {
			int hc_ret = dect_net_l2_cdd_apply_hc_contexts(dect_iface, &profile);

			if (hc_ret == 0) {
				profile.hc_contexts_applied = true;
				dect_net_l2_cvg_hc_ready_set(dect_iface, true);
			} else {
				dect_net_l2_cvg_hc_ready_set(dect_iface, false);
				LOG_WRN("CDD Response 6Lo context apply failed (%d)", hc_ret);
			}
		} else {
			/*
			 * No prefix carries Context Usage = 1 (ETSI TS 103 874-3 V1.2.1,
			 * Annex A.2 Table A-2), or local HC is disabled: keep TX on EP 0x8002.
			 */
			dect_net_l2_cdd_6lo_context_cache_clear(dect_iface);
			dect_net_l2_cvg_hc_ready_set(dect_iface, false);
			if (has_hc && !IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC)) {
				LOG_WRN("CDD Response advertises 6Lo contexts, but local HC is "
					"disabled; TX stays on EP 0x8002");
			}
		}

		if (ctx != NULL) {
			ctx->cvg_cdd_profile_asn = profile.asn;
			ctx->cvg_cdd_received = true;
			ctx->cvg_cdd_fallback = false;
		}
	}

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	{
		int addr_ret = dect_net_l2_cdd_client_apply_addressing_from_profile(dect_iface,
										     &profile);

		if (addr_ret < 0) {
			LOG_WRN("CDD Response addressing from profile failed (%d)", addr_ret);
			if (ret == 0) {
				ret = addr_ret;
			}
		}
	}
#else
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER)
	if (ret == 0) {
		dect_net_l2_cdd_client_parent_default_router_refresh(dect_iface);
	}
#endif
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS) && defined(CONFIG_DNS_RESOLVER)
	{
		int dns_ret = cdd_apply_dns_from_profile(dect_iface, &profile);

		if (ret == 0 && dns_ret < 0) {
			LOG_WRN("CDD Response DNS apply failed (%d)", dns_ret);
			ret = dns_ret;
		}
	}
#endif

	dect_net_l2_cdd_profile_log(&profile);
	cdd_client_applied_asn = (ret == 0) ? profile.asn : 0U;
	cdd_client_applied_sink = cdd_client_applied_asn != 0U ? sink_long_rd_id : 0U;

	return ret;
}

/** Test hook: build response SDU from an explicit profile (integration tests). */
int dect_net_l2_cdd_build_response_sdu_from_profile(const struct dect_cdd_ipv6_profile *profile,
						      uint8_t *sdu_out, size_t sdu_out_max)
{
	if (profile == NULL || sdu_out == NULL) {
		return -EINVAL;
	}

	return build_response_from_profile(profile, sdu_out, sdu_out_max);
}
