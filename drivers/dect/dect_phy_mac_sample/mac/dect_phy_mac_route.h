/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_ROUTE_H
#define DECT_PHY_MAC_ROUTE_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/sys/util.h>
#include "dect_common.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_dlc.h"

/* RD-to-RD unicast header with both addresses, hop fields and sequence number. */
#define DECT_PHY_MAC_ROUTE_HEADER_LEN 13
#define DECT_PHY_MAC_ROUTE_HEADER_MAX_LEN 17
#define DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN 6
#define DECT_PHY_MAC_ROUTE_BACKEND_ID 0xfffffffeU
#define DECT_PHY_MAC_ROUTE_BROADCAST_ID 0xffffffffU

/* Routing type, ETSI TS 103 636-5 Table 5.3.4-2. */
enum dect_phy_mac_route_type {
	DECT_PHY_MAC_ROUTE_TO_BACKEND = 0,
	DECT_PHY_MAC_ROUTE_FROM_BACKEND = 3,
	DECT_PHY_MAC_ROUTE_SOURCE_ROUTED = 4,
	DECT_PHY_MAC_ROUTE_RD_TO_RD = 5,
};

/* Routing header QoS, ETSI TS 103 636-5 Table 5.3.4-1. */
enum dect_phy_mac_route_qos {
	DECT_PHY_MAC_ROUTE_QOS_LOW = 0,
	DECT_PHY_MAC_ROUTE_QOS_HIGH_DATA = 3,
	DECT_PHY_MAC_ROUTE_QOS_HIGH_SIGNALLING = 6,
};
#define DECT_PHY_MAC_ROUTE_MAX_DATA_LEN DECT_PHY_MAC_DLC_MAX_SDU_LEN

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
/* Sink source routing prefix: Next Hop extensions, the Route extension with the backend
 * routing header, and the CVG extension header.
 */
#define DECT_PHY_MAC_ROUTE_SSR_PREFIX_MAX_LEN                                                     \
	(2 + DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN + 1 +                                          \
	 (CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_HOP_LIMIT - 1) * 5)
#else
#define DECT_PHY_MAC_ROUTE_SSR_PREFIX_MAX_LEN 0
#endif

/* Writable bytes that the in-place TX functions need directly before the SDU. */
#define DECT_PHY_MAC_ROUTE_TX_HEADROOM                                                            \
	MAX(DECT_PHY_MAC_ROUTE_HEADER_MAX_LEN, DECT_PHY_MAC_ROUTE_SSR_PREFIX_MAX_LEN)

/* An omitted source or destination address is stored as the backend or broadcast ID. */
struct dect_phy_mac_route_header {
	uint32_t source;
	uint32_t destination;
	uint32_t delay;
	uint8_t hops;
	uint8_t limit;
	uint8_t sequence;
	uint8_t qos;
	enum dect_phy_mac_route_type routing_type;
	uint8_t length;
	bool hop_count_present;
	bool hop_limit_present;
	bool delay_present;
};

/* Release 2 routing header codec. Dest_Add follows from the source and destination.
 * The inner SDU belongs to the upper layer; routing does not interpret CVG.
 */
int dect_phy_mac_route_header_decode(const uint8_t *data, uint16_t length,
				     struct dect_phy_mac_route_header *header);
/* Return the encoded length, or a negative error for an invalid header. */
int dect_phy_mac_route_header_len(const struct dect_phy_mac_route_header *header);
int dect_phy_mac_route_header_encode(uint8_t *data, uint16_t size,
				     const struct dect_phy_mac_route_header *header);
/* Counters of the SDUs that this RD forwards for others (relay), and of the flow control. */
struct dect_phy_mac_route_stats {
	uint32_t forwarded;
	uint32_t dropped_queue_full;
	uint32_t dropped_memory;
	uint32_t dropped_other;
	uint32_t flow_control_sent;
};
void dect_phy_mac_route_stats_get(struct dect_phy_mac_route_stats *out);
/* True while the queue to a parent is above the flow control watermark or the MAC heap is
 * nearly full: a relay then asks its children to hold new MAC PDUs.
 */
bool dect_phy_mac_route_upstream_congested(void);
void dect_phy_mac_route_flow_control_sent(void);
/* Send locally originated data. A sink uses the backend as the source. */
int dect_phy_mac_route_tx(uint32_t destination, const uint8_t *data, uint16_t length,
			  uint8_t hop_limit);
/* Send backend data from the sink down the cluster tree. */
int dect_phy_mac_route_downlink_tx(uint32_t destination, const uint8_t *data, uint16_t length);
/* Same as the functions above, but the routing prefix is written to the
 * DECT_PHY_MAC_ROUTE_TX_HEADROOM bytes before data instead of to a copy of the SDU.
 * The next-hop DLC queue then holds the only copy of a full-MTU SDU.
 */
int dect_phy_mac_route_tx_in_place(uint32_t destination, uint8_t *data, uint16_t length,
				   uint8_t hop_limit);
int dect_phy_mac_route_downlink_tx_in_place(uint32_t destination, uint8_t *data,
					    uint16_t length);
/* Route data from a direct child without Mesh support for that child, in place as above.
 * The routing header carries the child as the source, and group data skips the child.
 */
int dect_phy_mac_route_relay_tx_in_place(uint32_t source, uint32_t destination, uint8_t *data,
					 uint16_t length, uint8_t hop_limit);
/* Upper-layer delivery hook. Data excludes the routing header and is borrowed
 * until this call returns. The shell consumer logs bytes; a future L2 adapter
 * must pass them unchanged to its CVG entity.
 */
void dect_phy_mac_route_sdu_received(const struct dect_phy_mac_route_header *header,
				    const uint8_t *data, uint16_t length);
int dect_phy_mac_route_rx(uint32_t peer, uint16_t short_id, uint8_t *data, uint16_t length);
int dect_phy_mac_route_pdu_rx(const dect_phy_mac_type_header_t *type,
			     const dect_phy_mac_common_header_t *common, uint16_t short_id,
			     uint8_t *data, uint16_t length);
int dect_phy_mac_route_extension_pdu_rx(const dect_phy_mac_type_header_t *type,
				       const dect_phy_mac_common_header_t *common,
				       uint16_t short_id, uint8_t *data, uint16_t length);
/* Invalidate duplicate and cached downlink entries of a replaced or removed link. ISR safe. */
void dect_phy_mac_route_peer_reset(uint32_t peer);

/* Multicast addresses are the configured Long RD ID range. */
bool dect_phy_mac_route_is_mcast(uint32_t id);
int dect_phy_mac_route_mcast_join(uint32_t group);
int dect_phy_mac_route_mcast_leave(uint32_t group);
bool dect_phy_mac_route_mcast_is_member(uint32_t group);
int dect_phy_mac_route_mcast_groups_get(uint32_t *groups, int max_count);

#endif /* DECT_PHY_MAC_ROUTE_H */
