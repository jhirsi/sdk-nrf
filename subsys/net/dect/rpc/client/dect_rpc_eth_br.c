/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 *
 * DECT NR+ RPC client Ethernet Border Router / Sink:
 * - Monitors eth0 for a delegated /64 GUA prefix and upstream DNS servers.
 * - Pushes sink state to the RPC server with DECT_RPC_CMD_SINK_UPDATE.
 * - Installs the /96 connected route (SINK_ROUTE96) on client dect0.
 * - Runs IPv6 ND proxy on eth0 for DECT PTs and multi-hop descendants.
 */

#include "dect_rpc_ids.h"
#include "dect_rpc_common.h"
#include "dect_rpc_eth_br.h"

#include <nrf_rpc.h>
#include <nrf_rpc_cbor.h>
#include <nrf_rpc/nrf_rpc_serialize.h>

#include <string.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/icmp.h>
#include <zephyr/net/mld.h>

#if defined(CONFIG_DNS_RESOLVER)
#include <zephyr/net/dns_resolve.h>
#endif

#if defined(CONFIG_NET_PKT_FILTER_IPV6_HOOK)
#include <zephyr/net/net_pkt_filter.h>
#endif

#include "route_ipv6.h"
#include "ipv6.h"
#include "icmpv6.h"

LOG_MODULE_DECLARE(dect_rpc, CONFIG_NET_DECT_RPC_LOG_LEVEL);

#include "net_private.h"

#define BR_PREFIX64_LEN_BYTES 8U
#define BR_PREFIX96_LEN_BYTES 12U
#define BR_RS_RETRY_INTERVAL  K_SECONDS(5)
#define BR_RS_MAX_ATTEMPTS    6U

static struct net_if *eth_iface;
static struct net_if *dect_iface_cached;

static struct k_mutex br_state_lock;
static bool eth_prefix_valid;
static struct in6_addr eth_prefix64;
static struct net_route_entry *eth_upstream_route;

static bool dect_prefix96_valid;
static struct in6_addr dect_prefix96;

static uint8_t rs_attempts;

static void br_push_sink_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(br_push_sink_work, br_push_sink_work_fn);

static void br_rs_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(br_rs_work, br_rs_work_fn);

