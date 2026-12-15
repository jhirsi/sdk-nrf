/*
 * Copyright (c) 2025 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <zephyr/init.h>

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT)
#include <zephyr/net/ethernet.h>
#endif
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT) && defined(CONFIG_NET_IPV6_MLD)
#include <zephyr/net/mld.h>
#endif
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS)
#include <zephyr/net/icmp.h>
#endif
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS_UNICAST_INTERCEPT)
#include <zephyr/net/net_pkt_filter.h>
#endif

#include "ipv6.h"
#include "nbr.h"
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96)
#include "route_ipv6.h"
#endif

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS)
#define ICMPV6_NS_TYPE 135
#endif

#include <net/dect/dect_net_l2.h>
#include <net/dect/dect_net_l2_mgmt.h>
#include <net/dect/dect_utils.h>

#include "dect_net_l2_cdd.h"
#include "dect_net_l2_internal.h"
#include "dect_net_l2_ipv6.h"
#include "dect_net_l2_sink.h"

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(net_l2_dect, CONFIG_NET_L2_DECT_LOG_LEVEL);

#include "net_private.h"

#define IPV6_LINK_LOCAL_PREFIX_BE32  0xfe800000

/** On-link ULA on DECT: common /64 from Kconfig + 32-bit peer RD id (bits 64–95), /96. */
#define DECT_L2_ULA_DECT_ONLINK_PLEN_BITS 96

/** On-DECT delegated /64 prefix length in struct dect_net_ipv6_prefix_config::prefix (bytes). */
#define DECT_IPV6_PREFIX_LEN_64_BYTES 8
/** On-DECT /96-style prefix length (delegated /64 + 32-bit sink scope) in bytes. */
#define DECT_IPV6_PREFIX_LEN_96_BYTES 12
/** Last bytes of a 128-bit address after the /96 prefix (IID fragment from link-local). */
#define DECT_IPV6_IID_TAIL_BYTES (NET_IPV6_ADDR_SIZE - DECT_IPV6_PREFIX_LEN_96_BYTES)

#if defined(CONFIG_NET_L2_DECT_ULA)
static void dect_net_l2_ipv6_ula_remove(struct net_if *iface, struct dect_net_l2_context *ctx)
{
	if (!ctx->ula_ipv6_configured) {
		return;
	}

	(void)net_if_ipv6_addr_rm(iface, &ctx->ula_ipv6_addr);
	if (ctx->ula_iface_plen_bits > 0U) {
		(void)net_if_ipv6_prefix_rm(
			iface, &ctx->ula_iface_prefix, ctx->ula_iface_plen_bits);
	}
	ctx->ula_ipv6_configured = false;
	ctx->ula_iface_plen_bits = 0U;
	memset(&ctx->ula_ipv6_addr, 0, sizeof(ctx->ula_ipv6_addr));
	memset(&ctx->ula_iface_prefix, 0, sizeof(ctx->ula_iface_prefix));
}
#endif

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96)
static void dect_net_l2_ipv6_sink_route96_normalize(const struct dect_net_ipv6_prefix_config *cfg,
						    struct net_in6_addr *out)
{
	memcpy(out->s6_addr, cfg->prefix.s6_addr, DECT_IPV6_PREFIX_LEN_96_BYTES);
	memset(out->s6_addr + DECT_IPV6_PREFIX_LEN_96_BYTES, 0, DECT_IPV6_IID_TAIL_BYTES);
}

static void dect_net_l2_ipv6_sink_route96_remove(struct net_if *dect_iface,
						 const struct dect_net_ipv6_prefix_config *cfg)
{
	struct net_in6_addr p96;
	struct net_route_entry *re;

	if (cfg->prefix_len != DECT_IPV6_PREFIX_LEN_96_BYTES) {
		return;
	}

	dect_net_l2_ipv6_sink_route96_normalize(cfg, &p96);

	re = net_route_ipv6_lookup(dect_iface, &p96);
	if (re != NULL) {
		(void)net_route_ipv6_del(re);
	}

	(void)net_ipv6_nbr_rm(dect_iface, &p96);
}

static void dect_net_l2_ipv6_sink_route96_add(struct net_if *dect_iface,
					      const struct dect_net_ipv6_prefix_config *cfg)
{
	struct net_in6_addr p96;
	struct net_route_entry *re;

	if (cfg->prefix_len != DECT_IPV6_PREFIX_LEN_96_BYTES) {
		return;
	}

	dect_net_l2_ipv6_sink_route96_normalize(cfg, &p96);

	if (!net_ipv6_nbr_add(dect_iface, &p96, net_if_get_link_addr(dect_iface), false,
			      NET_IPV6_NBR_STATE_REACHABLE)) {
		LOG_ERR("(%s): cannot add nbr for %s (/96 sink route nexthop)",
			__func__, net_sprint_ipv6_addr(&p96));
		return;
	}

	/*
	 * nexthop == p96 on purpose (standard Zephyr "connected route" idiom, cf.
	 * add_route() in ipv6.c): only wins longest-prefix-match onto DECT. The
	 * resolved lladdr is never used to reach a PT - dect_net_l2_send() always
	 * re-derives the real target long RD ID from the packet's IPv6 dst addr.
	 */
	re = net_route_ipv6_add(dect_iface, &p96, 96, &p96, NET_IPV6_ND_INFINITE_LIFETIME,
		NET_ROUTE_PREFERENCE_HIGH);
	if (re == NULL) {
		LOG_ERR("(%s): failed to add /96 route for %s/96",
			__func__, net_sprint_ipv6_addr(&p96));
		(void)net_ipv6_nbr_rm(dect_iface, &p96);
		return;
	}

	LOG_INF("(%s): /96 route %s/96 on iface %p",
		__func__, net_sprint_ipv6_addr(&p96), dect_iface);
}
#endif /* CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96 */

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT)
static struct net_if *dect_net_l2_ipv6_eth_iface_first(void)
{
	return net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET));
}

/* 32-bit uptime (ms) of the last ND proxy frame sent on the Ethernet uplink. */
static atomic_t dect_eth_nd_proxy_last_tx_ms;

static void dect_eth_nd_proxy_tx_mark(void)
{
	(void)atomic_set(&dect_eth_nd_proxy_last_tx_ms, (atomic_val_t)k_uptime_get_32());
}

/* Time left before the next ND proxy Ethernet send is allowed (TX pacing). */
static k_timeout_t dect_eth_nd_proxy_tx_holdoff(void)
{
	uint32_t elapsed = k_uptime_get_32() - (uint32_t)atomic_get(&dect_eth_nd_proxy_last_tx_ms);

	if (elapsed >= CONFIG_NET_L2_DECT_BR_IPV6_ETH_TX_PACING_MS) {
		return K_NO_WAIT;
	}

	return K_MSEC(CONFIG_NET_L2_DECT_BR_IPV6_ETH_TX_PACING_MS - elapsed);
}

/*
 * Initial PT publish on Ethernet, one frame per work run so register() never sleeps in the
 * caller context: RFC 4861 7.2.3 NS prime, 7.2.4 unicast NA, 7.2.6 multicast NA.
 */
enum dect_eth_nd_proxy_publish_step {
	DECT_ETH_ND_PROXY_PUBLISH_NS_PRIME,
	DECT_ETH_ND_PROXY_PUBLISH_NA_UNICAST,
	DECT_ETH_ND_PROXY_PUBLISH_NA_UNSOLICITED,
	DECT_ETH_ND_PROXY_PUBLISH_STEP_COUNT,
};

struct dect_eth_nd_proxy_publish {
	bool in_use;
	uint8_t next_step;
	struct net_in6_addr addr;
};

static struct dect_eth_nd_proxy_publish
	dect_eth_nd_proxy_publish_queue[CONFIG_DECT_CLUSTER_MAX_CHILD_ASSOCIATION_COUNT];
static struct k_spinlock dect_eth_nd_proxy_publish_lock;

static void dect_eth_nd_proxy_publish_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(dect_eth_nd_proxy_publish_dwork,
			       dect_eth_nd_proxy_publish_work_handler);

/* Returns false when the step is disabled in Kconfig and nothing was sent. */
static bool dect_eth_nd_proxy_publish_step_send(const struct net_in6_addr *addr, uint8_t step)
{
	const struct in6_addr *pt = (const struct in6_addr *)addr;

	ARG_UNUSED(pt);

	switch (step) {
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS_PRIME)
	case DECT_ETH_ND_PROXY_PUBLISH_NS_PRIME:
		dect_net_l2_sink_eth_pt_nd_proxy_ns_prime(pt, "initial");
		return true;
#endif
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NA_UNICAST_REFRESH)
	case DECT_ETH_ND_PROXY_PUBLISH_NA_UNICAST:
		dect_net_l2_sink_eth_pt_nd_proxy_na_unicast(pt, "initial");
		return true;
#endif
#if defined(CONFIG_NET_L2_DECT_BR_UNSOLICITED_NA)
	case DECT_ETH_ND_PROXY_PUBLISH_NA_UNSOLICITED:
		dect_net_l2_sink_eth_unsol_na_pt_nd_proxy(pt);
		return true;
#endif
	default:
		return false;
	}
}

/* Take the next step of the first pending address; the entry is freed after its last step. */
static bool dect_eth_nd_proxy_publish_next(struct net_in6_addr *addr_out, uint8_t *step_out,
					   bool *more_out)
{
	k_spinlock_key_t key;
	bool found = false;

	*more_out = false;

	key = k_spin_lock(&dect_eth_nd_proxy_publish_lock);
	ARRAY_FOR_EACH_PTR(dect_eth_nd_proxy_publish_queue, e) {
		if (!e->in_use) {
			continue;
		}
		if (found) {
			*more_out = true;
			break;
		}
		*addr_out = e->addr;
		*step_out = e->next_step++;
		e->in_use = e->next_step < DECT_ETH_ND_PROXY_PUBLISH_STEP_COUNT;
		*more_out = e->in_use;
		found = true;
		if (*more_out) {
			break;
		}
	}
	k_spin_unlock(&dect_eth_nd_proxy_publish_lock, key);

	return found;
}

