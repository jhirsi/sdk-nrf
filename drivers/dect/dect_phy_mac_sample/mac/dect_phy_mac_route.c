/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <string.h>

#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_dlc_rx.h"
#include "dect_phy_mac_ssr.h"

#define ROUTE_CACHE_SIZE 32
#define ROUTE_CACHE_LIFETIME_MS 30000
#define ROUTE_ID_MAX 0xfffffffdU

/* Routing bitmap, ETSI TS 103 636-5 Table 5.3.4-1. */
#define ROUTE_RESERVED_MASK 0xf0
#define ROUTE_QOS_SHIFT 1
#define ROUTE_DELAY_PRESENT BIT(0)
#define ROUTE_HOP_FIELDS_SHIFT 6
#define ROUTE_DEST_ADD_SHIFT 3
#define ROUTE_FIELD_MASK 0x07

enum route_hop_fields {
	ROUTE_HOP_FIELDS_NONE = 0,
	ROUTE_HOP_FIELDS_COUNT = 1,
	ROUTE_HOP_FIELDS_BOTH = 2,
};

enum route_dest_add {
	ROUTE_DEST_ADD_BOTH = 0,
	ROUTE_DEST_ADD_BROADCAST = 1,
	ROUTE_DEST_ADD_TO_BACKEND = 2,
	ROUTE_DEST_ADD_FROM_BACKEND = 3,
	ROUTE_DEST_ADD_BACKEND_BROADCAST = 4,
};

#define ROUTE_MCAST_FIRST CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_FIRST
#define ROUTE_MCAST_COUNT CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_COUNT

BUILD_ASSERT(ROUTE_MCAST_COUNT == 0 ||
	     (ROUTE_MCAST_FIRST > 0 &&
	      (uint64_t)ROUTE_MCAST_FIRST + ROUTE_MCAST_COUNT - 1 <= ROUTE_ID_MAX),
	     "Multicast range must be within valid Long RD IDs");

static struct {
	struct k_spinlock lock;
	uint8_t sequence;
	uint8_t next;
	struct {
		bool valid;
		uint32_t source;
		uint32_t peer;
		uint32_t network;
		uint32_t local;
		uint8_t sequence;
		int64_t time;
	} entries[ROUTE_CACHE_SIZE];
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL)
	/* Cached Downlink Routing: destination is reachable through child. */
	struct {
		uint32_t destination;
		uint32_t child;
		int64_t time;
	} downlink[CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL_ENTRIES];
#endif
	uint32_t groups[CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_MEMBERSHIPS];
} route_cache;

static bool route_id_valid(uint32_t id)
{
	return id && id <= ROUTE_ID_MAX;
}

bool dect_phy_mac_route_is_mcast(uint32_t id)
{
	uint32_t first = ROUTE_MCAST_FIRST;
	uint32_t count = ROUTE_MCAST_COUNT;

	return count && id >= first && id - first < count;
}

static bool route_is_group(uint32_t id)
{
	return id == DECT_PHY_MAC_ROUTE_BROADCAST_ID || dect_phy_mac_route_is_mcast(id);
}

static bool route_is_downlink(enum dect_phy_mac_route_type type)
{
	return type == DECT_PHY_MAC_ROUTE_FROM_BACKEND || type == DECT_PHY_MAC_ROUTE_SOURCE_ROUTED;
}

static uint8_t route_dest_add_allowed(enum dect_phy_mac_route_type type)
{
	switch (type) {
	case DECT_PHY_MAC_ROUTE_TO_BACKEND:
		return BIT(ROUTE_DEST_ADD_TO_BACKEND);
	case DECT_PHY_MAC_ROUTE_SOURCE_ROUTED:
		return BIT(ROUTE_DEST_ADD_BOTH) | BIT(ROUTE_DEST_ADD_FROM_BACKEND);
	case DECT_PHY_MAC_ROUTE_FROM_BACKEND:
	case DECT_PHY_MAC_ROUTE_RD_TO_RD:
		return BIT(ROUTE_DEST_ADD_BOTH) | BIT(ROUTE_DEST_ADD_BROADCAST) |
		       BIT(ROUTE_DEST_ADD_FROM_BACKEND) | BIT(ROUTE_DEST_ADD_BACKEND_BROADCAST);
	default:
		return 0;
	}
}

static bool route_source_present(uint8_t dest_add)
{
	return dest_add == ROUTE_DEST_ADD_BOTH || dest_add == ROUTE_DEST_ADD_BROADCAST ||
	       dest_add == ROUTE_DEST_ADD_TO_BACKEND;
}

