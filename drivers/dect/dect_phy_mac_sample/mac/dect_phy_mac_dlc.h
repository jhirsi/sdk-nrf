/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_DLC_H
#define DECT_PHY_MAC_DLC_H

#include <zephyr/kernel.h>
#include <zephyr/sys/slist.h>
#include <zephyr/sys/dlist.h>

#include "dect_phy_mac_pdu.h"

#define DECT_PHY_MAC_DLC_MAX_SDU_LEN 1536
#define DECT_PHY_MAC_DLC_SEQUENCE_MASK 0x3ff

/* Three-byte MAC MUX header and DLC service type 1 header of a complete SDU */
#define DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD \
	(3 + DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING_LEN)

/* DLC TX queue towards one peer. All functions are safe to call from ISR context. */
struct dect_phy_mac_dlc_tx_queue_stats {
	uint16_t sdu_count;
	uint32_t byte_count;
	uint16_t high_water_sdu_count;
	uint32_t high_water_byte_count;
};

struct dect_phy_mac_dlc_tx_queue {
	sys_slist_t sdus;
	uint16_t sdu_count;
	uint32_t byte_count;
	uint16_t high_water_sdu_count;
	uint32_t high_water_byte_count;
	uint16_t next_sequence;
	struct k_spinlock lock;
};

/******************************************************************************/

void dect_phy_mac_dlc_tx_queue_init(struct dect_phy_mac_dlc_tx_queue *queue);

/* Copies the given DLC SDU to the end of the queue.
 * Returns -ENOBUFS if the queue is full and -ENOMEM if out of heap.
 */
int dect_phy_mac_dlc_tx_queue_add(struct dect_phy_mac_dlc_tx_queue *queue, const uint8_t *data,
				  uint16_t data_len);
int dect_phy_mac_dlc_tx_queue_add_routed(struct dect_phy_mac_dlc_tx_queue *queue,
				       const uint8_t *data, uint16_t data_len);
int dect_phy_mac_dlc_tx_queue_add_extension(struct dect_phy_mac_dlc_tx_queue *queue,
					  const uint8_t *data, uint16_t data_len);

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* Copies a Resource Allocation IE to the end of the queue. The IE is sent as a MAC IE in the
 * next TX occasion, in the order of the queue, and has no DLC header or sequence number.
 * Returns -ENOBUFS if the queue is full and -ENOMEM if out of heap.
 */
int dect_phy_mac_dlc_tx_queue_add_resource_alloc(struct dect_phy_mac_dlc_tx_queue *queue,
						 const dect_phy_mac_resource_alloc_ie_t *ie);
/* True if any queued item is a MAC Resource Allocation IE */
bool dect_phy_mac_dlc_tx_queue_has_resource_alloc(struct dect_phy_mac_dlc_tx_queue *queue);
#endif

void dect_phy_mac_dlc_tx_queue_flush(struct dect_phy_mac_dlc_tx_queue *queue);

/* Takes the next DLC sequence number for a complete SDU sent outside the queue */
uint16_t dect_phy_mac_dlc_tx_sequence_next(struct dect_phy_mac_dlc_tx_queue *queue);

uint16_t dect_phy_mac_dlc_tx_queue_sdu_count(struct dect_phy_mac_dlc_tx_queue *queue);
uint32_t dect_phy_mac_dlc_tx_queue_byte_count(struct dect_phy_mac_dlc_tx_queue *queue);
void dect_phy_mac_dlc_tx_queue_stats_get(struct dect_phy_mac_dlc_tx_queue *queue,
					struct dect_phy_mac_dlc_tx_queue_stats *stats);

/* Encoded MAC SDU length (MAC MUX header + DLC header + data) for a DLC SDU of given length */
uint16_t dect_phy_mac_dlc_mac_sdu_len_get(uint16_t data_len);

/* TX occasion towards the peer: dequeues complete SDUs or segments fitting max_bytes, all with
 * the DLC service type 1 header, and appends them as MAC data SDUs to mac_sdu_list (to be encoded
 * with dect_phy_mac_pdu_sdus_encode()). flow_ie_type: MAC MUX IE type of the flow of the peer.
 * Returns the number of encoded bytes that were appended, or negative errno.
 */
int dect_phy_mac_dlc_tx_occasion(struct dect_phy_mac_dlc_tx_queue *queue, uint8_t flow_ie_type,
				 uint16_t max_bytes, sys_dlist_t *mac_sdu_list);
/* One staged fragment, using the client's three-byte MUX header. */
int dect_phy_mac_dlc_tx_fragment(struct dect_phy_mac_dlc_tx_queue *queue, uint8_t flow_ie_type,
				uint16_t max_bytes, sys_dlist_t *mac_sdu_list);

#endif /* DECT_PHY_MAC_DLC_H */
