/*
 * Copyright (c) 2025 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file dect_net_l2.c
 * @brief DECT NR+ L2 Networking Layer
 *
 * Implements DECT NR+-aware IPv6 networking layer that integrates with Zephyr networking stack.
 * Provides intelligent packet routing based on DECT cluster topology and RD ID addressing.
 *
 * Key Features:
 * - IPv6 link-local routing using DECT RD IDs embedded in addresses
 * - Association management for parent/child device relationships
 * - Multicast forwarding to all associated children
 * - Integration with Zephyr L2 networking API
 * - Thread-safe operation in RX thread context
 *
 * Call Chain:
 * Application → Zephyr Socket → IPv6 Stack → DECT L2 → DECT MAC → nRF Modem
 *
 * Thread Context:
 * - dect_net_l2_recv(): Called in RX thread (dect_nrf91_rx_th)
 * - dect_net_l2_send(): Called in application thread context
 * - Association callbacks: Called from MAC layer (various contexts)
 */
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_if.h>

#include "ipv6.h"
#include "packet_socket.h"

#include <zephyr/net/net_pkt.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/net/mld.h>
#include <zephyr/net/dns_sd.h>
#if defined(CONFIG_NET_L2_ETHERNET)
#include <zephyr/net/ethernet.h>
#endif

#include <net/dect/dect_utils.h>

#include <net/dect/dect_net_l2.h>
#include <net/dect/dect_net_l2_mgmt.h>
#if defined(CONFIG_DECT_NR_RPC_SERVER)
#include <net/dect/dect_net_l2_rpc.h>
#endif

#include "dect_net_l2_ipv6.h"
#include "dect_net_l2_sink.h"
#include "dect_net_l2_internal.h"
#if defined(CONFIG_DECT_TETHER_IPV6_LIB)
#include <net/dect/dect_tether_ipv6.h>
#endif
#if defined(CONFIG_NET_L2_DECT_CVG)
#include "dect_net_l2_cdd.h"
#include "dect_net_l2_cvg.h"
#include "dect_net_l2_cvg_path.h"
#endif

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(net_l2_dect, CONFIG_NET_L2_DECT_LOG_LEVEL);

#include "net_private.h" /* For net_sprint_ipv6_addr */
static K_MUTEX_DEFINE(associations_mutex);

/* GUAs of one network share the prefix and the sink Long RD ID. */
#define DECT_NET_L2_MAC_ROUTE_GUA_MATCH_LEN 12
/* ULAs of one network share the configured base prefix. */
#define DECT_NET_L2_MAC_ROUTE_ULA_MATCH_LEN 8

static int dect_net_l2_send(struct net_if *iface, struct net_pkt *pkt);

#if defined(CONFIG_DECT_TETHER_IPV6_LIB)
/*
 * IPv6 tethering + application-core MAC (CONFIG_DECT_PHY_MAC_SAMPLE):
 *
 * The tether library DHCPv6-leases DECT-format ULA/GUA /128 to the PC (IID encodes the PT
 * long RD ID). Those addresses are not installed on dect0; eth0 uses /128 routes + STATIC
 * neighbors (dect_tether_ipv6_fwd). With modem MAC, Zephyr forwarding egresses on eth.
 *
 * MAC routing maps in-prefix GUAs to a mesh long RD ID. Leased PC addresses then look like
 * "unicast to this PT on DECT", tripping the anti-loop send guard below while the stack
 * still holds the packet on dect0. This helper re-egresses on the tether Ethernet leg — the
 * same outcome as a successful route lookup to the DHCP /128 on eth0, not an alternate
 * tether design. Only compiled with CONFIG_DECT_TETHER_IPV6_LIB; call sites are further
 * restricted to DECT_NET_L2_MAC_ROUTING where the collision exists.
 */
static int dect_net_l2_tether_relay_to_host(struct net_if *dect, struct net_pkt *pkt)
{
	struct net_if *eth = dect_tether_ipv6_host_eth_iface();

	if (eth == NULL || !net_if_is_up(eth)) {
		return -ENETDOWN;
	}

	net_pkt_set_orig_iface(pkt, dect);
	net_pkt_set_forwarding(pkt, true);
	net_pkt_set_family(pkt, AF_INET6);
	net_pkt_set_iface(pkt, eth);
#if defined(CONFIG_NET_L2_ETHERNET)
	net_pkt_set_ll_proto_type(pkt, NET_ETH_PTYPE_IPV6);
#endif

	return net_send_data(pkt);
}
#endif /* CONFIG_DECT_TETHER_IPV6_LIB */

/* Map an IPv6 destination to the routing-layer destination. Addresses outside the
 * DECT network go to the backend through the sink.
 */
static uint32_t dect_net_l2_mac_route_target_get(const struct dect_net_l2_context *ctx,
						 struct in6_addr *dst)
{
	uint32_t long_rd_id = dect_utils_lib_long_rd_id_from_ipv6_addr(dst);

	if (net_ipv6_is_addr_mcast(dst)) {
		return DECT_NET_L2_LONG_RD_ID_BROADCAST;
	}
	if (net_ipv6_is_ll_addr(dst) ||
	    (ctx->global_ipv6_addr_set &&
	     !memcmp(dst->s6_addr, ctx->global_ipv6_addr.s6_addr,
		     DECT_NET_L2_MAC_ROUTE_GUA_MATCH_LEN))) {
		return long_rd_id;
	}
#if defined(CONFIG_NET_L2_DECT_ULA)
	if (ctx->ula_ipv6_configured &&
	    !memcmp(dst->s6_addr, ctx->ula_ipv6_addr.s6_addr,
		    DECT_NET_L2_MAC_ROUTE_ULA_MATCH_LEN)) {
		return long_rd_id;
	}
#endif
	return DECT_NET_L2_LONG_RD_ID_BACKEND;
}

/**
 * DLC TX after net_pkt_lladdr_dst holds the peer long RD ID (host byte order in
 * dect_utils helpers via htonl in linkaddr). Applies CVG framing when enabled.
 */
static int dect_net_l2_transmit_ll(struct net_if *iface, struct net_pkt *pkt)
{
	const struct dect_nr_hal_api *api = net_if_get_device(iface)->api;
#if defined(CONFIG_NET_L2_DECT_CVG)
	struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);
#endif
	int ret;

	if (!api || !api->send) {
		return -ENOTSUP;
	}

#if defined(CONFIG_NET_L2_DECT_CVG)
	if (!l2_ctx->cvg_cdd_fallback) {
		if (net_pkt_family(pkt) == AF_INET6) {
			uint32_t dst_long_rd_id =
				dect_utils_lib_dst_long_rd_id_get_from_pkt_dst_addr(pkt);
			int sdu_len;

			if (!dst_long_rd_id) {
				LOG_WRN("CVG TX drop: no dst long RD ID on IPv6 packet");
				return -EINVAL;
			}

			sdu_len = dect_net_l2_cvg_frame_tx_pkt(iface, pkt);
			if (sdu_len < 0) {
				LOG_WRN("CVG TX SDU build failed (%d)", sdu_len);
				return sdu_len;
			}

			ret = net_l2_send(api->send, net_if_get_device(iface), iface, pkt);
			if (ret < 0) {
				LOG_WRN("CVG DLC send to 0x%08x failed: modem TX (%d)",
					dst_long_rd_id, ret);
				return ret;
			}
			net_pkt_unref(pkt);

			LOG_DBG("iface %p sent CVG SDU %d bytes (caller %p)", iface, sdu_len,
				__builtin_return_address(0));
			return sdu_len;
		}

		if (net_pkt_family(pkt) == AF_PACKET) {
			uint16_t ep = (uint16_t)net_pkt_ll_proto_type(pkt);
			int sdu_len;

			if (dect_net_l2_cvg_ep_is_opaque_application(ep)) {
				sdu_len = dect_net_l2_cvg_frame_tx_opaque_pkt(pkt, ep);
				if (sdu_len < 0) {
					LOG_WRN("CVG opaque TX SDU build failed (%d)", sdu_len);
					return sdu_len;
				}

				ret = net_l2_send(api->send, net_if_get_device(iface), iface,
						  pkt);
				if (ret < 0) {
					LOG_WRN("CVG opaque DLC send failed (%d)", ret);
					return ret;
				}
				net_pkt_unref(pkt);

				LOG_DBG("iface %p sent CVG opaque SDU EP 0x%04x %d bytes", iface,
					ep, sdu_len);
				return sdu_len;
			}
		}
	}