static bool route_destination_present(uint8_t dest_add)
{
	return dest_add == ROUTE_DEST_ADD_BOTH || dest_add == ROUTE_DEST_ADD_FROM_BACKEND;
}

static uint8_t route_fields_len(uint8_t dest_add, const struct dect_phy_mac_route_header *header)
{
	return 2 + (route_source_present(dest_add) ? 4 : 0) +
	       (route_destination_present(dest_add) ? 4 : 0) +
	       (header->hop_count_present ? 1 : 0) + (header->hop_limit_present ? 1 : 0) +
	       (header->delay_present ? 4 : 0) +
	       (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD ? 1 : 0);
}

static int route_dest_add_get(const struct dect_phy_mac_route_header *header)
{
	bool from_backend = header->source == DECT_PHY_MAC_ROUTE_BACKEND_ID;

	if (header->destination == DECT_PHY_MAC_ROUTE_BACKEND_ID) {
		return from_backend ? -EINVAL : ROUTE_DEST_ADD_TO_BACKEND;
	}
	if (header->destination == DECT_PHY_MAC_ROUTE_BROADCAST_ID) {
		return from_backend ? ROUTE_DEST_ADD_BACKEND_BROADCAST : ROUTE_DEST_ADD_BROADCAST;
	}
	return from_backend ? ROUTE_DEST_ADD_FROM_BACKEND : ROUTE_DEST_ADD_BOTH;
}

static int route_header_check(uint8_t dest_add, const struct dect_phy_mac_route_header *header)
{
	if (!(route_dest_add_allowed(header->routing_type) & BIT(dest_add)) ||
	    (header->qos != DECT_PHY_MAC_ROUTE_QOS_LOW &&
	     header->qos != DECT_PHY_MAC_ROUTE_QOS_HIGH_DATA &&
	     header->qos != DECT_PHY_MAC_ROUTE_QOS_HIGH_SIGNALLING) ||
	    (header->hop_limit_present && !header->hop_count_present) ||
	    (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD && !header->hop_limit_present)) {
		return -ENOTSUP;
	}
	if ((route_source_present(dest_add) && !route_id_valid(header->source)) ||
	    (route_destination_present(dest_add) && !route_id_valid(header->destination)) ||
	    (header->hop_limit_present && header->hops > header->limit) ||
	    (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD &&
	     (!header->hops || !header->limit))) {
		return -EINVAL;
	}
	return 0;
}

int dect_phy_mac_route_header_decode(const uint8_t *data, uint16_t length,
				     struct dect_phy_mac_route_header *header)
{
	uint8_t hop_fields;
	uint8_t dest_add;
	const uint8_t *ptr;

	if (!data || !header || length < 2) {
		return -EINVAL;
	}
	hop_fields = data[1] >> ROUTE_HOP_FIELDS_SHIFT;
	dest_add = (data[1] >> ROUTE_DEST_ADD_SHIFT) & ROUTE_FIELD_MASK;
	if ((data[0] & ROUTE_RESERVED_MASK) || hop_fields > ROUTE_HOP_FIELDS_BOTH) {
		return -ENOTSUP;
	}
	memset(header, 0, sizeof(*header));
	header->routing_type = data[1] & ROUTE_FIELD_MASK;
	header->qos = (data[0] >> ROUTE_QOS_SHIFT) & ROUTE_FIELD_MASK;
	header->delay_present = data[0] & ROUTE_DELAY_PRESENT;
	header->hop_count_present = hop_fields != ROUTE_HOP_FIELDS_NONE;
	header->hop_limit_present = hop_fields == ROUTE_HOP_FIELDS_BOTH;
	if (!(route_dest_add_allowed(header->routing_type) & BIT(dest_add))) {
		return -ENOTSUP;
	}
	header->length = route_fields_len(dest_add, header);
	if (length < header->length) {
		return -EINVAL;
	}
	ptr = data + 2;
	header->source = DECT_PHY_MAC_ROUTE_BACKEND_ID;
	header->destination = dest_add == ROUTE_DEST_ADD_TO_BACKEND ?
		DECT_PHY_MAC_ROUTE_BACKEND_ID : DECT_PHY_MAC_ROUTE_BROADCAST_ID;
	if (route_source_present(dest_add)) {
		header->source = sys_get_be32(ptr);
		ptr += 4;
	}
	if (route_destination_present(dest_add)) {
		header->destination = sys_get_be32(ptr);
		ptr += 4;
	}
	if (header->hop_count_present) {
		header->hops = *ptr++;
	}
	if (header->hop_limit_present) {
		header->limit = *ptr++;
	}
	if (header->delay_present) {
		header->delay = sys_get_be32(ptr);
		ptr += 4;
	}
	if (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD) {
		header->sequence = *ptr;
	}
	return route_header_check(dest_add, header);
}

