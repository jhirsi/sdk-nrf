/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SSR_H
#define DECT_PHY_MAC_SSR_H

#include <errno.h>
#include <zephyr/sys/util.h>
#include "dect_phy_mac_pdu.h"

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
bool dect_phy_mac_ssr_info_get(dect_phy_mac_source_routing_t *info);
void dect_phy_mac_ssr_observe(uint32_t network, uint32_t peer, uint16_t short_id,
			     const dect_phy_mac_route_info_t *route,
			     const dect_phy_mac_source_routing_t *info);
void dect_phy_mac_ssr_peer_reset(uint32_t peer);
/* -ENOENT means no current source route; use ordinary downlink routing.
 * The prefix is written to the DECT_PHY_MAC_ROUTE_TX_HEADROOM bytes before data.
 */
int dect_phy_mac_ssr_downlink_tx(uint32_t destination, uint8_t *data, uint16_t length);
int dect_phy_mac_ssr_rx(uint32_t peer, uint16_t short_id, uint8_t *data, uint16_t length);
#else
static inline bool dect_phy_mac_ssr_info_get(dect_phy_mac_source_routing_t *info)
{
	ARG_UNUSED(info);
	return false;
}

static inline void dect_phy_mac_ssr_observe(uint32_t network, uint32_t peer, uint16_t short_id,
					   const dect_phy_mac_route_info_t *route,
					   const dect_phy_mac_source_routing_t *info)
{
	ARG_UNUSED(network);
	ARG_UNUSED(peer);
	ARG_UNUSED(short_id);
	ARG_UNUSED(route);
	ARG_UNUSED(info);
}

static inline void dect_phy_mac_ssr_peer_reset(uint32_t peer)
{
	ARG_UNUSED(peer);
}

static inline int dect_phy_mac_ssr_downlink_tx(uint32_t destination, uint8_t *data,
					     uint16_t length)
{
	ARG_UNUSED(destination);
	ARG_UNUSED(data);
	ARG_UNUSED(length);
	return -ENOENT;
}

static inline int dect_phy_mac_ssr_rx(uint32_t peer, uint16_t short_id, uint8_t *data,
				     uint16_t length)
{
	ARG_UNUSED(peer);
	ARG_UNUSED(short_id);
	ARG_UNUSED(data);
	ARG_UNUSED(length);
	return -ENOTSUP;
}
#endif

#endif /* DECT_PHY_MAC_SSR_H */