static void br_reinstall_eth_route_work_fn(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(br_reinstall_eth_route_work, br_reinstall_eth_route_work_fn);

static bool addr_is_global_unicast(const struct in6_addr *addr)
{
	if (addr == NULL) {
		return false;
	}
	if (net_ipv6_is_addr_unspecified((struct net_in6_addr *)addr) ||
	    net_ipv6_is_addr_loopback((struct net_in6_addr *)addr) ||
	    net_ipv6_is_addr_mcast((struct net_in6_addr *)addr) ||
	    net_ipv6_is_ll_addr((struct net_in6_addr *)addr) ||
	    net_ipv6_is_ula_addr((struct net_in6_addr *)addr)) {
		return false;
	}
	return true;
}

static void eth_upstream_route_install_locked(void)
{
	struct net_if_router *router;
	struct net_in6_addr router_addr;
	struct net_in6_addr pfx;

	if (eth_iface == NULL || !eth_prefix_valid) {
		return;
	}

	router = net_if_ipv6_router_find_default(eth_iface, NULL);
	if (router == NULL) {
		LOG_DBG("RPC BR: no default router on eth0 yet");
		return;
	}

	net_ipv6_addr_copy_raw(router_addr.s6_addr, router->address.in6_addr.s6_addr);
	memset(&pfx, 0, sizeof(pfx));
	memcpy(pfx.s6_addr, eth_prefix64.s6_addr, BR_PREFIX64_LEN_BYTES);

	if (eth_upstream_route != NULL) {
		(void)net_route_ipv6_del(eth_upstream_route);
		eth_upstream_route = NULL;
	}

	eth_upstream_route = net_route_ipv6_add(eth_iface, &pfx, 64U, &router_addr,
						NET_IPV6_ND_INFINITE_LIFETIME,
						NET_ROUTE_PREFERENCE_HIGH);
	if (eth_upstream_route == NULL) {
		LOG_WRN("RPC BR: failed to install upstream /64 route on eth0");
	}
}

static void eth_upstream_route_remove_locked(void)
{
	if (eth_upstream_route != NULL) {
		(void)net_route_ipv6_del(eth_upstream_route);
		eth_upstream_route = NULL;
	}
}

#if defined(CONFIG_DNS_RESOLVER)
static bool br_dns_addr_skip(const struct in6_addr *addr)
{
	if (net_ipv6_is_addr_mcast((struct net_in6_addr *)addr) ||
	    net_ipv6_is_addr_loopback((struct net_in6_addr *)addr) ||
	    net_ipv6_is_ll_addr((struct net_in6_addr *)addr)) {
		return true;
	}
	return false;
}

static bool br_dns_already(const struct in6_addr *addr, const struct in6_addr *list, size_t n)
{
	for (size_t i = 0U; i < n; i++) {
		if (memcmp(addr, &list[i], sizeof(*addr)) == 0) {
			return true;
		}
	}
	return false;
}

static void br_dns_collect_pass(struct dns_resolve_context *ctx,
				enum dns_server_source want_source, bool require_source,
				struct in6_addr *out, size_t *count, size_t max)
{
	for (int i = 0; i < DNS_RESOLVER_MAX_POLL && *count < max; i++) {
		struct net_sockaddr *sa = &ctx->servers[i].dns_server;

		if (sa->sa_family != NET_AF_INET6 || ctx->servers[i].is_mdns ||
		    ctx->servers[i].is_llmnr) {
			continue;
		}
		if (require_source && ctx->servers[i].source != want_source) {
			continue;
		}

		struct in6_addr a;

		memcpy(&a, &net_sin6(sa)->sin6_addr, sizeof(a));
		if (br_dns_addr_skip(&a) || br_dns_already(&a, out, *count)) {
			continue;
		}
		out[*count] = a;
		(*count)++;
	}
}

static size_t br_collect_dns_servers(struct in6_addr *out, size_t max)
{
	struct dns_resolve_context *ctx = dns_resolve_get_default();
	size_t count = 0U;

	if (ctx == NULL || out == NULL || max == 0U) {
		return 0U;
	}

	k_mutex_lock(&ctx->lock, K_FOREVER);
	br_dns_collect_pass(ctx, DNS_SOURCE_IPV6_RA, true, out, &count, max);
	if (count == 0U) {
		br_dns_collect_pass(ctx, DNS_SOURCE_IPV6_RA, false, out, &count, max);
	}
	k_mutex_unlock(&ctx->lock);
	return count;
}
#else
static size_t br_collect_dns_servers(struct in6_addr *out, size_t max)
{
	ARG_UNUSED(out);
	ARG_UNUSED(max);
	return 0U;
}
#endif /* CONFIG_DNS_RESOLVER */

static int br_send_sink_update(bool up, const struct in6_addr *prefix64,
			       const struct in6_addr *dns_addrs, size_t dns_count)
{
	struct nrf_rpc_cbor_ctx ctx;
	int32_t rsp_status = -EIO;
	size_t cbor_size;
	int rpc_err;

	if (!NRF_RPC_GROUP_STATUS(dect_rpc_group)) {
		return -ENOTCONN;
	}

	cbor_size = 8U + 2U + sizeof(struct in6_addr) + 4U +
		    dns_count * (2U + sizeof(struct in6_addr));

	NRF_RPC_CBOR_ALLOC(&dect_rpc_group, ctx, cbor_size);
	nrf_rpc_encode_bool(&ctx, up);
	nrf_rpc_encode_buffer(&ctx, prefix64, sizeof(struct in6_addr));
	nrf_rpc_encode_uint(&ctx, (uint32_t)dns_count);
	for (size_t i = 0U; i < dns_count; i++) {
		nrf_rpc_encode_buffer(&ctx, &dns_addrs[i], sizeof(struct in6_addr));
	}

	rpc_err = nrf_rpc_cbor_cmd(&dect_rpc_group, DECT_RPC_CMD_SINK_UPDATE, &ctx,
				   dect_rpc_decode_if_send_rsp, &rsp_status);
	if (rpc_err < 0) {
		return rpc_err;
	}
	return (int)rsp_status;
}

static void br_push_sink_work_fn(struct k_work *work)
{
	bool up;
	struct in6_addr pfx = { 0 };
	struct in6_addr dns[DECT_RPC_MAX_SINK_DNS];
	size_t dns_count = 0U;
	int ret;

	ARG_UNUSED(work);

	k_mutex_lock(&br_state_lock, K_FOREVER);
	up = eth_prefix_valid;
	if (up) {
		pfx = eth_prefix64;
	}
	k_mutex_unlock(&br_state_lock);

	if (up) {
		dns_count = br_collect_dns_servers(dns, ARRAY_SIZE(dns));
	}

	ret = br_send_sink_update(up, &pfx, dns, dns_count);
	if (ret < 0) {
		LOG_WRN("RPC BR: SINK_UPDATE(up=%d) failed (%d), retry in 3 s", up, ret);
		(void)k_work_reschedule(&br_push_sink_work, K_SECONDS(3));
	} else {
		LOG_INF("RPC BR: pushed SINK_UPDATE(up=%d, dns=%zu) to server", up, dns_count);
	}
}

static void br_rs_work_fn(struct k_work *work)
{
	bool have_prefix;

	ARG_UNUSED(work);

	if (eth_iface == NULL || !net_if_is_up(eth_iface)) {
		return;
	}

	k_mutex_lock(&br_state_lock, K_FOREVER);
	have_prefix = eth_prefix_valid;
	k_mutex_unlock(&br_state_lock);

	if (have_prefix) {
		rs_attempts = 0U;
		return;
	}

	if (rs_attempts < BR_RS_MAX_ATTEMPTS) {
		rs_attempts++;
		LOG_INF("RPC BR: sending RS on eth0 (attempt %u/%u)", rs_attempts,
			BR_RS_MAX_ATTEMPTS);
		net_if_start_rs(eth_iface);
		(void)k_work_reschedule(&br_rs_work, BR_RS_RETRY_INTERVAL);
	}
}

static void br_reinstall_eth_route_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	k_mutex_lock(&br_state_lock, K_FOREVER);
	eth_upstream_route_install_locked();
	k_mutex_unlock(&br_state_lock);
}