int dect_phy_mac_route_header_len(const struct dect_phy_mac_route_header *header)
{
	int dest_add;
	int ret;

	if (!header) {
		return -EINVAL;
	}
	dest_add = route_dest_add_get(header);
	if (dest_add < 0) {
		return dest_add;
	}
	ret = route_header_check(dest_add, header);
	return ret ? ret : route_fields_len(dest_add, header);
}

int dect_phy_mac_route_header_encode(uint8_t *data, uint16_t size,
				     const struct dect_phy_mac_route_header *header)
{
	int length = dect_phy_mac_route_header_len(header);
	uint8_t hop_fields = ROUTE_HOP_FIELDS_NONE;
	uint8_t dest_add;
	uint8_t *ptr;

	if (length < 0) {
		return length;
	}
	if (!data || size < length) {
		return -EINVAL;
	}
	if (header->hop_limit_present) {
		hop_fields = ROUTE_HOP_FIELDS_BOTH;
	} else if (header->hop_count_present) {
		hop_fields = ROUTE_HOP_FIELDS_COUNT;
	}
	dest_add = route_dest_add_get(header);
	data[0] = (header->qos << ROUTE_QOS_SHIFT) |
		  (header->delay_present ? ROUTE_DELAY_PRESENT : 0);
	data[1] = (hop_fields << ROUTE_HOP_FIELDS_SHIFT) | (dest_add << ROUTE_DEST_ADD_SHIFT) |
		  header->routing_type;
	ptr = data + 2;
	if (route_source_present(dest_add)) {
		sys_put_be32(header->source, ptr);
		ptr += 4;
	}
	if (route_destination_present(dest_add)) {
		sys_put_be32(header->destination, ptr);
		ptr += 4;
	}
	if (header->hop_count_present) {
		*ptr++ = header->hops;
	}
	if (header->hop_limit_present) {
		*ptr++ = header->limit;
	}
	if (header->delay_present) {
		sys_put_be32(header->delay, ptr);
		ptr += 4;
	}
	if (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD) {
		*ptr = header->sequence;
	}
	return length;
}

void dect_phy_mac_route_peer_reset(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&route_cache.lock);

	for (int i = 0; i < ROUTE_CACHE_SIZE; i++) {
		if (route_cache.entries[i].peer == peer || route_cache.entries[i].source == peer) {
			route_cache.entries[i].valid = false;
		}
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL)
	for (int i = 0; i < ARRAY_SIZE(route_cache.downlink); i++) {
		if (route_cache.downlink[i].child == peer ||
		    route_cache.downlink[i].destination == peer) {
			route_cache.downlink[i].destination = 0;
		}
	}
#endif
	k_spin_unlock(&route_cache.lock, key);
	dect_phy_mac_dlc_rx_peer_reset(peer);
	dect_phy_mac_ssr_peer_reset(peer);
}

static bool route_duplicate(const struct dect_phy_mac_route_header *header, uint32_t peer)
{
	if (header->routing_type != DECT_PHY_MAC_ROUTE_RD_TO_RD) {
		return false;
	}
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	int64_t now = k_uptime_get();
	k_spinlock_key_t key = k_spin_lock(&route_cache.lock);

	for (int i = 0; i < ROUTE_CACHE_SIZE; i++) {
		if (route_cache.entries[i].valid &&
		    route_cache.entries[i].source == header->source &&
		    route_cache.entries[i].sequence == header->sequence &&
		    route_cache.entries[i].network == settings->common.network_id &&
		    route_cache.entries[i].local == settings->common.transmitter_id &&
		    now - route_cache.entries[i].time < ROUTE_CACHE_LIFETIME_MS) {
			k_spin_unlock(&route_cache.lock, key);
			return true;
		}
	}
	int index = route_cache.next++ % ROUTE_CACHE_SIZE;

	route_cache.entries[index].valid = true;
	route_cache.entries[index].source = header->source;
	route_cache.entries[index].sequence = header->sequence;
	route_cache.entries[index].peer = peer;
	route_cache.entries[index].network = settings->common.network_id;
	route_cache.entries[index].local = settings->common.transmitter_id;
	route_cache.entries[index].time = now;
	k_spin_unlock(&route_cache.lock, key);
	return false;
}