#endif
	ret = net_l2_send(api->send, net_if_get_device(iface), iface, pkt);
	if (ret) {
		return ret;
	}
	ret = net_pkt_get_len(pkt);
	net_pkt_unref(pkt);

	LOG_DBG("iface %p sent %d bytes (caller %p)", iface, ret, __builtin_return_address(0));

	return ret;
}

#if defined(CONFIG_DECT_NR_RPC_SERVER)
static dect_net_l2_rpc_forward_cb_t dect_net_l2_rpc_forward_cb;
static dect_net_l2_link_state_cb_t dect_net_l2_link_state_cb;
static atomic_t rpc_client_connected;

void dect_net_l2_rpc_forward_register(dect_net_l2_rpc_forward_cb_t cb)
{
	dect_net_l2_rpc_forward_cb = cb;
}

void dect_net_l2_link_state_register(dect_net_l2_link_state_cb_t cb)
{
	dect_net_l2_link_state_cb = cb;
}

void dect_net_l2_rpc_client_set_connected(bool connected)
{
	atomic_set(&rpc_client_connected, connected);
}
#endif /* CONFIG_DECT_NR_RPC_SERVER */

static struct dect_net_l2_association_data
	child_associations[CONFIG_DECT_CLUSTER_MAX_CHILD_ASSOCIATION_COUNT];
static struct dect_net_l2_association_data parent_associations[1];

/**
 * @brief Check if association exists with target device
 *
 * Searches both child and parent association tables for existing connection
 * to specified DECT device by its long RD ID.
 *
 * @param target_long_rd_id DECT device long RD identifier
 * @return true if association exists, false otherwise
 */
static bool dect_net_l2_association_exists(uint32_t target_long_rd_id)
{
	return dect_net_l2_association_peer_known(target_long_rd_id);
}

bool dect_net_l2_association_peer_known(uint32_t target_long_rd_id)
{
	bool exists = false;

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use &&
		    child_associations[i].target_long_rd_id == target_long_rd_id) {
			exists = true;
			goto out;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use &&
		    parent_associations[i].target_long_rd_id == target_long_rd_id) {
			exists = true;
			goto out;
		}
	}
out:
	k_mutex_unlock(&associations_mutex);
	return exists;
}

bool dect_net_l2_association_child_known(uint32_t target_long_rd_id)
{
	bool exists = false;

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use &&
		    child_associations[i].target_long_rd_id == target_long_rd_id) {
			exists = true;
			break;
		}
	}
	k_mutex_unlock(&associations_mutex);
	return exists;
}

void dect_net_l2_foreach_child(dect_net_l2_child_visit_fn cb, void *user_data)
{
	if (cb == NULL) {
		return;
	}

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use) {
			cb(child_associations[i].target_long_rd_id, user_data);
		}
	}
	k_mutex_unlock(&associations_mutex);
}

unsigned int dect_net_l2_child_association_count(void)
{
	unsigned int count = 0;

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use) {
			count++;
		}
	}
	k_mutex_unlock(&associations_mutex);

	return count;
}

/* An FT has no parent; a PHY MAC sample PT-FT relay keeps one. */
static bool dect_net_l2_device_type_has_parent(dect_device_type_t device_type)
{
	return !(device_type & DECT_DEVICE_TYPE_FT) ||
	       (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE) && (device_type & DECT_DEVICE_TYPE_PT));
}

/**
 * @brief Get parent device long RD ID for routing
 *
 * Returns the long RD ID of parent device in DECT cluster topology.
 * Used for upstream packet routing in multi-hop networks.
 * FT devices have no parent (they are cluster coordinators).
 *
 * @param parent_long_rd_id_out Output parameter for parent ID
 * @param device_type Current device type (FT, PP, etc.)
 * @return true if parent exists, false if no parent (FT device)
 */
static bool dect_net_l2_association_parent_id_get(uint32_t *parent_long_rd_id_out,
						  dect_device_type_t device_type)
{
	bool found = false;

	if (!dect_net_l2_device_type_has_parent(device_type)) {
		*parent_long_rd_id_out = 0;
		return false;
	}

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use) {
			*parent_long_rd_id_out = parent_associations[i].target_long_rd_id;
			found = true;
			break;
		}
	}
	k_mutex_unlock(&associations_mutex);
	return found;
}

bool dect_net_l2_association_parent_long_rd_id(struct net_if *iface,
					       uint32_t *parent_long_rd_id_out)
{
	struct dect_net_l2_context *l2_ctx;

	if (iface == NULL || parent_long_rd_id_out == NULL) {
		return false;
	}

	l2_ctx = net_if_l2_data(iface);
	return dect_net_l2_association_parent_id_get(parent_long_rd_id_out, l2_ctx->device_type);
}

int dect_net_l2_parent_association_locked(
	struct net_if *iface,
	int (*fn)(struct dect_net_l2_association_data *parent, struct net_if *iface, void *arg),
	void *arg)
{
	struct dect_net_l2_context *l2_ctx;
	struct dect_net_l2_association_data *parent = NULL;
	int ret = -ENOENT;

	if (iface == NULL || fn == NULL) {
		return -EINVAL;
	}

	l2_ctx = net_if_l2_data(iface);
	if (!dect_net_l2_device_type_has_parent(l2_ctx->device_type)) {
		return -EINVAL;
	}

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use) {
			parent = &parent_associations[i];
			break;
		}
	}
	if (parent != NULL) {
		ret = fn(parent, iface, arg);
	}
	k_mutex_unlock(&associations_mutex);

	return ret;
}

/**
 * @brief Get reference to association data (caller must hold associations_mutex)
 *
 * @note This function must be called with associations_mutex held.
 *       The returned pointer is only valid while the mutex is held.
 */
static struct dect_net_l2_association_data *dect_net_l2_association_ref_get_unlocked(
	uint32_t target_long_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use &&
		    child_associations[i].target_long_rd_id == target_long_rd_id) {
			return &child_associations[i];
		}
	}
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use &&
		    parent_associations[i].target_long_rd_id == target_long_rd_id) {
			return &parent_associations[i];
		}
	}
	return NULL;
}

/**
 * @brief Get association count (caller must hold associations_mutex)
 *
 * @note This function must be called with associations_mutex held.
 */
static uint16_t dect_net_l2_association_count_get_unlocked(void)
{
	uint16_t count = 0;

	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use) {
			count++;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use) {
			count++;
		}
	}
	return count;
}

static void dect_status_copy_association(struct dect_association_data *out,
					 const struct dect_net_l2_association_data *in)
{
	out->long_rd_id = in->target_long_rd_id;
	out->local_ipv6_addr = in->local_ipv6_addr;
	out->global_ipv6_addr_set = in->global_ipv6_addr_set;
	if (in->global_ipv6_addr_set) {
		out->global_ipv6_addr = in->global_ipv6_addr;
	} else {
		memset(&out->global_ipv6_addr, 0, sizeof(out->global_ipv6_addr));
	}
}