static void dect_eth_nd_proxy_publish_work_handler(struct k_work *work)
{
	k_timeout_t holdoff = dect_eth_nd_proxy_tx_holdoff();
	struct net_in6_addr addr;
	uint8_t step = 0U;
	bool more = false;

	ARG_UNUSED(work);

	if (!K_TIMEOUT_EQ(holdoff, K_NO_WAIT)) {
		(void)k_work_reschedule(&dect_eth_nd_proxy_publish_dwork, holdoff);
		return;
	}

	while (dect_eth_nd_proxy_publish_next(&addr, &step, &more)) {
		if (dect_eth_nd_proxy_publish_step_send(&addr, step)) {
			dect_eth_nd_proxy_tx_mark();
			break;
		}
	}

	if (more) {
		(void)k_work_reschedule(&dect_eth_nd_proxy_publish_dwork,
					dect_eth_nd_proxy_tx_holdoff());
	}
}

static void dect_eth_nd_proxy_publish_queue_add(const struct net_in6_addr *addr)
{
	struct dect_eth_nd_proxy_publish *slot = NULL;
	k_spinlock_key_t key;

	key = k_spin_lock(&dect_eth_nd_proxy_publish_lock);
	ARRAY_FOR_EACH_PTR(dect_eth_nd_proxy_publish_queue, e) {
		if (e->in_use && net_ipv6_addr_cmp(&e->addr, addr)) {
			slot = e;
			break;
		}
		if (!e->in_use && slot == NULL) {
			slot = e;
		}
	}
	if (slot != NULL) {
		slot->in_use = true;
		slot->next_step = 0U;
		slot->addr = *addr;
	}
	k_spin_unlock(&dect_eth_nd_proxy_publish_lock, key);

	if (slot == NULL) {
		LOG_WRN("SINK: ND proxy publish queue full, PT %s not announced on Ethernet",
			net_sprint_ipv6_addr(addr));
		return;
	}

	(void)k_work_schedule(&dect_eth_nd_proxy_publish_dwork, dect_eth_nd_proxy_tx_holdoff());
}

static void dect_eth_nd_proxy_publish_queue_cancel(const struct net_in6_addr *addr)
{
	k_spinlock_key_t key;

	key = k_spin_lock(&dect_eth_nd_proxy_publish_lock);
	ARRAY_FOR_EACH_PTR(dect_eth_nd_proxy_publish_queue, e) {
		if (e->in_use && net_ipv6_addr_cmp(&e->addr, addr)) {
			e->in_use = false;
		}
	}
	k_spin_unlock(&dect_eth_nd_proxy_publish_lock, key);
}

/*
 * Register a PT GUA on the Ethernet sink uplink for ND proxy (FT border router):
 * join the solicited-node multicast group (MLD) and queue optional NS/NA priming
 * and unsolicited NA toward upstream LAN peers (Kconfig under NET_L2_ETHERNET).
 */
static void dect_net_l2_ipv6_eth_nd_proxy_register(const struct in6_addr *pt_global)
{
	struct net_if *eth;
	const struct net_in6_addr *pt = (const struct net_in6_addr *)pt_global;

	if (!net_ipv6_is_global_addr(pt)) {
		return;
	}

	eth = dect_net_l2_ipv6_eth_iface_first();
	if (eth == NULL) {
		LOG_DBG("(%s): no Ethernet iface", __func__);
		return;
	}

	LOG_DBG("(%s): register PT %s on eth ND proxy", __func__, net_sprint_ipv6_addr(pt));

#if defined(CONFIG_NET_IPV6_MLD)
	{
		struct net_in6_addr mcast;
		int ret;

		/* RFC 4861 solicited-node multicast (MLD join for upstream NS). */
		net_ipv6_addr_create_solicited_node(pt, &mcast);
		ret = net_ipv6_mld_join(eth, &mcast);
		if (ret < 0 && ret != -EALREADY) {
			LOG_ERR("(%s): MLD join %s for PT %s failed (%d)", __func__,
				net_sprint_ipv6_addr(&mcast), net_sprint_ipv6_addr(pt), ret);
		} else {
			dect_eth_nd_proxy_tx_mark();
			LOG_DBG("(%s): MLD join %s on eth for PT %s", __func__,
				net_sprint_ipv6_addr(&mcast), net_sprint_ipv6_addr(pt));
		}
	}
#endif

	dect_eth_nd_proxy_publish_queue_add(pt);
}

/* Leave PT GUA solicited-node group on the Ethernet uplink when PT is removed. */
static void dect_net_l2_ipv6_eth_nd_proxy_unregister(const struct in6_addr *pt_global)
{
	struct net_if *eth;
	const struct net_in6_addr *pt = (const struct net_in6_addr *)pt_global;

	if (!net_ipv6_is_global_addr(pt)) {
		return;
	}

	dect_eth_nd_proxy_publish_queue_cancel(pt);

	eth = dect_net_l2_ipv6_eth_iface_first();
	if (eth == NULL) {
		return;
	}

#if defined(CONFIG_NET_IPV6_MLD)
	{
		struct net_in6_addr mcast;
		int ret;

		net_ipv6_addr_create_solicited_node(pt, &mcast);
		ret = net_ipv6_mld_leave(eth, &mcast);
		if (ret < 0 && ret != -ENOENT) {
			LOG_DBG("(%s): MLD leave %s (%d)", __func__, net_sprint_ipv6_addr(&mcast),
				ret);
		}
	}
#endif
}

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_DESCENDANTS)
/*
 * Project-specific: a multi-hop descendant (below a PT-FT relay) is not a child of the sink, so
 * the child association hooks never publish its GUA on Ethernet. Learn such GUAs from uplink
 * traffic leaving the DECT prefix and proxy them like children. RFC 4861 7.2.8: a proxy MUST
 * join the solicited-node multicast group of every address it proxies for.
 */
#define DECT_ND_PROXY_DESC_CHECK_PERIOD K_SECONDS(30)

struct dect_nd_proxy_desc {
	bool in_use;
	bool registered;
	struct net_in6_addr addr;
	int64_t last_seen_ms;
	/* Published address replaced by a new descendant; work removes it from Ethernet. */
	bool evict_pending;
	struct net_in6_addr evicted_addr;
};

static struct dect_nd_proxy_desc
	dect_nd_proxy_descs[CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_DESCENDANT_COUNT];
static struct k_spinlock dect_nd_proxy_desc_lock;

static void dect_nd_proxy_desc_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(dect_nd_proxy_desc_work, dect_nd_proxy_desc_work_handler);

/* Caller holds dect_nd_proxy_desc_lock. */
static struct dect_nd_proxy_desc *dect_nd_proxy_desc_find(const struct net_in6_addr *addr)
{
	ARRAY_FOR_EACH_PTR(dect_nd_proxy_descs, d) {
		if (d->in_use && net_ipv6_addr_cmp(&d->addr, addr)) {
			return d;
		}
	}
	return NULL;
}

/* Spinlock only: also safe from net_pkt_filter rule callbacks. */
static __maybe_unused bool dect_nd_proxy_desc_match(const struct net_in6_addr *addr)
{
	k_spinlock_key_t key;
	bool found;

	key = k_spin_lock(&dect_nd_proxy_desc_lock);
	found = dect_nd_proxy_desc_find(addr) != NULL;
	k_spin_unlock(&dect_nd_proxy_desc_lock, key);

	return found;
}

/* Drop a learned entry without leaving its group: a direct child entry now owns it. */
static void dect_nd_proxy_desc_forget(const struct in6_addr *addr)
{
	struct dect_nd_proxy_desc *d;
	k_spinlock_key_t key;

	key = k_spin_lock(&dect_nd_proxy_desc_lock);
	d = dect_nd_proxy_desc_find((const struct net_in6_addr *)addr);
	if (d != NULL) {
		d->in_use = false;
	}
	k_spin_unlock(&dect_nd_proxy_desc_lock, key);

	if (d != NULL) {
		LOG_DBG("SINK: ND proxy descendant %s forgotten (direct child update)",
			net_sprint_ipv6_addr(addr));
	}
}

static void dect_nd_proxy_desc_work_handler(struct k_work *work)
{
	const int64_t idle_ms =
		(int64_t)CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_DESCENDANT_IDLE_TIMEOUT *
		MSEC_PER_SEC;
	bool active = false;

	ARG_UNUSED(work);

	ARRAY_FOR_EACH_PTR(dect_nd_proxy_descs, d) {
		struct net_in6_addr addr;
		struct net_in6_addr evicted;
		bool do_register = false;
		bool do_evict = false;
		bool expired = false;
		k_spinlock_key_t key;

		key = k_spin_lock(&dect_nd_proxy_desc_lock);
		if (d->evict_pending) {
			evicted = d->evicted_addr;
			d->evict_pending = false;
			do_evict = true;
		}
		if (d->in_use) {
			addr = d->addr;
			if (!d->registered) {
				d->registered = true;
				do_register = true;
			} else if (k_uptime_get() - d->last_seen_ms >= idle_ms) {
				d->in_use = false;
				expired = true;
			}
		}
		active |= d->in_use;
		k_spin_unlock(&dect_nd_proxy_desc_lock, key);

		/* Leave before joining so the slot never holds two Ethernet groups. Skip the
		 * leave if the address was learned again or became a direct child meanwhile.
		 */
		if (do_evict && !dect_nd_proxy_desc_match(&evicted) &&
		    !dect_net_l2_child_global_ipv6_match((const struct in6_addr *)&evicted)) {
			dect_net_l2_ipv6_eth_nd_proxy_unregister((const struct in6_addr *)&evicted);
			LOG_INF("SINK: ND proxy descendant %s evicted (table full, least recently "
				"seen), removed from Ethernet",
				net_sprint_ipv6_addr(&evicted));
		}

		if (do_register) {
			LOG_INF("SINK: ND proxy learned descendant %s, publishing on Ethernet",
				net_sprint_ipv6_addr(&addr));
			dect_net_l2_ipv6_eth_nd_proxy_register((const struct in6_addr *)&addr);
		} else if (expired) {
			if (!dect_net_l2_child_global_ipv6_match((const struct in6_addr *)&addr)) {
				dect_net_l2_ipv6_eth_nd_proxy_unregister(
					(const struct in6_addr *)&addr);
			}
			LOG_INF("SINK: ND proxy descendant %s idle, removed from Ethernet",
				net_sprint_ipv6_addr(&addr));
		}
	}

	if (active) {
		(void)k_work_reschedule(&dect_nd_proxy_desc_work, DECT_ND_PROXY_DESC_CHECK_PERIOD);
	}
}