/* Cached Downlink Routing, ETSI TS 103 636-5 clause 5.2.8.2. */
static void route_downlink_learn(uint32_t source, uint32_t child)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL)
	k_spinlock_key_t key;
	int slot = 0;

	if (dect_phy_mac_ft_assoc_pt_is_associated(source)) {
		return;
	}
	key = k_spin_lock(&route_cache.lock);
	for (int i = 0; i < ARRAY_SIZE(route_cache.downlink); i++) {
		if (route_cache.downlink[i].destination == source) {
			slot = i;
			break;
		}
		if (route_cache.downlink[slot].destination &&
		    (!route_cache.downlink[i].destination ||
		     route_cache.downlink[i].time < route_cache.downlink[slot].time)) {
			slot = i;
		}
	}
	route_cache.downlink[slot].destination = source;
	route_cache.downlink[slot].child = child;
	route_cache.downlink[slot].time = k_uptime_get();
	k_spin_unlock(&route_cache.lock, key);
#else
	ARG_UNUSED(source);
	ARG_UNUSED(child);
#endif
}

static uint32_t route_downlink_child_get(uint32_t destination)
{
	uint32_t child = 0;
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL)
	int64_t now = k_uptime_get();
	k_spinlock_key_t key = k_spin_lock(&route_cache.lock);

	for (int i = 0; i < ARRAY_SIZE(route_cache.downlink); i++) {
		if (route_cache.downlink[i].destination == destination &&
		    now - route_cache.downlink[i].time <
			    (int64_t)CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL_LIFETIME_S *
				    MSEC_PER_SEC) {
			child = route_cache.downlink[i].child;
			break;
		}
	}
	k_spin_unlock(&route_cache.lock, key);
#else
	ARG_UNUSED(destination);
#endif
	return child;
}

int dect_phy_mac_route_mcast_join(uint32_t group)
{
	int slot = -1;
	k_spinlock_key_t key;

	if (!dect_phy_mac_route_is_mcast(group)) {
		return -EINVAL;
	}
	key = k_spin_lock(&route_cache.lock);
	for (int i = 0; i < ARRAY_SIZE(route_cache.groups); i++) {
		if (route_cache.groups[i] == group) {
			k_spin_unlock(&route_cache.lock, key);
			return -EALREADY;
		}
		if (!route_cache.groups[i] && slot < 0) {
			slot = i;
		}
	}
	if (slot >= 0) {
		route_cache.groups[slot] = group;
	}
	k_spin_unlock(&route_cache.lock, key);
	return slot >= 0 ? 0 : -ENOMEM;
}

int dect_phy_mac_route_mcast_leave(uint32_t group)
{
	int ret = -ENOENT;
	k_spinlock_key_t key;

	if (!group) {
		return -EINVAL;
	}
	key = k_spin_lock(&route_cache.lock);
	for (int i = 0; i < ARRAY_SIZE(route_cache.groups); i++) {
		if (route_cache.groups[i] == group) {
			route_cache.groups[i] = 0;
			ret = 0;
		}
	}
	k_spin_unlock(&route_cache.lock, key);
	return ret;
}

bool dect_phy_mac_route_mcast_is_member(uint32_t group)
{
	bool member = false;
	k_spinlock_key_t key;

	if (!dect_phy_mac_route_is_mcast(group)) {
		return false;
	}
	key = k_spin_lock(&route_cache.lock);
	for (int i = 0; i < ARRAY_SIZE(route_cache.groups); i++) {
		member |= route_cache.groups[i] == group;
	}
	k_spin_unlock(&route_cache.lock, key);
	return member;
}

int dect_phy_mac_route_mcast_groups_get(uint32_t *groups, int max_count)
{
	int count = 0;
	k_spinlock_key_t key = k_spin_lock(&route_cache.lock);

	for (int i = 0; i < ARRAY_SIZE(route_cache.groups) && count < max_count; i++) {
		if (route_cache.groups[i]) {
			groups[count++] = route_cache.groups[i];
		}
	}
	k_spin_unlock(&route_cache.lock, key);
	return count;
}

static bool route_ids_contain(const uint32_t *ids, int count, uint32_t id)
{
	for (int i = 0; i < count; i++) {
		if (ids[i] == id) {
			return true;
		}
	}
	return false;
}

static struct dect_phy_mac_route_stats route_stats;

void dect_phy_mac_route_stats_get(struct dect_phy_mac_route_stats *out)
{
	*out = route_stats;
}

void dect_phy_mac_route_flow_control_sent(void)
{
	route_stats.flow_control_sent++;
}

/* The MAC heap holds the DLC queues, so a nearly full heap also stops the children. */
#define ROUTE_HEAP_CONGESTED_PERCENT 85U