/**
 * @brief Fill association data for status reporting
 *
 * Populates status information structure with current association details
 * including IPv6 addresses for both parent and child associations.
 * Used by management layer to report network topology status.
 *
 * @param iface Network interface
 * @param status_info_out Output structure to fill with association data
 */
void dect_net_l2_status_info_fill_association_data(struct net_if *iface,
						   struct dect_status_info *status_info_out)
{
	if (status_info_out == NULL) {
		return;
	}

	ARG_UNUSED(iface);

	k_mutex_lock(&associations_mutex, K_FOREVER);

	/* Host L2 tables are authoritative for RD IDs and IPv6 (modem ctx is IDs only). */
	status_info_out->parent_count = 0;
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (!parent_associations[i].in_use) {
			continue;
		}
		if (status_info_out->parent_count >=
		    ARRAY_SIZE(status_info_out->parent_associations)) {
			break;
		}
		dect_status_copy_association(
			&status_info_out->parent_associations[status_info_out->parent_count],
			&parent_associations[i]);
		status_info_out->parent_count++;
	}

	status_info_out->child_count = 0;
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (!child_associations[i].in_use) {
			continue;
		}
		if (status_info_out->child_count >=
		    ARRAY_SIZE(status_info_out->child_associations)) {
			break;
		}
		dect_status_copy_association(
			&status_info_out->child_associations[status_info_out->child_count],
			&child_associations[i]);
		status_info_out->child_count++;
	}

	k_mutex_unlock(&associations_mutex);
}

/**
 * @brief Fill sink IPv6 prefix data for status reporting
 *
 * Populates status information structure with current sink IPv6 prefix configuration.
 * Used by management layer to report FT device's global prefix delegation status.
 * Compares L2 sink prefix with driver prefix and reports any mismatches.
 *
 * Key functions:
 * - Retrieves current L2 sink IPv6 prefix configuration
 * - Validates consistency between L2 and driver on delegated /64 (upper 64 bits)
 * - Reports network interface and prefix length information
 * - Logs warnings if L2 and driver prefixes don't match
 *
 * @param iface Network interface
 * @param status_info_out Output structure to fill with sink prefix data
 */
#if defined(CONFIG_NET_L2_DECT_CVG)
void dect_net_l2_status_info_fill_cvg_data(struct net_if *iface,
					   struct dect_status_info *status_info_out)
{
	struct dect_net_l2_context *ctx;

	if (status_info_out == NULL || iface == NULL) {
		return;
	}

	ctx = net_if_l2_data(iface);
	if (ctx == NULL) {
		return;
	}

	status_info_out->cvg.supported = true;
	status_info_out->cvg.hc_enabled = IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC);
	status_info_out->cvg.hc_ready = ctx->cvg_hc_ready;
	status_info_out->cvg.cdd_fallback = ctx->cvg_cdd_fallback;
	status_info_out->cvg.cdd_dns_count = ctx->cvg_cdd_dns_count;
	status_info_out->cvg.cdd_profile_asn = ctx->cvg_cdd_profile_asn;
	status_info_out->cvg.cdd_6lo_gua = ctx->cvg_cdd_6lo_gua;
	status_info_out->cvg.cdd_6lo_ula = ctx->cvg_cdd_6lo_ula;
	status_info_out->cvg.cdd_6lo_ll = ctx->cvg_cdd_6lo_ll;
}
#endif

void dect_net_l2_status_info_fill_sink_data(struct net_if *iface,
					    struct dect_status_info *status_info_out)
{
	if (status_info_out == NULL) {
		return;
	}
	struct dect_net_l2_sink_ipv6_prefix l2_sink_prefix;
	struct in6_addr driver_ipv6_prefix = status_info_out->br_global_ipv6_addr_prefix;
	bool driver_ipv6_prefix_set = status_info_out->br_global_ipv6_addr_prefix_set;
	int driver_prefix_len_bytes = status_info_out->br_global_ipv6_addr_prefix_len;

	if (dect_net_l2_sink_ipv6_prefix_get(&l2_sink_prefix)) {
		struct in6_addr l2_sink_ipv6_prefix = l2_sink_prefix.prefix;
		bool prefix_mismatch = false;

		if (!driver_ipv6_prefix_set || driver_prefix_len_bytes <= 0) {
			prefix_mismatch = true;
		} else if (!net_ipv6_is_prefix(l2_sink_ipv6_prefix.s6_addr,
					       driver_ipv6_prefix.s6_addr, 64)) {
			/* Delegated /64 only; L2 may use /96 on DECT with extra sink-local bits. */
			prefix_mismatch = true;
		}

		if (prefix_mismatch && !DECT_NET_L2_MAC_ROUTING) {
			LOG_WRN("SINK: IPv6 prefix %s/%u does not match driver prefix %s/%u",
				net_sprint_ipv6_addr(&l2_sink_ipv6_prefix),
				(unsigned int)l2_sink_prefix.len * 8U,
				net_sprint_ipv6_addr(&driver_ipv6_prefix),
				(unsigned int)driver_prefix_len_bytes * 8U);
		}
		/* Anyways, we report L2 sink information as 64 bit what is what we get from
		 * actual BR interface.
		 */
		memset(&l2_sink_prefix.prefix.s6_addr[DECT_NET_L2_SINK_IPV6_PREFIX_LEN_BYTES], 0,
		       sizeof(l2_sink_prefix.prefix.s6_addr) -
				DECT_NET_L2_SINK_IPV6_PREFIX_LEN_BYTES);
		status_info_out->br_net_iface = l2_sink_prefix.iface;
		status_info_out->br_global_ipv6_addr_prefix = l2_sink_prefix.prefix;
		status_info_out->br_global_ipv6_addr_prefix_len =
			DECT_NET_L2_SINK_IPV6_PREFIX_LEN_BYTES;
		status_info_out->br_global_ipv6_addr_prefix_set = true;
	}
}

/* Project-specific relay for a child without Mesh support. Such a child sends data without a
 * routing header to its parent only, so the parent gives the data back to the MAC with the
 * child as the link-layer source, and the MAC sends it in the name of the child. The network
 * is mesh-under, so link-local scope covers all its radio links (ETSI TS 103 874-3 V1.2.1
 * clause 5.2) and the relay is not an IPv6 hop. Unicast data goes to the routing destination
 * that own data to the same IPv6 destination uses (clause 6.1.1). A sink relays only
 * link-local unicast data, with downlink routing (clause 6.1.2), because IPv6 forwarding
 * handles other unicast data there. Link-local scope multicast data goes to the broadcast
 * address (clause 6.2.2) and is also delivered locally.
 *
 * Return true if the relay consumed the packet.
 */