void dect_net_l2_ipv6_nd_proxy_descendant_learn(struct net_if *iface, struct net_pkt *pkt)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	const struct net_ipv6_hdr *hdr = NET_IPV6_HDR(pkt);
	struct dect_nd_proxy_desc *d;
	struct net_in6_addr src;
	struct net_in6_addr dst;
	k_spinlock_key_t key;
	uint8_t plen_bits;
	bool learned = false;

	if ((ctx->device_type & DECT_DEVICE_TYPE_FT) == 0 ||
	    ctx->ipv6_prefix_cfg.prefix_len == 0) {
		return;
	}

	net_ipv6_addr_copy_raw(src.s6_addr, hdr->src);
	net_ipv6_addr_copy_raw(dst.s6_addr, hdr->dst);
	plen_bits = ctx->ipv6_prefix_cfg.prefix_len * 8;

	/* Uplink only: from another RD inside the DECT prefix to a global address outside it. */
	if (!net_ipv6_is_global_addr(&src) || !net_ipv6_is_global_addr(&dst) ||
	    !net_ipv6_is_prefix(src.s6_addr, ctx->ipv6_prefix_cfg.prefix.s6_addr, plen_bits) ||
	    net_ipv6_is_prefix(dst.s6_addr, ctx->ipv6_prefix_cfg.prefix.s6_addr, plen_bits) ||
	    (ctx->global_ipv6_addr_set &&
	     net_ipv6_addr_cmp_raw(src.s6_addr, ctx->global_ipv6_addr.s6_addr))) {
		return;
	}

	key = k_spin_lock(&dect_nd_proxy_desc_lock);
	d = dect_nd_proxy_desc_find(&src);
	if (d != NULL) {
		d->last_seen_ms = k_uptime_get();
	}
	k_spin_unlock(&dect_nd_proxy_desc_lock, key);

	if (d != NULL || dect_net_l2_child_global_ipv6_match((const struct in6_addr *)&src) ||
	    dect_net_l2_ipv6_eth_iface_first() == NULL) {
		return;
	}

	key = k_spin_lock(&dect_nd_proxy_desc_lock);
	if (dect_nd_proxy_desc_find(&src) == NULL) {
		struct dect_nd_proxy_desc *slot = NULL;

		/* Free slot first; when full, replace the least recently seen descendant. */
		ARRAY_FOR_EACH_PTR(dect_nd_proxy_descs, cand) {
			if (!cand->in_use) {
				slot = cand;
				break;
			}
			if (slot == NULL || cand->last_seen_ms < slot->last_seen_ms) {
				slot = cand;
			}
		}

		if (slot->in_use && slot->registered) {
			slot->evicted_addr = slot->addr;
			slot->evict_pending = true;
		}
		slot->in_use = true;
		slot->registered = false;
		slot->addr = src;
		slot->last_seen_ms = k_uptime_get();
		learned = true;
	}
	k_spin_unlock(&dect_nd_proxy_desc_lock, key);

	if (learned) {
		(void)k_work_reschedule(&dect_nd_proxy_desc_work, K_NO_WAIT);
	}
}
#else
static __maybe_unused bool dect_nd_proxy_desc_match(const struct net_in6_addr *addr)
{
	ARG_UNUSED(addr);

	return false;
}

static void dect_nd_proxy_desc_forget(const struct in6_addr *addr)
{
	ARG_UNUSED(addr);
}
#endif /* CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_DESCENDANTS */

/* A direct child owns its own Ethernet registration; drop any learned descendant entry. */
static void dect_net_l2_ipv6_pt_eth_nd_proxy_add(const struct in6_addr *pt_global)
{
	dect_nd_proxy_desc_forget(pt_global);
	dect_net_l2_ipv6_eth_nd_proxy_register(pt_global);
}

static void dect_net_l2_ipv6_pt_eth_nd_proxy_remove(const struct in6_addr *pt_global)
{
	dect_nd_proxy_desc_forget(pt_global);
	dect_net_l2_ipv6_eth_nd_proxy_unregister(pt_global);
}

#endif /* CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT */

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS)

/*
 * ICMPv6 NS handler for PT GUAs on the Ethernet uplink: queue RFC 4861 7.2.4
 * solicited NA when the target matches a DECT child.
 */
static struct net_icmp_ctx dect_pt_nd_proxy_ns_ctx;

/* Queue solicited NA on sysworkq (Ethernet driver RX thread must not TX inline). */
#define DECT_PT_ND_PROXY_NA_QUEUE_DEPTH 8

struct dect_pt_nd_proxy_na_req {
	bool in_use;
	struct net_if *iface;
	struct net_in6_addr src;    /* = NS target = PT GUA. */
	struct net_in6_addr na_dst; /* = NS source (router) or all-nodes (DAD). */
};

static struct dect_pt_nd_proxy_na_req dect_pt_nd_proxy_na_queue[DECT_PT_ND_PROXY_NA_QUEUE_DEPTH];
static struct k_spinlock dect_pt_nd_proxy_na_lock;

static void dect_pt_nd_proxy_na_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(dect_pt_nd_proxy_na_dwork, dect_pt_nd_proxy_na_work_handler);

static int dect_pt_nd_proxy_na_enqueue(struct net_if *iface,
				    const struct net_in6_addr *src,
				    const struct net_in6_addr *na_dst)
{
	k_spinlock_key_t key;

	key = k_spin_lock(&dect_pt_nd_proxy_na_lock);
	for (int i = 0; i < ARRAY_SIZE(dect_pt_nd_proxy_na_queue); i++) {
		struct dect_pt_nd_proxy_na_req *r = &dect_pt_nd_proxy_na_queue[i];

		if (!r->in_use) {
			r->iface = iface;
			r->src = *src;
			r->na_dst = *na_dst;
			r->in_use = true;
			k_spin_unlock(&dect_pt_nd_proxy_na_lock, key);
			return 0;
		}
	}
	k_spin_unlock(&dect_pt_nd_proxy_na_lock, key);
	return -ENOSPC;
}

/* Take one queued request; @p more_out tells whether others are still pending. */
static bool dect_pt_nd_proxy_na_dequeue_one(struct net_if **iface_out,
					    struct net_in6_addr *src_out,
					    struct net_in6_addr *na_dst_out, bool *more_out)
{
	k_spinlock_key_t key;
	bool valid = false;

	*more_out = false;

	key = k_spin_lock(&dect_pt_nd_proxy_na_lock);
	ARRAY_FOR_EACH_PTR(dect_pt_nd_proxy_na_queue, r) {
		if (!r->in_use) {
			continue;
		}
		if (valid) {
			*more_out = true;
			break;
		}
		*iface_out = r->iface;
		*src_out = r->src;
		*na_dst_out = r->na_dst;
		r->in_use = false;
		valid = true;
	}
	k_spin_unlock(&dect_pt_nd_proxy_na_lock, key);

	return valid;
}

/* One NA per run, paced with the other ND proxy sends instead of sleeping on sysworkq. */
static void dect_pt_nd_proxy_na_work_handler(struct k_work *work)
{
	k_timeout_t holdoff = dect_eth_nd_proxy_tx_holdoff();
	struct net_if *iface = NULL;
	struct net_in6_addr src;
	struct net_in6_addr na_dst;
	bool more;
	int ret;

	ARG_UNUSED(work);

	if (!K_TIMEOUT_EQ(holdoff, K_NO_WAIT)) {
		(void)k_work_reschedule(&dect_pt_nd_proxy_na_dwork, holdoff);
		return;
	}

	if (!dect_pt_nd_proxy_na_dequeue_one(&iface, &src, &na_dst, &more)) {
		return;
	}

	/* RFC 4861 7.2.4 solicited NA: source and target = PT GUA, TLLAO = Ethernet MAC. */
	ret = net_ipv6_send_na(iface, &src, &na_dst, &src,
			       NET_ICMPV6_NA_FLAG_SOLICITED | NET_ICMPV6_NA_FLAG_OVERRIDE);
	dect_eth_nd_proxy_tx_mark();
	if (ret < 0) {
		LOG_WRN("SINK: ND proxy solicited NA failed for PT %s (ret=%d)",
			net_sprint_ipv6_addr(&src), ret);
	} else {
		LOG_INF("SINK: ND proxy solicited NA sent for PT %s -> %s",
			net_sprint_ipv6_addr(&src), net_sprint_ipv6_addr(&na_dst));
	}

	if (more) {
		(void)k_work_reschedule(&dect_pt_nd_proxy_na_dwork,
					dect_eth_nd_proxy_tx_holdoff());
	}
}

/* Queue solicited NA for a matching PT GUA (ICMP handler or unicast intercept). */
static bool dect_pt_nd_proxy_ns_schedule(struct net_if *rx,
					 const struct net_in6_addr *tgt,
					 const uint8_t *ns_src_raw,
					 const char *via)
{
	struct net_in6_addr ns_src;
	struct net_in6_addr na_dst;
	int qret;

	if (!net_ipv6_is_global_addr(tgt)) {
		return false;
	}

	net_ipv6_addr_copy_raw(ns_src.s6_addr, ns_src_raw);
	LOG_INF("SINK: solicited NS for PT %s from %s, scheduling ND proxy NA (%s)",
		net_sprint_ipv6_addr(tgt), net_sprint_ipv6_addr(&ns_src), via);

	if (net_ipv6_is_addr_unspecified(&ns_src)) {
		net_ipv6_addr_create_ll_allnodes_mcast(&na_dst);
	} else {
		na_dst = ns_src;
	}

	qret = dect_pt_nd_proxy_na_enqueue(rx, tgt, &na_dst);
	if (qret < 0) {
		LOG_WRN("SINK: ND proxy NA enqueue full for PT %s (depth=%d), dropping",
			net_sprint_ipv6_addr(tgt),
			(int)ARRAY_SIZE(dect_pt_nd_proxy_na_queue));
		return false;
	}

	(void)k_work_schedule(&dect_pt_nd_proxy_na_dwork, dect_eth_nd_proxy_tx_holdoff());
	return true;
}

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS_UNICAST_INTERCEPT)

