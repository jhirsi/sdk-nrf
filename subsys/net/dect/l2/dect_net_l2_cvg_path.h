/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_NET_L2_CVG_PATH_H_
#define DECT_NET_L2_CVG_PATH_H_

#include <stddef.h>
#include <stdint.h>

struct net_if;
struct net_pkt;

enum dect_net_l2_cvg_rx_verdict {
	DECT_NET_L2_CVG_RX_CONTINUE,
	DECT_NET_L2_CVG_RX_HANDLED,
};

void dect_net_l2_cvg_hc_ready_set(struct net_if *iface, bool ready);

enum dect_net_l2_cvg_rx_verdict dect_net_l2_cvg_recv(struct net_if *iface, struct net_pkt *pkt,
						     uint32_t peer_long_rd_id);

/**
 * Frame an IPv6 net_pkt in place as a CVG SDU (HC when ready, else EP 0x8002) and switch it
 * to AF_PACKET for the driver. The link-layer destination must already be set.
 * Returns SDU length or < 0; on error the packet may already be modified.
 */
int dect_net_l2_cvg_frame_tx_pkt(struct net_if *iface, struct net_pkt *pkt);

/**
 * Prepend CVG header for an AF_PACKET opaque payload using application EP @p ep_id.
 * @p ep_id must pass dect_cvg_ep_is_opaque_application() (see dect_cvg_ep.h). Link destination
 * must already be set on @p pkt.
 */
int dect_net_l2_cvg_frame_tx_opaque_pkt(struct net_pkt *pkt, uint16_t ep_id);

int dect_net_l2_cvg_dlc_send(struct net_if *iface, uint32_t dst_long_rd_id,
			     const uint8_t *sdu, size_t sdu_len);

void dect_net_l2_cdd_client_on_parent_associated(struct net_if *iface,
						 uint32_t parent_long_rd_id);

void dect_net_l2_cdd_client_on_parent_removed(struct net_if *iface);

/**
 * Parent's Route Info IE changed. Requests the CDC again when its sink or ASN differs from
 * the cached CDC (ETSI TS 103 636-5 V2.2.1, Annex C.2.1.2). ASN 0 is ignored.
 */
void dect_net_l2_cdd_client_on_parent_route_info(struct net_if *iface,
						 uint32_t parent_long_rd_id,
						 uint32_t sink_long_rd_id,
						 uint8_t application_sequence);

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
void dect_net_l2_cdd_server_on_association_changed(struct net_if *iface);
void dect_net_l2_cdd_server_schedule_broadcast_immediate(struct net_if *iface);
#endif

#endif /* DECT_NET_L2_CVG_PATH_H_ */
