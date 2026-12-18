/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_RPC_ETH_BR_H_
#define DECT_RPC_ETH_BR_H_

#include <stdint.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_pkt.h>

#if defined(CONFIG_DECT_NR_RPC_CLIENT_ETH_BR)
void dect_rpc_eth_br_rpc_ready(void);
void dect_rpc_eth_br_dect_prefix_sync(struct net_if *dect_iface,
				      const struct in6_addr *gua_prefix96,
				      bool present);
void dect_rpc_eth_br_learn_descendant(struct net_if *dect_iface, struct net_pkt *pkt);
#else
static inline void dect_rpc_eth_br_rpc_ready(void)
{
}

static inline void dect_rpc_eth_br_dect_prefix_sync(struct net_if *dect_iface,
						    const struct in6_addr *gua_prefix96,
						    bool present)
{
	ARG_UNUSED(dect_iface);
	ARG_UNUSED(gua_prefix96);
	ARG_UNUSED(present);
}

static inline void dect_rpc_eth_br_learn_descendant(struct net_if *dect_iface,
						    struct net_pkt *pkt)
{
	ARG_UNUSED(dect_iface);
	ARG_UNUSED(pkt);
}
#endif /* CONFIG_DECT_NR_RPC_CLIENT_ETH_BR */

#endif /* DECT_RPC_ETH_BR_H_ */
