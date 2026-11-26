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
#include "dect_phy_mac_sample_log.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_ssr.h"

extern struct k_work_q dect_phy_ctrl_work_q;

#define SSR_MAX_HOPS 15
#define SSR_EXT_ROUTE 0
#define SSR_EXT_CVG 1
#define SSR_EXT_NEXT_HOP 2
#define SSR_EXT_REGISTER 3
#define SSR_EXT_ERROR 4
#define SSR_ERROR_NEXT_HOP_LOST 0
#define SSR_RETRY_MS 5000

struct ssr_registration {
	uint32_t rd;
	uint32_t parent;
	uint32_t ingress;
	int64_t updated;
};

static struct {
	struct k_spinlock lock;
	uint32_t network;
	uint32_t local;
	uint32_t generation;
	uint32_t parent;
	uint16_t short_id;
	uint32_t sink;
	dect_phy_mac_source_routing_t info;
	int64_t register_at;
	bool registered;
	struct ssr_registration entries[CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_ENTRIES];
} ssr;

struct ssr_pdu {
	struct dect_phy_mac_route_header route;
	uint32_t next;
	uint16_t next_length;
	uint16_t route_offset;
	uint16_t payload_offset;
	uint16_t payload_length;
	uint8_t payload_type;
};

static void ssr_register_work(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(ssr_work, ssr_register_work);

static int64_t ssr_validity_ms(uint8_t code)
{
	static const uint32_t seconds[] = {
		0, 1, 2, 10, 30, 60, 120, 300, 600, 1800, 3600, 7200, 18000,
		36000, 72000, 180000, 360000, 720000, 1800000, 3600000,
	};

	return code < ARRAY_SIZE(seconds) ? (int64_t)seconds[code] * MSEC_PER_SEC : -EINVAL;
}

static bool ssr_id_valid(uint32_t id)
{
	return id && id < DECT_PHY_MAC_ROUTE_BACKEND_ID && !dect_phy_mac_route_is_mcast(id);
}

/* Called with ssr.lock held; registrations cannot survive an identity/network change. */
static void ssr_context_check(void)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();

	if (ssr.network != settings->common.network_id ||
	    ssr.local != settings->common.transmitter_id) {
		ssr.network = settings->common.network_id;
		ssr.local = settings->common.transmitter_id;
		ssr.parent = 0;
		ssr.registered = false;
		ssr.generation++;
		memset(ssr.entries, 0, sizeof(ssr.entries));
	}
}

void dect_phy_mac_ssr_peer_reset(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&ssr.lock);

	if (!peer || ssr.parent == peer) {
		ssr.parent = 0;
		ssr.registered = false;
		ssr.generation++;
	}
	for (int i = 0; i < ARRAY_SIZE(ssr.entries); i++) {
		if (!peer || ssr.entries[i].rd == peer || ssr.entries[i].ingress == peer ||
		    ssr.entries[i].parent == peer) {
			ssr.entries[i].rd = 0;
		}
	}
	k_spin_unlock(&ssr.lock, key);
}

bool dect_phy_mac_ssr_info_get(dect_phy_mac_source_routing_t *info)
{
	uint32_t peer;
	uint16_t short_id;
	k_spinlock_key_t key = k_spin_lock(&ssr.lock);

	ssr_context_check();
	if (dect_common_settings_mac_backend_get()) {
		*info = (dect_phy_mac_source_routing_t) {
			.id = ssr.local,
			.hop_limit = CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_HOP_LIMIT,
			.validity = CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_VALIDITY,
		};
		k_spin_unlock(&ssr.lock, key);
		return true;
	}
	*info = ssr.info;
	peer = ssr.parent;
	short_id = ssr.short_id;
	if (info->hop_count < UINT8_MAX) {
		info->hop_count++;
	}
	if (info->hop_count <= info->hop_limit) {
		info->id = ssr.local;
	}
	k_spin_unlock(&ssr.lock, key);
	return peer && dect_phy_mac_client_parent_matches(peer, short_id) &&
	       dect_phy_mac_mesh_parent_route_usable(peer);
}