static bool dect_pt_nd_proxy_ns_parse(struct net_pkt *pkt, struct net_in6_addr *tgt_out)
{
	struct net_ipv6_hdr *hdr = NET_IPV6_HDR(pkt);
	struct net_pkt_cursor backup;
	struct net_icmp_hdr icmp_hdr;
	uint32_t reserved;

	if (hdr->nexthdr != IPPROTO_ICMPV6) {
		return false;
	}

	net_pkt_cursor_init(pkt);
	net_pkt_cursor_backup(pkt, &backup);

	if (net_pkt_skip(pkt, sizeof(struct net_ipv6_hdr)) != 0) {
		goto restore;
	}

	if (net_pkt_read(pkt, &icmp_hdr, sizeof(icmp_hdr)) < 0) {
		goto restore;
	}

	if (icmp_hdr.type != ICMPV6_NS_TYPE) {
		goto restore;
	}

	if (net_pkt_read(pkt, &reserved, sizeof(reserved)) < 0) {
		goto restore;
	}

	if (net_pkt_read(pkt, tgt_out->s6_addr, sizeof(tgt_out->s6_addr)) < 0) {
		goto restore;
	}

	net_pkt_cursor_restore(pkt, &backup);
	return true;

restore:
	net_pkt_cursor_restore(pkt, &backup);
	return false;
}

static bool dect_pt_nd_proxy_unicast_ns_npf_test(struct npf_test *test, struct net_pkt *pkt)
{
	struct net_if *rx;
	struct net_ipv6_hdr *hdr;
	struct net_in6_addr tgt;

	ARG_UNUSED(test);

	rx = net_pkt_iface(pkt);
	if (rx == NULL || net_if_l2(rx) != &NET_L2_GET_NAME(ETHERNET)) {
		return false;
	}

	hdr = NET_IPV6_HDR(pkt);
	if (net_ipv6_is_addr_mcast_raw(hdr->dst)) {
		return false;
	}

	if (!dect_pt_nd_proxy_ns_parse(pkt, &tgt)) {
		return false;
	}

	/* npf rule callback context: lock-free child match, spinlock-only descendant match. */
	if (!dect_net_l2_npf_child_global_ipv6_match((const struct in6_addr *)&tgt) &&
	    !dect_nd_proxy_desc_match(&tgt)) {
		return false;
	}

	return dect_pt_nd_proxy_ns_schedule(rx, &tgt, hdr->src,
					    "unicast intercept");
}

static struct npf_test dect_pt_nd_proxy_unicast_ns_npf_test_inst = {
	.fn = dect_pt_nd_proxy_unicast_ns_npf_test,
};

static struct npf_rule dect_pt_nd_proxy_unicast_ns_intercept = {
	.result = NET_DROP,
	.nb_tests = 1,
	.tests = { &dect_pt_nd_proxy_unicast_ns_npf_test_inst },
};

static int dect_net_l2_ipv6_pt_nd_proxy_unicast_intercept_init(void)
{
	/* Intercept rule first, then npf_default_ok for other IPv6 traffic. */
	npf_insert_ipv6_recv_rule(&dect_pt_nd_proxy_unicast_ns_intercept);
	npf_append_ipv6_recv_rule(&npf_default_ok);
	LOG_INF("PT ND proxy unicast NS intercept rule registered on IPv6 recv");
	return 0;
}

SYS_INIT(dect_net_l2_ipv6_pt_nd_proxy_unicast_intercept_init, APPLICATION, 1);

#endif /* CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS_UNICAST_INTERCEPT */

static enum net_verdict dect_net_l2_ipv6_pt_nd_proxy_ns_handler(struct net_icmp_ctx *icmp_ctx,
							      struct net_pkt *pkt,
							      struct net_icmp_ip_hdr *ip_hdr,
							      struct net_icmp_hdr *icmp_hdr,
							      void *user_data)
{
	NET_PKT_DATA_ACCESS_CONTIGUOUS_DEFINE(ns_access, struct net_icmpv6_ns_hdr);
	struct net_icmpv6_ns_hdr *ns_hdr;
	struct net_if *rx;
	struct net_in6_addr tgt;

	ARG_UNUSED(icmp_ctx);
	ARG_UNUSED(icmp_hdr);
	ARG_UNUSED(user_data);

	/*
	 * Return NET_CONTINUE for every "not my NS" early exit so the
	 * dispatch loop continues to Zephyr's own NS handler.
	 */
	rx = net_pkt_iface(pkt);
	if (rx == NULL || net_if_l2(rx) != &NET_L2_GET_NAME(ETHERNET)) {
		return NET_CONTINUE;
	}

	ns_hdr = (struct net_icmpv6_ns_hdr *)net_pkt_get_data(pkt, &ns_access);
	if (ns_hdr == NULL) {
		return NET_CONTINUE;
	}

	net_ipv6_addr_copy_raw(tgt.s6_addr, ns_hdr->tgt);

	/* ICMP handler runs in regular thread context: take the mutex-guarded
	 * variant so the membership decision is exact.
	 */
	if (!dect_net_l2_child_global_ipv6_match((const struct in6_addr *)&tgt) &&
	    !dect_nd_proxy_desc_match(&tgt)) {
		return NET_CONTINUE;
	}

	(void)dect_pt_nd_proxy_ns_schedule(rx, &tgt, ip_hdr->ipv6->src, "icmp");

	return NET_CONTINUE;
}

static int dect_net_l2_ipv6_pt_nd_proxy_ns_sys_init(void)
{
	int ret;

	ret = net_icmp_init_ctx(&dect_pt_nd_proxy_ns_ctx, NET_AF_INET6, ICMPV6_NS_TYPE, 0,
				dect_net_l2_ipv6_pt_nd_proxy_ns_handler);
	LOG_INF("PT ND proxy NS handler registered (ret=%d)", ret);
	return 0;
}
SYS_INIT(dect_net_l2_ipv6_pt_nd_proxy_ns_sys_init, APPLICATION, 0);

#endif /* CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT_NS */

static bool dect_net_l2_ipv6_child_needs_global_nbr_cache(void)
{
	/*
	 * dect0 sets NET_IF_IPV6_NO_ND, so locally originated TX never queries the
	 * neighbor cache on dect0. With NET_L2_DECT_BR_IPV6_SINK_ROUTE96 enabled,
	 * forwarding to children and descendants uses the single /96 route and its
	 * p96 nexthop neighbor entry. Only a flat-/64 border router still relies on
	 * per-child GUA neighbor entries for downlink forwarding onto dect0.
	 */
	return IS_ENABLED(CONFIG_NET_IPV6_NBR_CACHE) &&
	       IS_ENABLED(CONFIG_NET_L2_DECT_BR) &&
	       !IS_ENABLED(CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96);
}

static void dect_net_l2_ipv6_util_global_addr_set(
	struct net_if *iface, struct dect_net_ipv6_prefix_config *ipv6_prefix_cfg,
	uint32_t sink_long_rd_id, uint32_t peer_long_rd_id, bool is_child,
	bool *peer_global_addr_was_set, struct in6_addr *peer_global_ipv6_addr_out)
{
	bool addr_generated;
	struct in6_addr peer_addr = {};

	__ASSERT_NO_MSG(ipv6_prefix_cfg != NULL);
	__ASSERT_NO_MSG(peer_global_addr_was_set != NULL);
	__ASSERT_NO_MSG(peer_global_ipv6_addr_out != NULL);

	if (ipv6_prefix_cfg->prefix_len == 0) {
		return;
	}

	addr_generated = dect_utils_lib_net_ipv6_addr_create_from_sink_and_long_rd_id(
		ipv6_prefix_cfg->prefix, sink_long_rd_id, peer_long_rd_id, &peer_addr);
	if (!addr_generated) {
		return;
	}

#if defined(CONFIG_NET_IPV6_NBR_CACHE)
	if (is_child && dect_net_l2_ipv6_child_needs_global_nbr_cache()) {
		if (!net_ipv6_nbr_add(iface, &peer_addr, net_if_get_link_addr(iface), false,
				      NET_IPV6_NBR_STATE_REACHABLE)) {
			LOG_ERR("(%s): cannot add global addr (%s) as nbr to dect iface "
				"(sink long RD ID %u, peer long RD ID %u)",
				(__func__), net_sprint_ipv6_addr(&peer_addr),
				sink_long_rd_id, peer_long_rd_id);
			return;
		}
	}
#endif

	*peer_global_addr_was_set = true;
	*peer_global_ipv6_addr_out = peer_addr;
	LOG_DBG("(%s): global addr %s set for %s long RD ID %u on dect iface %p",
		(__func__), net_sprint_ipv6_addr(&peer_addr),
		is_child ? "child" : "parent", peer_long_rd_id, iface);

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT)
	if (is_child) {
		struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);

		if ((l2_ctx->device_type & DECT_DEVICE_TYPE_FT) != 0) {
			dect_net_l2_ipv6_pt_eth_nd_proxy_add(&peer_addr);
		}
	}
#endif
}

static void dect_net_l2_ipv6_util_peer_addr_set(
	struct net_if *iface, struct dect_net_ipv6_prefix_config *ipv6_prefix_cfg,
	uint32_t sink_long_rd_id, uint32_t peer_long_rd_id, bool is_child,
	bool *peer_local_addr_was_set, struct in6_addr *peer_local_ipv6_addr_out,
	bool *peer_global_addr_was_set, struct in6_addr *peer_global_ipv6_addr_out)
{
	bool addr_generated;
	struct in6_addr peer_addr = {};
	struct in6_addr prefix = {};

	__ASSERT_NO_MSG(peer_local_addr_was_set != NULL && peer_global_addr_was_set != NULL);
	__ASSERT_NO_MSG(peer_local_ipv6_addr_out != NULL && peer_global_ipv6_addr_out != NULL);

	UNALIGNED_PUT(htonl(IPV6_LINK_LOCAL_PREFIX_BE32), &prefix.s6_addr32[0]);

	addr_generated = dect_utils_lib_net_ipv6_addr_create_from_sink_and_long_rd_id(
		prefix, sink_long_rd_id, peer_long_rd_id, &peer_addr);
	if (addr_generated) {
		bool local_ok = true;

#if defined(CONFIG_NET_IPV6_NBR_CACHE)
		/*
		 * Keep the parent link-local address in the neighbor cache: CDD installs
		 * it as the default router on dect0, and Zephyr IPv6 forwarding looks up
		 * the default-router nexthop in the neighbor cache to resolve egress
		 * interface (for example in tethered PT forwarding). Child link-local
		 * addresses are never routed (RFC 4291 section 2.5.6) and dect0 has
		 * NET_IF_IPV6_NO_ND set.
		 */
		if (!is_child) {
			if (!net_ipv6_nbr_add(iface, &peer_addr, net_if_get_link_addr(iface),
					      false, NET_IPV6_NBR_STATE_REACHABLE)) {
				LOG_ERR("(%s): cannot add local addr (%s) as nbr to dect iface",
					(__func__), net_sprint_ipv6_addr(&peer_addr));
				local_ok = false;
			}
		}
#endif
		if (local_ok) {
			*peer_local_addr_was_set = true;
			*peer_local_ipv6_addr_out = peer_addr;
			LOG_DBG("(%s): %s long RD ID %u, local addr %s set on dect iface %p",
				(__func__), is_child ? "child" : "parent", peer_long_rd_id,
				net_sprint_ipv6_addr(&peer_addr), iface);
		}
	} else {
		LOG_ERR("(%s): cannot create local addr on dect iface for long RD ID %u",
			(__func__), peer_long_rd_id);
	}

	dect_net_l2_ipv6_util_global_addr_set(
		iface, ipv6_prefix_cfg, sink_long_rd_id, peer_long_rd_id, is_child,
		peer_global_addr_was_set, peer_global_ipv6_addr_out);
}