static bool dect_net_l2_mac_route_child_relay(struct net_if *iface, struct net_pkt *pkt)
{
	struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);
	struct net_linkaddr *ll_src = net_pkt_lladdr_src(pkt);
	struct in6_addr *dst = (struct in6_addr *)NET_IPV6_HDR(pkt)->dst;
	bool sink = !dect_net_l2_device_type_has_parent(l2_ctx->device_type);
	bool mcast = net_ipv6_is_addr_mcast(dst);
	struct net_pkt *relay = pkt;
	uint32_t source;
	uint32_t target;
	int ret;

	/* Group data that the MAC routes itself keeps its group destination. */
	if (ll_src->len != sizeof(source) ||
	    dect_utils_lib_dst_long_rd_id_get_from_pkt_dst_addr(pkt) !=
		    l2_ctx->transmitter_long_rd_id) {
		return false;
	}
	if (mcast) {
		if (!net_ipv6_is_addr_mcast_link(dst)) {
			return false;
		}
		target = DECT_NET_L2_LONG_RD_ID_BROADCAST;
	} else {
		if (net_ipv6_is_addr_unspecified(dst) || net_ipv6_is_addr_loopback(dst) ||
		    (sink && !net_ipv6_is_ll_addr(dst)) ||
		    net_if_ipv6_addr_lookup_by_iface_raw(iface, NET_IPV6_HDR(pkt)->dst)) {
			return false;
		}
		target = dect_net_l2_mac_route_target_get(l2_ctx, dst);
	}
	memcpy(&source, ll_src->addr, sizeof(source));
	source = ntohl(source);
	if (!target || target == l2_ctx->transmitter_long_rd_id || target == source ||
	    !dect_net_l2_association_child_known(source)) {
		return false;
	}
	if (mcast) {
		relay = net_pkt_clone(pkt, K_NO_WAIT);
		if (!relay) {
			LOG_WRN("Cannot clone multicast from child %u for relay", source);
			return false;
		}
	} else if (sink) {
		net_pkt_set_forwarding(pkt, true);
	}
	net_pkt_set_family(relay, AF_INET6);
	ret = dect_net_l2_send(iface, relay);
	if (ret < 0) {
		LOG_DBG("Relay from child %u to %u failed (%d)", source, target, ret);
		net_pkt_unref(relay);
	}
	return !mcast;
}

/**
 * @brief DECT L2 receive handler - processes incoming packets from network stack
 *
 * Called by Zephyr networking core when packets are received on DECT interface.
 * Runs in RX thread context (e.g. dect_nrf91_rx_th), not ISR context.
 *
 * Functions:
 * - Opaque SDUs: Delivers non-IP payloads to packet sockets only
 * - Child relay: Relays data of a child without Mesh support in MAC-routed profiles
 * - Legacy routing: Forwards link-local unicast/multicast in non-routed profiles
 * - DECT topology awareness: Uses RD IDs embedded in IPv6 addresses for routing
 *
 * @param iface Network interface (DECT interface)
 * @param pkt Received packet before IP parsing
 * @return NET_OK if packet handled/forwarded, NET_CONTINUE to pass up stack
 */
static enum net_verdict dect_net_l2_recv(struct net_if *iface, struct net_pkt *pkt)
{
	uint8_t vtc_vhl;
	int ret;

#if defined(CONFIG_NET_L2_DECT_CVG)
	{
		uint32_t peer_long_rd_id = 0;
		struct net_linkaddr *ll_src = net_pkt_lladdr_src(pkt);

		if (ll_src != NULL && ll_src->len == sizeof(uint32_t)) {
			memcpy(&peer_long_rd_id, ll_src->addr, sizeof(peer_long_rd_id));
			peer_long_rd_id = ntohl(peer_long_rd_id);
		}

		if (dect_net_l2_cvg_recv(iface, pkt, peer_long_rd_id) ==
		    DECT_NET_L2_CVG_RX_HANDLED) {
			net_pkt_unref(pkt);
			return NET_OK;
		}
	}
#endif

	if (IS_ENABLED(CONFIG_NET_IPV4) &&
	    net_pkt_get_len(pkt) >= sizeof(struct net_ipv4_hdr) &&
	    (NET_IPV4_HDR(pkt)->vhl & 0xf0) == 0x40) {
		return NET_CONTINUE;
	}

	/* Need IPv6 header to decide single-egress for PC-destined packets. */
	if (net_pkt_get_len(pkt) < sizeof(struct net_ipv6_hdr)) {
		goto raw;
	}

	vtc_vhl = NET_IPV6_HDR(pkt)->vtc & 0xf0;
	if (vtc_vhl != 0x60) {
		goto raw;
	}

#if defined(CONFIG_DECT_NR_RPC_SERVER)
	/* RPC mode: either handle only in RPC client or only locally (never both). */
	if (atomic_get(&rpc_client_connected) && dect_net_l2_rpc_forward_cb) {
		dect_net_l2_rpc_forward_cb(iface, pkt);
		/* Forward callback copies out payload; caller still owns pkt. NET_OK means
		 * consumed here (see net_core processing_data); do not leak the buffer.
		 */
		net_pkt_unref(pkt);
		return NET_OK;
	}
	/* RPC client not connected: handle locally in server stack (fall through). */
#endif

	dect_net_l2_ipv6_nd_proxy_descendant_learn(iface, pkt);

	LOG_DBG("iface %p recv %d bytes from ipv6 addr %s", iface, net_pkt_get_len(pkt),
		net_sprint_ipv6_addr((struct in6_addr *)NET_IPV6_HDR(pkt)->src));

	/* Check if this possible ipv6 packet is targeted to one of our children,
	 * then we route directly from here
	 * OR
	 * In case of multicast, we forward to all children (except the one who sent this)
	 */

#if defined(CONFIG_NET_L2_ETHERNET)
	/* Set type to IPV6 for Ethernet TX */
	net_pkt_set_ll_proto_type(pkt, NET_ETH_PTYPE_IPV6);
#endif

#if defined(CONFIG_DECT_TETHER_IPV6_LIB) && DECT_NET_L2_MAC_ROUTING
	/* Mesh -> tethered host: dst is PC DHCP /128 (not on dect0). Prefer NET_CONTINUE
	 * and CONFIG_NET_IPV6_FORWARDING; this handles the case where the pkt would
	 * otherwise be handled as local mesh unicast to our RD ID on recv/send glue.
	 */
	if (dect_tether_ipv6_host_dst_is_leased(
		    (struct net_in6_addr *)NET_IPV6_HDR(pkt)->dst)) {
		ret = dect_net_l2_tether_relay_to_host(iface, pkt);
		if (ret < 0) {
			LOG_DBG("tether relay dect->eth failed %d", ret);
			net_pkt_unref(pkt);
		}
		return ret < 0 ? NET_DROP : NET_OK;
	}
#endif

	if (DECT_NET_L2_MAC_ROUTING && dect_net_l2_mac_route_child_relay(iface, pkt)) {
		return NET_OK;
	}

	if (!DECT_NET_L2_MAC_ROUTING &&
	    net_ipv6_is_ll_addr((struct in6_addr *)NET_IPV6_HDR(pkt)->dst)) {
		uint32_t target_long_rd_id = dect_utils_lib_long_rd_id_from_ipv6_addr(
			(struct in6_addr *)NET_IPV6_HDR(pkt)->dst);

		if (dect_net_l2_association_exists(target_long_rd_id)) {
			net_pkt_set_family(pkt, AF_INET6);

			ret = dect_net_l2_send(iface, pkt);
			if (ret >= 0) {
				LOG_DBG("%s (iface %p): forwarded to long rd id %u (%d bytes)",
					(__func__), iface, target_long_rd_id, ret);
			} else {
				LOG_ERR("%s: iface %p forwarding send error %d to long rd id %u",
					(__func__), iface, ret, target_long_rd_id);
				net_pkt_unref(pkt);
			}

			return NET_OK; /* We handled this one... */
		}
	} else if (!DECT_NET_L2_MAC_ROUTING &&
		   net_ipv6_is_addr_mcast_link((struct in6_addr *)NET_IPV6_HDR(pkt)->dst)) {
		/* link local scope multicast address (FFx2::) -> forward to all children */
		uint32_t source_long_rd_id = dect_utils_lib_long_rd_id_from_ipv6_addr(
			(struct in6_addr *)NET_IPV6_HDR(pkt)->src);
		uint32_t targets[CONFIG_DECT_CLUSTER_MAX_CHILD_ASSOCIATION_COUNT];
		int target_count = 0;

		LOG_DBG("%s: IPv6 multicast packet to link local scope address", (__func__));

		/* Snapshot child targets while holding mutex */
		k_mutex_lock(&associations_mutex, K_FOREVER);
		for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
			if (child_associations[i].in_use &&
			    child_associations[i].target_long_rd_id != source_long_rd_id) {
				targets[target_count++] = child_associations[i].target_long_rd_id;
			}
		}
		k_mutex_unlock(&associations_mutex);