void dect_phy_mac_ssr_observe(uint32_t network, uint32_t peer, uint16_t short_id,
			     const dect_phy_mac_route_info_t *route,
			     const dect_phy_mac_source_routing_t *info)
{
	bool wake = false;

	if (dect_common_settings_mac_backend_get() ||
	    network != dect_common_settings_ref_get()->common.network_id ||
	    !dect_phy_mac_client_parent_matches(peer, short_id) ||
	    !dect_phy_mac_mesh_parent_route_usable(peer)) {
		return;
	}
	if (!info) {
		dect_phy_mac_ssr_peer_reset(peer);
		return;
	}
	uint32_t sink = route ? route->sink : (info->hop_count == 0 ? peer : 0);

	if (!ssr_id_valid(sink) || !ssr_id_valid(info->id) || info->hop_limit > SSR_MAX_HOPS ||
	    ssr_validity_ms(info->validity) < 0) {
		dect_mac_warn("Invalid source routing advertisement from %u", peer);
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&ssr.lock);

	ssr_context_check();
	if (ssr.parent != peer || ssr.sink != sink || ssr.info.id != info->id ||
	    ssr.info.validity != info->validity) {
		ssr.registered = false;
		ssr.generation++;
		ssr.register_at = 0;
	}
	ssr.parent = peer;
	ssr.short_id = short_id;
	ssr.sink = sink;
	ssr.info = *info;
	wake = !ssr.registered;
	k_spin_unlock(&ssr.lock, key);
	if (wake) {
		k_work_schedule_for_queue(&dect_phy_ctrl_work_q, &ssr_work, K_NO_WAIT);
	}
}

static int ssr_uplink_tx(const uint8_t *data, uint16_t length)
{
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	int count = dect_phy_mac_client_parent_ids_get(parents);

	for (int i = 0; i < count; i++) {
		if (dect_phy_mac_mesh_parent_route_usable(parents[i])) {
			return dect_phy_mac_ctrl_extension_tx(parents[i], data, length);
		}
	}
	return -ENETUNREACH;
}

static int ssr_control_tx(uint8_t type, uint32_t id)
{
	struct dect_phy_mac_route_header header = {
		.source = dect_common_settings_ref_get()->common.transmitter_id,
		.destination = DECT_PHY_MAC_ROUTE_BACKEND_ID,
		.routing_type = DECT_PHY_MAC_ROUTE_TO_BACKEND,
		.qos = DECT_PHY_MAC_ROUTE_QOS_HIGH_SIGNALLING,
	};
	uint8_t pdu[14] = {0x40, DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN};
	int ret = dect_phy_mac_route_header_encode(pdu + 2, sizeof(pdu) - 2, &header);

	if (ret < 0) {
		return ret;
	}
	int offset = 2 + ret;

	pdu[offset++] = type;
	if (type == SSR_EXT_ERROR) {
		pdu[offset++] = SSR_ERROR_NEXT_HOP_LOST;
	}
	sys_put_be32(id, pdu + offset);
	return ssr_uplink_tx(pdu, offset + 4);
}

static void ssr_register_work(struct k_work *work)
{
	ARG_UNUSED(work);
	k_spinlock_key_t key = k_spin_lock(&ssr.lock);

	ssr_context_check();
	uint32_t parent = ssr.parent;
	uint16_t short_id = ssr.short_id;
	uint32_t id = ssr.info.id;
	uint32_t generation = ssr.generation;
	int64_t interval = ssr_validity_ms(ssr.info.validity);
	int64_t remaining = ssr.register_at - k_uptime_get();
	bool due = !ssr.registered || (interval && remaining <= 0);

	k_spin_unlock(&ssr.lock, key);
	if (!parent || !dect_phy_mac_client_parent_matches(parent, short_id) ||
	    !dect_phy_mac_mesh_parent_route_usable(parent) ||
	    dect_common_settings_mac_backend_get()) {
		return;
	}
	int ret = due ? ssr_control_tx(SSR_EXT_REGISTER, id) : 0;

	if (ret) {
		dect_mac_warn("Source route registration to sink deferred: %d", ret);
	}
	key = k_spin_lock(&ssr.lock);
	if (ssr.generation != generation) {
		k_spin_unlock(&ssr.lock, key);
		return;
	}
	if (due && !ret) {
		ssr.registered = true;
		ssr.register_at = k_uptime_get() + interval;
	}
	remaining = ret ? SSR_RETRY_MS : MAX(1, ssr.register_at - k_uptime_get());
	k_spin_unlock(&ssr.lock, key);
	if (ret || interval) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &ssr_work, K_MSEC(remaining));
	}
}