bool dect_phy_mac_route_upstream_congested(void)
{
	struct dect_phy_mac_mem_stats mem;

	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL)) {
		return false;
	}
	if (dect_phy_mac_client_parent_queue_fill_percent() >=
	    CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HIGH_PERCENT) {
		return true;
	}
	dect_phy_mac_mem_stats_get(&mem);
	return mem.usage_valid && mem.allocated * 100U >= mem.size * ROUTE_HEAP_CONGESTED_PERCENT;
}

static int route_next_hop_tx(uint32_t peer, bool parent, bool routed, uint32_t ingress,
			     const struct dect_phy_mac_route_header *header,
			     const uint8_t *data, uint16_t length)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	const uint8_t *sdu = data + header->length;
	uint16_t sdu_length = length - header->length;
	int ret;

	if (parent && routed) {
		ret = dect_phy_mac_ctrl_routed_tx(peer, data, length);
	} else if (parent) {
		/* A parent without Mesh support gets the SDU without the routing header, as
		 * a child without Mesh support does below. The parent's Association Response
		 * carries its RD Capability IE (TS 103 636-4 V2.2.1, clause 6.4.3.5).
		 * route_forward() sends to such a parent only data that this RD originates.
		 */
		ret = dect_phy_mac_ctrl_direct_tx(peer, sdu, sdu_length);
	} else if (routed) {
		ret = dect_phy_mac_ft_assoc_tx_routed_data_add(peer, data, length,
							       settings->tx.mcs,
							       settings->tx.power_dbm);
	} else {
		/* A child without Mesh support gets the SDU without the routing header.
		 * Routing is Mesh operation (TS 103 636-5 V2.1.1, clauses 5.3.1 and B.1.3),
		 * and an FT does not configure features that the PT does not support
		 * (TS 103 636-4 V2.2.1, clause 6.4.3.5). route_forward() sends to such a
		 * child only data for that child or for a group.
		 */
		ret = dect_phy_mac_ft_assoc_tx_data_add(peer, sdu, sdu_length, settings->tx.mcs,
							settings->tx.power_dbm);
	}

	if (ingress) {
		/* An SDU of another RD that this RD relays: the MAC has acknowledged it already */
		if (!ret) {
			route_stats.forwarded++;
		} else if (ret == -ENOBUFS) {
			route_stats.dropped_queue_full++;
		} else if (ret == -ENOMEM) {
			route_stats.dropped_memory++;
		} else {
			route_stats.dropped_other++;
		}
	}
	if (ret) {
		/* A full queue makes a network stack sender retry every few milliseconds, so
		 * print the first failure of each second with the count of the others.
		 */
		static uint32_t failures;
		static int64_t failure_logged;
		int64_t now = k_uptime_get();

		failures++;
		if (now - failure_logged >= MSEC_PER_SEC || !failure_logged) {
			dect_mac_error("Routed data to next hop %u failed: %d (%u failures)", peer,
				       ret, failures);
			failures = 0;
			failure_logged = now;
		}
	} else if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		dect_mac_print("Routed SDU from %u to %u: type %u, %u bytes, "
			       "queued to next hop %u (ingress %u)%s",
			       header->source, header->destination, header->routing_type,
			       sdu_length, peer, ingress,
			       routed ? "" : " without routing header");
	}
	return ret;
}

/* A child relays only in FT mode and with Mesh support. */
static bool route_child_relays(uint32_t child)
{
	return dect_phy_mac_ft_assoc_peer_is_ft(child) && dect_phy_mac_ft_assoc_peer_mesh(child);
}

/* Next-hop selection, ETSI TS 103 636-5 clauses 5.2.8.2 to 5.2.8.4. Uplink uses one
 * parent. Downlink never goes to a parent. Unicast goes only to a destination that is
 * a direct neighbour. Other unicast data skips children that do not relay: PT-mode
 * children and children without Mesh support. Group data goes to every neighbour except
 * the ingress. A parent without Mesh support cannot route, so it gets no relayed data:
 * without the routing header, it would take the data as sent by this RD.
 */