		/* Forward to all children (outside mutex to avoid holding during I/O) */
		for (int i = 0; i < target_count; i++) {
			struct net_pkt *pkt_cpy = net_pkt_clone(pkt, K_NO_WAIT);
			uint32_t target_long_rd_id = targets[i];

			if (pkt_cpy == NULL) {
				LOG_ERR("Cannot clone pkt");
				continue;
			}

			net_pkt_set_forwarding(pkt_cpy, true);
			net_pkt_set_orig_iface(pkt_cpy, pkt->iface);
			net_pkt_set_family(pkt_cpy, AF_INET6);
			net_pkt_set_iface(pkt_cpy, iface);

			target_long_rd_id = htonl(target_long_rd_id);
			net_pkt_lladdr_dst(pkt_cpy)->len = sizeof(target_long_rd_id);
			memcpy(net_pkt_lladdr_dst(pkt_cpy)->addr, &target_long_rd_id,
			       net_pkt_lladdr_dst(pkt_cpy)->len);

			ret = dect_net_l2_transmit_ll(iface, pkt_cpy);
			if (ret < 0) {
				LOG_ERR("%s: iface %p send error %d for multicast forward",
					(__func__), iface, ret);
				net_pkt_unref(pkt_cpy);
			} else {
				LOG_DBG("%s (iface %p): multicast forwarded to long rd id %u "
					"(%d bytes)",
					(__func__), iface, ntohl(target_long_rd_id), ret);
			}
		}

		/* ... and pass also to us */
	}
	return NET_CONTINUE;

raw:
	/* Opaque SDUs belong to packet sockets, even if their first nibble resembles IPv6. */
	net_pkt_set_l2_processed(pkt, true);
	net_pkt_cursor_init(pkt);
	if (IS_ENABLED(CONFIG_NET_SOCKETS_PACKET_DGRAM)) {
		net_packet_socket_input(pkt, net_pkt_ll_proto_type(pkt), NET_SOCK_DGRAM);
	}
	net_pkt_unref(pkt);
	return NET_OK;
}

/**
 * @brief DECT L2 send handler - transmits packets through DECT driver
 *
 * Called by Zephyr networking core when applications send packets on DECT interface.
 * Extracts target RD ID from IPv6 destination address and forwards to MAC layer.
 *
 * Process:
 * 1. Extract target long RD ID from IPv6 destination address
 * 2. Look up association information for routing
 * 3. Call DECT MAC driver send function with target ID
 * 4. Handle transmission errors and cleanup
 *
 * @param iface Network interface (DECT interface)
 * @param pkt Network packet to transmit
 * @return 0 on success, negative error code on failure
 */
static int dect_net_l2_send(struct net_if *iface, struct net_pkt *pkt)
{
	const struct dect_nr_hal_api *api = net_if_get_device(iface)->api;

	int ret = -1;
	uint32_t target_long_rd_id = 0;

	if (!api) {
		ret = -ENOENT;
		goto error;
	}

	if (!api->send) {
		ret = -ENOTSUP;
		goto error;
	}

	struct net_context *context;
	struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);
	dect_device_type_t device_type = l2_ctx->device_type;

	if (IS_ENABLED(CONFIG_NET_IPV6) && net_pkt_family(pkt) == AF_INET6) {
		uint32_t parent_long_rd_id = 0;

		target_long_rd_id = dect_utils_lib_long_rd_id_from_ipv6_addr(
			(struct in6_addr *)NET_IPV6_HDR(pkt)->dst);

		if (DECT_NET_L2_MAC_ROUTING) {
			target_long_rd_id = dect_net_l2_mac_route_target_get(
				l2_ctx, (struct in6_addr *)NET_IPV6_HDR(pkt)->dst);
#if defined(CONFIG_DECT_TETHER_IPV6_LIB)
			/* Return traffic to leased ULA/GUA would hit the anti-loop drop
			 * (target RD ID == us, address not on dect0). Egress on eth0 instead
			 * of DECT NR+ TX.
			 */
			if (dect_tether_ipv6_host_dst_is_leased(
				    (struct net_in6_addr *)NET_IPV6_HDR(pkt)->dst)) {
				return dect_net_l2_tether_relay_to_host(iface, pkt);
			}
#endif
			/* Do not loop unassigned IPv6 addresses with our RD ID back into RX. */
			if (target_long_rd_id == l2_ctx->transmitter_long_rd_id &&
			    !net_if_ipv6_addr_lookup_by_iface_raw(iface, NET_IPV6_HDR(pkt)->dst)) {
				LOG_WRN("Unassigned IPv6 destination %s for local RD ID %u",
					net_sprint_ipv6_addr(NET_IPV6_HDR(pkt)->dst),
					target_long_rd_id);
				ret = -EHOSTUNREACH;
				goto error;
			}
		} else if (!dect_net_l2_association_exists(target_long_rd_id) &&
			   !(IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE) && target_long_rd_id &&
			     !net_ipv6_is_addr_mcast((struct in6_addr *)NET_IPV6_HDR(pkt)->dst))) {
			if (!dect_net_l2_association_parent_id_get(&parent_long_rd_id,
								   device_type)) {
				if (!((device_type & DECT_DEVICE_TYPE_FT) &&
				    net_ipv6_is_addr_mcast_link(
					    (struct in6_addr *)NET_IPV6_HDR(pkt)->dst))) {
					LOG_WRN("%s: IPv6: no parent and no association with "
						"target long RD ID %u (parsed from ipv dst addr "
						"%s) - drop",
						(__func__), target_long_rd_id,
						net_sprint_ipv6_addr(
							(struct in6_addr *)NET_IPV6_HDR(pkt)->dst));
					ret = -EINVAL;
					goto error;
				}

				/* FT device: forward multicasts to all children */
				uint32_t mcast_targets[
					CONFIG_DECT_CLUSTER_MAX_CHILD_ASSOCIATION_COUNT];
				int mcast_target_count = 0;

				LOG_DBG("%s: FT device: forward multicast to all children",
					(__func__));

				/* Snapshot child targets while holding mutex */
				k_mutex_lock(&associations_mutex, K_FOREVER);
				for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
					if (child_associations[i].in_use) {
						mcast_targets[mcast_target_count++] =
							child_associations[i].target_long_rd_id;
					}
				}
				k_mutex_unlock(&associations_mutex);

				/* Forward outside mutex */
				for (int i = 0; i < mcast_target_count; i++) {
					struct net_pkt *pkt_cpy = net_pkt_clone(pkt, K_NO_WAIT);
					uint32_t mcast_target_rd_id = mcast_targets[i];

					if (pkt_cpy == NULL) {
						LOG_ERR("Cannot clone pkt");
						continue;
					}
					net_pkt_set_forwarding(pkt_cpy, true);
					net_pkt_set_orig_iface(pkt_cpy, pkt->iface);
					net_pkt_set_family(pkt_cpy, AF_INET6);
					net_pkt_set_iface(pkt_cpy, iface);
					/* Set ll addr for driver level to know
					 * destination long rd id
					 */
					mcast_target_rd_id = htonl(mcast_target_rd_id);
					net_pkt_lladdr_dst(pkt_cpy)->len =
						sizeof(mcast_target_rd_id);
					memcpy(net_pkt_lladdr_dst(pkt_cpy)->addr,
					       &mcast_target_rd_id,
					       net_pkt_lladdr_dst(pkt_cpy)->len);
					ret = dect_net_l2_transmit_ll(iface, pkt_cpy);
					if (ret < 0) {
						LOG_ERR("%s: iface %p send error %d for multicast "
							"forward",
							(__func__), iface, ret);
						net_pkt_unref(pkt_cpy);
					} else {
						LOG_DBG("%s (iface %p): multicast forwarded to "
							"long rd id %u (%d bytes)",
							(__func__), iface,
							ntohl(mcast_target_rd_id),
							ret);
					}
				}
				if (ret < 0) {
					LOG_WRN("%s: IPv6: multicast: no parent and no "
						"association with "
						"target long RD ID %u (parsed from ipv dst "
						"addr %s) - drop",
						(__func__), target_long_rd_id,
						net_sprint_ipv6_addr(
							(struct in6_addr *)NET_IPV6_HDR(pkt)
								->dst));
					ret = -EINVAL;
					goto error;
				}
				net_pkt_unref(pkt);
				return ret;
			}
			/* else: use parent long RD ID */
			target_long_rd_id = parent_long_rd_id;
		}
		LOG_DBG("IPv6 send: target_long_rd_id %u to ipv6 addr %s", target_long_rd_id,
			net_sprint_ipv6_addr((struct in6_addr *)NET_IPV6_HDR(pkt)->dst));

		/* Set ll addr for driver level to know destination long rd id */
		target_long_rd_id = htonl(target_long_rd_id);
		net_pkt_lladdr_dst(pkt)->len = sizeof(target_long_rd_id);
		memcpy(net_pkt_lladdr_dst(pkt)->addr, &target_long_rd_id,
		       net_pkt_lladdr_dst(pkt)->len);

		goto send;
	} else if (IS_ENABLED(CONFIG_NET_SOCKETS_PACKET) && net_pkt_family(pkt) == AF_PACKET) {
		enum net_sock_type socket_type;

		context = net_pkt_context(pkt);
		if (!context) {
			LOG_DBG("AF_PACKET: No context in the packet");
			ret = -EINVAL;
			goto error;
		}

		socket_type = net_context_get_type(context);
		if (socket_type == SOCK_DGRAM) {
			struct sockaddr_ll *dst_addr = (struct sockaddr_ll *)&context->remote;

			target_long_rd_id =
				dect_utils_lib_dst_long_rd_id_get_from_dst_sock_ll_addr(
					dst_addr);
			if (dect_net_l2_association_exists(target_long_rd_id) ||
			    (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE) && target_long_rd_id)) {
				struct sockaddr_ll_ptr *src_addr =
					(struct sockaddr_ll_ptr *)&context->local;

				/* Set destination to pkt for the driver level */
				__ASSERT_NO_MSG(dst_addr->sll_halen <=
						sizeof(net_pkt_lladdr_dst(pkt)->addr));

				memcpy(net_pkt_lladdr_dst(pkt)->addr, dst_addr->sll_addr,
				       dst_addr->sll_halen);
				net_pkt_lladdr_dst(pkt)->len = dst_addr->sll_halen;

				__ASSERT_NO_MSG(src_addr->sll_halen <=
						sizeof(net_pkt_lladdr_src(pkt)->addr));
				memcpy(net_pkt_lladdr_src(pkt)->addr, src_addr->sll_addr,
				       src_addr->sll_halen);
				net_pkt_lladdr_src(pkt)->len = src_addr->sll_halen;

				goto send;
			} else {
				LOG_WRN("No association with target %u - drop", target_long_rd_id);
				ret = -EINVAL;
				goto error;
			}

			/* Send the packet as it is */
			goto send;
		} else {
			/* Others not supported */
			LOG_ERR("Socket type %d not supported", socket_type);
			ret = -EINVAL;
			goto error;
		}
	} else {
		/* Others not yet supported */
		LOG_ERR("Packet type %d not supported", net_pkt_family(pkt));
		ret = -EINVAL;
		goto error;
	}