static void dect_net_l2_ipv6_util_peer_addr_clear(
	struct net_if *iface, struct dect_net_l2_association_data *ass_list_item, bool is_child)
{
	if (ass_list_item->local_ipv6_addr_set) {
#if defined(CONFIG_NET_IPV6_NBR_CACHE)
		if (!is_child && !net_ipv6_nbr_rm(iface, &ass_list_item->local_ipv6_addr)) {
			LOG_WRN("Failed to remove local IPv6 neighbor %s on iface %p",
				net_sprint_ipv6_addr(&ass_list_item->local_ipv6_addr), iface);
		}
#endif
		ass_list_item->local_ipv6_addr_set = false;
	}
	if (ass_list_item->global_ipv6_addr_set) {
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT)
		if (is_child) {
			struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);

			if ((l2_ctx->device_type & DECT_DEVICE_TYPE_FT) != 0) {
				dect_net_l2_ipv6_pt_eth_nd_proxy_remove(
					&ass_list_item->global_ipv6_addr);
			}
		}
#endif
#if defined(CONFIG_NET_IPV6_NBR_CACHE)
		if (is_child && dect_net_l2_ipv6_child_needs_global_nbr_cache() &&
		    !net_ipv6_nbr_rm(iface, &ass_list_item->global_ipv6_addr)) {
			LOG_ERR("Failed to remove global IPv6 neighbor %s on iface %p",
				net_sprint_ipv6_addr(&ass_list_item->global_ipv6_addr), iface);
		}
#endif
		ass_list_item->global_ipv6_addr_set = false;
	}
}

#if defined(CONFIG_NET_L2_DECT_ULA)
static bool dect_net_l2_ipv6_ula_parse_base_prefix(struct net_in6_addr *base_pfx)
{
	if (sizeof(CONFIG_NET_L2_DECT_ULA_PREFIX) <= 1U ||
	    CONFIG_NET_L2_DECT_ULA_PREFIX[0] == '\0') {
		return false;
	}

	if (net_addr_pton(AF_INET6, CONFIG_NET_L2_DECT_ULA_PREFIX, base_pfx) != 0) {
		LOG_WRN("NET_L2_DECT_ULA_PREFIX: parse failed");
		return false;
	}

	if (!net_ipv6_is_ula_addr(base_pfx)) {
		LOG_WRN("NET_L2_DECT_ULA_PREFIX: not a ULA (fc00::/7)");
		return false;
	}

	memset(base_pfx->s6_addr + 8, 0, 8);
	return true;
}

bool dect_net_l2_ipv6_ula_base_prefix_get(struct net_in6_addr *base_pfx)
{
	if (base_pfx == NULL) {
		return false;
	}

	return dect_net_l2_ipv6_ula_parse_base_prefix(base_pfx);
}
#else
bool dect_net_l2_ipv6_ula_base_prefix_get(struct net_in6_addr *base_pfx)
{
	ARG_UNUSED(base_pfx);

	return false;
}
#endif

/*
 * ETSI TS 103 874-3 V1.2.1, clause 5.4.2: the IPv6 IID is the 32-bit Sink Long RD ID followed
 * by the device's own Long RD ID. Drivers encode the same pair in the 8-byte link address, so a
 * relay below another relay still uses the sink, not its parent. @p fallback covers a link
 * address without a sink part yet.
 */
static __maybe_unused uint32_t dect_net_l2_ipv6_sink_long_rd_id_get(struct net_if *iface,
								  uint32_t fallback)
{
	const struct net_linkaddr *lladdr = net_if_get_link_addr(iface);
	uint32_t sink = 0;

	if (lladdr != NULL && lladdr->len == 2 * sizeof(uint32_t)) {
		sink = sys_get_be32(lladdr->addr);
	}
	return sink ? sink : fallback;
}

void dect_net_l2_ipv6_ula_sync_for_peer(struct net_if *iface,
					const struct in6_addr *link_local_addr,
					uint32_t sink_long_rd_id)
{
#if !defined(CONFIG_NET_L2_DECT_ULA)
	ARG_UNUSED(iface);
	ARG_UNUSED(link_local_addr);
	ARG_UNUSED(sink_long_rd_id);
#else /* CONFIG_NET_L2_DECT_ULA */
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	struct net_in6_addr base_pfx;
	struct net_in6_addr pfx;
	struct in6_addr ula;
	struct net_if_addr *ifaddr;
	uint32_t id = sink_long_rd_id;

	if (id == DECT_NET_L2_LONG_RD_ID_NOT_SET) {
		dect_net_l2_ipv6_ula_remove(iface, ctx);
		LOG_WRN("%s: RD id not known yet - not building a ULA", __func__);
		return;
	}

	/* No valid base prefix configured (parse_base_prefix already warns on
	 * misconfiguration): leave ULA removed.
	 */
	if (!dect_net_l2_ipv6_ula_parse_base_prefix(&base_pfx)) {
		dect_net_l2_ipv6_ula_remove(iface, ctx);
		return;
	}

	/* 96-bit ULA prefix: full common 64-bit prefix from Kconfig + BE32(sink)
	 * in bytes 8–11 (e.g. fdde:ad00:0000:0000:0000:0001::/96 when sink long RD id is 1).
	 */
	memcpy(pfx.s6_addr, base_pfx.s6_addr, DECT_IPV6_PREFIX_LEN_64_BYTES);
	sys_put_be32(id, pfx.s6_addr + DECT_IPV6_PREFIX_LEN_64_BYTES);
	memset(pfx.s6_addr + DECT_IPV6_PREFIX_LEN_96_BYTES, 0, DECT_IPV6_IID_TAIL_BYTES);

	memcpy(ula.s6_addr, pfx.s6_addr, DECT_IPV6_PREFIX_LEN_96_BYTES);
	memcpy(ula.s6_addr + DECT_IPV6_PREFIX_LEN_96_BYTES,
	       link_local_addr->s6_addr + DECT_IPV6_PREFIX_LEN_96_BYTES, DECT_IPV6_IID_TAIL_BYTES);

	/* Same prefix + host already configured (e.g. FT gaining another child, or a sink
	 * prefix replace that did not change the sink id): skip the remove/add flap.
	 */
	if (ctx->ula_ipv6_configured &&
	    ctx->ula_iface_plen_bits == DECT_L2_ULA_DECT_ONLINK_PLEN_BITS &&
	    memcmp(ctx->ula_iface_prefix.s6_addr, pfx.s6_addr, NET_IPV6_ADDR_SIZE) == 0 &&
	    memcmp(ctx->ula_ipv6_addr.s6_addr, ula.s6_addr, NET_IPV6_ADDR_SIZE) == 0) {
		return;
	}

	dect_net_l2_ipv6_ula_remove(iface, ctx);

	if (!IS_ENABLED(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)) {
		ctx->ula_ipv6_configured = true;
		ctx->ula_ipv6_addr = ula;
		ctx->ula_iface_plen_bits = DECT_L2_ULA_DECT_ONLINK_PLEN_BITS;
		net_ipv6_addr_copy_raw(ctx->ula_iface_prefix.s6_addr, pfx.s6_addr);
		LOG_INF("DECT ULA %s (off iface, sink RD id %u)", net_sprint_ipv6_addr(&ula),
			sink_long_rd_id);
		return;
	}

	ifaddr = net_if_ipv6_addr_add(iface, &ula, NET_ADDR_AUTOCONF, 0);
	if (ifaddr == NULL) {
		LOG_WRN("%s: cannot add ULA %s on DECT", __func__,
			net_sprint_ipv6_addr(&ula));
		return;
	}
	ifaddr->addr_state = NET_ADDR_PREFERRED;

	if (!net_if_ipv6_prefix_add(iface, &pfx, DECT_L2_ULA_DECT_ONLINK_PLEN_BITS,
				    NET_IPV6_ND_INFINITE_LIFETIME)) {
		LOG_WRN("%s: cannot add ULA /%u prefix on DECT", __func__,
			(unsigned int)DECT_L2_ULA_DECT_ONLINK_PLEN_BITS);
		(void)net_if_ipv6_addr_rm(iface, &ula);
		return;
	}
#if defined(CONFIG_NET_L2_DECT_BR)
	if (!net_if_ipv6_prefix_add(iface, &base_pfx, DECT_IPV6_PREFIX_LEN_64_BYTES * 8,
				    NET_IPV6_ND_INFINITE_LIFETIME)) {
		LOG_WRN("%s: cannot add ULA /64 prefix %s on DECT", __func__,
			net_sprint_ipv6_addr(&base_pfx));
		(void)net_if_ipv6_prefix_rm(iface, &pfx, DECT_L2_ULA_DECT_ONLINK_PLEN_BITS);
		(void)net_if_ipv6_addr_rm(iface, &ula);
		return;
	}
#endif
	ctx->ula_ipv6_configured = true;
	ctx->ula_ipv6_addr = ula;
	ctx->ula_iface_plen_bits = DECT_L2_ULA_DECT_ONLINK_PLEN_BITS;
	net_ipv6_addr_copy_raw(ctx->ula_iface_prefix.s6_addr, pfx.s6_addr);
	LOG_INF("DECT ULA %s (on-link /%u on iface, sink RD id %u)", net_sprint_ipv6_addr(&ula),
		(unsigned int)DECT_L2_ULA_DECT_ONLINK_PLEN_BITS, sink_long_rd_id);
#endif
}