/* Explicit lengths are accepted too. The final CVG element consumes the remaining SDU. */
static int ssr_decode(const uint8_t *data, uint16_t length, struct ssr_pdu *pdu)
{
	uint16_t offset = 0;
	bool route_seen = false;

	memset(pdu, 0, sizeof(*pdu));
	while (offset < length) {
		uint16_t start = offset;
		uint8_t tag = data[offset++];
		uint8_t ext = tag >> 6;
		uint8_t type = tag & 0x3f;
		uint16_t size;
		int ret;

		if (ext == 3 || type > SSR_EXT_ERROR || length - offset < ext) {
			return -EBADMSG;
		}
		size = ext == 1 ? data[offset] :
		       ext == 2 ? sys_get_be16(data + offset) : 0;
		offset += ext;
		if (ext && size > length - offset) {
			return -EBADMSG;
		}
		if (type == SSR_EXT_ROUTE) {
			if (route_seen) {
				return -EBADMSG;
			}
			ret = dect_phy_mac_route_header_decode(data + offset,
				ext ? size : length - offset, &pdu->route);
			if (ret || (ext && size != pdu->route.length)) {
				return -EBADMSG;
			}
			size = pdu->route.length;
			pdu->route_offset = offset;
			route_seen = true;
		} else if (type == SSR_EXT_NEXT_HOP) {
			if (route_seen || (ext && size != 4) || length - offset < 4 ||
			    !ssr_id_valid(sys_get_be32(data + offset))) {
				return -EBADMSG;
			}
			if (!pdu->next) {
				pdu->next = sys_get_be32(data + offset);
				pdu->next_length = offset + 4 - start;
			}
			size = 4;
		} else {
			uint16_t expected = type == SSR_EXT_REGISTER ? 4 :
					    type == SSR_EXT_ERROR ? 5 : length - offset;

			if (!route_seen || !expected || (ext && size != expected) ||
			    expected != length - offset ||
			    (pdu->next &&
			     pdu->route.routing_type != DECT_PHY_MAC_ROUTE_SOURCE_ROUTED) ||
			    (type != SSR_EXT_CVG &&
			     (pdu->next ||
			      pdu->route.routing_type != DECT_PHY_MAC_ROUTE_TO_BACKEND))) {
				return -EBADMSG;
			}
			pdu->payload_type = type;
			pdu->payload_offset = offset;
			pdu->payload_length = expected;
			return 0;
		}
		offset += size;
	}
	return -EBADMSG;
}

static void ssr_learn(uint32_t rd, uint32_t parent, uint32_t ingress)
{
	int slot = 0;
	k_spinlock_key_t key = k_spin_lock(&ssr.lock);

	ssr_context_check();
	for (int i = 0; i < ARRAY_SIZE(ssr.entries); i++) {
		if (ssr.entries[i].rd == rd) {
			slot = i;
			break;
		}
		if (ssr.entries[slot].rd &&
		    (!ssr.entries[i].rd || ssr.entries[i].updated < ssr.entries[slot].updated)) {
			slot = i;
		}
	}
	ssr.entries[slot] = (struct ssr_registration) {
		.rd = rd, .parent = parent, .ingress = ingress, .updated = k_uptime_get(),
	};
	k_spin_unlock(&ssr.lock, key);
}

