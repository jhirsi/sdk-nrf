/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file dect_tether_ipv6.h
 * @brief Host-leg IPv6 for DECT tether: minimal RA (default router + RDNSS + M) and optional
 *        minimal DHCPv6 server (ULA + GUA /128 derived from @c dect0).
 */

#ifndef DECT_TETHER_IPV6_H__
#define DECT_TETHER_IPV6_H__

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct net_if;
struct net_in6_addr;

/**
 * @defgroup dect_tether_ipv6 DECT IPv6 tethering library
 * @brief IPv6 gateway for a tethered host on Ethernet with a DECT NR+ uplink.
 *
 * @{
 */

/**
 * @brief Start RA and/or DHCPv6 server (Kconfig).
 *
 * Call after nrf_modem_lib_init() and with the network stack initialized.
 *
 * @return 0 on success, negative errno on failure.
 */
int dect_tether_ipv6_init(void);

/**
 * @brief Stop RA and DHCPv6 server threads or handlers.
 */
void dect_tether_ipv6_deinit(void);

/**
 * @brief Ethernet leg toward the tethered host (Kconfig name or first Ethernet).
 */
struct net_if *dect_tether_ipv6_host_eth_iface(void);

/**
 * @brief True when @p dst is the active DHCPv6 ULA or GUA on the tethered host.
 *
 * With application-core MAC and IPv6 tethering, those /128s embed the PT long RD ID
 * but live on the PC (not on dect0). DECT L2 uses this to egress on Ethernet when MAC
 * routing would otherwise treat the destination as local mesh unicast.
 */
bool dect_tether_ipv6_host_dst_is_leased(const struct net_in6_addr *dst);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* DECT_TETHER_IPV6_H__ */