#if defined(CONFIG_NET_L2_DECT_ULA)
bool dect_net_l2_ipv6_dect_ula_onlink_prefix_get(struct net_if *dect_iface,
						 struct net_in6_addr *pfx_out,
						 uint8_t *prefix_len_bits_out)
{
	struct dect_net_l2_context *ctx;

	if (dect_iface == NULL || pfx_out == NULL || prefix_len_bits_out == NULL) {
		return false;
	}

	ctx = net_if_l2_data(dect_iface);
	if (!ctx->ula_ipv6_configured || ctx->ula_iface_plen_bits == 0U) {
		return false;
	}

	net_ipv6_addr_copy_raw(pfx_out->s6_addr, ctx->ula_iface_prefix.s6_addr);
	memset(pfx_out->s6_addr + DECT_IPV6_PREFIX_LEN_96_BYTES, 0, DECT_IPV6_IID_TAIL_BYTES);
	*prefix_len_bits_out = ctx->ula_iface_plen_bits;
	return true;
}
#endif /* CONFIG_NET_L2_DECT_ULA */

#if !defined(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)
void dect_net_l2_ipv6_off_iface_unicast_get(struct net_if *dect_iface,
					    struct net_in6_addr *ula_out,
					    struct net_in6_addr *gua_out,
					    bool *have_ula, bool *have_gua)
{
	struct dect_net_l2_context *ctx;

	if (dect_iface == NULL || ula_out == NULL || gua_out == NULL || have_ula == NULL ||
	    have_gua == NULL) {
		return;
	}

	ctx = net_if_l2_data(dect_iface);
	*have_ula = false;
	*have_gua = false;

#if defined(CONFIG_NET_L2_DECT_ULA)
	if (ctx->ula_ipv6_configured) {
		net_ipv6_addr_copy_raw(ula_out->s6_addr, ctx->ula_ipv6_addr.s6_addr);
		*have_ula = true;
	}
#else
	ARG_UNUSED(ula_out);
#endif

	if (ctx->global_ipv6_addr_set) {
		net_ipv6_addr_copy_raw(gua_out->s6_addr, ctx->global_ipv6_addr.s6_addr);
		*have_gua = true;
	}
}
#endif /* !CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL */

static bool dect_net_l2_ipv6_util_link_local_addr_create_add(struct net_if *iface,
							     struct in6_addr *link_local_addr_out)
{
	struct net_if_addr *ifaddr;
	struct in6_addr iid;

	dect_utils_lib_net_ipv6_addr_create_iid(&iid, net_if_get_link_addr(iface));
	ifaddr = net_if_ipv6_addr_add(iface, &iid, NET_ADDR_AUTOCONF, 0);
	if (!ifaddr) {
		LOG_WRN("%s: cannot add link address to interface %p", (__func__), iface);
		return false;
	}
	LOG_DBG("Link local IPv6 address %s added to interface %p",
		net_sprint_ipv6_addr(&iid), iface);
	*link_local_addr_out = iid;
	return true;
}

static bool dect_net_l2_ipv6_util_global_addr_create_add(struct net_if *iface,
	struct dect_net_ipv6_prefix_config *ipv6_prefix_config,
	struct in6_addr *global_ipv6_addr_out)
{
	struct in6_addr global_addr = {};
	struct net_if_addr *ifaddr;
	bool added = false;

	/* Set ipv6 addr based on given info from peer FT device */
	if (ipv6_prefix_config->prefix_len == 0) {
		LOG_WRN("No global IPv6 address to set - using link local only");
	} else {
		/* Create our own IPv6 address using the given prefix and iid. We first
		 * setup link local address, and then copy prefix over first 16/8
		 * bytes of that address.
		 */
		dect_utils_lib_net_ipv6_addr_create_iid(
			&global_addr, net_if_get_link_addr(iface));
		memcpy(&global_addr.s6_addr,
		       ipv6_prefix_config->prefix.s6_addr, ipv6_prefix_config->prefix_len);

		if (!IS_ENABLED(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)) {
			*global_ipv6_addr_out = global_addr;
			added = true;
			LOG_INF("DECT GUA %s (off iface)", net_sprint_ipv6_addr(&global_addr));
		} else {
			ifaddr = net_if_ipv6_addr_lookup(&global_addr, NULL);
			if (ifaddr) {
				LOG_WRN("IPv6 address %s already exists - continue",
					net_sprint_ipv6_addr(&global_addr));
				net_if_addr_set_lf(ifaddr, true);
			} else {
				ifaddr = net_if_ipv6_addr_add(
						iface, &global_addr, NET_ADDR_AUTOCONF, 0);
				if (!ifaddr) {
					LOG_WRN("%s: cannot add address (%s) to interface %p",
						(__func__), net_sprint_ipv6_addr(&global_addr),
						iface);
				} else {
					added = true;
					*global_ipv6_addr_out = global_addr;
					LOG_DBG("Global IPv6 address %s added to interface %p",
						net_sprint_ipv6_addr(&global_addr), iface);
				}
			}
		}
	}
	return added;
}

void dect_net_l2_ipv6_addressing_parent_changed_handle(
	struct dect_net_l2_association_data *list_item,
	struct net_if *iface, uint32_t parent_long_rd_id,
	struct dect_net_ipv6_prefix_config *ipv6_prefix_config)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	ARG_UNUSED(list_item);
	ARG_UNUSED(iface);
	ARG_UNUSED(parent_long_rd_id);
	ARG_UNUSED(ipv6_prefix_config);

	return;
#else
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	/* Check what has changed in parent IPv6 addressing */
	if (ctx->ipv6_prefix_cfg.prefix_len == 0 &&
	    ipv6_prefix_config->prefix_len > 0) {
		/* Prefix added -> we got Internet connectivity */
		LOG_INF("Parent IPv6 prefix added as %s/%d",
			net_sprint_ipv6_addr(&ipv6_prefix_config->prefix),
			ipv6_prefix_config->prefix_len * 8);
		dect_net_l2_ipv6_addressing_parent_added_handle(
			list_item, iface, parent_long_rd_id, ipv6_prefix_config);
	} else if (ctx->ipv6_prefix_cfg.prefix_len > 0 &&
		   ipv6_prefix_config->prefix_len == 0) {
		/* Prefix removed */
		LOG_WRN("Parent IPv6 prefix removed from %s/%d",
			net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix),
			ctx->ipv6_prefix_cfg.prefix_len * 8);
		if (ctx->global_ipv6_addr_set) {
			net_if_ipv6_addr_rm(iface, &ctx->global_ipv6_addr);
		}
		ctx->global_ipv6_addr_set = false;
		ctx->ipv6_prefix_cfg.prefix_len = 0;
		memset(&ctx->ipv6_prefix_cfg.prefix, 0, sizeof(ctx->ipv6_prefix_cfg.prefix));

		list_item->global_ipv6_addr_set = false;
	} else if (ctx->ipv6_prefix_cfg.prefix_len > 0 &&
		   ipv6_prefix_config->prefix_len > 0 &&
		   !net_ipv6_is_prefix(ctx->ipv6_prefix_cfg.prefix.s6_addr,
				       ipv6_prefix_config->prefix.s6_addr,
				       MIN(ctx->ipv6_prefix_cfg.prefix_len,
					   ipv6_prefix_config->prefix_len) *
					       8U)) {
		/* Prefix changed */
		LOG_WRN("Parent IPv6 prefix changed from %s/%d to %s/%d",
			net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix),
			ctx->ipv6_prefix_cfg.prefix_len * 8,
			net_sprint_ipv6_addr(&ipv6_prefix_config->prefix),
			ipv6_prefix_config->prefix_len * 8);
		/* Remove our global addr */
		if (ctx->global_ipv6_addr_set) {
			net_if_ipv6_addr_rm(iface, &ctx->global_ipv6_addr);
		}
		ctx->global_ipv6_addr_set = false;

		/* Add new prefix */
		dect_net_l2_ipv6_addressing_parent_added_handle(
			list_item, iface, parent_long_rd_id, ipv6_prefix_config);
	} else {
		/* No change */
		LOG_WRN("No change in parent IPv6 prefix - ignore");
		return;
	}
#endif /* !CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE */
}

void dect_net_l2_ipv6_addressing_parent_added_handle(
	struct dect_net_l2_association_data *list_item,
	struct net_if *iface, uint32_t parent_long_rd_id,
	struct dect_net_ipv6_prefix_config *ipv6_prefix_config)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	ARG_UNUSED(list_item);
	ARG_UNUSED(iface);
	ARG_UNUSED(parent_long_rd_id);
	ARG_UNUSED(ipv6_prefix_config);

	return;
#else
	bool removed = false;
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	__maybe_unused uint32_t sink_long_rd_id;

	/* Store prefix config */
	ctx->ipv6_prefix_cfg = *ipv6_prefix_config;

	/* Parent added: remove/update our link local addr and ipv6 IID */
	removed = net_if_ipv6_addr_rm(iface, &ctx->local_ipv6_addr);
	if (!removed) {
		LOG_ERR("Failed to remove local IPv6 address %s on iface %p",
			net_sprint_ipv6_addr(&ctx->local_ipv6_addr), iface);
	}

	/* Link level addr has been set by the driver according
	 * to sink long rd id + our long rd id.
	 * Let's continue from that on IPv6 level.
	 * Let's add our link local addr and possible global address to net iface
	 * and also add parent as a neighbor.
	 */
	sink_long_rd_id = dect_net_l2_ipv6_sink_long_rd_id_get(iface, parent_long_rd_id);
	if (!dect_net_l2_ipv6_util_link_local_addr_create_add(iface, &ctx->local_ipv6_addr)) {
		LOG_WRN("%s: cannot add our link local address to interface %p",
			(__func__), iface);
	}

	ctx->global_ipv6_addr_set = dect_net_l2_ipv6_util_global_addr_create_add(
		iface, ipv6_prefix_config,
		&ctx->global_ipv6_addr);

#if defined(CONFIG_NET_L2_DECT_ULA)
	dect_net_l2_ipv6_ula_sync_for_peer(iface, &ctx->local_ipv6_addr, sink_long_rd_id);