static int ssr_path(uint32_t destination, uint32_t *path)
{
	uint32_t reverse[SSR_MAX_HOPS + 1];
	uint32_t cursor = destination;
	int count = 0;
	int64_t now = k_uptime_get();
	int64_t lifetime = 2 * ssr_validity_ms(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_VALIDITY);
	k_spinlock_key_t key = k_spin_lock(&ssr.lock);

	ssr_context_check();
	while (cursor != ssr.local && count < ARRAY_SIZE(reverse)) {
		uint32_t parent = 0;

		for (int i = 0; i < count; i++) {
			if (reverse[i] == cursor) {
				goto missing;
			}
		}
		for (int i = 0; i < ARRAY_SIZE(ssr.entries); i++) {
			if (ssr.entries[i].rd == cursor &&
			    (!lifetime || now - ssr.entries[i].updated < lifetime)) {
				parent = ssr.entries[i].parent;
				break;
			}
		}
		if (!parent) {
			goto missing;
		}
		reverse[count++] = cursor;
		cursor = parent;
	}
	if (cursor != ssr.local || !count) {
		goto missing;
	}
	for (int i = 0; i < count; i++) {
		path[i] = reverse[count - i - 1];
	}
	k_spin_unlock(&ssr.lock, key);
	return MIN(count, CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_HOP_LIMIT);
missing:
	k_spin_unlock(&ssr.lock, key);
	return -ENOENT;
}

static int ssr_child_tx(uint32_t child, const uint8_t *data, uint16_t length)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	int ret = dect_phy_mac_ft_assoc_tx_extension_add(
		child, data, length, settings->tx.mcs, settings->tx.power_dbm);

	if (!ret && IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
	}
	return ret;
}

int dect_phy_mac_ssr_downlink_tx(uint32_t destination, uint8_t *data, uint16_t length)
{
	uint32_t path[SSR_MAX_HOPS + 1];
	struct dect_phy_mac_route_header header = {
		.source = DECT_PHY_MAC_ROUTE_BACKEND_ID, .destination = destination,
		.routing_type = DECT_PHY_MAC_ROUTE_SOURCE_ROUTED,
	};
	int count;
	int ret;
	uint8_t *pdu;

	if (!dect_common_settings_mac_backend_get()) {
		return -EACCES;
	}
	if (!ssr_id_valid(destination)) {
		return -ENOENT;
	}
	count = ssr_path(destination, path);
	/* A next hop without Mesh support cannot take the source route extensions. */
	if (count < 0 || !dect_phy_mac_ft_assoc_pt_is_associated(path[0]) ||
	    !dect_phy_mac_ft_assoc_peer_mesh(path[0]) ||
	    (path[0] != destination && !dect_phy_mac_ft_assoc_peer_is_ft(path[0]))) {
		return -ENOENT;
	}
	uint16_t overhead = 2 + DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN + 1;

	if (!data || !length || length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN) {
		return -EMSGSIZE;
	}
	if (length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN - overhead) {
		dect_mac_warn("Source route extensions do not fit; using ordinary downlink");
		return -ENOENT;
	}
	/* Cover only the prefix that fits; ordinary downlink completes the remaining path. */
	count = MIN(count, 1 + (DECT_PHY_MAC_ROUTE_MAX_DATA_LEN - length - overhead) / 5);
	overhead += (count - 1) * 5;
	if (overhead > DECT_PHY_MAC_ROUTE_TX_HEADROOM) {
		return -ENOENT;
	}
	pdu = data - overhead;
	uint16_t offset = 0;

	for (int i = 1; i < count; i++) {
		pdu[offset++] = SSR_EXT_NEXT_HOP;
		sys_put_be32(path[i], pdu + offset);
		offset += 4;
	}
	pdu[offset++] = 0x40 | SSR_EXT_ROUTE;
	pdu[offset++] = DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN;
	ret = dect_phy_mac_route_header_encode(pdu + offset, overhead - offset, &header);
	if (ret != DECT_PHY_MAC_ROUTE_BACKEND_HEADER_LEN) {
		return ret < 0 ? ret : -EINVAL;
	}
	offset += ret;
	pdu[offset++] = SSR_EXT_CVG;
	return ssr_child_tx(path[0], pdu, offset + length);
}

