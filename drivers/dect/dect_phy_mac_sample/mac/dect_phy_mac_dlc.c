/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <string.h>

#include "dect_common.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_dlc.h"

/* DLC spec: ETSI TS 103 636-5, service type 1. A flow uses one DLC service type, and a receiver
 * may lock the flow to the segmentation mode of its first PDU: complete SDUs also carry the
 * service type 1 header.
 */

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* A queue item that is a MAC Resource Allocation IE and not a DLC SDU. It has no DLC sequence
 * number and no segments, and takes its place in the order of the queue.
 */
#define DLC_TX_SDU_TYPE_RESOURCE_ALLOC 0xFF
#endif

struct dect_phy_mac_dlc_tx_sdu {
	sys_snode_t node;
	uint16_t data_len;
	uint16_t offset;
	uint16_t sequence;
	uint8_t type;
	uint8_t data[];
};

/**************************************************************************************************/

void dect_phy_mac_dlc_tx_queue_init(struct dect_phy_mac_dlc_tx_queue *queue)
{
	sys_slist_init(&queue->sdus);
	queue->sdu_count = 0;
	queue->byte_count = 0;
	queue->high_water_sdu_count = 0;
	queue->high_water_byte_count = 0;
	queue->next_sequence = 0;
}

static bool dlc_tx_queue_has_space_locked(const struct dect_phy_mac_dlc_tx_queue *queue,
					  uint16_t data_len)
{
	return queue->sdu_count < CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS &&
	       queue->byte_count + data_len <= CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES;
}

static int dlc_tx_queue_add(struct dect_phy_mac_dlc_tx_queue *queue, const uint8_t *data,
			    uint16_t data_len, uint8_t type)
{
	struct dect_phy_mac_dlc_tx_sdu *sdu;
	k_spinlock_key_t key;

	if (!data || data_len == 0 || data_len > DECT_PHY_MAC_DLC_MAX_SDU_LEN) {
		return -EINVAL;
	}

	key = k_spin_lock(&queue->lock);
	bool has_space = dlc_tx_queue_has_space_locked(queue, data_len);

	k_spin_unlock(&queue->lock, key);
	if (!has_space) {
		return -ENOBUFS;
	}

	sdu = dect_phy_mac_mem_alloc(sizeof(*sdu) + data_len);
	if (sdu == NULL) {
		return -ENOMEM;
	}
	sdu->data_len = data_len;
	sdu->offset = 0;
	sdu->type = type;
	memcpy(sdu->data, data, data_len);

	key = k_spin_lock(&queue->lock);
	if (!dlc_tx_queue_has_space_locked(queue, data_len)) {
		k_spin_unlock(&queue->lock, key);
		dect_phy_mac_mem_free(sdu);
		return -ENOBUFS;
	}
	sdu->sequence = 0;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* A MAC IE item takes no DLC sequence number, which would be a gap for the receiver */
	if (type != DLC_TX_SDU_TYPE_RESOURCE_ALLOC) {
		sdu->sequence = queue->next_sequence++ & DECT_PHY_MAC_DLC_SEQUENCE_MASK;
	}
#else
	sdu->sequence = queue->next_sequence++ & DECT_PHY_MAC_DLC_SEQUENCE_MASK;
#endif
	sys_slist_append(&queue->sdus, &sdu->node);
	queue->sdu_count++;
	queue->byte_count += data_len;
	queue->high_water_sdu_count = MAX(queue->high_water_sdu_count, queue->sdu_count);
	queue->high_water_byte_count = MAX(queue->high_water_byte_count, queue->byte_count);
	k_spin_unlock(&queue->lock, key);

	return 0;
}

uint16_t dect_phy_mac_dlc_tx_sequence_next(struct dect_phy_mac_dlc_tx_queue *queue)
{
	k_spinlock_key_t key = k_spin_lock(&queue->lock);
	uint16_t sequence = queue->next_sequence++ & DECT_PHY_MAC_DLC_SEQUENCE_MASK;

	k_spin_unlock(&queue->lock, key);
	return sequence;
}