/* SINK_ROUTE96 on client dect0 */
static void dect_route96_remove(struct net_if *dect_iface, const struct in6_addr *pfx96)
{
	struct net_in6_addr p96 = { 0 };
	struct net_route_entry *re;

	if (dect_iface == NULL || pfx96 == NULL) {
		return;
	}

	memcpy(p96.s6_addr, pfx96->s6_addr, BR_PREFIX96_LEN_BYTES);
	re = net_route_ipv6_lookup(dect_iface, &p96);
	if (re != NULL) {
		(void)net_route_ipv6_del(re);
	}
	(void)net_ipv6_nbr_rm(dect_iface, &p96);
}

static void dect_route96_add(struct net_if *dect_iface, const struct in6_addr *pfx96)
{
	struct net_in6_addr p96 = { 0 };
	struct net_route_entry *re;

	if (dect_iface == NULL || pfx96 == NULL) {
		return;
	}

	memcpy(p96.s6_addr, pfx96->s6_addr, BR_PREFIX96_LEN_BYTES);
	if (!net_ipv6_nbr_add(dect_iface, &p96, net_if_get_link_addr(dect_iface), false,
			      NET_IPV6_NBR_STATE_STATIC)) {
		LOG_WRN("RPC BR: failed to add /96 nbr on dect0");
		return;
	}

	re = net_route_ipv6_add(dect_iface, &p96, 96U, &p96, NET_IPV6_ND_INFINITE_LIFETIME,
				NET_ROUTE_PREFERENCE_HIGH);
	if (re == NULL) {
		LOG_WRN("RPC BR: failed to add /96 route on dect0");
		(void)net_ipv6_nbr_rm(dect_iface, &p96);
		return;
	}

	LOG_INF("RPC BR: installed /96 connected route on client dect0 (%s/96)",
		net_sprint_ipv6_addr(&p96));
}

static void br_nd_desc_flush(void);

void dect_rpc_eth_br_dect_prefix_sync(struct net_if *dect_iface,
				      const struct in6_addr *gua_prefix96, bool present)
{
	bool flush_nd = false;

	k_mutex_lock(&br_state_lock, K_FOREVER);
	dect_iface_cached = dect_iface;

	if (present && gua_prefix96 != NULL) {
		struct in6_addr norm = { 0 };

		memcpy(norm.s6_addr, gua_prefix96->s6_addr, BR_PREFIX96_LEN_BYTES);
		if (dect_prefix96_valid &&
		    memcmp(&dect_prefix96, &norm, BR_PREFIX96_LEN_BYTES) == 0) {
			k_mutex_unlock(&br_state_lock);
			return;
		}
		if (dect_prefix96_valid) {
			dect_route96_remove(dect_iface, &dect_prefix96);
			flush_nd = true;
		}
		dect_prefix96 = norm;
		dect_prefix96_valid = true;
		dect_route96_add(dect_iface, &dect_prefix96);
	} else if (dect_prefix96_valid) {
		dect_route96_remove(dect_iface, &dect_prefix96);
		memset(&dect_prefix96, 0, sizeof(dect_prefix96));
		dect_prefix96_valid = false;
		flush_nd = true;
	}

	k_mutex_unlock(&br_state_lock);

	if (flush_nd) {
		br_nd_desc_flush();
	}
}