int dect_phy_mac_ssr_rx(uint32_t peer, uint16_t short_id, uint8_t *data, uint16_t length)
{
	struct ssr_pdu pdu;
	bool parent = dect_phy_mac_client_parent_matches(peer, short_id);
	bool child = dect_phy_mac_ft_assoc_peer_matches(peer, short_id);
	int ret;

	if (!parent && !child) {
		return -EACCES;
	}
	if (!data || length > DECT_PHY_MAC_ROUTE_MAX_DATA_LEN) {
		return -EMSGSIZE;
	}
	ret = ssr_decode(data, length, &pdu);
	if (ret) {
		return ret;
	}
	bool uplink = pdu.route.routing_type == DECT_PHY_MAC_ROUTE_TO_BACKEND;

	if ((uplink && (!child || !dect_phy_mac_cluster_beacon_is_running())) ||
	    ((pdu.route.routing_type == DECT_PHY_MAC_ROUTE_SOURCE_ROUTED ||
	      pdu.route.routing_type == DECT_PHY_MAC_ROUTE_FROM_BACKEND) && !parent)) {
		return -EACCES;
	}
	if (pdu.payload_type != SSR_EXT_CVG) {
		uint8_t *payload = data + pdu.payload_offset;
		uint32_t id = sys_get_be32(payload + (pdu.payload_type == SSR_EXT_ERROR ? 1 : 0));

		if (!ssr_id_valid(id) ||
		    (pdu.payload_type == SSR_EXT_REGISTER && id == pdu.route.source) ||
		    (pdu.payload_type == SSR_EXT_ERROR && payload[0] > 1)) {
			return -EBADMSG;
		}
		if (!dect_common_settings_mac_backend_get()) {
			if (pdu.route.hop_limit_present && pdu.route.hops >= pdu.route.limit) {
				return -EHOSTUNREACH;
			}
			if (pdu.route.hop_count_present && pdu.route.hops < UINT8_MAX) {
				pdu.route.hops++;
				ret = dect_phy_mac_route_header_encode(data + pdu.route_offset,
					pdu.route.length, &pdu.route);
				if (ret < 0) {
					return ret;
				}
			}
			return ssr_uplink_tx(data, length);
		}
		if (pdu.payload_type == SSR_EXT_REGISTER) {
			ssr_learn(pdu.route.source, id, peer);
		} else {
			dect_phy_mac_ssr_peer_reset(id);
			dect_mac_warn("Source route error from %u: next hop %u, reason %u",
				      pdu.route.source, id, payload[0]);
		}
		return 0;
	}
	if (pdu.next) {
		if (pdu.route.hop_limit_present && pdu.route.hops >= pdu.route.limit) {
			return -EHOSTUNREACH;
		}
		if (pdu.next != peer && dect_phy_mac_ft_assoc_pt_is_associated(pdu.next) &&
		    dect_phy_mac_ft_assoc_peer_mesh(pdu.next) &&
		    (pdu.next == pdu.route.destination ||
		     dect_phy_mac_ft_assoc_peer_is_ft(pdu.next))) {
			if (pdu.route.hop_count_present && pdu.route.hops < UINT8_MAX) {
				pdu.route.hops++;
				ret = dect_phy_mac_route_header_encode(data + pdu.route_offset,
					pdu.route.length, &pdu.route);
				if (ret < 0) {
					return ret;
				}
			}
			return ssr_child_tx(pdu.next, data + pdu.next_length,
					    length - pdu.next_length);
		}
		ret = ssr_control_tx(SSR_EXT_ERROR, pdu.next);
		if (ret) {
			dect_mac_warn("Source route error report failed: %d", ret);
		}
		dect_mac_warn("Source route next hop %u missing; using downlink routing", pdu.next);
	}
	/* No next hop remains: ordinary downlink selection/delivery applies. */
	memmove(data + pdu.route_offset + pdu.route.length,
		data + pdu.payload_offset, pdu.payload_length);
	return dect_phy_mac_route_rx(peer, short_id, data + pdu.route_offset,
				    pdu.route.length + pdu.payload_length);
}
