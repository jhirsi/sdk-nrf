/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file
 * @brief DECT NR+ L2 hooks for DECT NR+ RPC server (experimental).
 */

#ifndef DECT_NET_L2_RPC_H_
#define DECT_NET_L2_RPC_H_

#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(CONFIG_DECT_NR_RPC_SERVER) || defined(__DOXYGEN__)

/**
 * @defgroup dect_net_l2_rpc DECT NR+ L2 RPC server hooks
 * @ingroup dect_rpc
 * @{
 */

/**
 * @brief Handle an IPv6 packet received on the DECT iface for RPC forwarding.
 *
 * Called from dect_net_l2_recv() when the RPC client session is active.
 * Do not unref @p pkt; L2 unrefs it after return.
 *
 * @param iface DECT network interface.
 * @param pkt   Received packet.
 */
typedef void (*dect_net_l2_rpc_forward_cb_t)(struct net_if *iface, struct net_pkt *pkt);

/**
 * @brief Register the RPC forward callback.
 *
 * @param cb Callback, or NULL to clear. Only one callback is stored.
 */
void dect_net_l2_rpc_forward_register(dect_net_l2_rpc_forward_cb_t cb);

/**
 * @brief Notify that DECT iface link state may have changed.
 *
 * @param iface DECT network interface.
 */
typedef void (*dect_net_l2_link_state_cb_t)(struct net_if *iface);

/**
 * @brief Register the link-state callback.
 *
 * @param cb Callback, or NULL to clear. Only one callback is stored.
 */
void dect_net_l2_link_state_register(dect_net_l2_link_state_cb_t cb);

/**
 * @brief Enable or disable RPC forwarding of received IPv6 in dect_net_l2_recv().
 *
 * @param connected true to forward to the registered forward callback; false for local L2 RX.
 */
void dect_net_l2_rpc_client_set_connected(bool connected);

#if defined(CONFIG_DECT_NR_RPC_SERVER_REMOTE_SINK) || defined(__DOXYGEN__)
/**
 * @brief Apply remote sink uplink state pushed by an RPC client border router.
 *
 * Updates the DECT sink /96 prefix (from the delegated /64 + own long RD ID),
 * stores upstream DNS servers for the CDD server profile, and notifies L2/CDD.
 *
 * @param up         true when the remote uplink has a usable global /64 prefix.
 * @param gua_prefix Delegated /64 prefix (required when @p up is true).
 * @param dns_addrs  Optional array of upstream IPv6 DNS server addresses.
 * @param dns_count  Number of entries in @p dns_addrs.
 * @return 0 on success, negative errno on error.
 */
int dect_net_l2_sink_remote_update(bool up, const struct in6_addr *gua_prefix,
				   const struct in6_addr *dns_addrs, size_t dns_count);
#endif /* CONFIG_DECT_NR_RPC_SERVER_REMOTE_SINK || __DOXYGEN__ */

/** @} */

#endif /* CONFIG_DECT_NR_RPC_SERVER || __DOXYGEN__ */

#ifdef __cplusplus
}
#endif

#endif /* DECT_NET_L2_RPC_H_ */