#endif

	/* Track parent addresses in association list (and parent LL in neighbor cache) */
	dect_net_l2_ipv6_util_peer_addr_set(iface, ipv6_prefix_config,
					    sink_long_rd_id,
					    parent_long_rd_id,
					    false,
					    &list_item->local_ipv6_addr_set,
					    &list_item->local_ipv6_addr,
					    &list_item->global_ipv6_addr_set,
					    &list_item->global_ipv6_addr);
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT) &&                                                      \
	defined(CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER)
	dect_net_l2_cdd_client_parent_default_router_refresh(iface);
#endif
#endif /* !CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE */
}

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)

struct cdd_pt_addr_apply_arg {
	const struct dect_cdd_ipv6_profile *profile;
};

static bool cdd_pt_delegated_prefix_from_profile(const struct dect_cdd_ipv6_profile *profile,
						 struct dect_net_ipv6_prefix_config *out)
{
	if (profile->gua.present) {
		memcpy(out->prefix.s6_addr, profile->gua.prefix.s6_addr,
		       DECT_IPV6_PREFIX_LEN_64_BYTES);
		out->prefix_len = DECT_IPV6_PREFIX_LEN_64_BYTES;
		return true;
	}

#if defined(CONFIG_NET_L2_DECT_ULA)
	if (profile->ula.present) {
		memcpy(out->prefix.s6_addr, profile->ula.prefix.s6_addr,
		       DECT_IPV6_PREFIX_LEN_64_BYTES);
		out->prefix_len = DECT_IPV6_PREFIX_LEN_64_BYTES;
		return true;
	}
#endif

	return false;
}

static int cdd_pt_addressing_apply_parent(struct dect_net_l2_association_data *parent,
					  struct net_if *iface, void *arg)
{
	const struct cdd_pt_addr_apply_arg *apply_arg = arg;
	const struct dect_cdd_ipv6_profile *profile = apply_arg->profile;
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	struct dect_net_ipv6_prefix_config pfx_cfg = {};
	struct in6_addr ll_prefix = {};
	struct in6_addr ll_addr = {};
	struct in6_addr gua_addr = {};
	uint32_t sink_rd;
	uint32_t own_rd;
	uint32_t parent_rd = parent->target_long_rd_id;

	if (profile == NULL || ctx == NULL || !profile->sink_long_rd_present) {
		return -EINVAL;
	}

	if (!cdd_pt_delegated_prefix_from_profile(profile, &pfx_cfg)) {
		return -EINVAL;
	}

	sink_rd = profile->sink_long_rd_id;
	own_rd = ctx->transmitter_long_rd_id;
	if (own_rd == 0U) {
		own_rd = dect_utils_lib_long_rd_id_from_ipv6_addr(&ctx->local_ipv6_addr);
	}
	if (own_rd == 0U) {
		return -EINVAL;
	}

	ctx->ipv6_prefix_cfg = pfx_cfg;

	(void)net_if_ipv6_addr_rm(iface, &ctx->local_ipv6_addr);
	if (ctx->global_ipv6_addr_set) {
		bool is_ula = false;

#if defined(CONFIG_NET_L2_DECT_ULA)
		/* Without a GUA the address comes from the ULA prefix and is the ULA itself. */
		is_ula = ctx->ula_ipv6_configured &&
			 net_ipv6_addr_cmp(&ctx->global_ipv6_addr, &ctx->ula_ipv6_addr);
#endif
		if (!is_ula) {
			(void)net_if_ipv6_addr_rm(iface, &ctx->global_ipv6_addr);
		}
		ctx->global_ipv6_addr_set = false;
	}

	UNALIGNED_PUT(htonl(IPV6_LINK_LOCAL_PREFIX_BE32), &ll_prefix.s6_addr32[0]);
	ll_prefix.s6_addr32[1] = 0;

	if (!dect_utils_lib_net_ipv6_addr_create_from_sink_and_long_rd_id(
		    ll_prefix, sink_rd, own_rd, &ll_addr)) {
		return -EINVAL;
	}

	if (net_if_ipv6_addr_add(iface, &ll_addr, NET_ADDR_AUTOCONF, 0) == NULL) {
		return -EIO;
	}
	ctx->local_ipv6_addr = ll_addr;

	if (!dect_utils_lib_net_ipv6_addr_create_from_sink_and_long_rd_id(
		    pfx_cfg.prefix, sink_rd, own_rd, &gua_addr)) {
		return -EINVAL;
	}
	ctx->global_ipv6_addr = gua_addr;
	ctx->global_ipv6_addr_set = true;
	if (IS_ENABLED(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)) {
		if (net_if_ipv6_addr_add(iface, &gua_addr, NET_ADDR_AUTOCONF, 0) == NULL) {
			ctx->global_ipv6_addr_set = false;
			return -EIO;
		}
	}

#if defined(CONFIG_NET_L2_DECT_ULA)
	dect_net_l2_ipv6_ula_sync_for_peer(iface, &ctx->local_ipv6_addr, sink_rd);
#endif

	dect_net_l2_ipv6_util_peer_addr_set(iface, &pfx_cfg, sink_rd, parent_rd, false,
					    &parent->local_ipv6_addr_set, &parent->local_ipv6_addr,
					    &parent->global_ipv6_addr_set,
					    &parent->global_ipv6_addr);

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER)
	dect_net_l2_cdd_client_parent_default_router_refresh(iface);
#endif

	LOG_INF("PT IPv6 from CDD: sink RD 0x%08x parent RD 0x%08x prefix %s/%d",
		sink_rd, parent_rd, net_sprint_ipv6_addr(&pfx_cfg.prefix),
		pfx_cfg.prefix_len * 8);

	return 0;
}

int dect_net_l2_cdd_client_apply_addressing_from_profile(
	struct net_if *dect_iface, const struct dect_cdd_ipv6_profile *profile)
{
	struct cdd_pt_addr_apply_arg arg = { .profile = profile };

	if (dect_iface == NULL || profile == NULL) {
		return -EINVAL;
	}

	return dect_net_l2_parent_association_locked(dect_iface, cdd_pt_addressing_apply_parent,
						     &arg);
}

#endif /* CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE */

/* Rebuild the own link-local address when the link address IID has changed. */
static bool dect_net_l2_ipv6_link_local_refresh(struct net_if *iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	struct in6_addr iid;

	dect_utils_lib_net_ipv6_addr_create_iid(&iid, net_if_get_link_addr(iface));
	if (net_ipv6_addr_cmp(&iid, &ctx->local_ipv6_addr) &&
	    net_if_ipv6_addr_lookup_by_iface(iface, &iid) != NULL) {
		return false;
	}
	if (!net_if_ipv6_addr_rm(iface, &ctx->local_ipv6_addr)) {
		LOG_WRN("%s: cannot remove our local address %s from interface %p", (__func__),
			net_sprint_ipv6_addr(&ctx->local_ipv6_addr), iface);
	}
	if (!dect_net_l2_ipv6_util_link_local_addr_create_add(iface, &ctx->local_ipv6_addr)) {
		LOG_WRN("%s: cannot add our link local address to interface %p", (__func__),
			iface);
	}
	return true;
}

void dect_net_l2_ipv6_own_addressing_update(struct net_if *iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	/* A relay FT advertises the sink of its own parent route. */
	uint32_t sink_long_rd_id __maybe_unused =
		dect_net_l2_ipv6_sink_long_rd_id_get(iface, ctx->transmitter_long_rd_id);

	(void)dect_net_l2_ipv6_link_local_refresh(iface);
#if defined(CONFIG_NET_L2_DECT_ULA)
	/* DECT ULA /96 uses common base + sink long RD id (not the child's). */
	dect_net_l2_ipv6_ula_sync_for_peer(iface, &ctx->local_ipv6_addr, sink_long_rd_id);
#endif
	dect_net_l2_ipv6_global_addressing_replace(iface);
}

void dect_net_l2_ipv6_addressing_settings_changed_handle(struct net_if *iface)
{
	if (!dect_net_l2_ipv6_link_local_refresh(iface)) {
		return;
	}
#if defined(CONFIG_NET_L2_DECT_ULA)
	/* The ULA host part follows the old link address. A cluster or an association
	 * rebuilds it.
	 */
	dect_net_l2_ipv6_ula_remove(iface, net_if_l2_data(iface));
#endif
}

void dect_net_l2_ipv6_addressing_child_added_handle(
	struct dect_net_l2_association_data *ass_list_item, struct net_if *iface,
	uint32_t child_long_rd_id, bool first_child)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	/* A relay FT advertises the sink of its own parent route. */
	uint32_t sink_long_rd_id __maybe_unused =
		dect_net_l2_ipv6_sink_long_rd_id_get(iface, ctx->transmitter_long_rd_id);

	/* Settings could have changed since the cluster was created: refresh own addressing
	 * when the first association is created.
	 */
	if (first_child) {
		dect_net_l2_ipv6_own_addressing_update(iface);
	}

	/* Track child addresses in association list (and Ethernet ND proxy / flat-/64 nbr) */
	dect_net_l2_ipv6_util_peer_addr_set(
		iface, &ctx->ipv6_prefix_cfg, sink_long_rd_id, child_long_rd_id, true,
		&ass_list_item->local_ipv6_addr_set, &ass_list_item->local_ipv6_addr,
		&ass_list_item->global_ipv6_addr_set, &ass_list_item->global_ipv6_addr);
}

void dect_net_l2_ipv6_addressing_child_removed_handle(
	struct dect_net_l2_association_data *ass_list_item,
	struct net_if *iface, uint32_t child_long_rd_id)
{
	if (ass_list_item == NULL) {
		return;
	}
	dect_net_l2_ipv6_util_peer_addr_clear(iface, ass_list_item, true);
}

void dect_net_l2_ipv6_global_addressing_child_removed_handle(
	struct dect_net_l2_association_data *ass_list_item, struct net_if *iface)
{
	if (ass_list_item == NULL) {
		return;
	}
	if (ass_list_item->global_ipv6_addr_set) {
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_PT)
		{
			struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);

			if ((l2_ctx->device_type & DECT_DEVICE_TYPE_FT) != 0) {
				dect_net_l2_ipv6_pt_eth_nd_proxy_remove(
					&ass_list_item->global_ipv6_addr);
			}
		}
#endif
#if defined(CONFIG_NET_IPV6_NBR_CACHE)
		if (dect_net_l2_ipv6_child_needs_global_nbr_cache() &&
		    !net_ipv6_nbr_rm(iface, &ass_list_item->global_ipv6_addr)) {
			LOG_ERR("Failed to remove global IPv6 neighbor %s on iface %p",
				net_sprint_ipv6_addr(&ass_list_item->global_ipv6_addr), iface);
		}