static int route_forward(uint32_t ingress, const struct dect_phy_mac_route_header *header,
			 const uint8_t *data, uint16_t length)
{
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	bool uplink = header->routing_type == DECT_PHY_MAC_ROUTE_TO_BACKEND;
	bool downlink = route_is_downlink(header->routing_type);
	bool group = route_is_group(header->destination);
	int parent_count = downlink ? 0 : dect_phy_mac_client_parent_ids_get(parents);
	int child_count = uplink || !dect_phy_mac_cluster_beacon_is_running() ? 0 :
		dect_phy_mac_ft_assoc_long_rd_ids_get(children, ARRAY_SIZE(children));
	uint32_t target = 0;
	bool parent_blocked = false;
	int candidates = 0;
	int accepted = 0;
	int error = -ENETUNREACH;

	if (!uplink && !group &&
	    (route_ids_contain(parents, parent_count, header->destination) ||
	     route_ids_contain(children, child_count, header->destination))) {
		target = header->destination;
	} else if (downlink && !group) {
		uint32_t child = route_downlink_child_get(header->destination);

		if (child != ingress && route_ids_contain(children, child_count, child) &&
		    route_child_relays(child)) {
			target = child;
		}
	}
	for (int i = 0; i < parent_count + child_count; i++) {
		bool parent = i < parent_count;
		uint32_t peer = parent ? parents[i] : children[i - parent_count];
		bool routed;
		int ret;

		if (peer == ingress || (target && peer != target) ||
		    (!parent && !target && !group && !route_child_relays(peer))) {
			continue;
		}
		/* Data addressed to the parent itself needs only a usable link, not a usable
		 * route to the sink.
		 */
		if (parent &&
		    !(IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER) &&
		      target && peer == target) &&
		    !dect_phy_mac_mesh_parent_route_usable(peer)) {
			parent_blocked = true;
			continue;
		}
		routed = parent ? dect_phy_mac_client_parent_mesh(peer) :
				  dect_phy_mac_ft_assoc_peer_mesh(peer);
		if (parent && !routed && ingress) {
			continue;
		}
		candidates++;
		ret = route_next_hop_tx(peer, parent, routed, ingress, header, data, length);
		if (ret) {
			error = ret;
		} else {
			accepted++;
		}
		if (uplink) {
			break;
		}
	}
	if (accepted && IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
	}
	/* Relayed group data, or relayed flooded unicast data, that has no further hop is
	 * dropped silently. ETSI TS 103 636-5 V2.2.1 clauses 5.2.8.3 and 5.2.8.4.1 flood
	 * unknown unicast destinations and define no error for a flood dead end. Uplink, an
	 * unusable parent and a known next hop keep the error.
	 */
	if (!candidates && ingress &&
	    (group || (!uplink && !target && !parent_blocked))) {
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			dect_mac_print("Routed flood from %u to %u (ingress %u): "
				       "no further hop; dropped",
				       header->source, header->destination, ingress);
		}
		return 0;
	}
	return accepted ? 0 : error;
}

BUILD_ASSERT(DECT_PHY_MAC_ROUTE_TX_HEADROOM >= DECT_PHY_MAC_ROUTE_HEADER_MAX_LEN);

/* The routing header is encoded into the headroom before data. A relayed SDU gives its
 * sender as ingress, so that group data and floods skip that sender.
 */
static int route_originate(struct dect_phy_mac_route_header *header, uint32_t ingress,
			   uint8_t *data, uint16_t length)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint8_t *pdu;
	int ret = dect_phy_mac_route_header_len(header);

	if (ret < 0) {
		return ret;
	}
	header->length = ret;
	if (!data || !length || length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN - header->length) {
		return -EMSGSIZE;
	}
	if (header->destination == settings->common.transmitter_id ||
	    (header->destination == DECT_PHY_MAC_ROUTE_BACKEND_ID &&
	     dect_common_settings_mac_backend_get())) {
		header->hops = 0;
		dect_phy_mac_route_sdu_received(header, data, length);
		return 0;
	}
	if (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD) {
		k_spinlock_key_t key = k_spin_lock(&route_cache.lock);

		header->sequence = route_cache.sequence++;
		k_spin_unlock(&route_cache.lock, key);
		(void)route_duplicate(header, 0);
	}
	pdu = data - header->length;
	(void)dect_phy_mac_route_header_encode(pdu, header->length, header);
	return route_forward(ingress, header, pdu, length + header->length);
}

static int route_tx_header_get(uint32_t destination, uint8_t hop_limit, bool downlink,
				struct dect_phy_mac_route_header *header)
{
	uint32_t own = dect_common_settings_ref_get()->common.transmitter_id;