int dect_phy_mac_dlc_tx_queue_add(struct dect_phy_mac_dlc_tx_queue *queue, const uint8_t *data,
				 uint16_t data_len)
{
	return dlc_tx_queue_add(queue, data, data_len,
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
}

int dect_phy_mac_dlc_tx_queue_add_routed(struct dect_phy_mac_dlc_tx_queue *queue,
				       const uint8_t *data, uint16_t data_len)
{
	return dlc_tx_queue_add(queue, data, data_len,
				DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING);
}

int dect_phy_mac_dlc_tx_queue_add_extension(struct dect_phy_mac_dlc_tx_queue *queue,
					  const uint8_t *data, uint16_t data_len)
{
	return dlc_tx_queue_add(queue, data, data_len, DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION);
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
int dect_phy_mac_dlc_tx_queue_add_resource_alloc(struct dect_phy_mac_dlc_tx_queue *queue,
						 const dect_phy_mac_resource_alloc_ie_t *ie)
{
	return dlc_tx_queue_add(queue, (const uint8_t *)ie, sizeof(*ie),
				DLC_TX_SDU_TYPE_RESOURCE_ALLOC);
}

bool dect_phy_mac_dlc_tx_queue_has_resource_alloc(struct dect_phy_mac_dlc_tx_queue *queue)
{
	k_spinlock_key_t key = k_spin_lock(&queue->lock);
	struct dect_phy_mac_dlc_tx_sdu *sdu;
	bool found = false;

	SYS_SLIST_FOR_EACH_CONTAINER(&queue->sdus, sdu, node) {
		if (sdu->type == DLC_TX_SDU_TYPE_RESOURCE_ALLOC) {
			found = true;
			break;
		}
	}
	k_spin_unlock(&queue->lock, key);
	return found;
}
#endif

void dect_phy_mac_dlc_tx_queue_flush(struct dect_phy_mac_dlc_tx_queue *queue)
{
	sys_slist_t flushed;
	sys_snode_t *node;
	k_spinlock_key_t key;

	key = k_spin_lock(&queue->lock);
	flushed = queue->sdus;
	sys_slist_init(&queue->sdus);
	queue->sdu_count = 0;
	queue->byte_count = 0;
	k_spin_unlock(&queue->lock, key);

	while ((node = sys_slist_get(&flushed)) != NULL) {
		dect_phy_mac_mem_free(CONTAINER_OF(node, struct dect_phy_mac_dlc_tx_sdu, node));
	}
}

uint16_t dect_phy_mac_dlc_tx_queue_sdu_count(struct dect_phy_mac_dlc_tx_queue *queue)
{
	k_spinlock_key_t key = k_spin_lock(&queue->lock);
	uint16_t count = queue->sdu_count;

	k_spin_unlock(&queue->lock, key);
	return count;
}

uint32_t dect_phy_mac_dlc_tx_queue_byte_count(struct dect_phy_mac_dlc_tx_queue *queue)
{
	k_spinlock_key_t key = k_spin_lock(&queue->lock);
	uint32_t count = queue->byte_count;

	k_spin_unlock(&queue->lock, key);
	return count;
}

void dect_phy_mac_dlc_tx_queue_stats_get(struct dect_phy_mac_dlc_tx_queue *queue,
					struct dect_phy_mac_dlc_tx_queue_stats *stats)
{
	k_spinlock_key_t key = k_spin_lock(&queue->lock);

	stats->sdu_count = queue->sdu_count;
	stats->byte_count = queue->byte_count;
	stats->high_water_sdu_count = queue->high_water_sdu_count;
	stats->high_water_byte_count = queue->high_water_byte_count;
	k_spin_unlock(&queue->lock, key);
}

/**************************************************************************************************/

static uint16_t dect_phy_mac_dlc_mac_sdu_payload_len_get(uint16_t data_len)
{
	return DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING_LEN + data_len;
}

static dect_phy_mac_ext_field_t dect_phy_mac_dlc_mac_ext_get(uint16_t payload_len)
{
	return (payload_len > UINT8_MAX) ? DECT_PHY_MAC_EXT_16BIT_LEN : DECT_PHY_MAC_EXT_8BIT_LEN;
}

uint16_t dect_phy_mac_dlc_mac_sdu_len_get(uint16_t data_len)
{
	uint16_t payload_len = dect_phy_mac_dlc_mac_sdu_payload_len_get(data_len);
	dect_phy_mac_mux_header_t mux_header = {
		.mac_ext = dect_phy_mac_dlc_mac_ext_get(payload_len),
		.ie_type = DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1,
	};

	return dect_phy_mac_pdu_mux_header_length_get(&mux_header) + payload_len;
}

static int dlc_tx_occasion(struct dect_phy_mac_dlc_tx_queue *queue, uint8_t flow_ie_type,
			   uint16_t max_bytes, sys_dlist_t *mac_sdu_list, bool single)
{
	int used_bytes = 0;

	while (true) {
		struct dect_phy_mac_dlc_tx_sdu *sdu;
		dect_phy_mac_sdu_t *mac_sdu;
		sys_snode_t *node;
		uint16_t mac_sdu_len;
		uint16_t data_len;
		uint16_t header_len;
		uint16_t complete_len;
		bool segmented;
		k_spinlock_key_t key;

		key = k_spin_lock(&queue->lock);
		node = sys_slist_peek_head(&queue->sdus);
		if (node == NULL) {
			k_spin_unlock(&queue->lock, key);
			break;
		}
		sdu = CONTAINER_OF(node, struct dect_phy_mac_dlc_tx_sdu, node);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		if (sdu->type == DLC_TX_SDU_TYPE_RESOURCE_ALLOC) {
			dect_phy_mac_resource_alloc_ie_t ie;
			dect_phy_mac_mux_header_t ie_mux = {.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN};
			uint16_t ie_len;

			memcpy(&ie, sdu->data, sizeof(ie));
			ie_len = dect_phy_mac_pdu_mux_header_length_get(&ie_mux) +
				 dect_phy_mac_pdu_resource_alloc_ie_length_get(&ie, false);
			if (ie_len > max_bytes - used_bytes) {
				k_spin_unlock(&queue->lock, key);
				break;
			}
			mac_sdu = dect_phy_mac_pdu_resource_alloc_sdu_alloc(&ie);
			if (mac_sdu == NULL) {
				k_spin_unlock(&queue->lock, key);
				return (used_bytes > 0) ? used_bytes : -ENOMEM;
			}
			(void)sys_slist_get(&queue->sdus);
			queue->sdu_count--;
			queue->byte_count -= sdu->data_len;
			dect_phy_mac_mem_free(sdu);
			k_spin_unlock(&queue->lock, key);
			sys_dlist_append(mac_sdu_list, &mac_sdu->dnode);
			used_bytes += ie_len;
			if (single) {
				break;
			}
			continue;
		}
#endif
		data_len = sdu->data_len - sdu->offset;
		complete_len = single ? data_len + DECT_PHY_MAC_DLC_SINGLE_SDU_OVERHEAD :
			dect_phy_mac_dlc_mac_sdu_len_get(data_len);
		segmented = sdu->offset ||
			complete_len > max_bytes - used_bytes ||
			data_len > DECT_DATA_MAX_LEN;
		header_len = sdu->offset ? 4 : 2;
		data_len = MIN(data_len, DECT_DATA_MAX_LEN);
		while (data_len) {
			dect_phy_mac_mux_header_t mux = {
				.mac_ext = single ? DECT_PHY_MAC_EXT_16BIT_LEN :
					dect_phy_mac_dlc_mac_ext_get(header_len + data_len),
			};

			mac_sdu_len = dect_phy_mac_pdu_mux_header_length_get(&mux) +
				header_len + data_len;
			if (mac_sdu_len <= max_bytes - used_bytes) {
				break;
			}
			data_len--;
		}
		if (!data_len) {
			k_spin_unlock(&queue->lock, key);
			break;
		}
		mac_sdu = dect_phy_mac_sdu_alloc(data_len);
		if (mac_sdu == NULL) {
			k_spin_unlock(&queue->lock, key);
			return (used_bytes > 0) ? used_bytes : -ENOMEM;
		}
		mac_sdu->mux_header.ie_type = flow_ie_type;
		mac_sdu->mux_header.payload_length = header_len + data_len;
		mac_sdu->mux_header.mac_ext = single ? DECT_PHY_MAC_EXT_16BIT_LEN :
			dect_phy_mac_dlc_mac_ext_get(mac_sdu->mux_header.payload_length);
		mac_sdu->message_type = DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU;
		mac_sdu->message.data_sdu.dlc_ie_type = sdu->type;
		mac_sdu->message.data_sdu.seg_info = !segmented ? DECT_PHY_MAC_DLC_SI_COMPLETE :
			!sdu->offset ? DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT :
			sdu->offset + data_len == sdu->data_len ? DECT_PHY_MAC_DLC_SI_LAST_SEGMENT :
								DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT;
		mac_sdu->message.data_sdu.seq_nbr = sdu->sequence;
		mac_sdu->message.data_sdu.seg_offset = sdu->offset;
		mac_sdu->message.data_sdu.data_length = data_len;
		memcpy(mac_sdu->message.data_sdu.data, sdu->data + sdu->offset, data_len);
		sdu->offset += data_len;
		queue->byte_count -= data_len;
		if (sdu->offset == sdu->data_len) {
			(void)sys_slist_get(&queue->sdus);
			queue->sdu_count--;
			dect_phy_mac_mem_free(sdu);
		}
		k_spin_unlock(&queue->lock, key);

		sys_dlist_append(mac_sdu_list, &mac_sdu->dnode);
		used_bytes += mac_sdu_len;
		if (single) {
			break;
		}
	}

	return used_bytes;
}

int dect_phy_mac_dlc_tx_occasion(struct dect_phy_mac_dlc_tx_queue *queue, uint8_t flow_ie_type,
				 uint16_t max_bytes, sys_dlist_t *mac_sdu_list)
{
	return dlc_tx_occasion(queue, flow_ie_type, max_bytes, mac_sdu_list, false);
}

int dect_phy_mac_dlc_tx_fragment(struct dect_phy_mac_dlc_tx_queue *queue, uint8_t flow_ie_type,
				uint16_t max_bytes, sys_dlist_t *mac_sdu_list)
{
	return dlc_tx_occasion(queue, flow_ie_type, max_bytes, mac_sdu_list, true);
}