#if defined(CONFIG_DECT_NR_RPC_CLIENT_ETH_BR_ND_PROXY)
#define ICMPV6_NS_TYPE 135U
#define ND_PROXY_NA_QUEUE_DEPTH 8

struct br_nd_desc {
	bool in_use;
	bool published;
	struct in6_addr addr;
	int64_t last_seen_ms;
};

static struct br_nd_desc br_nd_descs[CONFIG_DECT_NR_RPC_CLIENT_ETH_BR_DESCENDANT_COUNT];
static struct k_spinlock br_nd_desc_lock;

static void br_nd_desc_work_fn(struct k_work *work);
static K_WORK_DEFINE(br_nd_desc_work, br_nd_desc_work_fn);

struct br_na_req {
	bool in_use;
	struct net_if *iface;
	struct net_in6_addr tgt;
	struct net_in6_addr na_dst;
};

static struct br_na_req br_na_queue[ND_PROXY_NA_QUEUE_DEPTH];
static struct k_spinlock br_na_lock;

static void br_na_work_fn(struct k_work *work);
static K_WORK_DEFINE(br_na_work, br_na_work_fn);

static struct net_icmp_ctx br_ns_ctx;

static bool addr_matches_dect_prefix96(const struct net_in6_addr *addr)
{
	bool match = false;

	if (addr == NULL) {
		return false;
	}

	k_mutex_lock(&br_state_lock, K_FOREVER);
	if (dect_prefix96_valid &&
	    memcmp(addr->s6_addr, dect_prefix96.s6_addr, BR_PREFIX96_LEN_BYTES) == 0) {
		match = true;
	}
	k_mutex_unlock(&br_state_lock);

	return match;
}

static bool addr_is_dect_proxy_target(const struct net_in6_addr *tgt)
{
	if (!addr_matches_dect_prefix96(tgt)) {
		return false;
	}
	if (eth_iface != NULL &&
	    net_if_ipv6_addr_lookup_by_iface(eth_iface, (struct in6_addr *)tgt) != NULL) {
		return false;
	}
	return true;
}

static void br_nd_desc_flush(void)
{
	for (size_t i = 0U; i < ARRAY_SIZE(br_nd_descs); i++) {
		struct in6_addr addr;
		bool was_published = false;
		k_spinlock_key_t key = k_spin_lock(&br_nd_desc_lock);

		if (br_nd_descs[i].in_use) {
			addr = br_nd_descs[i].addr;
			was_published = br_nd_descs[i].published;
			memset(&br_nd_descs[i], 0, sizeof(br_nd_descs[i]));
		}
		k_spin_unlock(&br_nd_desc_lock, key);

		if (was_published && eth_iface != NULL) {
			struct net_in6_addr sn_mcast;

			net_ipv6_addr_create_solicited_node((struct net_in6_addr *)&addr,
							    &sn_mcast);
			(void)net_ipv6_mld_leave(eth_iface, &sn_mcast);
		}
	}
}