	if (downlink) {
		if (!dect_common_settings_mac_backend_get()) {
			return -EACCES;
		}
		*header = (struct dect_phy_mac_route_header) {
			.source = DECT_PHY_MAC_ROUTE_BACKEND_ID,
			.destination = destination,
			.routing_type = DECT_PHY_MAC_ROUTE_FROM_BACKEND,
		};
		return dect_phy_mac_route_header_len(header);
	}
	if (!hop_limit || !route_id_valid(own)) {
		return -EINVAL;
	}
	*header = (struct dect_phy_mac_route_header) {
		.source = own,
		.destination = destination,
		.hops = 1,
		.limit = hop_limit,
		.routing_type = DECT_PHY_MAC_ROUTE_RD_TO_RD,
		.hop_count_present = true,
		.hop_limit_present = true,
	};

	if (destination == DECT_PHY_MAC_ROUTE_BACKEND_ID) {
		*header = (struct dect_phy_mac_route_header) {
			.source = own,
			.destination = destination,
			.routing_type = DECT_PHY_MAC_ROUTE_TO_BACKEND,
		};
	} else if (destination != own && dect_common_settings_mac_backend_get()) {
		/* A sink omits its own address, ETSI TS 103 636-5 clause 5.2.8.4.1. */
		header->source = DECT_PHY_MAC_ROUTE_BACKEND_ID;
	}
	return dect_phy_mac_route_header_len(header);
}

/* Copy data behind a headroom for the in-place functions. */
static int route_tx_copy(uint32_t destination, const uint8_t *data, uint16_t length,
			 uint8_t hop_limit, bool downlink)
{
	struct dect_phy_mac_route_header header;
	uint8_t *buf;
	int ret = route_tx_header_get(destination, hop_limit, downlink, &header);

	if (ret < 0) {
		return ret;
	}
	if (!data || !length || length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN - ret) {
		return -EMSGSIZE;
	}
	buf = dect_phy_mac_mem_alloc(DECT_PHY_MAC_ROUTE_TX_HEADROOM + length);
	if (!buf) {
		dect_mac_error("Routed TX SDU allocation failed (%u bytes)", length);
		return -ENOMEM;
	}
	memcpy(buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM, data, length);
	ret = downlink ?
		dect_phy_mac_route_downlink_tx_in_place(
			destination, buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM, length) :
		route_originate(&header, 0, buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM, length);
	dect_phy_mac_mem_free(buf);
	return ret;
}

int dect_phy_mac_route_tx(uint32_t destination, const uint8_t *data, uint16_t length,
			  uint8_t hop_limit)
{
	return route_tx_copy(destination, data, length, hop_limit, false);
}

int dect_phy_mac_route_downlink_tx(uint32_t destination, const uint8_t *data, uint16_t length)
{
	return route_tx_copy(destination, data, length, 0, true);
}

int dect_phy_mac_route_tx_in_place(uint32_t destination, uint8_t *data, uint16_t length,
				   uint8_t hop_limit)
{
	struct dect_phy_mac_route_header header;
	int ret = route_tx_header_get(destination, hop_limit, false, &header);

	if (ret < 0) {
		return ret;
	}
	return route_originate(&header, 0, data, length);
}

int dect_phy_mac_route_downlink_tx_in_place(uint32_t destination, uint8_t *data,
					    uint16_t length)
{
	struct dect_phy_mac_route_header header;
	int ret = route_tx_header_get(destination, 0, true, &header);

	if (ret < 0) {
		return ret;
	}
	ret = dect_phy_mac_ssr_downlink_tx(destination, data, length);
	if (ret != -ENOENT) {
		return ret;
	}
	return route_originate(&header, 0, data, length);
}

/* Project-specific relay for a child without Mesh support. Such a child sends data without a
 * routing header, so its parent forms the header for it. The source address is the child's
 * Long RD ID, which the originating RD sets in ETSI TS 103 636-5 V2.2.1 clauses 5.2.8.2 and
 * 5.2.8.4.1. Replies and duplicate detection then refer to the child, and group data and
 * floods skip it. A sink includes the child's address instead of omitting the source.
 */
int dect_phy_mac_route_relay_tx_in_place(uint32_t source, uint32_t destination, uint8_t *data,
					 uint16_t length, uint8_t hop_limit)
{
	struct dect_phy_mac_route_header header;
	int ret;

	if (!dect_phy_mac_ft_assoc_pt_is_associated(source) ||
	    dect_phy_mac_ft_assoc_peer_mesh(source)) {
		return -EPERM;
	}
	if (destination == dect_common_settings_ref_get()->common.transmitter_id ||
	    (destination == DECT_PHY_MAC_ROUTE_BACKEND_ID &&
	     dect_common_settings_mac_backend_get())) {
		return -EINVAL;
	}
	ret = route_tx_header_get(destination, hop_limit, false, &header);
	if (ret < 0) {
		return ret;
	}
	header.source = source;
	return route_originate(&header, source, data, length);
}