#endif
	}
	ass_list_item->global_ipv6_addr_set = false;
}

void dect_net_l2_ipv6_global_addressing_child_changed_handle(struct dect_net_l2_context *ctx,
	struct dect_net_l2_association_data *ass_list_item, struct net_if *iface)
{
	if (ass_list_item == NULL) {
		return;
	}

	dect_net_l2_ipv6_util_global_addr_set(
		iface, &ctx->ipv6_prefix_cfg,
		dect_net_l2_ipv6_sink_long_rd_id_get(iface, ctx->transmitter_long_rd_id),
		ass_list_item->target_long_rd_id, true,
		&ass_list_item->global_ipv6_addr_set, &ass_list_item->global_ipv6_addr);
}

void dect_net_l2_ipv6_parent_addressing_removed_handle(
	struct dect_net_l2_association_data *ass_list_item, struct net_if *iface,
	uint32_t parent_long_rd_id)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	bool removed;

	dect_net_l2_ipv6_util_peer_addr_clear(iface, ass_list_item, false);
#if defined(CONFIG_NET_L2_DECT_ULA)
	dect_net_l2_ipv6_ula_remove(iface, ctx);
#endif
	removed = net_if_ipv6_addr_rm(iface, &ctx->local_ipv6_addr);
	if (!removed) {
		LOG_WRN("%s: cannot remove our local address %s from interface %p",
			(__func__), net_sprint_ipv6_addr(&ctx->local_ipv6_addr), iface);
	}

	/* Set link local addr back as original */
	if (!dect_net_l2_ipv6_util_link_local_addr_create_add(iface, &ctx->local_ipv6_addr)) {
		LOG_WRN("%s: cannot add our orig link local address to interface %p",
			(__func__), iface);
	}

	/* Our local address was already updated, now remove our global IP address */
	if (ctx->global_ipv6_addr_set) {
		net_if_ipv6_addr_rm(iface, &ctx->global_ipv6_addr);
	}
	ctx->global_ipv6_addr_set = false;
	ass_list_item->global_ipv6_addr_set = false;
	ass_list_item->local_ipv6_addr_set = false;
}

void dect_net_l2_ipv6_global_addressing_replace(struct net_if *dect_iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(dect_iface);
	struct net_if_ipv6 *dect_ipv6s = dect_iface->config.ip.ipv6;
	struct dect_net_l2_sink_ipv6_prefix sink_global_prefix;

	if (dect_net_l2_sink_ipv6_prefix_get(&sink_global_prefix)) {
		__ASSERT_NO_MSG(sink_global_prefix.len == DECT_IPV6_PREFIX_LEN_64_BYTES ||
				sink_global_prefix.len == DECT_IPV6_PREFIX_LEN_96_BYTES);
		ctx->ipv6_prefix_cfg.prefix = sink_global_prefix.prefix;
		ctx->ipv6_prefix_cfg.prefix_len = sink_global_prefix.len;
	} else {
		ctx->ipv6_prefix_cfg.prefix_len = 0;
	}

	/* Remove all old global address from dect nr+ iface*/
	ARRAY_FOR_EACH(dect_ipv6s->unicast, i)
	{
		if (net_ipv6_is_global_addr(&dect_ipv6s->unicast[i].address.in6_addr)) {
			LOG_DBG("Removing old global address %s",
				net_sprint_ipv6_addr(&dect_ipv6s->unicast[i].address.in6_addr));
			net_if_ipv6_addr_rm(dect_iface,
					    &dect_ipv6s->unicast[i].address.in6_addr);
		}
	}
	/* ...and finally set new global address */
	ctx->global_ipv6_addr_set = dect_net_l2_ipv6_util_global_addr_create_add(
		dect_iface, &ctx->ipv6_prefix_cfg,
		&ctx->global_ipv6_addr);
}

void dect_net_l2_addr_util_prefix_replace(struct dect_net_l2_context *ctx,
	struct net_if *dect_iface, struct dect_net_ipv6_prefix_config *new_ipv6_prefix_config)
{
	struct net_if_ipv6 *dect_ipv6s = dect_iface->config.ip.ipv6;

	__ASSERT_NO_MSG(ctx != NULL);
	__ASSERT_NO_MSG(dect_iface != NULL);
	__ASSERT_NO_MSG(new_ipv6_prefix_config != NULL);

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96)
	if (ctx->ipv6_prefix_cfg.prefix_len == DECT_IPV6_PREFIX_LEN_96_BYTES) {
		dect_net_l2_ipv6_sink_route96_remove(dect_iface, &ctx->ipv6_prefix_cfg);
	}
#endif

	ctx->ipv6_prefix_cfg = *new_ipv6_prefix_config;

#if defined(CONFIG_NET_L2_DECT_ULA)
	/* Removing the ULA prefixes below drops the autoconf ULA too; resync re-adds it. */
	dect_net_l2_ipv6_ula_remove(dect_iface, ctx);
#endif
	/* Remove all prefixes*/
	ARRAY_FOR_EACH(dect_ipv6s->prefix, i)
	{
		net_if_ipv6_prefix_rm(dect_iface,
			&dect_ipv6s->prefix[i].prefix,
			dect_ipv6s->prefix[i].len);
	}
	/* Add new prefix */
	if (ctx->ipv6_prefix_cfg.prefix_len > 0) {
		if (!net_if_ipv6_prefix_add(dect_iface,
			&ctx->ipv6_prefix_cfg.prefix,
			ctx->ipv6_prefix_cfg.prefix_len * 8,
			NET_IPV6_ND_INFINITE_LIFETIME)) {
			LOG_WRN("Failed to add IPv6 prefix %s/%d to dect nr+ iface %p",
				net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix),
				ctx->ipv6_prefix_cfg.prefix_len * 8, dect_iface);
		} else {
			LOG_INF("IPv6 prefix %s/%d added to dect nr+ iface %p",
				net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix),
				ctx->ipv6_prefix_cfg.prefix_len * 8, dect_iface);
#if defined(CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96)
			if (ctx->ipv6_prefix_cfg.prefix_len == DECT_IPV6_PREFIX_LEN_96_BYTES) {
				dect_net_l2_ipv6_sink_route96_add(
					dect_iface, &ctx->ipv6_prefix_cfg);
			}
#endif
		}
	}
#if defined(CONFIG_NET_L2_DECT_ULA)
	/* Replacing sink prefixes removes every on-net prefix, including the ULA /64. */
	dect_net_l2_ipv6_ula_sync_for_peer(
		dect_iface, &ctx->local_ipv6_addr,
		dect_net_l2_ipv6_sink_long_rd_id_get(dect_iface, ctx->transmitter_long_rd_id));
#endif
}

bool dect_net_l2_ipv6_addressing_sink_changed_handle(struct net_if *iface,
	struct dect_net_ipv6_prefix_config *ipv6_prefix_config)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	bool global_address_changed = false;

	/* Check what has changed in sink IPv6 addressing and update our addressing accordingly */
	if (ctx->ipv6_prefix_cfg.prefix_len == 0 &&
	    ipv6_prefix_config->prefix_len > 0) {
		/* Prefix added -> we got Internet connectivity */
		LOG_DBG("Sink IPv6 prefix added as %s/%d",
			net_sprint_ipv6_addr(&ipv6_prefix_config->prefix),
			ipv6_prefix_config->prefix_len * 8);
		dect_net_l2_ipv6_global_addressing_replace(iface);
		dect_net_l2_addr_util_prefix_replace(ctx, iface, ipv6_prefix_config);
		global_address_changed = true;
	} else if (ctx->ipv6_prefix_cfg.prefix_len > 0 &&
		   ipv6_prefix_config->prefix_len == 0) {
		/* Prefix removed */
		LOG_WRN("Sink IPv6 prefix removed from %s/%d from dect nr+ iface %p",
			net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix),
			ctx->ipv6_prefix_cfg.prefix_len * 8, iface);

#if defined(CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96)
		if (ctx->ipv6_prefix_cfg.prefix_len == DECT_IPV6_PREFIX_LEN_96_BYTES) {
			dect_net_l2_ipv6_sink_route96_remove(iface, &ctx->ipv6_prefix_cfg);
		}
#endif

		/* Remove prefix */
		if (!net_if_ipv6_prefix_rm(
			iface, &ctx->ipv6_prefix_cfg.prefix, ctx->ipv6_prefix_cfg.prefix_len * 8)) {
			LOG_WRN("SINK: IPv6 prefix %s/64 removal failed from "
				"dect nr+ iface %p",
					net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix), iface);
		}
		if (ctx->global_ipv6_addr_set) {
			net_if_ipv6_addr_rm(iface, &ctx->global_ipv6_addr);
		}
		ctx->global_ipv6_addr_set = false;
		ctx->ipv6_prefix_cfg.prefix_len = 0;
		memset(&ctx->ipv6_prefix_cfg.prefix, 0, sizeof(ctx->ipv6_prefix_cfg.prefix));
	} else if (ctx->ipv6_prefix_cfg.prefix_len > 0 &&
		   ipv6_prefix_config->prefix_len > 0 &&
		   (ctx->ipv6_prefix_cfg.prefix_len != ipv6_prefix_config->prefix_len ||
		    !net_ipv6_is_prefix(ctx->ipv6_prefix_cfg.prefix.s6_addr,
					ipv6_prefix_config->prefix.s6_addr,
					MIN(ctx->ipv6_prefix_cfg.prefix_len,
					    ipv6_prefix_config->prefix_len) *
						8U))) {

		/* Prefix changed */
		LOG_WRN("Sink IPv6 prefix changed from %s/%d to %s/%d",
			net_sprint_ipv6_addr(&ctx->ipv6_prefix_cfg.prefix),
			ctx->ipv6_prefix_cfg.prefix_len * 8,
			net_sprint_ipv6_addr(&ipv6_prefix_config->prefix),
			ipv6_prefix_config->prefix_len * 8);
		dect_net_l2_ipv6_global_addressing_replace(iface);
		dect_net_l2_addr_util_prefix_replace(ctx, iface, ipv6_prefix_config);
		global_address_changed = true;
	} else {
		/* No change */
		LOG_WRN("No change in parent IPv6 prefix - ignore");
	}
	return global_address_changed;
}