static void br_nd_desc_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	if (eth_iface == NULL || !net_if_is_up(eth_iface)) {
		return;
	}

	for (size_t i = 0U; i < ARRAY_SIZE(br_nd_descs); i++) {
		struct in6_addr addr;
		bool need_publish = false;
		k_spinlock_key_t key = k_spin_lock(&br_nd_desc_lock);

		if (br_nd_descs[i].in_use && !br_nd_descs[i].published) {
			addr = br_nd_descs[i].addr;
			br_nd_descs[i].published = true;
			need_publish = true;
		}
		k_spin_unlock(&br_nd_desc_lock, key);

		if (need_publish) {
			struct net_in6_addr sn_mcast;
			struct net_in6_addr allnodes;

			/* RFC 4861: join solicited-node multicast + unsolicited NA (7.2.6). */
			net_ipv6_addr_create_solicited_node((struct net_in6_addr *)&addr,
							    &sn_mcast);
			(void)net_ipv6_mld_join(eth_iface, &sn_mcast);

			net_ipv6_addr_create_ll_allnodes_mcast(&allnodes);
			(void)net_ipv6_send_na(eth_iface, (struct net_in6_addr *)&addr,
					       &allnodes, (struct net_in6_addr *)&addr,
					       NET_ICMPV6_NA_FLAG_OVERRIDE);
			LOG_INF("RPC BR: ND proxy published DECT descendant %s on eth0",
				net_sprint_ipv6_addr(&addr));
		}
	}
}

void dect_rpc_eth_br_learn_descendant(struct net_if *dect_iface, struct net_pkt *pkt)
{
	uint8_t ipv6_hdr_prefix[24];
	struct net_in6_addr src;
	int64_t now;
	bool need_work = false;
	k_spinlock_key_t key;
	struct br_nd_desc *slot = NULL;

	if (pkt == NULL || net_pkt_get_len(pkt) < NET_IPV6H_LEN) {
		return;
	}

	net_pkt_cursor_init(pkt);
	if (net_pkt_read(pkt, ipv6_hdr_prefix, sizeof(ipv6_hdr_prefix)) < 0) {
		net_pkt_cursor_init(pkt);
		return;
	}
	net_pkt_cursor_init(pkt);
	memcpy(src.s6_addr, ipv6_hdr_prefix + 8U, sizeof(src.s6_addr));

	if (!addr_matches_dect_prefix96(&src)) {
		return;
	}
	if (dect_iface != NULL &&
	    net_if_ipv6_addr_lookup_by_iface(dect_iface, (struct in6_addr *)&src) != NULL) {
		return;
	}

	now = k_uptime_get();
	key = k_spin_lock(&br_nd_desc_lock);
	for (size_t i = 0U; i < ARRAY_SIZE(br_nd_descs); i++) {
		if (br_nd_descs[i].in_use &&
		    memcmp(&br_nd_descs[i].addr, &src, sizeof(src)) == 0) {
			br_nd_descs[i].last_seen_ms = now;
			k_spin_unlock(&br_nd_desc_lock, key);
			return;
		}
		if (!br_nd_descs[i].in_use && slot == NULL) {
			slot = &br_nd_descs[i];
		}
	}

	if (slot == NULL) {
		/* Evict oldest entry. */
		slot = &br_nd_descs[0];
		for (size_t i = 1U; i < ARRAY_SIZE(br_nd_descs); i++) {
			if (br_nd_descs[i].last_seen_ms < slot->last_seen_ms) {
				slot = &br_nd_descs[i];
			}
		}
	}

	slot->in_use = true;
	slot->published = false;
	memcpy(&slot->addr, &src, sizeof(slot->addr));
	slot->last_seen_ms = now;
	need_work = true;
	k_spin_unlock(&br_nd_desc_lock, key);

	if (need_work) {
		(void)k_work_submit(&br_nd_desc_work);
	}
}

static void br_na_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	for (;;) {
		struct net_if *iface = NULL;
		struct net_in6_addr tgt;
		struct net_in6_addr na_dst;
		bool found = false;
		k_spinlock_key_t key = k_spin_lock(&br_na_lock);

		for (size_t i = 0U; i < ARRAY_SIZE(br_na_queue); i++) {
			if (br_na_queue[i].in_use) {
				iface = br_na_queue[i].iface;
				tgt = br_na_queue[i].tgt;
				na_dst = br_na_queue[i].na_dst;
				br_na_queue[i].in_use = false;
				found = true;
				break;
			}
		}
		k_spin_unlock(&br_na_lock, key);

		if (!found) {
			return;
		}

		if (iface != NULL && net_if_is_up(iface)) {
			uint8_t flags = NET_ICMPV6_NA_FLAG_OVERRIDE;

			if (!net_ipv6_is_addr_mcast(&na_dst)) {
				flags |= NET_ICMPV6_NA_FLAG_SOLICITED;
			}
			/* RFC 4861 7.2.4: solicited NA with eth0 link-layer address. */
			(void)net_ipv6_send_na(iface, &tgt, &na_dst, &tgt, flags);
		}
	}
}