send:
	ret = dect_net_l2_transmit_ll(iface, pkt);
	if (ret < 0) {
		goto error;
	}

	return ret;
error:
	LOG_ERR("%s: iface %p send error %d", (__func__), iface, ret);
	return ret;
}

static int dect_net_l2_enable(struct net_if *iface, bool state)
{
	LOG_DBG("%s: iface %p %s", (__func__), iface, state ? "up" : "down");

	return 0;
}

/**
 * @brief Get DECT L2 interface flags
 *
 * Returns current interface state flags (UP/DOWN) for Zephyr networking core.
 * Used by network stack to determine interface capabilities and status.
 *
 * @param iface Network interface
 * @return Current interface flags (NET_L2_MULTICAST typically)
 */
static enum net_l2_flags dect_net_l2_flags(struct net_if *iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	return ctx->flags;
}

/**
 * @brief DECT L2 layer registration with Zephyr networking stack
 *
 * Registers DECT as a custom L2 protocol with Zephyr networking core.
 */
NET_L2_INIT(DECT_L2, dect_net_l2_recv, dect_net_l2_send, dect_net_l2_enable, dect_net_l2_flags);

void dect_net_l2_init(struct net_if *iface, struct dect_settings *initial_settings)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	struct net_if_addr *ifaddr;
	struct in6_addr iid;

	LOG_DBG("Initializing DECT L2 %p for iface %d (%p)", ctx, net_if_get_by_iface(iface),
		iface);

	net_if_flag_set(iface, NET_IF_IPV6);
	net_if_flag_set(iface, NET_IF_IPV6_NO_ND);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
	net_if_flag_set(iface, NET_IF_IPV6_NO_MLD);
#endif
	net_if_dormant_on(iface);
#if defined(CONFIG_DECT_NR_RPC_SERVER)
	if (dect_net_l2_link_state_cb) {
		dect_net_l2_link_state_cb(iface);
	}
#endif
	ctx->network_id = initial_settings->identities.network_id;
	ctx->transmitter_long_rd_id = initial_settings->identities.transmitter_long_rd_id;
	ctx->device_type = initial_settings->device_type;
	ctx->ipv6_prefix_cfg.prefix_len = 0; /* No prefix by default */

	/* Add link-local address */
	dect_utils_lib_net_ipv6_addr_create_iid(&iid, net_if_get_link_addr(iface));
	ifaddr = net_if_ipv6_addr_add(iface, &iid, NET_ADDR_AUTOCONF, 0);
	if (!ifaddr) {
		LOG_ERR("%s: cannot add address to interface %p", (__func__), iface);
	} else {
		/* As DAD is disabled in dect net iface,
		 * we need to mark the address as a preferred one.
		 */
		ifaddr->addr_state = NET_ADDR_PREFERRED;
		ctx->local_ipv6_addr = iid;
	}
}

static void dect_net_l2_join_ipv6_mdns_group(struct net_if *iface)
{
	struct in6_addr ipv6mr_multiaddr;
	int ret;

	/* Well known IPv6 ff02::fb address */
	net_ipv6_addr_create(&ipv6mr_multiaddr, 0xff02, 0, 0, 0, 0, 0, 0, 0x00fb);

	ret = net_ipv6_mld_join(iface, &ipv6mr_multiaddr);
	if (ret < 0) {
		LOG_DBG("Iface %p, cannot join mDNS (ff02::fb) IPv6 multicast group (%d)", iface,
			ret);
	} else {
		LOG_DBG("Iface %p, joined mDNS (ff02::fb) IPv6 multicast group", iface);
	}
}