int dect_phy_mac_route_rx(uint32_t peer, uint16_t short_id, uint8_t *data, uint16_t length)
{
	struct dect_phy_mac_route_header header;
	uint32_t own = dect_common_settings_ref_get()->common.transmitter_id;
	bool from_parent = dect_phy_mac_client_parent_matches(peer, short_id);
	bool from_child = dect_phy_mac_ft_assoc_peer_matches(peer, short_id);
	bool cluster = dect_phy_mac_cluster_beacon_is_running();
	bool group;
	int ret;

	if (!from_parent && !from_child) {
		return -EACCES;
	}
	ret = dect_phy_mac_route_header_decode(data, length, &header);
	if (ret) {
		return ret;
	}
	if (length <= header.length ||
	    length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN) {
		return -EMSGSIZE;
	}
	if ((header.routing_type == DECT_PHY_MAC_ROUTE_TO_BACKEND && (!from_child || !cluster)) ||
	    (route_is_downlink(header.routing_type) && !from_parent)) {
		return -EACCES;
	}
	if (route_duplicate(&header, peer)) {
		return 0;
	}
	if (header.routing_type == DECT_PHY_MAC_ROUTE_TO_BACKEND) {
		route_downlink_learn(header.source, peer);
	}
	group = route_is_group(header.destination);
	if (header.destination == own ||
	    header.destination == DECT_PHY_MAC_ROUTE_BROADCAST_ID ||
	    dect_phy_mac_route_mcast_is_member(header.destination) ||
	    (header.destination == DECT_PHY_MAC_ROUTE_BACKEND_ID &&
	     dect_common_settings_mac_backend_get())) {
		dect_phy_mac_route_sdu_received(&header, data + header.length,
						length - header.length);
		if (!group) {
			return 0;
		}
	}
	if (!cluster) {
		return group ? 0 : -ENETUNREACH;
	}
	if (header.hop_limit_present && header.hops >= header.limit) {
		if (group) {
			return 0;
		}
		dect_mac_warn("Routed data from %u to %u reached hop limit %u",
			      header.source, header.destination, header.limit);
		return -EHOSTUNREACH;
	}
	if (header.hop_count_present && header.hops < UINT8_MAX) {
		header.hops++;
		(void)dect_phy_mac_route_header_encode(data, header.length, &header);
	}
	return route_forward(peer, &header, data, length);
}

static int route_pdu_rx(const dect_phy_mac_type_header_t *type,
			const dect_phy_mac_common_header_t *common, uint16_t short_id,
			uint8_t *data, uint16_t length, bool extension)
{
	uint32_t peer = 0;

	if (type->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
		if (common->receiver_id !=
		    dect_common_settings_ref_get()->common.transmitter_id) {
			return -EACCES;
		}
		peer = common->transmitter_id;
	} else if (type->type == DECT_PHY_MAC_HEADER_TYPE_PDU) {
		uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
		uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
		int count = dect_phy_mac_client_parent_ids_get(parents);

		/* Ordinary MAC PDUs carry no long addresses. Reject ambiguous short IDs. */
		for (int i = 0; i < count; i++) {
			if (dect_phy_mac_client_parent_matches(parents[i], short_id)) {
				if (peer && peer != parents[i]) {
					return -EADDRINUSE;
				}
				peer = parents[i];
			}
		}
		count = dect_phy_mac_ft_assoc_long_rd_ids_get(children, ARRAY_SIZE(children));
		for (int i = 0; i < count; i++) {
			if (dect_phy_mac_ft_assoc_peer_matches(children[i], short_id)) {
				if (peer && peer != children[i]) {
					return -EADDRINUSE;
				}
				peer = children[i];
			}
		}
	} else {
		return -EACCES;
	}
	if (!peer) {
		return -EACCES;
	}
	return extension ? dect_phy_mac_ssr_rx(peer, short_id, data, length) :
			   dect_phy_mac_route_rx(peer, short_id, data, length);
}

int dect_phy_mac_route_pdu_rx(const dect_phy_mac_type_header_t *type,
			     const dect_phy_mac_common_header_t *common, uint16_t short_id,
			     uint8_t *data, uint16_t length)
{
	return route_pdu_rx(type, common, short_id, data, length, false);
}

int dect_phy_mac_route_extension_pdu_rx(const dect_phy_mac_type_header_t *type,
				       const dect_phy_mac_common_header_t *common,
				       uint16_t short_id, uint8_t *data, uint16_t length)
{
	return route_pdu_rx(type, common, short_id, data, length, true);
}