static bool br_nd_proxy_schedule_na(struct net_if *rx, const struct net_in6_addr *tgt,
				    const uint8_t ns_src[16])
{
	struct net_in6_addr na_dst;
	k_spinlock_key_t key;
	bool queued = false;

	memcpy(na_dst.s6_addr, ns_src, sizeof(na_dst.s6_addr));
	if (net_ipv6_is_addr_unspecified(&na_dst)) {
		net_ipv6_addr_create_ll_allnodes_mcast(&na_dst);
	}

	key = k_spin_lock(&br_na_lock);
	for (size_t i = 0U; i < ARRAY_SIZE(br_na_queue); i++) {
		if (!br_na_queue[i].in_use) {
			br_na_queue[i].in_use = true;
			br_na_queue[i].iface = rx;
			br_na_queue[i].tgt = *tgt;
			br_na_queue[i].na_dst = na_dst;
			queued = true;
			break;
		}
	}
	k_spin_unlock(&br_na_lock, key);

	if (queued) {
		(void)k_work_submit(&br_na_work);
	}
	return queued;
}

static enum net_verdict br_nd_proxy_ns_handler(struct net_icmp_ctx *icmp_ctx,
					       struct net_pkt *pkt,
					       struct net_icmp_ip_hdr *ip_hdr,
					       struct net_icmp_hdr *icmp_hdr,
					       void *user_data)
{
	struct net_if *rx;
	struct net_pkt_cursor saved;
	uint8_t reserved[4];
	struct net_in6_addr tgt;

	ARG_UNUSED(icmp_ctx);
	ARG_UNUSED(icmp_hdr);
	ARG_UNUSED(user_data);

	rx = net_pkt_iface(pkt);
	if (rx == NULL || rx != eth_iface || ip_hdr == NULL || ip_hdr->family != NET_AF_INET6) {
		return NET_CONTINUE;
	}

	net_pkt_cursor_backup(pkt, &saved);
	if (net_pkt_read(pkt, reserved, sizeof(reserved)) < 0 ||
	    net_pkt_read(pkt, tgt.s6_addr, sizeof(tgt.s6_addr)) < 0) {
		net_pkt_cursor_restore(pkt, &saved);
		return NET_CONTINUE;
	}
	net_pkt_cursor_restore(pkt, &saved);

	if (!addr_is_dect_proxy_target(&tgt)) {
		return NET_CONTINUE;
	}

	(void)br_nd_proxy_schedule_na(rx, &tgt, ip_hdr->ipv6->src);
	return NET_OK;
}

#if defined(CONFIG_NET_PKT_FILTER_IPV6_HOOK)
static bool br_unicast_ns_npf_test(struct npf_test *test, struct net_pkt *pkt)
{
	struct net_if *rx = net_pkt_iface(pkt);
	struct net_pkt_cursor saved;
	struct net_ipv6_hdr hdr;
	struct net_icmp_hdr icmp;
	uint8_t reserved[4];
	struct net_in6_addr tgt;

	ARG_UNUSED(test);

	if (rx == NULL || rx != eth_iface || net_pkt_get_len(pkt) < NET_IPV6H_LEN + 24U) {
		return false;
	}

	net_pkt_cursor_backup(pkt, &saved);
	net_pkt_cursor_init(pkt);
	if (net_pkt_read(pkt, &hdr, sizeof(hdr)) < 0 ||
	    hdr.nexthdr != NET_IPPROTO_ICMPV6 ||
	    net_pkt_read(pkt, &icmp, sizeof(icmp)) < 0 ||
	    icmp.type != ICMPV6_NS_TYPE ||
	    net_pkt_read(pkt, reserved, sizeof(reserved)) < 0 ||
	    net_pkt_read(pkt, tgt.s6_addr, sizeof(tgt.s6_addr)) < 0) {
		net_pkt_cursor_restore(pkt, &saved);
		return false;
	}
	net_pkt_cursor_restore(pkt, &saved);

	if (!addr_is_dect_proxy_target(&tgt)) {
		return false;
	}

	return br_nd_proxy_schedule_na(rx, &tgt, hdr.src);
}

static struct npf_test br_unicast_ns_npf_test_inst = {
	.fn = br_unicast_ns_npf_test,
};