void dect_net_l2_parent_association_created(struct net_if *iface, uint32_t target_long_rd_id,
					    struct dect_net_ipv6_prefix_config *ipv6_prefix_config)
{
	struct dect_net_l2_association_data *assoc = NULL;

	LOG_DBG("dect_net_l2_parent_association_created: iface %p target_long_rd_id %u", iface,
		target_long_rd_id);

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (!parent_associations[i].in_use) {
			parent_associations[i].in_use = true;
			parent_associations[i].target_long_rd_id = target_long_rd_id;
			assoc = &parent_associations[i];
			break;
		}
	}
	/* We support only one parent */
	__ASSERT_NO_MSG(assoc != NULL);
	__ASSERT_NO_MSG(IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE) ||
			 dect_net_l2_association_count_get_unlocked() == 1);
	k_mutex_unlock(&associations_mutex);

	/* Do external calls outside of mutex to avoid lock ordering issues */
	dect_net_l2_ipv6_addressing_parent_added_handle(
		assoc, iface, target_long_rd_id, ipv6_prefix_config);
	dect_mgmt_parent_association_created_evt(iface, target_long_rd_id);
	net_if_dormant_off(iface);
#if defined(CONFIG_DECT_NR_RPC_SERVER)
	if (dect_net_l2_link_state_cb) {
		dect_net_l2_link_state_cb(iface);
	}
#endif
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	dect_net_l2_cdd_client_on_parent_associated(iface, target_long_rd_id);
#endif
	dect_net_l2_join_ipv6_mdns_group(iface);
}

int dect_net_l2_child_association_created(struct net_if *iface, uint32_t child_long_rd_id)
{
	struct dect_net_l2_association_data *assoc = NULL;
	bool first_child = false;

	LOG_DBG("dect_net_l2_child_association_created: iface %p child_long_rd_id %u", iface,
		child_long_rd_id);

	k_mutex_lock(&associations_mutex, K_FOREVER);

	/* Search for existing association */
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use &&
			child_associations[i].target_long_rd_id == child_long_rd_id) {
			LOG_INF("Re-association with child_long_rd_id %u", child_long_rd_id);
			k_mutex_unlock(&associations_mutex);
			goto send_event;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (!child_associations[i].in_use) {
			child_associations[i].in_use = true;
			child_associations[i].target_long_rd_id = child_long_rd_id;
			assoc = &child_associations[i];
			first_child = (dect_net_l2_association_count_get_unlocked() == 1);
			break;
		}
	}
	k_mutex_unlock(&associations_mutex);

	if (assoc == NULL) {
		LOG_WRN("No free slot for child association (long rd id %u)", child_long_rd_id);
		return -ENOSPC;
	}

	/* Do external calls outside of mutex to avoid lock ordering issues */
	dect_net_l2_ipv6_addressing_child_added_handle(
		assoc, iface, child_long_rd_id, first_child);

send_event:
	dect_mgmt_child_association_created_evt(iface, child_long_rd_id);

	/* Put the carrier on if this was the first association */
	if (first_child) {
		net_if_dormant_off(iface);
#if defined(CONFIG_DECT_NR_RPC_SERVER)
		if (dect_net_l2_link_state_cb) {
			dect_net_l2_link_state_cb(iface);
		}
#endif
		dect_net_l2_join_ipv6_mdns_group(iface);
	}

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	dect_net_l2_cdd_server_sync_local_hc_contexts(iface);
	dect_net_l2_cdd_server_on_association_changed(iface);
#endif

	return 0;
}

/**
 * @brief Check if there are no associations (caller must hold associations_mutex)
 *
 * @note This function must be called with associations_mutex held.
 */
static bool dect_net_l2_no_associations_unlocked(void)
{
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use) {
			return false;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use) {
			return false;
		}
	}
	return true;
}

void dect_net_l2_association_removed(struct net_if *iface, uint32_t long_rd_id,
				     enum dect_association_release_cause cause,
				     bool neighbor_initiated)
{
	struct dect_net_l2_association_data *assoc = NULL;
	enum dect_neighbor_role role = DECT_NEIGHBOR_ROLE_CHILD;
	bool no_associations = false;

	LOG_DBG("dect_net_l2_association_removed: iface %p, "
		"long_rd_id %u, release_cause %d", iface, long_rd_id, cause);

	k_mutex_lock(&associations_mutex, K_FOREVER);

	/* Search in child associations */
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use &&
		    child_associations[i].target_long_rd_id == long_rd_id) {
			child_associations[i].in_use = false;
			assoc = &child_associations[i];
			role = DECT_NEIGHBOR_ROLE_CHILD;
			no_associations = dect_net_l2_no_associations_unlocked();
			break;
		}
	}

	/* Search in parent associations if not found */
	if (assoc == NULL) {
		for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
			if (parent_associations[i].in_use &&
			    parent_associations[i].target_long_rd_id == long_rd_id) {
				parent_associations[i].in_use = false;
				assoc = &parent_associations[i];
				role = DECT_NEIGHBOR_ROLE_PARENT;
				no_associations = dect_net_l2_no_associations_unlocked();
				break;
			}
		}
	}

	k_mutex_unlock(&associations_mutex);

	if (assoc == NULL) {
		LOG_WRN("Association not found for long_rd_id %u", long_rd_id);
		return;
	}

	/* Do external calls outside of mutex to avoid lock ordering issues */
	if (role == DECT_NEIGHBOR_ROLE_CHILD) {
		dect_net_l2_ipv6_addressing_child_removed_handle(assoc, iface, long_rd_id);
	} else {
		dect_net_l2_ipv6_parent_addressing_removed_handle(assoc, iface, long_rd_id);
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
		dect_net_l2_cdd_client_on_parent_removed(iface);
#elif defined(CONFIG_NET_L2_DECT_CVG)
		{
			struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);

			l2_ctx->cvg_hc_ready = false;
			l2_ctx->cvg_cdd_received = false;
		}
#endif
	}

	if (role == DECT_NEIGHBOR_ROLE_CHILD) {
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
		dect_net_l2_cdd_server_on_association_changed(iface);
#endif
	}

	dect_mgmt_association_released_evt(iface, long_rd_id, role, neighbor_initiated, cause);

	/* If this was the last association, set interface as dormant */
	if (no_associations) {
		net_if_dormant_on(iface);
#if defined(CONFIG_DECT_NR_RPC_SERVER)
		if (dect_net_l2_link_state_cb) {
			dect_net_l2_link_state_cb(iface);
		}
#endif
	}
}

void dect_net_l2_cluster_created(struct net_if *iface)
{
	bool no_associations;

	k_mutex_lock(&associations_mutex, K_FOREVER);
	no_associations = dect_net_l2_no_associations_unlocked();
	k_mutex_unlock(&associations_mutex);

	/* With a parent or children the association handlers own the addressing. */
	if (no_associations) {
		dect_net_l2_ipv6_own_addressing_update(iface);
	}
}

void dect_net_l2_settings_changed(struct net_if *iface,
				  struct dect_settings *driver_current_settings)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	uint32_t prev_tx_rd = ctx->transmitter_long_rd_id;
	bool no_associations;

	/* Update needed settings in our side to context. Without associations the link-local
	 * address follows the new link address now. Other addressing is updated when a
	 * cluster or the first association is created.
	 */
	ctx->network_id = driver_current_settings->identities.network_id;
	ctx->transmitter_long_rd_id = driver_current_settings->identities.transmitter_long_rd_id;
	ctx->device_type = driver_current_settings->device_type;

	k_mutex_lock(&associations_mutex, K_FOREVER);
	no_associations = dect_net_l2_no_associations_unlocked();
	k_mutex_unlock(&associations_mutex);
	if (no_associations) {
		dect_net_l2_ipv6_addressing_settings_changed_handle(iface);
	}

	if (IS_ENABLED(CONFIG_NET_L2_DECT_BR) && prev_tx_rd != ctx->transmitter_long_rd_id) {
		dect_net_l2_sink_reapply_prefix_for_tx_rd(iface);
	}
}