static struct npf_rule br_unicast_ns_intercept = {
	.result = NET_DROP,
	.nb_tests = 1,
	.tests = { &br_unicast_ns_npf_test_inst },
};
#endif /* CONFIG_NET_PKT_FILTER_IPV6_HOOK */
#else
static void br_nd_desc_flush(void)
{
}

void dect_rpc_eth_br_learn_descendant(struct net_if *dect_iface, struct net_pkt *pkt)
{
	ARG_UNUSED(dect_iface);
	ARG_UNUSED(pkt);
}
#endif /* CONFIG_DECT_NR_RPC_CLIENT_ETH_BR_ND_PROXY */

/* net_mgmt event callbacks for eth0 */
static struct net_mgmt_event_callback br_if_cb;
static struct net_mgmt_event_callback br_ipv6_cb;
#if defined(CONFIG_DNS_RESOLVER)
static struct net_mgmt_event_callback br_dns_cb;
#endif

static void br_set_eth_prefix(const struct in6_addr *addr)
{
	struct in6_addr p64 = { 0 };
	bool changed = false;

	memcpy(p64.s6_addr, addr->s6_addr, BR_PREFIX64_LEN_BYTES);

	k_mutex_lock(&br_state_lock, K_FOREVER);
	if (!eth_prefix_valid || memcmp(&eth_prefix64, &p64, BR_PREFIX64_LEN_BYTES) != 0) {
		eth_prefix64 = p64;
		eth_prefix_valid = true;
		changed = true;
	}
	eth_upstream_route_install_locked();
	k_mutex_unlock(&br_state_lock);

	if (changed) {
		(void)k_work_cancel_delayable(&br_rs_work);
		rs_attempts = 0U;
		LOG_INF("RPC BR: learned eth0 GUA /64 prefix %s/64",
			net_sprint_ipv6_addr(&p64));
		(void)k_work_reschedule(&br_push_sink_work, K_MSEC(100));
	}
}

static void br_clear_eth_prefix(void)
{
	bool changed = false;

	k_mutex_lock(&br_state_lock, K_FOREVER);
	if (eth_prefix_valid) {
		eth_prefix_valid = false;
		memset(&eth_prefix64, 0, sizeof(eth_prefix64));
		changed = true;
	}
	eth_upstream_route_remove_locked();
	k_mutex_unlock(&br_state_lock);

	if (changed) {
		LOG_INF("RPC BR: cleared eth0 GUA /64 prefix");
		(void)k_work_reschedule(&br_push_sink_work, K_NO_WAIT);
	}
}

static void br_if_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
				struct net_if *iface)
{
	ARG_UNUSED(cb);

	if (iface != eth_iface) {
		return;
	}

	if (event == NET_EVENT_IF_UP) {
		rs_attempts = 0U;
		(void)k_work_reschedule(&br_rs_work, K_MSEC(500));
	} else if (event == NET_EVENT_IF_DOWN) {
		(void)k_work_cancel_delayable(&br_rs_work);
		br_clear_eth_prefix();
	}
}

static void br_ipv6_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
				  struct net_if *iface)
{
	if (iface != eth_iface) {
		return;
	}

	switch (event) {
	case NET_EVENT_IPV6_PREFIX_ADD: {
		const struct net_event_ipv6_prefix *evt = cb->info;

		if (evt != NULL && evt->len == 64U &&
		    addr_is_global_unicast((const struct in6_addr *)&evt->addr)) {
			br_set_eth_prefix((const struct in6_addr *)&evt->addr);
		}
		break;
	}
	case NET_EVENT_IPV6_ADDR_ADD: {
		const struct net_event_ipv6_addr *evt = cb->info;

		if (evt != NULL && addr_is_global_unicast((const struct in6_addr *)&evt->addr)) {
			br_set_eth_prefix((const struct in6_addr *)&evt->addr);
		}
		break;
	}
	case NET_EVENT_IPV6_PREFIX_DEL:
	case NET_EVENT_IPV6_ADDR_DEL: {
		const struct in6_addr *addr = cb->info;

		if (addr != NULL && eth_prefix_valid &&
		    memcmp(addr->s6_addr, eth_prefix64.s6_addr, BR_PREFIX64_LEN_BYTES) == 0) {
			br_clear_eth_prefix();
		}
		break;
	}
	case NET_EVENT_IPV6_ROUTER_ADD:
		(void)k_work_reschedule(&br_reinstall_eth_route_work, K_NO_WAIT);
		break;
	case NET_EVENT_IPV6_NBR_DEL:
		(void)k_work_reschedule(&br_reinstall_eth_route_work, K_MSEC(100));
		break;
	default:
		break;
	}
}

#if defined(CONFIG_DNS_RESOLVER)
static void br_dns_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
				 struct net_if *iface)
{
	bool up;

	ARG_UNUSED(cb);
	ARG_UNUSED(event);
	ARG_UNUSED(iface);

	k_mutex_lock(&br_state_lock, K_FOREVER);
	up = eth_prefix_valid;
	k_mutex_unlock(&br_state_lock);

	if (up) {
		(void)k_work_reschedule(&br_push_sink_work, K_MSEC(200));
	}
}
#endif

static void br_scan_existing_eth_prefix(void)
{
	struct net_if_ipv6 *ipv6;

	if (eth_iface == NULL || net_if_config_ipv6_get(eth_iface, &ipv6) < 0 || ipv6 == NULL) {
		return;
	}

	for (int i = 0; i < NET_IF_MAX_IPV6_PREFIX; i++) {
		if (ipv6->prefix[i].is_used && ipv6->prefix[i].len == 64U &&
		    addr_is_global_unicast((const struct in6_addr *)&ipv6->prefix[i].prefix)) {
			br_set_eth_prefix((const struct in6_addr *)&ipv6->prefix[i].prefix);
			return;
		}
	}

	for (int i = 0; i < NET_IF_MAX_IPV6_ADDR; i++) {
		if (ipv6->unicast[i].is_used &&
		    addr_is_global_unicast(
			    (const struct in6_addr *)&ipv6->unicast[i].address.in6_addr)) {
			br_set_eth_prefix(
				(const struct in6_addr *)&ipv6->unicast[i].address.in6_addr);
			return;
		}
	}
}

void dect_rpc_eth_br_rpc_ready(void)
{
	bool up;

	br_scan_existing_eth_prefix();

	k_mutex_lock(&br_state_lock, K_FOREVER);
	up = eth_prefix_valid;
	k_mutex_unlock(&br_state_lock);

	if (up) {
		(void)k_work_reschedule(&br_push_sink_work, K_MSEC(200));
	}
}

static int dect_rpc_eth_br_init(void)
{
	k_mutex_init(&br_state_lock);

	eth_iface = net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET));
	if (eth_iface == NULL) {
		LOG_ERR("RPC BR: no Ethernet interface found");
		return -ENOENT;
	}

	net_mgmt_init_event_callback(&br_if_cb, br_if_event_handler,
				     NET_EVENT_IF_UP | NET_EVENT_IF_DOWN);
	net_mgmt_add_event_callback(&br_if_cb);

	net_mgmt_init_event_callback(&br_ipv6_cb, br_ipv6_event_handler,
				     NET_EVENT_IPV6_PREFIX_ADD | NET_EVENT_IPV6_PREFIX_DEL |
				     NET_EVENT_IPV6_ADDR_ADD | NET_EVENT_IPV6_ADDR_DEL |
				     NET_EVENT_IPV6_ROUTER_ADD | NET_EVENT_IPV6_NBR_DEL);
	net_mgmt_add_event_callback(&br_ipv6_cb);

#if defined(CONFIG_DNS_RESOLVER)
	net_mgmt_init_event_callback(&br_dns_cb, br_dns_event_handler,
				     NET_EVENT_DNS_SERVER_ADD | NET_EVENT_DNS_SERVER_DEL);
	net_mgmt_add_event_callback(&br_dns_cb);
#endif

#if defined(CONFIG_DECT_NR_RPC_CLIENT_ETH_BR_ND_PROXY)
	(void)net_icmp_init_ctx(&br_ns_ctx, NET_AF_INET6, ICMPV6_NS_TYPE, 0,
				br_nd_proxy_ns_handler);
#if defined(CONFIG_NET_PKT_FILTER_IPV6_HOOK)
	npf_insert_ipv6_recv_rule(&br_unicast_ns_intercept);
	npf_append_ipv6_recv_rule(&npf_default_ok);
#endif
#endif

	br_scan_existing_eth_prefix();

	if (net_if_is_up(eth_iface)) {
		(void)k_work_reschedule(&br_rs_work, K_MSEC(500));
	}

	LOG_INF("RPC BR: initialized on eth0 (%p)", eth_iface);
	return 0;
}

SYS_INIT(dect_rpc_eth_br_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