void dect_net_l2_parent_ipv6_config_changed(struct net_if *iface, uint32_t parent_long_rd_id,
					    struct dect_net_ipv6_prefix_config *ipv6_prefix_config)
{
	struct dect_net_l2_association_data *assoc_data;

	k_mutex_lock(&associations_mutex, K_FOREVER);
	assoc_data = dect_net_l2_association_ref_get_unlocked(parent_long_rd_id);
	k_mutex_unlock(&associations_mutex);

	if (assoc_data) {
		dect_net_l2_ipv6_addressing_parent_changed_handle(
			assoc_data, iface, parent_long_rd_id,
			ipv6_prefix_config);
	}
}

uint8_t dect_net_l2_cdd_application_sequence_get(struct net_if *iface)
{
#if defined(CONFIG_NET_L2_DECT_CDD)
	uint32_t parent_long_rd_id;

	if (iface == NULL) {
		return 0U;
	}
	if (dect_net_l2_association_parent_long_rd_id(iface, &parent_long_rd_id)) {
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
		uint8_t asn;

		return dect_net_l2_cdd_cdc_metadata_get(NULL, &asn) ? asn : 0U;
#else
		return 0U;
#endif
	}
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	if (((struct dect_net_l2_context *)net_if_l2_data(iface))->device_type &
	    DECT_DEVICE_TYPE_FT) {
		return dect_net_l2_cdd_server_profile_asn_get();
	}
#endif
#else
	ARG_UNUSED(iface);
#endif
	return 0U;
}

void dect_net_l2_parent_route_info_changed(struct net_if *iface, uint32_t parent_long_rd_id,
					   const struct dect_route_info *route_info)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	if (iface == NULL || route_info == NULL) {
		return;
	}
	dect_net_l2_cdd_client_on_parent_route_info(iface, parent_long_rd_id,
						    route_info->sink_address,
						    route_info->application_sequence_number);
#else
	ARG_UNUSED(iface);
	ARG_UNUSED(parent_long_rd_id);
	ARG_UNUSED(route_info);
#endif
}

#if defined(CONFIG_NET_IPV6)
bool dect_net_l2_parent_ipv6_addr_get(struct net_in6_addr *addr)
{
	struct dect_net_l2_association_data *parent;

	if (addr == NULL) {
		return false;
	}

	k_mutex_lock(&associations_mutex, K_FOREVER);
	parent = NULL;
	for (int i = 0; i < ARRAY_SIZE(parent_associations); i++) {
		if (parent_associations[i].in_use) {
			parent = &parent_associations[i];
			break;
		}
	}
	if (parent == NULL) {
		k_mutex_unlock(&associations_mutex);
		return false;
	}

	if (parent->global_ipv6_addr_set) {
		net_ipv6_addr_copy_raw(addr->s6_addr, parent->global_ipv6_addr.s6_addr);
	} else if (parent->local_ipv6_addr_set) {
		net_ipv6_addr_copy_raw(addr->s6_addr, parent->local_ipv6_addr.s6_addr);
	} else {
		k_mutex_unlock(&associations_mutex);
		return false;
	}

	k_mutex_unlock(&associations_mutex);
	return true;
}
#endif /* CONFIG_NET_IPV6 */

/**
 * @brief Handle sink IPv6 configuration changes
 *
 * Called by L2 sink module when this device (acting as FT/sink) receives new IPv6 prefix
 * configuration from external network. Updates own addressing and propagates
 * changes to all child devices in the DECT cluster.
 *
 * Process:
 * 1. Update own IPv6 addressing with new prefix
 * 2. Remove old global addresses from all children
 * 3. Add new global addresses to all associated children
 * 4. Ensure proper neighbor discovery for updated addresses
 *
 * Typically occurs when:
 * - FT device receives new prefix from network infrastructure
 * - Global prefix delegation changes
 * - Network reconnection with different addressing
 *
 * @param iface Network interface
 * @param ipv6_prefix_config New IPv6 prefix configuration for sink
 */
void dect_net_l2_sink_ipv6_config_changed(struct net_if *iface,
					  struct dect_net_ipv6_prefix_config *ipv6_prefix_config)
{
	struct dect_net_l2_context *l2_ctx = net_if_l2_data(iface);
	bool update_global = false;

	__ASSERT_NO_MSG(iface);
	__ASSERT_NO_MSG(ipv6_prefix_config);
	__ASSERT_NO_MSG(l2_ctx);

	/* Update our addressing */
	update_global = dect_net_l2_ipv6_addressing_sink_changed_handle(
		iface, ipv6_prefix_config);

	k_mutex_lock(&associations_mutex, K_FOREVER);

	/* Update children, by first removing all global nbrs */
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (child_associations[i].in_use) {
			dect_net_l2_ipv6_global_addressing_child_removed_handle(
				&child_associations[i], iface);
		}
	}

	/* Then update / add global neighbors */
	if (update_global) {
		for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
			if (child_associations[i].in_use) {
				dect_net_l2_ipv6_global_addressing_child_changed_handle(
					l2_ctx, &child_associations[i], iface);
			}
		}
	}
	k_mutex_unlock(&associations_mutex);

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	if (update_global || ipv6_prefix_config->prefix_len == 0U) {
		dect_net_l2_cdd_server_profile_revision_notify(iface);
	} else {
		dect_net_l2_cdd_server_sync_local_hc_contexts(iface);
	}
#endif
}

bool dect_net_l2_child_global_ipv6_match(const struct in6_addr *addr)
{
	bool match = false;

	if (addr == NULL) {
		return false;
	}

	k_mutex_lock(&associations_mutex, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		if (!child_associations[i].in_use ||
		    !child_associations[i].global_ipv6_addr_set) {
			continue;
		}

		if (net_ipv6_addr_cmp(&child_associations[i].global_ipv6_addr, addr)) {
			match = true;
			break;
		}
	}
	k_mutex_unlock(&associations_mutex);

	return match;
}

/*
 * Child global IPv6 membership test intended for use from Zephyr
 * net_pkt_filter rule callbacks. The pkt_filter framework evaluates
 * rule tests with a k_spinlock held (IRQs disabled), which forbids any
 * blocking call inside the test. This helper is therefore implemented
 * without taking associations_mutex: reads are unsynchronised and a
 * slot mutation concurrent with this read may at most yield a single
 * false-negative result for the in-flight call. Writers in this file
 * continue to serialise on associations_mutex among themselves.
 *
 * Do not reuse from other call sites; use dect_net_l2_child_global_ipv6_match()
 * when an exact answer is required.
 */
bool dect_net_l2_npf_child_global_ipv6_match(const struct in6_addr *addr)
{
	if (addr == NULL) {
		return false;
	}

	for (int i = 0; i < ARRAY_SIZE(child_associations); i++) {
		const volatile struct dect_net_l2_association_data *slot =
			&child_associations[i];

		if (!slot->in_use || !slot->global_ipv6_addr_set) {
			continue;
		}

		if (net_ipv6_addr_cmp((const struct in6_addr *)&slot->global_ipv6_addr,
				      addr)) {
			return true;
		}
	}

	return false;
}
