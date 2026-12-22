/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/net_context.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/net/conn_mgr_connectivity.h>
#include <net/dect/dect_net_l2.h>
#include <net/dect/dect_net_l2_mgmt.h>
#include <net/dect/dect_utils.h>
#include <nrf_modem_dect_phy.h>
#include <dect_radio_resource_ctrl.h>
#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_route.h"
#include "../dect_phy_mac_l2_tx_stats.h"
#include "dect_phy_ctrl.h"
#include "modem.h"
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SHELL)
#include <zephyr/shell/shell_dummy.h>
#if !defined(CONFIG_DECT_L2_SHELL_LIB)
SHELL_SUBCMD_SET_CREATE(dect_commands, (dect));
SHELL_CMD_REGISTER(dect, &dect_commands, "DECT NR+ commands", NULL);
#endif
#endif
#if defined(CONFIG_DECT_L2_SHELL_LIB)
#include <net/dect/dect_net_l2_shell_util.h>
#include <stdio.h>
#endif
#if defined(CONFIG_NET_L2_DECT_CVG)
#include "dect_net_l2_cvg.h"
#include "dect_net_l2_cvg_path.h"
#include "dect_net_l2_cdd.h"
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(phy_mac_cvg_test, LOG_LEVEL_WRN);
#include "net_private.h"
#endif

/* First parent tracking handle, DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN. */
#define PARENT_TRACKING_HANDLE 1006
#define ASSOCIATION_RESPONSE_HEADER_LEN 14
/* RD Capability Mesh bit of the local device, which is always set. */
#define OWN_MESH_CAPABILITY 0x02
#define BAND2_CHANNELS \
	(DECT_PHY_SUPPORTED_CHANNEL_BAND2_MAX - DECT_PHY_SUPPORTED_CHANNEL_BAND2_MIN + 1)

/* Peer fixtures and wire assertions deliberately do not use the stack's PDU codec. */
/* The Access Token IE at the end carries the Beacon Nonce, which an FT checks (TS 103 636-4
 * V2.2.1, clause 5.8.5). association_request_get() sets it from the latest beacon of the FT.
 */
static uint8_t association_request[] = {
	0x02, 0x00, 0x00, 0, 0, 0, 1, 0, 0, 0, 2,
	0x4a, 5, 0x04, 0, 0, 0, 1,
	0x54, 7, 1, 0x12, 0x10, 0x10, 0x34, 0x14, 0x20,
	0x5d, 4, 0, 0, 0, 0,
};

static const uint8_t *association_request_get(void)
{
	uint32_t nonce = 0;
	int64_t deadline = k_uptime_get() + 5000;
	bool seen = test_modem_beacon_nonce_get(&nonce);

	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN)) {
		return association_request;
	}

	while (!seen && k_uptime_get() < deadline) {
		k_sleep(K_MSEC(10));
		seen = test_modem_beacon_nonce_get(&nonce);
	}
	zassert_true(seen, "The FT sent no beacon nonce");
	sys_put_be32(nonce, association_request + sizeof(association_request) - 4);
	return association_request;
}
static const uint8_t association_response[] = {
	0x02, 0x10, 0x00, 0, 0, 0, 2, 0, 0, 0, 1, 0x4b, 1, 0x9c,
	0x54, 7, 1, 0x16, 0x10, 0x10, 0x34, 0x14, 0x20,
};
/* RD Capability IE byte with the Mesh bit in association_response. */
#define ASSOCIATION_RESPONSE_CAPABILITY_OFFSET (ASSOCIATION_RESPONSE_HEADER_LEN + 3)
static const uint8_t keep_alive[] = {
	0x02, 0x00, 0x01, 0, 0, 0, 1, 0, 0, 0, 2, 0xc2,
};
static const uint8_t test_binary[] = {0, 0xff, 0x80, 0, 0x12, 0x34, 0, 0x7f};

static struct net_if *iface;
static atomic_t activation_events;
static atomic_t child_events;
static atomic_t network_events;
static atomic_t cluster_channel;
static struct net_mgmt_event_callback events;
static struct test_modem_tx tree_beacon;
static atomic_t record_notifications;
static atomic_t notification_overflow;
K_MSGQ_DEFINE(neighbor_notifications, sizeof(struct dect_neighbor_list_evt), 8, 4);
K_MSGQ_DEFINE(network_notifications, sizeof(struct dect_network_status_evt), 16, 4);
K_MSGQ_DEFINE(association_notifications, sizeof(struct dect_association_changed_evt), 32, 4);
struct cluster_notification {
	bool running;
	enum dect_status_values status;
	uint16_t channel;
};
K_MSGQ_DEFINE(cluster_notifications, sizeof(struct cluster_notification), 16, 4);
struct info_notification {
	uint64_t event;
	union {
		enum dect_status_values status;
		struct dect_common_resp_evt common;
		struct dect_scan_result_evt scan;
		struct dect_rssi_scan_result_evt rssi;
		struct dect_neighbor_info_evt neighbor;
		struct dect_cluster_info_evt cluster;
	};
};
K_MSGQ_DEFINE(info_notifications, sizeof(struct info_notification), 16, 8);

static void event_received(struct net_mgmt_event_callback *cb, uint64_t event,
			   struct net_if *event_iface)
{
	if (event_iface != iface) {
		return;
	}
	if (atomic_get(&record_notifications)) {
		int ret = 0;

		if (event == NET_EVENT_DECT_NETWORK_STATUS) {
			ret = k_msgq_put(&network_notifications, cb->info, K_NO_WAIT);
		} else if (event == NET_EVENT_DECT_NEIGHBOR_LIST) {
			ret = k_msgq_put(&neighbor_notifications, cb->info, K_NO_WAIT);
		} else if (event == NET_EVENT_DECT_ASSOCIATION_CHANGED) {
			ret = k_msgq_put(&association_notifications, cb->info, K_NO_WAIT);
		} else if (event == NET_EVENT_DECT_CLUSTER_CREATED_RESULT ||
			   event == NET_EVENT_DECT_CLUSTER_STOPPED_RESULT) {
			struct cluster_notification notification = {
				.running = event == NET_EVENT_DECT_CLUSTER_CREATED_RESULT,
			};

			if (notification.running) {
				const struct dect_cluster_start_resp_evt *cluster = cb->info;

				notification.status = cluster->status;
				notification.channel = cluster->cluster_channel;
			} else {
				const struct dect_common_resp_evt *stopped = cb->info;

				notification.status = stopped->status;
			}
			ret = k_msgq_put(&cluster_notifications, &notification, K_NO_WAIT);
		} else if (event == NET_EVENT_DECT_SCAN_RESULT ||
			   event == NET_EVENT_DECT_SCAN_DONE ||
			   event == NET_EVENT_DECT_RSSI_SCAN_RESULT ||
			   event == NET_EVENT_DECT_RSSI_SCAN_DONE ||
			   event == NET_EVENT_DECT_NEIGHBOR_INFO ||
			   event == NET_EVENT_DECT_CLUSTER_INFO) {
			struct info_notification notification = {.event = event};

			memcpy(&notification.status, cb->info,
			       MIN(cb->info_length, sizeof(notification) -
							    offsetof(struct info_notification,
								     status)));
			ret = k_msgq_put(&info_notifications, &notification, K_NO_WAIT);
		}
		if (ret) {
			atomic_set(&notification_overflow, 1);
		}
	}
	if (event == NET_EVENT_DECT_ACTIVATE_DONE) {
		atomic_inc(&activation_events);
	} else if (event == NET_EVENT_DECT_ASSOCIATION_CHANGED) {
		struct dect_association_changed_evt *association = (void *)cb->info;

		if (association->neighbor_role == DECT_NEIGHBOR_ROLE_CHILD) {
			atomic_inc(&child_events);
		}
	} else if (event == NET_EVENT_DECT_NETWORK_STATUS) {
		atomic_inc(&network_events);
	} else if (event == NET_EVENT_DECT_CLUSTER_CREATED_RESULT) {
		const struct dect_cluster_start_resp_evt *cluster = cb->info;

		if (cluster->status == DECT_STATUS_OK) {
			atomic_set(&cluster_channel, cluster->cluster_channel);
		}
	}
}

static struct dect_status_info get_status(void)
{
	struct dect_status_info status;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_STATUS_INFO_GET, iface, &status, sizeof(status)));
	return status;
}

static void peer_poll(void);
static void peer_poll_from(uint32_t source_long_rd_id,
			   uint32_t target_long_rd_id, uint16_t short_rd_id, bool best_effort);

static void notifications_start(void)
{
	k_msgq_purge(&network_notifications);
	k_msgq_purge(&association_notifications);
	k_msgq_purge(&cluster_notifications);
	k_msgq_purge(&neighbor_notifications);
	k_msgq_purge(&info_notifications);
	atomic_clear(&notification_overflow);
	atomic_set(&record_notifications, 1);
}

static void network_notification_check(enum dect_network_status expected)
{
	struct dect_network_status_evt event;

	zassert_ok(k_msgq_get(&network_notifications, &event, K_SECONDS(3)),
		   "Missing network notification %d", expected);
	zassert_equal(event.network_status, expected);
	zassert_equal(event.dect_err_cause, DECT_STATUS_OK);
	zassert_equal(event.os_err_cause, 0);
	zassert_false(atomic_get(&notification_overflow));
}

static void association_notification_check(uint32_t peer, enum dect_neighbor_role role,
					  enum dect_association_change_type change,
					  enum dect_association_release_cause cause)
{
	struct dect_association_changed_evt event;

	zassert_ok(k_msgq_get(&association_notifications, &event, K_SECONDS(3)));
	zassert_equal(event.long_rd_id, peer);
	zassert_equal(event.neighbor_role, role);
	zassert_equal(event.association_change_type, change);
	if (change == DECT_ASSOCIATION_RELEASED) {
		zassert_equal(event.association_released.release_cause, cause);
		zassert_false(event.association_released.neighbor_initiated);
	}
	zassert_false(atomic_get(&notification_overflow));
}

static void cluster_notification_check(bool running, uint16_t channel)
{
	struct cluster_notification event;

	zassert_ok(k_msgq_get(&cluster_notifications, &event, K_SECONDS(3)));
	zassert_equal(event.running, running);
	zassert_equal(event.status, DECT_STATUS_OK);
	if (running) {
		zassert_equal(event.channel, channel);
	}
	zassert_false(atomic_get(&notification_overflow));
}

static void stopped(void)
{
	int ret = -EBUSY;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_NETWORK_REMOVE, iface, NULL, 0));
	for (int i = 0; i < 300 && ret == -EBUSY; i++) {
		if (!(i % 10)) {
			struct dect_status_info status = get_status();

			for (int j = 0; j < status.child_count; j++) {
				uint32_t peer =
					status.child_associations[j].long_rd_id;

				if (peer == 2 || peer == 3) {
					peer_poll_from(peer, peer == 2 ? 1 : 2,
						       peer == 2 ? 22 : 33, true);
				}
			}
		}
		ret = net_mgmt(NET_REQUEST_DECT_DEACTIVATE, iface, NULL, 0);
		k_sleep(K_MSEC(10));
	}
	zassert_ok(ret, "Managed radio operations did not drain");
	zassert_false(get_status().mdm_activated);
}

static void radio_operations_drain(void)
{
	struct dect_radio_resource_ctrl_status radio;

	for (int i = 0; i < 500; i++) {
		dect_radio_resource_ctrl_status_get(&radio);
		if (!radio.operations) {
			return;
		}
		k_sleep(K_MSEC(10));
	}
	zassert_equal(radio.operations, 0, "Accepted radio operations did not complete");
}

static void mesh_feasibility_reset(void)
{
	const struct dect_phy_mac_mesh_feasible empty = {.cost = UINT8_MAX};

	zassert_ok(dect_common_settings_mesh_feasible_set(&empty));
}

static void padding_check(const uint8_t *data, size_t length)
{
	if (!length) {
		return;
	}
	if (length <= 2) {
		zassert_equal(data[0], length == 1 ? 0xc0 : 0xe0);
		data++;
		length--;
	} else {
		zassert_equal(data[0], 0x40, "Only padding may follow the expected SDU");
		zassert_equal(data[1], length - 2);
		data += 2;
		length -= 2;
	}
	for (size_t i = 0; i < length; i++) {
		zassert_equal(data[i], 0, "Nonzero padding at %zu", i);
	}
}

static void peer_poll(void)
{
	peer_poll_from(2, 1, 22, false);
}

static void peer_poll_from(uint32_t source_long_rd_id,
			   uint32_t target_long_rd_id, uint16_t short_rd_id, bool best_effort)
{
	static uint16_t sequence = 1;
	uint8_t pdu[sizeof(keep_alive)];

	memcpy(pdu, keep_alive, sizeof(pdu));
	sys_put_be16(sequence++ & 0x0fff, pdu + 1);
	sys_put_be32(target_long_rd_id, pdu + 3);
	sys_put_be32(source_long_rd_id, pdu + 7);
	if (best_effort) {
		test_modem_receive_try(pdu, sizeof(pdu), short_rd_id,
				       IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ));
		return;
	}
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		test_modem_receive_harq(pdu, sizeof(pdu), short_rd_id);
	} else {
		test_modem_receive(pdu, sizeof(pdu), short_rd_id);
	}
}

static bool network_beacon_handle(const struct test_modem_tx *tx);

static void tx_wait(struct test_modem_tx *tx, uint8_t mac_type, bool poll)
{
	int64_t deadline = k_uptime_get() + 3000;

	do {
		if (poll) {
			peer_poll();
		}
		int ret = test_modem_tx_get(tx, K_MSEC(100));

		if (ret == -EAGAIN || ret == -ENOMSG) {
			continue;
		}
		zassert_ok(ret, "Modem TX capture failed: %d", ret);
		zassert_true(tx->length > 0);
		if (network_beacon_handle(tx)) {
			continue;
		}
		if (tx->data[0] == mac_type) {
			if (!mac_type && tx->data[3] == 0x40) {
				padding_check(tx->data + 3, tx->length - 3);
				continue;
			}
			return;
		}
		/* Periodic cluster beacons may interleave with a response. */
		zassert_equal(tx->data[0], 1, "Unexpected MAC PDU type %u, IE %u, length %u",
			      tx->data[0], tx->data[11], tx->length);
	} while (k_uptime_get() < deadline);
	zassert_unreachable("Expected MAC type %u did not reach libmodem", mac_type);
}

/* Data waits poll as child long RD ID 2, so use them only when the local RD is FT long RD ID 1. */
static void tx_get(struct test_modem_tx *tx, uint8_t mac_type)
{
	tx_wait(tx, mac_type, !mac_type);
}

static bool route_info_ie_present(const struct test_modem_tx *tx)
{
	for (size_t i = 3; i + 8 <= tx->length; i++) {
		if (tx->data[i] == 0x51 && tx->data[i + 1] == 6 &&
		    sys_get_be32(tx->data + i + 2) == 1) {
			return true;
		}
	}
	return false;
}

/* ETSI TS 103 636-4 V2.2.1, clauses 5.6 and 5.8.2: the Access Token IE is appended after the
 * other beacon IEs when the beacon is plain text (2 bytes of header and 4 bytes of nonce).
 */
#define BEACON_TOKEN_LEN (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN) ? 6 : 0)

static bool beacon_access_token_find(const struct test_modem_tx *beacon, uint32_t *nonce)
{
	if (beacon->length < 10 || beacon->data[0] != 1) {
		return false;
	}
	for (size_t pos = 8; pos < beacon->length; ) {
		uint8_t mac_ext = beacon->data[pos] >> 6;
		uint8_t ie_type = beacon->data[pos] & 0x3f;

		if (mac_ext == 3) {
			size_t len = (beacon->data[pos] >> 5) & 1;

			if (pos + 1 + len > beacon->length) {
				break;
			}
			pos += 1 + len;
		} else if (mac_ext == 1) {
			if (pos + 2 > beacon->length) {
				break;
			}
			size_t len = beacon->data[pos + 1];

			if (pos + 2 + len > beacon->length) {
				break;
			}
			if (ie_type == 29 && len == 4) {
				*nonce = sys_get_be32(beacon->data + pos + 2);
				return true;
			}
			pos += 2 + len;
		} else if (mac_ext == 2) {
			if (pos + 3 > beacon->length) {
				break;
			}
			size_t len = sys_get_be16(beacon->data + pos + 1);

			if (pos + 3 + len > beacon->length) {
				break;
			}
			pos += 3 + len;
		} else {
			break;
		}
	}
	return false;
}

/* ETSI TS 103 636-4 V2.2.1, Table 6.4.2.2-1: the FT sends the Network Beacon every 2000 ms, which
 * is a multiple of both 500 ms and 2000 ms cluster beacon periods, and advertises code 5.
 */
#define NW_BEACON_PERIOD_CODE (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON) ? 5 : 0)
#define NW_BEACON_PERIOD_MS 2000

static atomic_t network_beacons_seen;

/* TS 103 636-4 V2.2.1, clause 6.4.2.2 and Table 6.4.2.2-1: the Network Beacon IE of an FT. The
 * next cluster beacon period is the one of the Cluster Beacon that follows in the next frame,
 * so Next Cluster Channel is the carrier of the Network Beacon and the current channel is not
 * included.
 */
static bool network_beacon_handle(const struct test_modem_tx *tx)
{
	if (tx->length < 8 + 2 + 8 || tx->data[0] != 1 || tx->data[8] != 0x48) {
		return false;
	}
	const uint8_t *ie = tx->data + 10;
	const size_t token = BEACON_TOKEN_LEN;
	size_t offset = 19;

	zassert_equal(tx->data[9], 9, "Network Beacon IE length with the Clusters Max TX Power");
	zassert_equal(ie[0], 0x10, "Max TX power field only");
	zassert_equal(ie[1] >> 4, NW_BEACON_PERIOD_CODE);
	zassert_true((ie[1] & 0xf) == 3 || (ie[1] & 0xf) == 6, "Cluster Beacon period");
	zassert_equal(sys_get_be16(ie + 2), tx->carrier, "Next Cluster Channel");
	/* The Cluster Beacon starts in the next frame, 4 slots after the start of this frame */
	zassert_within(sys_get_be32(ie + 4), 8333, 2, "Time to next in microseconds");
	zassert_equal(ie[8], 4, "Clusters Max TX Power code");
	zassert_equal(tx->phy_type, 0, "Beacon requires PHY type 1");
	zassert_equal(sys_get_be24(tx->data + 1), 0x123456);
	if (tx->data[offset] == 0x51) {
		zassert_equal(tx->data[offset + 1], 6, "Route Info IE");
		offset += 8;
	}
	if (token) {
		zassert_equal(tx->data[offset], 0x5d, "Access Token IE, 8-bit length");
		zassert_equal(tx->data[offset + 1], 4);
	}
	atomic_inc(&network_beacons_seen);
	return true;
}

static void beacon_check(const struct test_modem_tx *tx, uint32_t transmitter, uint8_t cost)
{
	const uint8_t *phy = (const uint8_t *)&tx->phy;
	const size_t token = BEACON_TOKEN_LEN;
	/* Cluster Max TX Power code 4: -12 dBm (Table 6.2.1-3b) */
	uint8_t cluster[] = {0x10, 0x06, 0, 0x04};
	uint8_t rach[] = {0x53, 8, 0x0c, 12, 0x8e, 0xa1, 0x7f, 4, 100, 1};

	/* Network Beacon and Cluster Beacon period codes (Table 6.4.2.2-1): the cluster period
	 * 500 ms is 3 and 2000 ms is 6.
	 */
	cluster[1] = (NW_BEACON_PERIOD_CODE << 4) |
		     (dect_common_settings_mac_cluster_beacon_period_get() == 500 ? 0x03 : 0x06);
	/* Max RACH length (slots) follows the RACH settings, the validity is half of the frames
	 * of the beacon period (20 ms per validity step).
	 */
	rach[5] = 0x81 | (dect_common_settings_ref_get()->rach.max_transmission_length_slots << 3);
	rach[8] = dect_common_settings_mac_cluster_beacon_period_get() / 20;
	if (transmitter != 1) {
		/* A relay limits the validity to a share of the time between its parent tracking
		 * windows.
		 */
		zassert_true(tx->data[23] >= 2 && tx->data[23] <= rach[8],
			     "Relay RA validity %u", tx->data[23]);
		rach[8] = tx->data[23];
	}

	zassert_equal(tx->phy_type, 0, "Beacon requires PHY type 1");
	zassert_equal(phy[0], 0x12, "Type-1 format, slots, three-slot transport block");
	zassert_equal(phy[1], 0x78);
	zassert_not_equal(sys_get_be16(phy + 2), 0);
	zassert_not_equal(sys_get_be16(phy + 2), UINT16_MAX);
	zassert_equal(phy[4], 0x40, "MCS 0, TX power -12 dBm");
	zassert_equal(tx->network_id, 0x12345678);
	zassert_true(tx->carrier >= 1680 && tx->carrier <= 1700);
	zassert_equal(tx->length, 83, "PHY transport block size");
	zassert_true(tx->start_time != 0);
	zassert_equal(tx->data[0], 1, "Cleartext version-0 beacon");
	zassert_equal(sys_get_be24(tx->data + 1), 0x123456);
	zassert_equal(sys_get_be32(tx->data + 4), transmitter);
	zassert_equal(tx->data[8], 0x49, "Cluster Beacon IE");
	zassert_equal(tx->data[9], 5);
	zassert_mem_equal(tx->data + 11, cluster, sizeof(cluster));
	zassert_mem_equal(tx->data + 15, rach, sizeof(rach));
	zassert_equal(tx->data[25], 0x51, "Route Info IE");
	zassert_equal(tx->data[26], 6);
	zassert_equal(sys_get_be32(tx->data + 27), 1, "Sink RD ID");
	zassert_equal(tx->data[31], cost, "Advertised route cost");
	/* ETSI TS 103 636-5 V2.2.1, Annex C.2.1.1: the beacon carries the ASN of the held CDC.
	 * A parentless relay holds none.
	 */
	zassert_equal(tx->data[32],
		      cost == UINT8_MAX ? 0U : dect_net_l2_cdd_application_sequence_get(iface),
		      "Application sequence");
	size_t offset = 33;

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR) && tx->data[offset] == 0x5a) {
		zassert_equal(tx->data[offset + 1], 7);
		zassert_equal(sys_get_be32(tx->data + offset + 2), transmitter);
		zassert_equal(tx->data[offset + 6], 0x40);
		zassert_equal(tx->data[offset + 7], cost);
		zassert_equal(tx->data[offset + 8], 7);
		offset += 9;
	} else {
		zassert_true(!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR) || cost != 0,
			     "SSR-enabled sink omitted Source Routing IE");
	}
	if (token) {
		zassert_equal(tx->data[offset], 0x5d, "Access Token IE, 8-bit length");
		zassert_equal(tx->data[offset + 1], 4);
		offset += token;
	}
	padding_check(tx->data + offset, tx->length - offset);
}

static void association_response_tail_check(const struct test_modem_tx *tx, bool relay)
{
	/* Soft buffer 25344 bits and 2 HARQ processes (0x14) as configured in the modem */
	const uint8_t capability[] = {
		0x54, 7, 2, (relay ? 0x18 : 0x14) | OWN_MESH_CAPABILITY,
		0x04, 0x30, 0x54, 0x14, 0x20,
	};

	zassert_equal(tx->length, 50);
	zassert_mem_equal(tx->data + ASSOCIATION_RESPONSE_HEADER_LEN, capability,
			  sizeof(capability));
	size_t used = ASSOCIATION_RESPONSE_HEADER_LEN + sizeof(capability);

	padding_check(tx->data + used, tx->length - used);
}

static void parent_transaction_check(const struct test_modem_tx *tx,
				     const struct test_modem_tx *parent, bool combined)
{
	const uint8_t *phy = (const uint8_t *)&tx->phy;

	zassert_equal(tx->phy_type, 1);
	zassert_equal(phy[0], 0x31, "Type-2 format-1, two-slot association request");
	zassert_equal(phy[1], 0x78);
	zassert_equal(phy[4], 0x40);
	zassert_mem_equal(phy + 5, (const uint8_t *)&parent->phy + 2, 2);
	zassert_equal(phy[7], 0);
	zassert_equal(phy[8], 0);
	zassert_equal(phy[9], 0);
	zassert_equal(tx->network_id, parent->network_id);
	zassert_equal(tx->carrier, parent->carrier);
	zassert_equal(tx->lbt_period, NRF_MODEM_DECT_LBT_PERIOD_MIN);
	zassert_equal(tx->length, 50);
	zassert_equal(tx->data[0], 2);
	zassert_equal(sys_get_be32(tx->data + 3), 1);
	zassert_equal(sys_get_be32(tx->data + 7), 2);
	zassert_equal(tx->combined, combined);
	if (!combined) {
		return;
	}
	zassert_equal(tx->response_rx.carrier, parent->carrier);
	zassert_equal(tx->response_rx.network_id, parent->network_id);
	zassert_equal(tx->response_rx.mode, NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS);
	zassert_equal(tx->response_rx.duration, 20 * 69120);
	zassert_not_equal(tx->response_rx.handle, tx->handle);
	zassert_equal(tx->response_rx.start_time,
		      tx->start_time + 2 * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS +
			      3 * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	zassert_true(tx->response_rx.filter.is_short_network_id_used);
	zassert_equal(tx->response_rx.filter.short_network_id, 0x78);
	zassert_equal(tx->response_rx.filter.receiver_identity, sys_get_be16(phy + 2));
}

static void association_request_check(const struct test_modem_tx *tx,
				      const struct test_modem_tx *parent, bool relay)
{
	static const uint8_t request[] = {0x4a, 5, 4, 0, 0x24, 0x24, 1};
	const uint8_t capability[] = {
		0x54, 7, 2, (relay ? 0x18 : 0x10) | OWN_MESH_CAPABILITY,
		0x04, 0x30, 0x54, 0x14, 0x20,
	};

	/* A PT with HARQ reserves the transmission and the response RX as one transaction */
	parent_transaction_check(tx, parent, relay || IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ));
	zassert_equal(sys_get_be16(tx->data + 1) & 0xf000, 0x1000);
	zassert_mem_equal(tx->data + 11, request, sizeof(request));
	zassert_mem_equal(tx->data + 18, capability, sizeof(capability));

	size_t used = 18 + sizeof(capability);

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_CONTROL_IE)) {
		/* TS 103 636-4 V2.2.1, clause 6.4.3.18: short IE, CB_M 0, ULPeriod 0 (10 s) */
		static const uint8_t control[] = {0xe3, 0x00};

		zassert_mem_equal(tx->data + used, control, sizeof(control));
		used += sizeof(control);
	}
	uint32_t parent_nonce = 0;

	if (beacon_access_token_find(parent, &parent_nonce)) {
		/* TS 103 636-4 V2.2.1, clause 5.8.4: the request repeats the Beacon Nonce of the
		 * plain-text beacon.
		 */
		zassert_equal(tx->data[used], 0x5d, "Access Token IE");
		zassert_equal(tx->data[used + 1], 4);
		zassert_equal(sys_get_be32(tx->data + used + 2), parent_nonce,
			      "Beacon Nonce of the parent beacon");
		used += 6;
	}
	padding_check(tx->data + used, tx->length - used);
}

/* A captured local beacon is replayed as the beacon of another FT. That FT needs its own Short
 * RD ID: TS 103 636-4 V2.2.1, clauses 5.1.2 and 5.8.3, make the local Short RD ID invalid when
 * another RD uses it.
 */
#define PEER_FT_SHORT_RD_ID 11

/* The tests shorten the beacon period of the captured FT for the cluster start survey, which
 * dwells for a beacon period. Restore the default 2000 ms advertisement (Cluster Beacon period
 * code 6, validity in 20 ms steps) of the FT that the PT side of a test discovers.
 */
static void beacon_period_default_set(struct test_modem_tx *beacon)
{
	beacon->data[12] = 0x06;
	beacon->data[23] = 2000 / 20;
}

static void peer_ft_beacon_set(struct test_modem_tx *beacon)
{
	sys_put_be16(PEER_FT_SHORT_RD_ID, (uint8_t *)&beacon->phy + 2);
}

static struct test_modem_tx peer_unicast(const struct test_modem_tx *local,
					uint16_t source, const uint8_t *pdu, size_t length)
{
	struct test_modem_tx frame = {
		.handle = local->combined ? local->response_rx.handle : 0,
		.phy_type = 1,
		.network_id = local->network_id,
		.carrier = local->carrier,
		.length = length <= 17 ? 17 : length <= 50 ? 50 : length <= 83 ? 83 : 115,
	};
	uint8_t *phy = (uint8_t *)&frame.phy;

	zassert_true(length <= 115);
	phy[0] = length <= 17 ? 0x30 : length <= 50 ? 0x31 : length <= 83 ? 0x32 : 0x33;
	phy[1] = 0x78;
	sys_put_be16(source, phy + 2);
	phy[4] = 0x40;
	memcpy(phy + 5, (const uint8_t *)&local->phy + 2, 2);
	memcpy(frame.data, pdu, length);
	if (frame.length > length) {
		size_t padding = frame.length - length;

		frame.data[length] = padding == 1 ? 0xc0 : padding == 2 ? 0xe0 : 0x40;
		if (padding > 2) {
			frame.data[length + 1] = padding - 2;
		}
	}
	return frame;
}

static void ipv6_addr_check(const struct in6_addr *addr, const char *expected)
{
	struct in6_addr expected_addr;
	char text[NET_IPV6_ADDR_LEN];

	zassert_ok(net_addr_pton(AF_INET6, expected, &expected_addr));
	zassert_not_null(net_addr_ntop(AF_INET6, addr, text, sizeof(text)));
	zassert_true(net_ipv6_addr_cmp(addr, &expected_addr), "Address %s, expected %s", text,
		     expected);
}

static void iface_ipv6_addr_check(const char *address, bool present)
{
	struct in6_addr addr;

	zassert_ok(net_addr_pton(AF_INET6, address, &addr));
	zassert_equal(net_if_ipv6_addr_lookup_by_iface(iface, &addr) != NULL, present,
		      "Interface address %s %s", address, present ? "missing" : "present");
}

/* Acknowledge a PT uplink MAC PDU from the parent with an empty downlink PDU */
static void uplink_ack(const struct test_modem_tx *tx, const struct test_modem_tx *parent)
{
	static const uint8_t padding[] = {0, 0, 0, 0x40, 12};
	struct test_modem_tx ack = peer_unicast(
		tx, sys_get_be16((const uint8_t *)&parent->phy + 2), padding, sizeof(padding));
	struct dect_phy_header_type2_format1_t header;

	memcpy(&header, &ack.phy, sizeof(header));
	memset(&header.feedback, 0, sizeof(header.feedback));
	header.feedback.format1.format = 1;
	header.feedback.format1.transmission_feedback0 = 1;
	header.feedback.format1.harq_process_number0 = ((const uint8_t *)&tx->phy)[7] & 7;
	memcpy(&ack.phy, &header, sizeof(header));
	zassert_ok(test_modem_receive_frame(&ack, K_SECONDS(3)));
}

#if defined(CONFIG_NET_L2_DECT_CVG)
static void parent_data_tx_get(struct test_modem_tx *tx, const struct test_modem_tx *parent)
{
	for (int i = 0; ; i++) {
		zassert_true(i < 10, "Parent data was not submitted");
		zassert_ok(test_modem_tx_get(tx, K_SECONDS(3)));
		if (tx->data[0] == 0) {
			return;
		}
		zassert_equal(tx->data[0], 2);
		zassert_equal(tx->data[11], 0xc2, "Expected a Keep Alive before data");
		static const uint8_t padding[] = {0, 0, 0, 0x40, 12};
		struct test_modem_tx ack = peer_unicast(
			tx, sys_get_be16((const uint8_t *)&parent->phy + 2),
			padding, sizeof(padding));
		struct dect_phy_header_type2_format1_t header;

		memcpy(&header, &ack.phy, sizeof(header));
		memset(&header.feedback, 0, sizeof(header.feedback));
		header.feedback.format1.format = 1;
		header.feedback.format1.transmission_feedback0 = 1;
		header.feedback.format1.harq_process_number0 =
			((const uint8_t *)&tx->phy)[7] & 7;
		memcpy(&ack.phy, &header, sizeof(header));
		zassert_ok(test_modem_receive_frame(&ack, K_SECONDS(3)));
	}
}
#endif

static unsigned int relay_mode_updates;
static bool relay_parent_released;
static unsigned int relay_announcements_checked;
static uint64_t relay_announced_beacon;

#if defined(CONFIG_NET_L2_DECT_CVG)
/* Routing header length from its bitmap, ETSI TS 103 636-5 V2.2.1, Table 5.3.4-1. */
static size_t route_header_len(const uint8_t *route)
{
	uint8_t hop_fields = route[1] >> 6;
	uint8_t dest_add = (route[1] >> 3) & 7;

	return 2 + ((route[0] & BIT(0)) ? 4 : 0) + hop_fields +
	       (dest_add <= 2 ? 4 : 0) + ((dest_add == 0 || dest_add == 3) ? 4 : 0) +
	       ((route[1] & 7) == 5 ? 1 : 0);
}
#endif

/* Network Beacon and Cluster Beacon period codes (Table 6.4.2.2-1): the cluster period 500 ms is 3
 * and 2000 ms is 6.
 */
static uint8_t cluster_period_code(void)
{
	return (NW_BEACON_PERIOD_CODE << 4) |
	       (dect_common_settings_mac_cluster_beacon_period_get() == 500 ? 3 : 6);
}

static void relay_tx_get(struct test_modem_tx *tx, uint8_t mac_type,
			 const struct test_modem_tx *parent)
{
	uint32_t beacon_period_ms = dect_common_settings_mac_cluster_beacon_period_get();
	int64_t deadline = k_uptime_get() + 15000;

	do {
		int ret = test_modem_tx_get(tx, K_MSEC(100));

		if (ret == -EAGAIN || ret == -ENOMSG) {
			continue;
		}
		zassert_ok(ret);
		if (network_beacon_handle(tx)) {
			continue;
		}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
		if (tx->data[0] == 0 && mac_type != 0 && (tx->data[6] >> 4) == 6) {
			static const uint8_t registration[] = {
				0x40, 6, 0x0c, 0x10, 0, 0, 0, 2, 3, 0, 0, 0, 1,
			};

			zassert_mem_equal(tx->data + 8, registration, sizeof(registration));
			continue;
		}
#endif
#if defined(CONFIG_NET_L2_DECT_CVG)
		if (tx->data[0] == 0 && mac_type != 0) {
			zassert_equal(tx->data[3], 0x81);
			/* The CDD request to the direct parent has no routing header */
			size_t ep_offset = (tx->data[6] & 0xfc) == 0x30 ?
				9 : 9 + route_header_len(tx->data + 8);

			zassert_equal(sys_get_be16(tx->data + ep_offset),
				      DECT_CVG_EP_CDD_REQ, "Unexpected background routed data");
			continue;
		}
#endif
		/* An idle link gets a Keep Alive between the beacons */
		if (tx->data[0] == 2 && tx->data[11] == 0xc2) {
			continue;
		}
		/* A released parent is requested again after its beacon is acquired */
		if (relay_parent_released && tx->data[0] == 2 && tx->data[11] == 0x4a &&
		    mac_type != 2) {
			continue;
		}
		if (tx->data[0] == 2 && tx->data[11] == 0x4a) {
			parent_transaction_check(tx, parent, true);
			zassert_equal(sys_get_be16(tx->data + 1) & 0xf000, 0);
			zassert_equal(tx->data[12], 11);
			zassert_equal(tx->data[13], 0xa1, "Change operating mode: FT active");
			zassert_equal(tx->data[14], 0);
			zassert_equal(tx->data[15], 0x24);
			zassert_equal(tx->data[16], 0x24);
			zassert_equal(tx->data[17], cluster_period_code(), "Cluster period");
			zassert_equal(sys_get_be16(tx->data + 18), get_status().cluster_channel);
			uint32_t time_to_next = sys_get_be32(tx->data + 20);

			zassert_true(time_to_next > 0);
			relay_announced_beacon =
				tx->start_time + (uint64_t)time_to_next * 69120 / 1000;
			static const uint8_t capability[] = {
				0x54, 7, 2, 0x18 | OWN_MESH_CAPABILITY,
				0x04, 0x30, 0x54, 0x14, 0x20,
			};

			zassert_mem_equal(tx->data + 24, capability, sizeof(capability));
			padding_check(tx->data + 24 + sizeof(capability),
				      tx->length - 24 - sizeof(capability));
			zassert_equal(tx->carrier, parent->carrier);
			relay_mode_updates++;
			continue;
		}
		if (tx->data[0] == mac_type) {
			if (mac_type == 1 && relay_announced_beacon &&
			    tx->start_time >= relay_announced_beacon) {
				zassert_true((tx->start_time - relay_announced_beacon) %
					     ((uint64_t)beacon_period_ms * 69120) < 70,
					     "TimeToNext does not match the actual beacon phase");
				relay_announcements_checked++;
				relay_announced_beacon = 0;
			}
			return;
		}
		zassert_equal(tx->data[0], 1, "Unexpected relay MAC PDU: %u, IE 0x%02x",
			      tx->data[0], tx->data[11]);
		beacon_check(tx, 2, get_status().mesh.route_cost);
	} while (k_uptime_get() < deadline);
	zassert_unreachable("Relay MAC type %u did not reach libmodem", mac_type);
}

/* ETSI buffer status: level n covers up to 16 << (n - 1) bytes. */
static uint8_t buffer_status(size_t queued)
{
	uint8_t level = 0;

	while (level < 15 && queued > (level ? 16U << (level - 1) : 0)) {
		level++;
	}
	return level;
}

static const uint16_t mcs0_slot_bytes[] = {17, 50, 83, 115};

static void phy_check(const struct test_modem_tx *tx, uint16_t local_short_id,
		      uint8_t packet_length, bool harq, size_t queued)
{
	const uint8_t *phy = (const uint8_t *)&tx->phy;
	static int last_ndi = -1;

	zassert_equal(tx->phy_type, 1, "Expected PHY type 2");
	zassert_equal(tx->network_id, 0x12345678);
	zassert_equal(tx->carrier, test_last_rx_channel);
	zassert_equal(phy[0], (harq ? 0x10 : 0x30) | packet_length,
		      "PHY format/length/type: 0x%02x", phy[0]);
	zassert_equal(phy[1], 0x78, "Short network ID");
	zassert_equal(sys_get_be16(phy + 2), local_short_id);
	zassert_equal(phy[4], 0x40, "MCS 0, power -12 dBm");
	zassert_equal(sys_get_be16(phy + 5), 22, "Receiver short RD ID");
	zassert_equal(phy[7] & (harq ? 0xf7 : 0xff), 0,
		      "HARQ process/redundancy/spatial-stream bits");
	if (harq) {
		int ndi = (phy[7] >> 3) & 1;

		zassert_not_equal(ndi, last_ndi, "New downlink PDU must toggle HARQ NDI");
		last_ndi = ndi;
	}
	zassert_equal(phy[8], harq ? 0x10 : 0, "Feedback format/process");
	zassert_equal(phy[9], harq ? (buffer_status(queued) << 4) | 1 : 0,
		      "Feedback buffer status/CQI with %zu bytes queued", queued);
	zassert_true(packet_length < ARRAY_SIZE(mcs0_slot_bytes));
	zassert_equal(tx->length, mcs0_slot_bytes[packet_length],
		      "Payload must match the PHY transport block size");
}

static void packet_send(int sock, const struct sockaddr_ll *address, const uint8_t *data,
			size_t length)
{
	zassert_equal(zsock_sendto(sock, data, length, 0, (const struct sockaddr *)address,
				   sizeof(*address)), length);
}

#if defined(CONFIG_NET_L2_DECT_CVG)
#define DECT_PHY_MAC_CVG_HDR_MAX DECT_CVG_PDU_DATA_EP_HDR_LEN
#else
#define DECT_PHY_MAC_CVG_HDR_MAX 0
#endif

static void downlink_check(int sock, const struct sockaddr_ll *address, uint16_t local_short_id,
			   const uint8_t *payload, size_t payload_length,
			   uint8_t sequence)
{
	struct test_modem_tx tx;
	static int last_mac_sequence = -1;
	/* An FT root is a sink by default. Its own data is routing type 101 without its
	 * source address: destination RD 2, hop count 1, hop limit 16, sequence.
	 */
	uint8_t routed[9 + DECT_PHY_MAC_CVG_HDR_MAX + DECT_L2_SDU_MAX] = {
		0, 0x9d, 0, 0, 0, 2, 1, 16
	};
	size_t routing_length = 9;
	/* A CVG build puts the CVG Data EP header, with its own sequence, in front of the data */
	size_t cvg_length = address->sll_protocol ? DECT_PHY_MAC_CVG_HDR_MAX : 0;
	size_t total = routing_length + cvg_length + payload_length;
	size_t offset = 0;
	bool segmented = false;
	bool fitted = false;
	unsigned int segments = 0;

	zassert_true(total <= sizeof(routed));
	printk("Checking downlink SDU %u (%zu payload bytes)\n", sequence, payload_length);
	memcpy(routed + routing_length + cvg_length, payload, payload_length);
	test_modem_capture_start();
	packet_send(sock, address, payload, payload_length);
	do {
		tx_get(&tx, 0);
		/* MCS 0, up to a four-slot response: 115 bytes minus MAC/MUX/DLC headers. The FT
		 * fits the response to the rest of the response window, which is shorter for a
		 * request late in the RA window.
		 */
		uint8_t packet_length = ((const uint8_t *)&tx.phy)[0] & 0x0f;

		zassert_true(packet_length < ARRAY_SIZE(mcs0_slot_bytes));
		size_t header_length = offset ? 4 : 2;
		size_t capacity = mcs0_slot_bytes[packet_length] - 3 - 2 - header_length;
		size_t fragment_length = MIN(total - offset, capacity);
		size_t sdu_length = header_length + fragment_length;
		size_t used = 3 + 2 + sdu_length;
		const uint8_t *dlc = tx.data + 5;

		zassert_equal(packet_length, used <= 17 ? 0 : used <= 50 ? 1 : used <= 83 ? 2 : 3,
			      "Response longer than its data");
		if (!offset) {
			segmented = fragment_length < total;
		}
		if (packet_length < ARRAY_SIZE(mcs0_slot_bytes) - 1 &&
		    offset + fragment_length < total) {
			printk("Fragment at offset %zu fitted to %u slots\n", offset,
			       packet_length + 1);
			fitted = true;
		}
		phy_check(&tx, local_short_id, packet_length,
			  IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ),
			  total - offset - fragment_length);
		zassert_equal(tx.data[1] & 0xf0, 0, "MAC reset/reserved bits");
		int mac_sequence = sys_get_be16(tx.data + 1);

		zassert_not_equal(mac_sequence, last_mac_sequence, "MAC sequence reused");
		last_mac_sequence = mac_sequence;
		zassert_equal(tx.data[3], 0x41, "Expected flow-1 MUX with 8-bit length");
		zassert_equal(tx.data[4], sdu_length,
			      "SDU %u offset %zu: MUX length %u, expected %zu",
			      sequence, offset, tx.data[4], sdu_length);
		uint8_t si = !segmented ? 0 : !offset ? 1 :
			offset + fragment_length == total ? 2 : 3;
		uint8_t ie = routing_length ? 0x20 : 0x30;

		zassert_equal(dlc[0], ie | (si << 2), "DLC service/SI/sequence high bits");
		zassert_equal(dlc[1], sequence, "DLC sequence changed within the SDU");
		if (offset) {
			zassert_equal(sys_get_be16(dlc + 2), offset, "DLC segment offset");
		} else if (routing_length) {
			routed[8] = dlc[header_length + 8];
			memcpy(routed + routing_length, dlc + header_length + routing_length,
			       cvg_length);
		}
		zassert_mem_equal(dlc + header_length, routed + offset, fragment_length,
				  "DLC payload fragment differs at offset %zu", offset);
		padding_check(tx.data + used, tx.length - used);
		offset += fragment_length;
		segments++;
	} while (offset < total);
	if (!fitted) {
		zassert_equal(segments, total <= 108 ? 1 : 1 + DIV_ROUND_UP(total - 108, 106),
			      "Unexpected segmentation at the four-slot capacity boundary");
	}
	peer_poll();
	/* No data may remain queued once the complete SDU was sent. */
	int ret;

	while ((ret = test_modem_tx_get(&tx, K_MSEC(100))) == 0) {
		if (tx.data[0] == 0) {
			padding_check(tx.data + 3, tx.length - 3);
		} else {
			zassert_equal(tx.data[0], 1, "Extra or duplicate data PDU");
		}
	}
	zassert_true(ret == -EAGAIN || ret == -ENOMSG, "Capture failed: %d", ret);
	test_modem_capture_stop();
}

static void uplink_check(int sock, const uint8_t *payload, size_t payload_length,
			 uint16_t sequence, bool segmented)
{
	uint8_t routed[13 + DECT_L2_SDU_MAX] = {0, 0x85, 0, 0, 0, 2, 0, 0, 0, 1, 1, 16, 42};
	uint8_t pdu[128];
	uint8_t received[DECT_L2_SDU_MAX];
	struct sockaddr_ll source;
	socklen_t source_length = sizeof(source);
	struct zsock_pollfd pollfd = {.fd = sock, .events = ZSOCK_POLLIN};
	size_t routing_length = 13;
	size_t total = routing_length + payload_length;
	size_t offset = 0;
	size_t length = 0;

	zassert_true(total <= sizeof(routed));
	routed[12] = sequence;
	memcpy(routed + routing_length, payload, payload_length);
	do {
		size_t fragment_length = MIN(total - offset, 90);
		uint8_t si = !segmented ? 0 : !offset ? 1 :
			offset + fragment_length == total ? 2 : 3;
		size_t dlc_length = offset ? 4 : 2;

		memcpy(pdu, keep_alive, 11);
		pdu[11] = 0x41;
		pdu[12] = dlc_length + fragment_length;
		pdu[13] = (routing_length ? 0x20 : 0x30) | (si << 2) | ((sequence >> 8) & 3);
		pdu[14] = sequence;
		if (offset) {
			sys_put_be16(offset, pdu + 15);
		}
		memcpy(pdu + 13 + dlc_length, routed + offset, fragment_length);
		length = 13 + dlc_length + fragment_length;
		test_modem_receive(pdu, length, 22);
		offset += fragment_length;
		if (sock >= 0 && offset < total) {
			zassert_equal(zsock_poll(&pollfd, 1, 20), 0,
				      "Incomplete DLC SDU reached the socket");
		}
	} while (offset < total);
	if (sock < 0) {
		return;
	}
	zassert_equal(zsock_poll(&pollfd, 1, 1000), 1);
	zassert_equal(zsock_recvfrom(sock, received, sizeof(received), ZSOCK_MSG_DONTWAIT,
				     (struct sockaddr *)&source, &source_length), payload_length);
	zassert_mem_equal(received, payload, payload_length);
	zassert_equal(sys_get_be32(source.sll_addr), 2);
	test_modem_receive(pdu, length, 22);
	zassert_equal(zsock_poll(&pollfd, 1, 100), 0, "Duplicate DLC SDU reached L2 twice");
}

#if defined(CONFIG_NET_L2_DECT_CVG)
static void cvg_check(int packet_sock, const struct sockaddr_ll *address,
		      uint16_t local_short_id)
{
	uint8_t ipv6[DECT_MTU] = {0x60};
	uint8_t sdu[DECT_L2_SDU_MAX];
	uint8_t received[DECT_MTU - 48];
	struct sockaddr_in6 local = {
		.sin6_family = AF_INET6,
		.sin6_port = htons(4242),
	};
	int udp_sock = zsock_socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);

	zassert_true(udp_sock >= 0);
	zassert_equal(net_if_get_mtu(iface), DECT_MTU);
	zassert_ok(zsock_bind(udp_sock, (struct sockaddr *)&local, sizeof(local)));
	sys_put_be16(DECT_MTU - 40, ipv6 + 4);
	ipv6[6] = IPPROTO_UDP;
	ipv6[7] = 64;
	zassert_ok(net_addr_pton(AF_INET6, "fe80::1:0:2", ipv6 + 8));
	zassert_ok(net_addr_pton(AF_INET6, "fe80::1:0:1", ipv6 + 24));
	sys_put_be16(4243, ipv6 + 40);
	sys_put_be16(4242, ipv6 + 42);
	sys_put_be16(DECT_MTU - 40, ipv6 + 44);
	for (size_t i = 48; i < sizeof(ipv6); i++) {
		ipv6[i] = (uint8_t)(i * 37);
	}
	for (int compressed = 0; compressed < 2; compressed++) {
		struct net_pkt *pkt =
			net_pkt_alloc_with_buffer(iface, sizeof(ipv6), AF_INET6, 0, K_NO_WAIT);
		uint16_t checksum;

		zassert_not_null(pkt);
		zassert_ok(net_pkt_write(pkt, ipv6, sizeof(ipv6)));
		net_pkt_set_ip_hdr_len(pkt, 40);
		net_pkt_cursor_init(pkt);
		zassert_ok(net_calc_chksum_udp(pkt, &checksum));
		net_pkt_cursor_init(pkt);
		net_pkt_set_overwrite(pkt, true);
		zassert_ok(net_pkt_skip(pkt, 46));
		zassert_ok(net_pkt_write(pkt, &checksum, sizeof(checksum)));
		struct net_linkaddr src = {0}, dst = {0};

		dect_utils_lib_net_linkaddr_set_from_long_rd_id(&src, 2);
		dect_utils_lib_net_linkaddr_set_from_long_rd_id(&dst, 1);
		net_linkaddr_set(net_pkt_lladdr_src(pkt), src.addr, src.len);
		net_linkaddr_set(net_pkt_lladdr_dst(pkt), dst.addr, dst.len);
		dect_net_l2_cvg_hc_ready_set(iface, compressed);
		int length = dect_net_l2_cvg_frame_tx_pkt(iface, pkt);

		zassert_true(length > 0);
		zassert_equal(net_pkt_family(pkt), AF_PACKET);
		net_pkt_cursor_init(pkt);
		zassert_ok(net_pkt_read(pkt, sdu, length));
		net_pkt_unref(pkt);
		zassert_equal(sys_get_be16(sdu + 1),
			      compressed ? DECT_CVG_EP_IPV6_HC : DECT_CVG_EP_IPV6_FULL);
		if (!compressed) {
			zassert_equal(length, DECT_MTU + DECT_CVG_PDU_DATA_EP_HDR_LEN);
		} else {
			zassert_true(length < DECT_MTU, "IPv6 headers were not compressed");
		}
		/* An SDU that is already CVG framed is sent unwrapped: EP 0 is unframed */
		struct sockaddr_ll framed_address = *address;

		framed_address.sll_protocol = 0;
		downlink_check(packet_sock, &framed_address, local_short_id, sdu, length,
			       4 + compressed);
		uplink_check(-1, sdu, length, 93 + compressed, true);
		struct zsock_pollfd pollfd = {.fd = udp_sock, .events = ZSOCK_POLLIN};

		zassert_equal(zsock_poll(&pollfd, 1, 1000), 1,
			      "CVG SDU did not reach the IPv6 socket");
		zassert_equal(zsock_recv(udp_sock, received, sizeof(received), 0),
			      sizeof(received));
		zassert_mem_equal(received, ipv6 + 48, sizeof(received));
	}
	zassert_ok(zsock_close(udp_sock));
	struct net_pkt *oversized = net_pkt_alloc_with_buffer(
		iface, DECT_L2_SDU_MAX + 1, AF_PACKET, 0, K_NO_WAIT);
	const struct device *dev = net_if_get_device(iface);
	const struct dect_nr_hal_api *api = dev->api;
	uint8_t extra = 0;

	zassert_not_null(oversized);
	zassert_ok(net_pkt_write(oversized, ipv6, sizeof(ipv6)));
	for (size_t i = sizeof(ipv6); i <= DECT_L2_SDU_MAX; i++) {
		zassert_ok(net_pkt_write(oversized, &extra, 1));
	}
	zassert_equal(api->send(dev, oversized), -EMSGSIZE,
		      "Driver accepted a DLC SDU larger than MTU plus CVG header");
	net_pkt_unref(oversized);

	static const uint8_t request[] = {0x02, 0x80, 0x04, 0, 0, 0};
	struct test_modem_tx response;

	test_modem_capture_start();
	uplink_check(-1, request, sizeof(request), 95, false);
	tx_get(&response, 0);
	size_t routing_length = 9;
	const uint8_t *cdd = response.data + 5 + 2 + routing_length;
	uint16_t ep;
	const uint8_t *content;
	size_t content_length;

	zassert_equal(response.data[3], 0x41);
	zassert_equal(response.data[5] & 0xfc, routing_length ? 0x20 : 0x30,
		      "CDD Response must retain the selected DLC service-1 framing");
	zassert_ok(dect_net_l2_cvg_decode_sdu(cdd, response.data[4] - 2 - routing_length, &ep,
					      &content, &content_length));
	zassert_equal(ep, DECT_CVG_EP_CDD_RESP);
	zassert_equal(content[0], 0, "CDD Content type/reserved");
	zassert_true(sys_get_be32(content + 1) != 0, "CDD response omitted sink Long RD ID");
	zassert_equal(content[6], 1, "CDD response data-item count");
	zassert_equal(sys_get_be16(content + 7), DECT_CVG_EP_IPV6_HC);
	zassert_equal(content_length, 10 + content[9], "CDD profile data-item length");
	zassert_true(content[9] > 4, "CDD response omitted the IPv6 profile");
	peer_poll();
	test_modem_capture_stop();
}
#endif

ZTEST(fullstack, test_raw_text_stays_at_packet_sockets)
{
	static const char text[] = "leaf_to_root_001";
	struct sockaddr_ll address = {
		.sll_family = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
		.sll_ifindex = net_if_get_by_iface(iface),
	};
	int sock = zsock_socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	struct net_pkt *pkt = net_pkt_rx_alloc_with_buffer(
		iface, sizeof(text), AF_UNSPEC, 0, K_NO_WAIT);
	struct zsock_pollfd pollfd = {.fd = sock, .events = ZSOCK_POLLIN};
	char received[sizeof(text)];

	zassert_true(sock >= 0);
	zassert_not_null(pkt);
	zassert_ok(zsock_bind(sock, (struct sockaddr *)&address, sizeof(address)));
	zassert_ok(net_pkt_write(pkt, text, sizeof(text)));
	net_pkt_cursor_init(pkt);
	enum net_verdict verdict = net_if_l2(iface)->recv(iface, pkt);

	if (verdict != NET_OK) {
		net_pkt_unref(pkt);
	}
	zassert_equal(verdict, NET_OK, "Short text beginning with 0x6c reached IPv6");
	zassert_equal(zsock_poll(&pollfd, 1, 1000), 1);
	zassert_equal(zsock_recv(sock, received, sizeof(received), ZSOCK_MSG_DONTWAIT),
		      sizeof(text));
	zassert_mem_equal(received, text, sizeof(text));
	zassert_equal(zsock_poll(&pollfd, 1, 20), 0, "Raw SDU delivered twice");
	zassert_ok(zsock_close(sock));

	if (IS_ENABLED(CONFIG_NET_IPV4)) {
		uint8_t ipv4[sizeof(struct net_ipv4_hdr)] = {0x45};

		sys_put_be16(sizeof(ipv4), ipv4 + 2);
		pkt = net_pkt_rx_alloc_with_buffer(
			iface, sizeof(ipv4), AF_UNSPEC, 0, K_NO_WAIT);
		zassert_not_null(pkt);
		zassert_ok(net_pkt_write(pkt, ipv4, sizeof(ipv4)));
		net_pkt_cursor_init(pkt);
		verdict = net_if_l2(iface)->recv(iface, pkt);
		if (verdict != NET_OK) {
			net_pkt_unref(pkt);
		}
		zassert_equal(verdict, NET_CONTINUE, "Existing IPv4 passthrough was lost");
	}
}

static void local_ipv6_targets_check(void)
{
	static const char *const addresses[] = {
		"fe80::1:0:1",
#if defined(CONFIG_NET_L2_DECT_ULA)
		"fdde:ad00::1:0:1",
#endif
	};
	struct sockaddr_ll address = {
		.sll_family = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
		.sll_ifindex = net_if_get_by_iface(iface),
	};
	int sock = zsock_socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	struct zsock_pollfd pollfd = {.fd = sock, .events = ZSOCK_POLLIN};

	zassert_true(sock >= 0);
	zassert_ok(zsock_bind(sock, (struct sockaddr *)&address, sizeof(address)));
	for (size_t i = 0; i < ARRAY_SIZE(addresses); i++) {
		uint8_t ipv6[DECT_MTU] = {0x60};

		sys_put_be16(sizeof(ipv6) - 40, ipv6 + 4);
		ipv6[6] = NET_IPV6_NEXTHDR_NONE;
		ipv6[7] = 64;
		zassert_ok(net_addr_pton(AF_INET6, "fe80::1:0:2", ipv6 + 8));
		zassert_ok(net_addr_pton(AF_INET6, addresses[i], ipv6 + 24));
		zassert_not_null(net_if_ipv6_addr_lookup_by_iface_raw(iface, ipv6 + 24));
		for (int attempt = 0; attempt < 16; attempt++) {
			/* Preserve the local RD ID while changing the parent portion of the IID. */
			sys_put_be32(attempt ? 3 : 1, ipv6 + 32);
			struct net_pkt *pkt = net_pkt_alloc_with_buffer(
				iface, sizeof(ipv6), AF_INET6, 0, K_NO_WAIT);

			zassert_not_null(pkt, "Local-address rejection leaked packets/buffers");
			zassert_ok(net_pkt_write(pkt, ipv6, sizeof(ipv6)));
			net_pkt_cursor_init(pkt);
			int ret = net_if_l2(iface)->send(iface, pkt);

			if (ret < 0) {
				zassert_equal(net_pkt_family(pkt), AF_INET6,
					      "Rejected packet was already CVG-framed");
				net_pkt_unref(pkt);
			}
			if (attempt) {
				zassert_equal(ret, -EHOSTUNREACH,
					      "Invalid local IPv6 destination re-entered MAC RX");
			} else {
				uint8_t received[sizeof(ipv6)];

				zassert_true(ret >= 0, "Assigned local IPv6 destination rejected");
				zassert_equal(zsock_poll(&pollfd, 1, 1000), 1);
				zassert_equal(zsock_recv(sock, received, sizeof(received), 0),
					      sizeof(ipv6));
				zassert_mem_equal(received, ipv6, sizeof(ipv6));
			}
		}
	}
	zassert_equal(zsock_poll(&pollfd, 1, 20), 0, "Rejected IPv6 destination reached RX");
	zassert_ok(zsock_close(sock));
}

#if defined(CONFIG_DECT_L2_SHELL_LIB)
static char rx_shell_output[DECT_MTU + 3];
static int rx_shell_output_length;
K_SEM_DEFINE(rx_shell_printed, 0, 1);

static void rx_shell_print(const struct shell *shell, const char *fmt, ...)
{
	va_list args;

	ARG_UNUSED(shell);
	if (strncmp(fmt, "  ", 2)) {
		return;
	}
	va_start(args, fmt);
	rx_shell_output_length = vsnprintf(rx_shell_output, sizeof(rx_shell_output), fmt, args);
	va_end(args);
	k_sem_give(&rx_shell_printed);
}

static void rx_shell_maximum_check(void)
{
	static uint8_t payload[DECT_MTU];
	const struct dect_net_lib_shell_print_fns print_fns = {.print_fn = rx_shell_print};
	const struct shell *shell = shell_backend_dummy_get_ptr();

	memset(payload, 'A', sizeof(payload));
	payload[sizeof(payload) - 1] = 'Z';
	k_sem_reset(&rx_shell_printed);
	zassert_ok(dect_net_l2_shell_init(&print_fns));
	zassert_ok(shell_execute_cmd(shell, "dect rx start"));
	uplink_check(-1, payload, sizeof(payload), 96, true);
	zassert_ok(k_sem_take(&rx_shell_printed, K_SECONDS(3)));
	zassert_ok(shell_execute_cmd(shell, "dect rx stop"));
	zassert_equal(rx_shell_output_length, sizeof(payload) + 2);
	zassert_mem_equal(rx_shell_output + 2, payload, sizeof(payload));
	zassert_ok(dect_net_l2_shell_init(NULL));
}

#define DIAGNOSTIC_SHELL_LINE_SIZE 128
K_MSGQ_DEFINE(diagnostic_shell_lines, DIAGNOSTIC_SHELL_LINE_SIZE, 8, 4);

static void diagnostic_shell_print(const struct shell *shell, const char *fmt, ...)
{
	char line[DIAGNOSTIC_SHELL_LINE_SIZE];
	va_list args;
	int length;

	ARG_UNUSED(shell);
	va_start(args, fmt);
	length = vsnprintf(line, sizeof(line), fmt, args);
	va_end(args);
	if (strstr(line, "Last RX mcs") || strstr(line, "Last RX RSSI 2") ||
	    strstr(line, "Number of Association requests:") ||
	    strstr(line, "Number of received RACH PDCs:") ||
	    strstr(line, "Current RSSI scan result of cluster channel:")) {
		zassert_true(length >= 0 && length < sizeof(line));
		zassert_ok(k_msgq_put(&diagnostic_shell_lines, line, K_NO_WAIT));
	}
}

ZTEST(fullstack, test_diagnostic_shell_distinguishes_unavailable_from_zero)
{
	static const char *const expected[] = {
		"  Last RX mcs....................................unavailable",
		"  Last RX RSSI 2.................................-70",
		"  Last RX mcs....................................0",
		"  Last RX RSSI 2.................................unavailable",
		"  Number of Association requests:  0",
		"  Number of received RACH PDCs:    unavailable",
		"  Current RSSI scan result of cluster channel: unavailable",
	};
	const struct dect_net_lib_shell_print_fns print_fns = {.print_fn = diagnostic_shell_print};
	struct dect_neighbor_info_evt neighbor = {
		.status = DECT_STATUS_OK,
		.valid_fields = DECT_NEIGHBOR_INFO_VALID_RX_RSSI,
		.last_rx_signal_info.rssi_2 = -70,
	};
	struct dect_cluster_info_evt cluster = {
		.status = DECT_STATUS_OK,
		.valid_fields = DECT_CLUSTER_INFO_VALID_ASSOCIATIONS |
				DECT_CLUSTER_INFO_VALID_NEIGHBORS,
		.status_info.rssi_result.channel = 1682,
	};
	char lines[ARRAY_SIZE(expected)][DIAGNOSTIC_SHELL_LINE_SIZE];
	int count;

	k_msgq_purge(&diagnostic_shell_lines);
	zassert_ok(dect_net_l2_shell_init(&print_fns));
	dect_mgmt_neighbor_info_evt(iface, neighbor);
	neighbor.valid_fields = DECT_NEIGHBOR_INFO_VALID_RX_MCS;
	dect_mgmt_neighbor_info_evt(iface, neighbor);
	dect_mgmt_cluster_info_evt(iface, cluster);
	for (count = 0; count < ARRAY_SIZE(expected); count++) {
		if (k_msgq_get(&diagnostic_shell_lines, lines[count], K_SECONDS(3))) {
			break;
		}
	}
	zassert_ok(dect_net_l2_shell_init(NULL));
	zassert_equal(count, ARRAY_SIZE(expected), "Missing diagnostic shell output");
	for (int i = 0; i < count; i++) {
		zassert_equal(strcmp(lines[i], expected[i]), 0, "Unexpected line: %s", lines[i]);
	}
}
#endif

ZTEST(fullstack, test_00_boot_configure_before_connect)
{
	struct dect_settings settings;
	uint8_t modem_rx_mcs;
	static const uint16_t valid_child_limits[] = {1, 16};
	static const uint16_t invalid_child_limits[] = {0, 17};
	static const int8_t sensitivities[] = {-128, -95, 0, -100};
	static const uint8_t default_key[16] = {
		0x4a, 0x75, 0x73, 0x74, 0x41, 0x64, 0x65, 0x66,
		0x61, 0x75, 0x6c, 0x74, 0x21, 0x21, 0x21, 0x21,
	};

	for (int i = 0; i < 200 && !get_status().mdm_activated; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().mdm_activated, "Default boot activation did not complete");
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_true(settings.mesh.enabled, "Mesh setting should default on");
	zassert_equal(settings.performance_profile, DECT_SETTINGS_PROFILE_THROUGHPUT);
	zassert_equal(settings.cluster.beacon_period,
		      settings.device_type == DECT_DEVICE_TYPE_FT
			      ? DECT_CLUSTER_BEACON_PERIOD_1000MS
			      : DECT_CLUSTER_BEACON_PERIOD_500MS);
	zassert_equal(settings.cluster.rach_conf_resp_win_length,
		      settings.device_type == DECT_DEVICE_TYPE_PT ? 15 : 8);
	zassert_equal(settings.rach.fill_percentage, 100);
	zassert_equal(settings.rach.repetition, 1);
	zassert_equal(settings.rach.cw_min_sig,
		      settings.device_type == DECT_DEVICE_TYPE_PT ? 1 : 0);
	zassert_equal(settings.rach.cw_max_sig, 7);
	zassert_equal(dect_common_settings_ref_get()->common.startup_radio_mode,
		      NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY);

	zassert_equal(settings.sec_conf.mode, DECT_SECURITY_MODE_NONE);
	zassert_mem_equal(settings.sec_conf.integrity_key, default_key, sizeof(default_key));
	zassert_mem_equal(settings.sec_conf.cipher_key, default_key, sizeof(default_key));
	zassert_equal(settings.tx.max_power_dbm, 19);
	zassert_equal(settings.tx.max_mcs, 4);
	zassert_equal(settings.band_nbr, CONFIG_DECT_DEFAULT_BAND);
	zassert_equal(settings.rssi_scan.time_per_channel_ms, 200);
	zassert_equal(settings.cluster.max_beacon_tx_power_dbm, 10);
	zassert_equal(settings.cluster.max_cluster_power_dbm, 13);
	zassert_equal(settings.association.max_beacon_rx_failures, 10);
	zassert_equal(dect_common_settings_mac_cluster_beacon_tx_power_get(), 10);
	zassert_equal(dect_common_settings_mac_cluster_max_tx_power_get(), 13);
	zassert_ok(dect_phy_ctrl_modem_mcs_max_get(&modem_rx_mcs));
	zassert_equal(modem_rx_mcs, 4);
	zassert_false(get_status().cluster_running);
	zassert_true(get_status().mesh.supported);
	zassert_false(get_status().mesh.enabled);
	zassert_false(get_status().mesh.connection_requested);
	zassert_not_equal(get_status().fw_version_str[0], '\0');
	zassert_equal(atomic_get(&test_radio_operations), 0, "Mesh started without connect");

	settings.performance_profile = DECT_SETTINGS_PROFILE_POWER;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.performance_profile, DECT_SETTINGS_PROFILE_POWER);
	zassert_equal(settings.tx.max_mcs, 2);
	zassert_equal(settings.cluster.beacon_period, DECT_CLUSTER_BEACON_PERIOD_4000MS);
	zassert_equal(settings.rach.fill_percentage, 25);
	zassert_equal(settings.rach.repetition, 8);
	/* Standby is used only by a PT that serves no children. */
	zassert_equal(dect_common_settings_ref_get()->common.startup_radio_mode,
		      settings.device_type == DECT_DEVICE_TYPE_PT
			      ? NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY_WITH_STANDBY
			      : NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY);

	settings.performance_profile = DECT_SETTINGS_PROFILE_THROUGHPUT;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.performance_profile, DECT_SETTINGS_PROFILE_THROUGHPUT);
	zassert_equal(settings.tx.max_mcs, 4);
	/* The device of the test is an FT */
	zassert_equal(settings.cluster.beacon_period, DECT_CLUSTER_BEACON_PERIOD_1000MS);
	zassert_equal(settings.rach.fill_percentage, 100);
	zassert_equal(settings.rach.repetition, 1);
	zassert_equal(dect_common_settings_ref_get()->common.startup_radio_mode,
		      NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY);

	/* The throughput profile depends on the device type: the FT and the relay (PT-FT) use the
	 * RA window from subslot 2 with 22 slots and no random back-off. The response window is 8
	 * in the FT and 2 in the relay.
	 */
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.performance_profile = DECT_SETTINGS_PROFILE_THROUGHPUT;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE |
						 DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.performance_profile, DECT_SETTINGS_PROFILE_THROUGHPUT);
	zassert_equal(settings.cluster.beacon_period, DECT_CLUSTER_BEACON_PERIOD_1000MS);
	zassert_equal(settings.cluster.rach_conf_resp_win_length, 8);
	zassert_equal(settings.rach.start_subslot, 2);
	zassert_equal(settings.rach.length_slots, 22);
	zassert_equal(settings.rach.cw_min_sig, 0);

	settings.device_type = DECT_DEVICE_TYPE_FT | DECT_DEVICE_TYPE_PT;
	settings.performance_profile = DECT_SETTINGS_PROFILE_BALANCED;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE |
						 DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.rach.start_subslot, 12);
	zassert_equal(settings.rach.length_slots, 14);
	zassert_equal(settings.rach.max_transmission_length_slots, 8);
	zassert_equal(settings.rach.cw_min_sig, 1);
	zassert_equal(settings.rach.cw_max_sig, 7);
	zassert_false(settings.dlc.harq_disabled);
	/* Only the device type changes: the profile values follow it */
	settings.performance_profile = DECT_SETTINGS_PROFILE_THROUGHPUT;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.cluster.beacon_period, DECT_CLUSTER_BEACON_PERIOD_500MS);
	zassert_equal(settings.cluster.rach_conf_resp_win_length, 8);
	zassert_equal(settings.rach.start_subslot, 2);
	zassert_equal(settings.rach.length_slots, 22);
	zassert_equal(settings.rach.cw_min_sig, 0);

	settings.device_type = DECT_DEVICE_TYPE_PT;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.performance_profile, DECT_SETTINGS_PROFILE_THROUGHPUT);
	zassert_equal(settings.cluster.rach_conf_resp_win_length, 15);
	zassert_equal(settings.rach.cw_min_sig, 1);
	zassert_equal(settings.rach.start_subslot, 12);

	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.performance_profile = DECT_SETTINGS_PROFILE_BALANCED;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE |
						 DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	settings.rach.fill_percentage = 25;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_RACH_CONFIGURATION;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.performance_profile, DECT_SETTINGS_PROFILE_CUSTOM);
	zassert_equal(settings.rach.fill_percentage, 25);
	zassert_equal(settings.rach.repetition, 8);
	settings.rach.fill_percentage = 101;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_RACH_CONFIGURATION;
	zassert_not_equal(
		net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)), 0);
	zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
		      DECT_SETTINGS_WRITE_SCOPE_RACH_CONFIGURATION);
	settings.performance_profile = DECT_SETTINGS_PROFILE_BALANCED;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));

	for (int i = 0; i < ARRAY_SIZE(valid_child_limits); i++) {
		zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings,
				    sizeof(settings)));
		settings.cluster.max_num_neighbors = valid_child_limits[i];
		settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_CLUSTER;
		zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
				    sizeof(settings)));
		zassert_equal(dect_common_settings_mac_max_neighbors_get(), valid_child_limits[i]);
	}
	for (int i = 0; i < ARRAY_SIZE(invalid_child_limits); i++) {
		settings.cluster.max_num_neighbors = invalid_child_limits[i];
		settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_CLUSTER;
		zassert_not_equal(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
					   sizeof(settings)), 0);
		zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
			      DECT_SETTINGS_WRITE_SCOPE_CLUSTER);
		zassert_equal(dect_common_settings_mac_max_neighbors_get(), 16);
	}
	for (int i = 0; i < ARRAY_SIZE(sensitivities); i++) {
		zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings,
				    sizeof(settings)));
		settings.association.min_sensitivity_dbm = sensitivities[i];
		settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_ASSOCIATION;
		zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
				    sizeof(settings)));
		zassert_equal(dect_common_settings_mac_min_sensitivity_get(), sensitivities[i]);
	}
	settings.association.min_sensitivity_dbm = 1;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_ASSOCIATION;
	zassert_not_equal(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
				   sizeof(settings)), 0);
	zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
		      DECT_SETTINGS_WRITE_SCOPE_ASSOCIATION);
	zassert_equal(dect_common_settings_mac_min_sensitivity_get(), -100);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 305419896;
	settings.identities.transmitter_long_rd_id = 1;
	settings.band_nbr = 2;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_BAND_NBR | DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_equal(settings.cmd_params.write_scope_bitmap, 0x084c);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)),
		   "Boot -> dect sett equivalent must work without manual deactivation");
	zassert_equal(settings.cmd_params.failure_scope_bitmap_out, 0);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.device_type, DECT_DEVICE_TYPE_FT);
	zassert_equal(settings.identities.network_id, 305419896);
	zassert_equal(settings.identities.transmitter_long_rd_id, 1);
	zassert_equal(settings.band_nbr, 2);
	zassert_equal(settings.network_join.target_ft_long_rd_id, 0);
	zassert_true(get_status().mdm_activated);
	zassert_false(get_status().cluster_running);
	zassert_equal(atomic_get(&test_radio_operations), 0, "Settings write started Mesh");
#if !defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	/* Without associations the link-local address follows an identity write. */
	settings.identities.transmitter_long_rd_id = 7;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_IDENTITIES;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	iface_ipv6_addr_check("fe80::7:0:7", true);
	iface_ipv6_addr_check("fe80::1:0:1", false);
	settings.identities.transmitter_long_rd_id = 1;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	iface_ipv6_addr_check("fe80::1:0:1", true);
	iface_ipv6_addr_check("fe80::7:0:7", false);
#endif
	zassert_true(net_if_is_dormant(iface), "Interface must be dormant without associations");

	settings.tx.max_power_dbm = 7;
	settings.tx.max_mcs = 1;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_TX;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_equal(dect_common_settings_ref_get()->tx.mcs, 1);
	zassert_equal(dect_common_settings_mac_cluster_beacon_tx_power_get(), 7);
	zassert_equal(dect_common_settings_mac_cluster_max_tx_power_get(), 7);
	zassert_ok(dect_phy_ctrl_modem_mcs_max_get(&modem_rx_mcs));
	zassert_equal(modem_rx_mcs, 4, "Local TX limit must not change modem RX capability");
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.cluster.max_beacon_tx_power_dbm, 10);
	zassert_equal(settings.cluster.max_cluster_power_dbm, 13);

	settings.tx.max_power_dbm = 19;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_TX;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_equal(dect_common_settings_mac_cluster_beacon_tx_power_get(), 10);
	zassert_equal(dect_common_settings_mac_cluster_max_tx_power_get(), 13);

	settings.cluster.max_cluster_power_dbm = -20;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_CLUSTER;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_equal(dect_common_settings_mac_cluster_beacon_tx_power_get(), -20,
		      "Without a cluster power field, the beacon must convey the limit");
	zassert_equal(dect_common_settings_mac_cluster_max_tx_power_get(), -20);

	/* The frame checks of this suite use MCS 0 and -12 dBm */
	settings.tx.max_power_dbm = -12;
	settings.tx.max_mcs = 0;
	settings.cluster.max_beacon_tx_power_dbm = -12;
	settings.cluster.max_cluster_power_dbm = -12;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_TX | DECT_SETTINGS_WRITE_SCOPE_CLUSTER;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_equal(atomic_get(&test_radio_operations), 0, "Power write started Mesh");
	stopped();
}

ZTEST(fullstack, test_activation_errors_do_not_report_carrier)
{
	atomic_set(&activation_events, 0);
	test_configure_error = -EIO;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ACTIVATE, iface, NULL, 0));
	for (int i = 0; i < 100 && atomic_get(&activation_events) < 1; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_equal(atomic_get(&activation_events), 1);
	zassert_false(get_status().mdm_activated);
	zassert_false(net_if_is_carrier_ok(iface));
	test_configure_error = 0;
	test_activate_error = -EINVAL;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ACTIVATE, iface, NULL, 0));
	for (int i = 0; i < 100 && atomic_get(&activation_events) < 2; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_equal(atomic_get(&activation_events), 2);
	zassert_false(get_status().mdm_activated);
	zassert_false(net_if_is_carrier_ok(iface));
	test_activate_error = 0;
}

ZTEST(fullstack, test_idle_mac_settings_do_not_reactivate_radio)
{
	struct dect_settings settings;
	struct dect_settings original;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_ACTIVATE, iface, NULL, 0));
	for (int i = 0; i < 100 && !get_status().mdm_activated; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().mdm_activated);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original,
			    sizeof(original)));
	settings = original;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN |
		DECT_SETTINGS_WRITE_SCOPE_SECURITY_CONFIGURATION |
		DECT_SETTINGS_WRITE_SCOPE_BAND_NBR;
	settings.network_join.target_ft_long_rd_id = 123;
	settings.sec_conf.integrity_key[0] ^= 1;
	settings.sec_conf.cipher_key[0] ^= 1;
	atomic_val_t configure_calls = atomic_get(&test_configure_calls);
	atomic_val_t events = atomic_get(&activation_events);

	test_deactivate_error = -EIO;
	int ret = net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
			   sizeof(settings));

	test_deactivate_error = 0;
	zassert_ok(ret, "MAC settings must not attempt radio deactivation");
	zassert_equal(atomic_get(&test_configure_calls), configure_calls);
	zassert_equal(atomic_get(&activation_events), events);
	zassert_true(get_status().mdm_activated);
	zassert_true(net_if_is_carrier_ok(iface));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.network_join.target_ft_long_rd_id, 123);
	zassert_equal(settings.sec_conf.integrity_key[0], original.sec_conf.integrity_key[0] ^ 1);
	zassert_equal(settings.sec_conf.cipher_key[0], original.sec_conf.cipher_key[0] ^ 1);
	original.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN |
		DECT_SETTINGS_WRITE_SCOPE_SECURITY_CONFIGURATION;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &original, sizeof(original)));
	stopped();
}

ZTEST(fullstack, test_idle_radio_settings_errors_and_reconfigure)
{
	static const uint8_t invalid_bands[] = {0, 3, 32, 99};
	static const uint8_t supported_bands[] = {1, 2, 4, 9, 22};

	struct dect_settings settings;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_ACTIVATE, iface, NULL, 0));
	for (int i = 0; i < 100 && !get_status().mdm_activated; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().mdm_activated);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_BAND_NBR;
	atomic_val_t configure_calls = atomic_get(&test_configure_calls);

	for (int i = 0; i < ARRAY_SIZE(invalid_bands); i++) {
		settings.band_nbr = invalid_bands[i];
		zassert_equal(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
				      sizeof(settings)), -ENOTSUP, "Band %u accepted",
			      invalid_bands[i]);
		zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
			      DECT_SETTINGS_WRITE_SCOPE_BAND_NBR);
	}
	zassert_equal(atomic_get(&test_configure_calls), configure_calls,
		      "Invalid settings must not reconfigure the modem");
	zassert_true(get_status().mdm_activated);
	settings.band_nbr = 4;
	test_deactivate_error = -EIO;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)),
		      -EIO);
	zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
		      DECT_SETTINGS_WRITE_SCOPE_BAND_NBR);
	test_deactivate_error = 0;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.band_nbr, 2, "Failed deactivation must not change settings");
	zassert_true(get_status().mdm_activated);
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_BAND_NBR;
	settings.band_nbr = 4;
	test_configure_error = -EIO;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)),
		      -EIO);
	zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
		      DECT_SETTINGS_WRITE_SCOPE_BAND_NBR);
	zassert_false(get_status().mdm_activated);
	zassert_false(net_if_is_carrier_ok(iface));
	test_configure_error = 0;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.band_nbr, 4, "Validated band retained after activation failure");
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ACTIVATE, iface, NULL, 0));
	for (int i = 0; i < 100 && !get_status().mdm_activated; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().mdm_activated, "Explicit activation must recover");
	zassert_equal(test_configured_band_group, 1, "Band 4 must reach libmodem configure");
	for (int i = 0; i < ARRAY_SIZE(supported_bands); i++) {
		settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_BAND_NBR;
		settings.band_nbr = supported_bands[i];
		zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings,
				   sizeof(settings)), "Band %u rejected", supported_bands[i]);
		zassert_equal(test_configured_band_group, supported_bands[i] == 4 ? 1 : 0,
			      "Wrong modem band group for band %u", supported_bands[i]);
		zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings,
				   sizeof(settings)));
		zassert_equal(settings.band_nbr, supported_bands[i]);
		zassert_true(get_status().mdm_activated);
	}
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_BAND_NBR;
	settings.band_nbr = 2;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_equal(test_configured_band_group, 0, "Band 2 must reach libmodem configure");
	zassert_true(get_status().mdm_activated);
	zassert_false(get_status().cluster_running);
	stopped();
}

static void network_create_binary_packets_and_disconnect(bool mesh)
{
	struct dect_settings settings;
	bool original_mesh;

	atomic_clear(&child_events);
	atomic_clear(&network_events);
	atomic_clear(&cluster_channel);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	original_mesh = settings.mesh.enabled;
	settings.mesh.enabled = mesh;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN | DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	if (!net_if_is_admin_up(iface)) {
		zassert_ok(net_if_up(iface));
	}
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NETWORK_CREATE, iface, NULL, 0));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NETWORK_CREATE, iface, NULL, 0));
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running, "Automatic FT root did not start");
	zassert_true(get_status().mdm_activated);
	struct dect_status_info root = get_status();

	zassert_true(root.mesh.supported);
	zassert_true(root.mesh.connection_requested);
	zassert_true(root.mesh.enabled);
	zassert_true(root.mesh.automatic);
	zassert_equal(root.mesh.route_info_enabled, mesh);
	zassert_true(root.mesh.cluster_owned);
	zassert_true(root.mesh.reachable);
	zassert_equal(root.mesh.sink_long_rd_id, 1);
	zassert_equal(root.mesh.route_cost, 0);
	zassert_equal(root.mesh.recovery, DECT_MESH_RECOVERY_IDLE);
	struct test_modem_tx beacon;

	test_modem_capture_start();
	tx_get(&beacon, 1);
	if (mesh) {
		beacon_check(&beacon, 1, 0);
	}
	zassert_equal(route_info_ie_present(&beacon), mesh,
		      "Root Route Info advertisement did not follow the Mesh setting");
	test_modem_capture_stop();
	for (int i = 0; i < 100 && !atomic_get(&cluster_channel); i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_equal(atomic_get(&cluster_channel), root.cluster_channel);
	/* L2 owns the dormant state: a root FT without children has no link to serve. */
	zassert_true(net_if_is_dormant(iface), "Root FT without children must stay dormant");
#if !defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	/* A root FT is the sink: its addressing is ready before the first child. L2 installs it
	 * before it notifies the cluster.
	 */
	iface_ipv6_addr_check("fe80::1:0:1", true);
#if defined(CONFIG_NET_L2_DECT_ULA) && defined(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)
	iface_ipv6_addr_check("fdde:ad00::1:0:1", true);
#endif
#endif
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_IDENTITIES;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)),
		      -EBUSY);
	settings.mesh.enabled = !mesh;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_MESH;
	int ret = net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings));

	zassert_equal(ret, -EBUSY, "Mesh setting must not change while managed Mesh is running: %d",
		      ret);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.mesh.enabled, mesh,
		      "Rejected write changed the persisted Mesh setting");
	struct test_modem_tx response;

	test_modem_capture_start();
	test_modem_receive(association_request_get(), sizeof(association_request), 22);
	tx_get(&response, 2);
	zassert_equal(response.carrier, root.cluster_channel,
		      "Status/event channel must match the modem operation");
	const uint8_t *phy = (const uint8_t *)&response.phy;
	uint16_t local_short_id = sys_get_be16(phy + 2);
	static const uint8_t expected_response[] = {
		0x02, 0x10, 0x00, 0, 0, 0, 2, 0, 0, 0, 1, 0x4b, 1, 0x9c,
	};

	zassert_not_equal(local_short_id, 0);
	zassert_not_equal(local_short_id, UINT16_MAX);
	phy_check(&response, local_short_id, 1, false, 0);
	zassert_mem_equal(response.data, expected_response, sizeof(expected_response),
			  "Association response headers/acknowledged flow");
	association_response_tail_check(&response, false);
	test_modem_capture_stop();
	for (int i = 0; i < 300 && get_status().child_count != 1; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_equal(get_status().child_count, 1, "Over-the-air association was not admitted");
	zassert_equal(atomic_get(&child_events), 1);
	zassert_true(atomic_get(&network_events) >= 1);
	zassert_false(net_if_is_dormant(iface), "First child must bring the interface up");

	int sock = zsock_socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	struct sockaddr_ll address = {
		.sll_family = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
		.sll_ifindex = net_if_get_by_iface(iface),
		.sll_halen = 4,
	};

	zassert_true(sock >= 0);
	sys_put_be32(2, address.sll_addr);
	uint8_t payload[300];

	for (size_t i = 0; i < sizeof(payload); i++) {
		payload[i] = (uint8_t)(i * 37);
	}
	downlink_check(sock, &address, local_short_id, test_binary, sizeof(test_binary), 0);
	size_t complete_payload = 102;

	downlink_check(sock, &address, local_short_id, payload, complete_payload, 1);
	downlink_check(sock, &address, local_short_id, payload, complete_payload + 1, 2);
	downlink_check(sock, &address, local_short_id, payload, sizeof(payload), 3);
#if defined(CONFIG_NET_L2_DECT_CVG)
	cvg_check(sock, &address, local_short_id);
#endif
	zassert_ok(zsock_close(sock));
	sock = zsock_socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	zassert_true(sock >= 0);
	sys_put_be32(1, address.sll_addr);
	zassert_ok(zsock_bind(sock, (struct sockaddr *)&address, sizeof(address)));
	uplink_check(sock, test_binary, sizeof(test_binary), 91, false);
	uplink_check(sock, payload, sizeof(payload), 92, true);
	zassert_ok(zsock_close(sock));
#if defined(CONFIG_DECT_L2_SHELL_LIB)
	rx_shell_maximum_check();
#endif
	local_ipv6_targets_check();

	notifications_start();
	zassert_ok(conn_mgr_if_disconnect(iface));
	for (int i = 0; i < 50 && get_status().child_count; i++) {
		peer_poll_from(2, 1, 22, true);
		k_sleep(K_MSEC(100));
	}
	association_notification_check(
		2, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_RELEASED,
		DECT_RELEASE_CAUSE_CONNECTION_TERMINATION);
	for (int i = 0; i < 300 && get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_false(get_status().cluster_running,
		      "Owned cluster stopped before child release completed");
	cluster_notification_check(false, root.cluster_channel);
	network_notification_check(DECT_NETWORK_STATUS_REMOVED);
	atomic_set(&record_notifications, 0);
	zassert_true(net_if_is_dormant(iface), "Last association release must set dormant");
#if !defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	iface_ipv6_addr_check("fe80::1:0:1", true);
#endif

	stopped();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NETWORK_REMOVE, iface, NULL, 0));
	k_sleep(K_MSEC(300));
	zassert_false(get_status().cluster_running);
	zassert_false(get_status().mdm_activated);
	zassert_equal(atomic_get(&child_events), 2);
	settings.mesh.enabled = original_mesh;
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
}

ZTEST(fullstack, test_network_create_binary_packets_and_disconnect)
{
	network_create_binary_packets_and_disconnect(true);
}

ZTEST(fullstack, test_pt_connect_status_and_disconnect)
{
	struct dect_settings settings;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	settings.device_type = DECT_DEVICE_TYPE_PT;
	settings.identities.transmitter_long_rd_id = 2;
	settings.network_join.target_ft_long_rd_id = 1;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	atomic_val_t operations = atomic_get(&test_radio_operations);

	zassert_ok(conn_mgr_if_connect(iface));
	uint32_t completed = 0;
	uint16_t first_channel = 0;
	uint16_t last_channel = 0;

	for (int i = 0; i < 120 && completed < 2; i++) {
		k_sleep(K_MSEC(100));
		int64_t start = k_uptime_get();
		struct dect_status_info status = get_status();

		zassert_true(k_uptime_get() - start < 50, "Status blocked during discovery");
		zassert_true(status.mdm_activated);
		zassert_false(status.cluster_running);
		if (!status.mesh.enabled) {
			continue;
		}
		zassert_true(status.mesh.supported);
		zassert_true(status.mesh.connection_requested);
		zassert_true(status.mesh.automatic);
		zassert_true(status.mesh.auto_band);
		zassert_false(status.mesh.reachable);
		zassert_false(status.mesh.cluster_owned);
		zassert_equal(status.mesh.target_parent_long_rd_id, 1);
		zassert_equal(status.mesh.route_cost, UINT8_MAX);
		zassert_equal(status.parent_count, 0);
		zassert_equal(status.mesh.scan_status, 0);
		if (status.mesh.scans_scheduled) {
			zassert_true(status.mesh.scan_channel >= 1680 &&
				     status.mesh.scan_channel <= 1700);
			zassert_equal(status.mesh.scan_duration_ms, 4020);
			if (!first_channel) {
				first_channel = status.mesh.scan_channel;
			}
			last_channel = status.mesh.scan_channel;
		}
		completed = status.mesh.scans_completed;
	}
	zassert_true(completed >= 2, "No-parent discovery did not complete two scans");
	zassert_not_equal(first_channel, last_channel, "Discovery did not advance channel");
	struct nrf_modem_dect_phy_rx_params rx;

	test_modem_rx_get(&rx);
	zassert_true(rx.carrier > first_channel,
		     "Later discovery channel did not reach libmodem");
	zassert_equal(rx.network_id, settings.identities.network_id);
	zassert_equal(rx.mode, NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS);
	zassert_equal(rx.duration, 4020 * 69120);
	zassert_true(rx.filter.is_short_network_id_used);
	zassert_equal(rx.filter.short_network_id, settings.identities.network_id & 0xff);
	zassert_true(atomic_get(&test_radio_operations) > operations);
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	zassert_false(get_status().mesh.enabled);
	zassert_false(get_status().mesh.connection_requested);
	zassert_false(get_status().mesh.scan_pending);
	operations = atomic_get(&test_radio_operations);
	k_sleep(K_MSEC(700));
	zassert_equal(atomic_get(&test_radio_operations), operations);
}

ZTEST(fullstack, test_pt_ft_strict_parent_manager_and_settings)
{
	struct dect_settings settings;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	settings.device_type = DECT_DEVICE_TYPE_PT | DECT_DEVICE_TYPE_FT;
	settings.network_join.target_ft_long_rd_id = 77;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	struct dect_settings readback;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &readback, sizeof(readback)));
	zassert_equal(readback.device_type, settings.device_type);
	zassert_equal(readback.network_join.target_ft_long_rd_id, 77);
	atomic_val_t operations = atomic_get(&test_radio_operations);

	zassert_ok(conn_mgr_if_connect(iface));
	k_sleep(K_MSEC(700));
	zassert_true(get_status().mdm_activated);
	zassert_true(atomic_get(&test_radio_operations) > operations,
		     "Connect did not initiate parent discovery at the modem boundary");
	zassert_false(get_status().cluster_running,
		      "A relay must acquire a parent before starting child service");
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	operations = atomic_get(&test_radio_operations);
	k_sleep(K_MSEC(700));
	zassert_equal(atomic_get(&test_radio_operations), operations,
		      "Persistent management restarted explicitly stopped Mesh");
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.network_join.target_ft_long_rd_id = 0;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
}

static void *setup(void)
{
	iface = net_if_get_first_by_type(&NET_L2_GET_NAME(DECT));
	zassert_not_null(iface);
	zassert_true(net_if_flag_is_set(iface, NET_IF_IPV6_NO_ND));
	zassert_true(net_if_flag_is_set(iface, NET_IF_IPV6_NO_MLD));
	net_mgmt_init_event_callback(&events, event_received,
				     NET_EVENT_DECT_ACTIVATE_DONE |
					     NET_EVENT_DECT_ASSOCIATION_CHANGED |
					     NET_EVENT_DECT_NETWORK_STATUS |
					     NET_EVENT_DECT_NEIGHBOR_LIST |
					     NET_EVENT_DECT_CLUSTER_CREATED_RESULT |
					     NET_EVENT_DECT_CLUSTER_STOPPED_RESULT |
					     NET_EVENT_DECT_SCAN_RESULT | NET_EVENT_DECT_SCAN_DONE |
					     NET_EVENT_DECT_RSSI_SCAN_RESULT |
					     NET_EVENT_DECT_RSSI_SCAN_DONE |
					     NET_EVENT_DECT_NEIGHBOR_INFO |
					     NET_EVENT_DECT_CLUSTER_INFO);
	net_mgmt_add_event_callback(&events);
	test_modem_boot();
	return NULL;
}

ZTEST(fullstack, test_settings_scoped_merge_and_rejection)
{
	struct dect_settings settings;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_equal(settings.identities.network_id, 0x12345678);
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	settings.network_join.target_ft_long_rd_id = 123;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	struct dect_settings actual;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &actual, sizeof(actual)));
	zassert_equal(actual.network_join.target_ft_long_rd_id, 123);
	zassert_equal(actual.identities.network_id, 0x12345678);
	settings.cmd_params.write_scope_bitmap = DECT_SETTINGS_WRITE_SCOPE_SECURITY_CONFIGURATION;
	settings.sec_conf.mode = DECT_SECURITY_MODE_1;
	zassert_not_equal(
		net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)), 0);
	zassert_equal(settings.cmd_params.failure_scope_bitmap_out,
		      DECT_SETTINGS_WRITE_SCOPE_SECURITY_CONFIGURATION);
}

/* Without Mesh, the parent models a modem-MAC FT: no Route Info IE and no Mesh support. */
static void parent_discovery(bool mesh)
{
	struct dect_settings settings;
	struct dect_settings original;
	struct test_modem_tx beacon;
	struct test_modem_tx association;
	uint8_t response_pdu[sizeof(association_response)];

	stopped();
	mesh_feasibility_reset();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original,
			    sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = mesh;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running, "FT did not start its cluster");
	zassert_equal(get_status().mesh.route_info_enabled, mesh);
	tx_get(&beacon, 1);
	if (mesh) {
		beacon_check(&beacon, 1, 0);
	}
	zassert_equal(route_info_ie_present(&beacon), mesh,
		      "FT Route Info advertisement did not follow the Mesh setting");
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	peer_ft_beacon_set(&beacon);
	beacon_period_default_set(&beacon);

	settings.device_type = DECT_DEVICE_TYPE_PT;
	settings.identities.transmitter_long_rd_id = 2;
	settings.network_join.target_ft_long_rd_id = 1;
	settings.cluster.beacon_period = original.cluster.beacon_period;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	k_sleep(K_MSEC(3500));
	beacon.handle = 0;
	zassert_ok(test_modem_receive_frame(&beacon, K_SECONDS(3)));
	tx_get(&association, 2);
	association_request_check(&association, &beacon, false);
	struct dect_status_info status = get_status();

	zassert_equal(status.mesh.route_info_enabled, mesh);
	zassert_equal(status.mesh.attempting_parent_long_rd_id, 1,
		      "PT did not select the advertising FT as its parent");
	zassert_equal(status.mesh.sink_long_rd_id, 1);
	memcpy(response_pdu, association_response, sizeof(response_pdu));
	if (!mesh) {
		response_pdu[ASSOCIATION_RESPONSE_CAPABILITY_OFFSET] &= ~0x02;
	}
	struct test_modem_tx response = peer_unicast(
		&association, sys_get_be16((const uint8_t *)&beacon.phy + 2),
		response_pdu, sizeof(response_pdu));

	zassert_ok(test_modem_receive_frame(&response, K_SECONDS(3)));
	for (int i = 0; i < 200 &&
	     (!get_status().parent_count || !get_status().mesh.reachable); i++) {
		k_sleep(K_MSEC(10));
	}
	status = get_status();
	zassert_equal(status.parent_count, 1, "Mesh-enabled PT did not complete association");
	zassert_equal(status.parent_associations[0].long_rd_id, 1);
	zassert_true(status.mesh.reachable, "PT association did not establish its Mesh route");
	zassert_equal(status.mesh.route_cost, 1);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SHELL)
	const struct shell *shell = shell_backend_dummy_get_ptr();
	static const char *const commands[] = {
		"dect mac beacon_scan -h", "dect mac beacon_start -h",
		"dect mac associate -h", "dect mac dissociate -h",
		"dect mac rach_tx -h", "dect mac ul_tx -h",
		"dect mac tx_raw -h", "dect mac route_tx -h",
	};

	zassert_true(status.mesh.connection_requested);
	for (int i = 0; i < ARRAY_SIZE(commands); i++) {
		size_t output_size;

		shell_backend_dummy_clear_output(shell);
		zassert_equal(shell_execute_cmd(shell, commands[i]), SHELL_CMD_HELP_PRINTED,
			      "%s", commands[i]);
		const char *output = shell_backend_dummy_get_output(shell, &output_size);

		zassert_not_null(strstr(output, "Usage"), "%s help was unavailable",
				 commands[i]);
	}
	test_modem_capture_start();
	zassert_ok(shell_execute_cmd(shell,
		"dect mac tx_raw -t 1 -d \"02 00 00 00 00 00 01 00 00 00 02 c2\""));
	struct test_modem_tx raw;
	static const uint8_t raw_pdu[] = {
		0x02, 0x00, 0x00, 0, 0, 0, 1, 0, 0, 0, 2, 0xc2,
	};

	for (int i = 0; i < 10; i++) {
		tx_get(&raw, 2);
		if (raw.length >= sizeof(raw_pdu) &&
		    !memcmp(raw.data, raw_pdu, sizeof(raw_pdu))) {
			break;
		}
	}
	zassert_true(raw.length >= sizeof(raw_pdu));
	zassert_mem_equal(raw.data, raw_pdu, sizeof(raw_pdu),
			  "Managed raw PDU did not reach the modem unchanged");
	zassert_equal(raw.carrier, beacon.carrier);
	zassert_true(get_status().mesh.connection_requested);
	zassert_equal(get_status().parent_count, 1);
#endif
#if defined(CONFIG_NET_L2_DECT_CVG)
	struct test_modem_tx cdd_request;
	static const uint8_t request_header[] = {0x02, 0x80, 0x04};
	bool direct = !mesh || !IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER);
	size_t request_offset = 8;

	/* ETSI TS 103 636-5 V2.2.1, Annex C.2.2.1: the request addresses the parent. A parent
	 * with Mesh support gets it with a routing header (clause 5.2.8.4.1: Dest_Add 000,
	 * routing type 101, hop count 1, hop limit 16), and one without it gets none. Without
	 * CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER there is no header either.
	 */
	parent_data_tx_get(&cdd_request, &beacon);
	if (direct) {
		zassert_equal(cdd_request.data[6] & 0xfc, 0x30);
	} else {
		static const uint8_t request_route[] = {
			0x00, 0x85, 0, 0, 0, 2, 0, 0, 0, 1, 1, 16,
		};

		zassert_equal(cdd_request.data[6] & 0xfc, 0x20,
			      "A Mesh parent must get the CDD Request with a routing header");
		zassert_mem_equal(cdd_request.data + request_offset, request_route,
				  sizeof(request_route));
		request_offset += route_header_len(cdd_request.data + request_offset);
	}
	zassert_mem_equal(cdd_request.data + request_offset, request_header, sizeof(request_header),
			  "CDD Request did not traverse the PHY MAC");
	zassert_equal(cdd_request.data[request_offset + DECT_CVG_PDU_DATA_EP_HDR_LEN], 0,
		      "CDD Request asks for complete configuration content");
	struct dect_cdd_ipv6_profile profile = {
		.asn = 1,
		.gua = {
			.present = true,
			.context_id = CONFIG_NET_L2_DECT_CDD_CTX_GUA,
			.context_usage = true,
		},
		.link_local = {
			.present = true,
			.context_id = CONFIG_NET_L2_DECT_CDD_CTX_LL,
			.context_usage = true,
		},
		.sink_long_rd_present = true,
		.sink_long_rd_id = 1,
	};
	uint8_t pdu[115] = {
		0x02, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1,
		0x41, 0, 0, 0, 0x9d, 0, 0, 0, 2, 1, 16, 96,
	};
	size_t response_offset = direct ? 15 : 23;

	if (direct) {
		pdu[13] = 0x30;
		pdu[14] = 96;
	}
	zassert_ok(net_addr_pton(AF_INET6, "fe80::", &profile.link_local.prefix));
	zassert_ok(net_addr_pton(AF_INET6, "2001:db8:1234:5678::", &profile.gua.prefix));
	int cdd_length = dect_net_l2_cdd_build_response_sdu_from_profile(
		&profile, pdu + response_offset, sizeof(pdu) - response_offset);

	zassert_true(cdd_length > 0);
	pdu[12] = response_offset - 13 + cdd_length;
	struct test_modem_tx cdd_response = peer_unicast(
		&cdd_request, sys_get_be16((const uint8_t *)&beacon.phy + 2),
		pdu, response_offset + cdd_length);
	struct dect_phy_header_type2_format0_t header;

	memcpy(&header, &cdd_response.phy, sizeof(header));
	header.format = DECT_PHY_HEADER_FORMAT_000;
	header.df_new_data_indication_toggle = 1;
	memset(&header.feedback, 0, sizeof(header.feedback));
	header.feedback.format1.format = 1;
	header.feedback.format1.transmission_feedback0 = 1;
	header.feedback.format1.harq_process_number0 =
		((const uint8_t *)&cdd_request.phy)[7] & 7;
	memcpy(&cdd_response.phy, &header, sizeof(header));
	zassert_ok(test_modem_receive_frame(&cdd_response, K_SECONDS(3)));
	for (int i = 0; i < 100 && !get_status().cvg.hc_ready; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cvg.hc_ready, "CDD Response did not enable header compression");
	zassert_false(get_status().cvg.cdd_fallback);
	zassert_true(get_status().cvg.cdd_6lo_ll.present);
	if (IS_ENABLED(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)) {
		struct in6_addr global;
		struct net_if *owner = iface;

		zassert_ok(net_addr_pton(AF_INET6, "2001:db8:1234:5678:0:1:0:2", &global));
		zassert_not_null(net_if_ipv6_addr_lookup(&global, &owner),
				 "Backend CDD profile did not install the sink-scoped address");
	}
#endif
	int sock = zsock_socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	struct sockaddr_ll address = {
		.sll_family = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
		.sll_ifindex = net_if_get_by_iface(iface),
		.sll_halen = 4,
	};
	struct test_modem_tx uplink;
	/* Routing header to the backend: no QoS or delay,
	 * only the source RD ID present, own RD 2
	 */
	static const uint8_t route_header[] = {0x00, 0x10, 0, 0, 0, 2};
#if defined(CONFIG_NET_L2_DECT_CVG)
	/* The CVG Data EP header precedes the payload */
	const size_t cvg_header = DECT_CVG_PDU_DATA_EP_HDR_LEN;
#else
	const size_t cvg_header = 0;
#endif

	zassert_true(sock >= 0);
	/* A parent without Mesh support gets data without a routing header. First address the
	 * backend, which is routed to the sink through the parent in the Mesh case.
	 */
	sys_put_be32(DECT_PHY_MAC_ROUTE_BACKEND_ID, address.sll_addr);
	packet_send(sock, &address, test_binary, sizeof(test_binary));
#if defined(CONFIG_NET_L2_DECT_CVG)
	parent_data_tx_get(&uplink, &beacon);
#else
	/* The local RD is PT long RD ID 2 here, so a child poll would duplicate its identity. */
	tx_wait(&uplink, 0, false);
#endif
	zassert_equal(uplink.carrier, beacon.carrier);
	zassert_equal(uplink.network_id, beacon.network_id);
	zassert_equal(sys_get_be16((const uint8_t *)&uplink.phy + 5),
		      sys_get_be16((const uint8_t *)&beacon.phy + 2));
	zassert_equal(uplink.data[3], 0x81, "Data flow IE with 16-bit length");
	if (!mesh) {
		zassert_equal(sys_get_be16(uplink.data + 4), 2 + cvg_header + sizeof(test_binary));
		zassert_equal(uplink.data[6] & 0xfc, 0x30,
			      "A parent without Mesh support must get no routing header");
		zassert_mem_equal(uplink.data + 8 + cvg_header, test_binary, sizeof(test_binary));
	} else {
		zassert_equal(sys_get_be16(uplink.data + 4),
			      2 + sizeof(route_header) + cvg_header + sizeof(test_binary));
		zassert_equal(uplink.data[6] & 0xfc, 0x20,
			      "Complete routed DLC service type 1 SDU");
		zassert_mem_equal(uplink.data + 8, route_header, sizeof(route_header));
		zassert_mem_equal(uplink.data + 8 + sizeof(route_header) + cvg_header, test_binary,
				  sizeof(test_binary));

		/* Data addressed to a Mesh parent itself gets a routing header: Dest_Add 000,
		 * routing type 101, hop count 1 and hop limit 16 (TS 103 636-5 V2.2.1,
		 * clause 5.2.8.4.1). It needs only a usable link, not a usable route to the
		 * sink.
		 */
		static const uint8_t parent_route[] = {
			0x00, 0x85, 0, 0, 0, 2, 0, 0, 0, 1, 1, 16,
		};

		/* Without HARQ, the next uplink waits for a beacon that this test does not send */
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
			uplink_ack(&uplink, &beacon);
			sys_put_be32(1, address.sll_addr);
			packet_send(sock, &address, test_binary, sizeof(test_binary));
#if defined(CONFIG_NET_L2_DECT_CVG)
			parent_data_tx_get(&uplink, &beacon);
#else
			tx_wait(&uplink, 0, false);
#endif
			if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER)) {
				zassert_equal(uplink.data[6] & 0xfc, 0x30,
					      "Data for the parent must be direct");
			} else {
				zassert_equal(uplink.data[6] & 0xfc, 0x20,
					      "Data for a Mesh parent must get a routing header");
				zassert_mem_equal(uplink.data + 8, parent_route,
						  sizeof(parent_route));
				zassert_equal(sys_get_be16(uplink.data + 4),
					      2 + sizeof(parent_route) + 1 + cvg_header +
					      sizeof(test_binary));
				zassert_mem_equal(uplink.data + 8 + sizeof(parent_route) + 1 +
						  cvg_header, test_binary, sizeof(test_binary));
			}
		}
	}
	zassert_ok(zsock_close(sock));
	if (!mesh) {
		const struct device *dev = net_if_get_device(iface);
		const struct dect_nr_hal_api *api = dev->api;
		struct net_pkt *pkt = net_pkt_alloc_with_buffer(
			iface, sizeof(test_binary), AF_PACKET, 0, K_NO_WAIT);
		uint8_t destination[4];

		zassert_not_null(pkt);
		zassert_ok(net_pkt_write(pkt, test_binary, sizeof(test_binary)));
		sys_put_be32(DECT_PHY_MAC_ROUTE_BACKEND_ID, destination);
		net_linkaddr_set(net_pkt_lladdr_dst(pkt), destination, sizeof(destination));
		dect_phy_mac_mesh_parent_lost(1);
		zassert_false(dect_phy_mac_mesh_parent_route_usable(1));
		int ret = api->send(dev, pkt);

		net_pkt_unref(pkt);
		zassert_equal(ret, -ENETUNREACH,
			      "Direct backend TX bypassed the unusable parent route");
	}
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	for (int i = 0; i < 300 && get_status().parent_count; i++) {
		k_sleep(K_MSEC(10));
	}
	status = get_status();
	zassert_equal(status.parent_count, 0,
		      "Mesh disconnect did not release its acquired parent");
#if defined(CONFIG_NET_L2_DECT_CVG)
	zassert_false(status.cvg.hc_ready, "Disconnect retained CDD readiness");
	zassert_false(status.cvg.cdd_fallback, "Disconnect retained CDD fallback");
	zassert_false(status.cvg.cdd_6lo_ll.present, "Disconnect retained the parent LL context");
#endif
	zassert_false(status.mesh.connection_requested,
		      "Mesh disconnect retained the connection request");
	zassert_false(status.mesh.enabled, "Mesh disconnect retained active management");
	radio_operations_drain();
	mesh_feasibility_reset();

	settings = original;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	int ret = net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings));

	status = get_status();
	zassert_ok(ret, "Settings restore failed %d (connect %d, mesh %d, parents %u, active %d)",
		   ret, status.mesh.connection_requested, status.mesh.enabled, status.parent_count,
		   status.mdm_activated);
}

ZTEST(fullstack, test_mesh_enabled_parent_discovery)
{
	parent_discovery(true);
}

/* ETSI TS 103 874-3 V1.2.1, clause 5.4.2: the IPv6 IID is the Sink Long RD ID followed by the
 * own Long RD ID, also when the parent is a relay and not the sink.
 */
ZTEST(fullstack, test_mesh_pt_below_relay_uses_sink_addresses)
{
	struct dect_settings settings;
	struct dect_settings original;
	struct test_modem_tx beacon;
	struct test_modem_tx association;
	struct dect_status_info status;
	uint8_t response[sizeof(association_response)];
	const struct net_linkaddr *lladdr;

	stopped();
	radio_operations_drain();
	mesh_feasibility_reset();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original,
			    sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = true;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running, "FT did not start its cluster");
	tx_get(&beacon, 1);
	beacon_check(&beacon, 1, 0);
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();

	/* Relay RD 2 advertises the route of sink RD 1. */
	sys_put_be32(2, beacon.data + 4);
	beacon.data[31] = 1;
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR) &&
	    beacon.data[33] == 0x5a) {
		sys_put_be32(2, beacon.data + 35);
		beacon.data[40] = 1;
	}
	sys_put_be16(22, (uint8_t *)&beacon.phy + 2);
	beacon_check(&beacon, 2, 1);
	beacon_period_default_set(&beacon);

	settings.cluster.beacon_period = original.cluster.beacon_period;
	settings.device_type = DECT_DEVICE_TYPE_PT;
	settings.identities.transmitter_long_rd_id = 3;
	settings.network_join.target_ft_long_rd_id = 2;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	k_sleep(K_MSEC(3500));
	beacon.handle = 0;
	zassert_ok(test_modem_receive_frame(&beacon, K_SECONDS(3)));
	tx_get(&association, 2);
	zassert_equal(sys_get_be32(association.data + 3), 2, "Request was not sent to the relay");
	zassert_equal(sys_get_be32(association.data + 7), 3);
	zassert_equal(association.data[11], 0x4a, "Association Request IE");
	status = get_status();
	zassert_equal(status.mesh.attempting_parent_long_rd_id, 2);
	zassert_equal(status.mesh.sink_long_rd_id, 1);
	memcpy(response, association_response, sizeof(response));
	sys_put_be32(3, response + 3);
	sys_put_be32(2, response + 7);
	struct test_modem_tx frame = peer_unicast(&association, 22, response, sizeof(response));

	zassert_ok(test_modem_receive_frame(&frame, K_SECONDS(3)));
	for (int i = 0; i < 200 &&
	     (!get_status().parent_count || !get_status().mesh.reachable); i++) {
		k_sleep(K_MSEC(10));
	}
	status = get_status();
	zassert_equal(status.parent_count, 1, "PT did not associate with the relay");
	zassert_equal(status.parent_associations[0].long_rd_id, 2);
	zassert_true(status.mesh.reachable);
	zassert_equal(status.mesh.route_cost, 2);
	zassert_equal(status.mesh.sink_long_rd_id, 1);
	lladdr = net_if_get_link_addr(iface);
	zassert_equal(lladdr->len, 8);
	zassert_equal(sys_get_be32(lladdr->addr), 1, "Link address must carry the sink");
	zassert_equal(sys_get_be32(lladdr->addr + 4), 3);
#if !defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	/* CDD profile addressing waits for the sink profile from the CDD response. */
	iface_ipv6_addr_check("fe80::1:0:3", true);
	iface_ipv6_addr_check("fe80::2:0:3", false);
	ipv6_addr_check(&status.parent_associations[0].local_ipv6_addr, "fe80::1:0:2");
#if defined(CONFIG_NET_L2_DECT_ULA) && defined(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)
	iface_ipv6_addr_check("fdde:ad00::1:0:3", true);
	iface_ipv6_addr_check("fdde:ad00::2:0:3", false);
#endif
#endif
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	for (int i = 0; i < 300 && get_status().parent_count; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_equal(get_status().parent_count, 0, "Disconnect did not release the relay parent");
	radio_operations_drain();
	mesh_feasibility_reset();

	settings = original;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
}

ZTEST(fullstack, test_pt_sends_unrouted_data_to_parent_without_mesh)
{
	parent_discovery(false);
}

ZTEST(fullstack, test_mesh_relay_join_and_parent_loss_recovery)
{
	struct dect_settings original;
	struct dect_settings settings;
	struct test_modem_tx parent;
	struct test_modem_tx tx;
	struct dect_status_info status;

	stopped();
	radio_operations_drain();
	mesh_feasibility_reset();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original, sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = true;
	settings.association.max_beacon_rx_failures = 2;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH | DECT_SETTINGS_WRITE_SCOPE_ASSOCIATION;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	notifications_start();
	atomic_val_t surveys = atomic_get(&test_rssi_operations);

	zassert_ok(conn_mgr_if_connect(iface));
	for (int i = 0; i < 3000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	status = get_status();
	zassert_true(status.cluster_running);
	zassert_true(status.mesh.reachable);
	zassert_equal(status.mesh.route_cost, 0);
	zassert_true(atomic_get(&test_rssi_operations) > surveys,
		     "Automatic FT creation skipped the PHY channel survey");
	test_modem_capture_start();
	tx_get(&parent, 1);
	beacon_check(&parent, 1, 0);
	tx_get(&tx, 1);
	beacon_check(&tx, 1, 0);
	zassert_equal(tx.carrier, status.cluster_channel);
	zassert_equal(tx.start_time - parent.start_time,
		      (uint64_t)dect_common_settings_mac_cluster_beacon_period_get() * 69120);
	/* The system frame number advances one step per 10 ms frame */
	zassert_equal((uint8_t)(tx.data[10] - parent.data[10]),
		      (uint8_t)(dect_common_settings_mac_cluster_beacon_period_get() / 10));
	cluster_notification_check(true, parent.carrier);
	network_notification_check(DECT_NETWORK_STATUS_CREATED);
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	radio_operations_drain();
	cluster_notification_check(false, 0);
	network_notification_check(DECT_NETWORK_STATUS_REMOVED);
	zassert_equal(k_msgq_num_used_get(&network_notifications), 0);

	/* The relay and its parent keep the short beacon period of the survey: a relay with a
	 * parent that surveys for longer than the DLC release window loses the parent.
	 */
	peer_ft_beacon_set(&parent);
	settings.device_type = DECT_DEVICE_TYPE_PT | DECT_DEVICE_TYPE_FT;
	settings.identities.transmitter_long_rd_id = 2;
	settings.network_join.target_ft_long_rd_id = 1;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	notifications_start();
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	k_sleep(K_MSEC(700));
	status = get_status();
	zassert_true(status.mesh.connection_requested);
	zassert_true(status.mesh.auto_band);
	zassert_false(status.cluster_running);
	zassert_equal(status.parent_count, 0);
	zassert_false(status.mesh.reachable);
	zassert_equal(k_msgq_num_used_get(&network_notifications), 0);
	struct nrf_modem_dect_phy_rx_params scan;

	test_modem_rx_get(&scan);
	zassert_equal(scan.mode, NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS);
	zassert_equal(scan.network_id, parent.network_id);
	zassert_equal(scan.duration, 4020 * 69120);
	zassert_equal(scan.carrier, status.mesh.scan_channel);
	zassert_true(scan.filter.is_short_network_id_used);
	zassert_equal(scan.filter.short_network_id, 0x78);
	struct test_modem_tx ineligible = parent;

	ineligible.handle = 0;
	ineligible.carrier = scan.carrier + 1;
	zassert_equal(test_modem_receive_frame(&ineligible, K_MSEC(20)), -ETIMEDOUT,
		      "Mock delivered a beacon on the wrong channel");
	ineligible.carrier = scan.carrier;
	ineligible.network_id++;
	zassert_equal(test_modem_receive_frame(&ineligible, K_MSEC(20)), -ETIMEDOUT,
		      "Mock ignored RX network scrambling");
	ineligible.network_id = parent.network_id;
	((uint8_t *)&ineligible.phy)[1] ^= 1;
	zassert_equal(test_modem_receive_frame(&ineligible, K_MSEC(20)), -ETIMEDOUT,
		      "Mock ignored the RX short-network filter");
	((uint8_t *)&ineligible.phy)[1] ^= 1;
	sys_put_be32(77, ineligible.data + 4);
	sys_put_be32(77, ineligible.data + 27);
	sys_put_be16(77, (uint8_t *)&ineligible.phy + 2);
	zassert_ok(test_modem_receive_frame(&ineligible, K_MSEC(100)));
	zassert_equal(test_modem_tx_get(&tx, K_MSEC(700)), -EAGAIN,
		      "Strict-target relay attempted association with another FT");
	zassert_equal(get_status().parent_count, 0);
	zassert_equal(k_msgq_num_used_get(&network_notifications), 0);
	test_modem_peer_start(&parent, dect_common_settings_mac_cluster_beacon_period_get(),
			      TEST_MODEM_PEER_ACCEPT);
	/* A relay needs a fresh tracked beacon before submitting its parent request. */
	zassert_ok(test_modem_tx_get(&tx, K_SECONDS(15)), "Relay did not request association");
	association_request_check(&tx, &parent, true);
	for (int i = 0; i < 6000; i++) {
		status = get_status();
		zassert_true(!status.parent_count || status.mesh.reachable,
			     "Parent reported before its Mesh route was usable");
		if (status.parent_count && status.mesh.reachable && status.cluster_running) {
			break;
		}
		k_sleep(K_MSEC(10));
	}
	zassert_equal(status.parent_count, 1);
	zassert_equal(status.parent_associations[0].long_rd_id, 1);
	zassert_true(status.mesh.reachable);
	zassert_equal(status.mesh.route_cost, 1);
	zassert_true(status.cluster_running, "Joined relay did not start child service");
	association_notification_check(1, DECT_NEIGHBOR_ROLE_PARENT, DECT_ASSOCIATION_CREATED, 0);
	network_notification_check(DECT_NETWORK_STATUS_JOINED);
	cluster_notification_check(true, status.cluster_channel);
	relay_parent_released = false;
	relay_mode_updates = 0;
	relay_announcements_checked = 0;
	relay_announced_beacon = 0;
	relay_tx_get(&tx, 1, &parent);
	beacon_check(&tx, 2, 1);
	zassert_equal(tx.carrier, status.cluster_channel);
	struct test_modem_tx relay = tx;
	uint8_t child_request[sizeof(association_request)];

	memcpy(child_request, association_request_get(), sizeof(child_request));
	sys_put_be32(2, child_request + 3);
	sys_put_be32(3, child_request + 7);
	struct test_modem_tx child = peer_unicast(&relay, 33, child_request,
						sizeof(child_request));

	zassert_ok(test_modem_receive_frame(&child, K_SECONDS(3)));
	relay_tx_get(&tx, 2, &parent);
	zassert_equal(tx.phy_type, 1);
	zassert_equal(((uint8_t *)&tx.phy)[0], 0x31);
	zassert_equal(((uint8_t *)&tx.phy)[1], 0x78);
	zassert_equal(((uint8_t *)&tx.phy)[4], 0x40);
	zassert_equal(sys_get_be16((uint8_t *)&tx.phy + 2),
		      sys_get_be16((uint8_t *)&relay.phy + 2));
	zassert_equal(sys_get_be16((uint8_t *)&tx.phy + 5), 33);
	zassert_equal(tx.carrier, relay.carrier);
	zassert_equal(tx.length, 50);
	uint8_t child_response[sizeof(association_response)];

	memcpy(child_response, association_response, sizeof(child_response));
	sys_put_be32(3, child_response + 3);
	sys_put_be32(2, child_response + 7);
	zassert_mem_equal(tx.data, child_response, ASSOCIATION_RESPONSE_HEADER_LEN);
	association_response_tail_check(&tx, true);
	association_notification_check(3, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_CREATED, 0);
	status = get_status();
	zassert_equal(status.child_count, 1);
	/* The child IID uses the relay's sink RD 1, not the relay RD 2. */
	ipv6_addr_check(&status.child_associations[0].local_ipv6_addr, "fe80::1:0:3");
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	/* A PT-FT relay derives its own addresses from the CDD sink like a PT. */
	struct dect_cdd_ipv6_profile relay_profile = {
		.asn = 7,
		.gua = {
			.present = true,
			.context_id = CONFIG_NET_L2_DECT_CDD_CTX_GUA,
			.context_usage = true,
		},
		.link_local = {
			.present = true,
			.context_id = CONFIG_NET_L2_DECT_CDD_CTX_LL,
			.context_usage = true,
		},
		.sink_long_rd_present = true,
		.sink_long_rd_id = 1,
	};
	uint8_t relay_cdd[128];
	int relay_cdd_length;

	zassert_ok(net_addr_pton(AF_INET6, "fe80::", &relay_profile.link_local.prefix));
	zassert_ok(net_addr_pton(AF_INET6, "2001:db8:1234:5678::", &relay_profile.gua.prefix));
	relay_cdd_length = dect_net_l2_cdd_build_response_sdu_from_profile(
		&relay_profile, relay_cdd, sizeof(relay_cdd));
	zassert_true(relay_cdd_length > 0);
	zassert_ok(dect_net_l2_cdd_client_handle_response(iface, relay_cdd, relay_cdd_length),
		   "PT-FT relay rejected CDD profile addressing");
	iface_ipv6_addr_check("fe80::1:0:2", true);
	iface_ipv6_addr_check("fe80::2:0:2", false);
	iface_ipv6_addr_check("2001:db8:1234:5678:0:1:0:2", true);
#else
	iface_ipv6_addr_check("fe80::1:0:2", true);
#if defined(CONFIG_NET_L2_DECT_ULA) && defined(CONFIG_NET_L2_DECT_IPV6_IFACE_UNICAST_INSTALL)
	iface_ipv6_addr_check("fdde:ad00::1:0:2", true);
#endif
#endif
	for (int i = 0; i < 5 && !relay_announcements_checked; i++) {
		relay_tx_get(&tx, 1, &parent);
		beacon_check(&tx, 2, 1);
	}
	zassert_true(relay_mode_updates > 0, "Relay did not signal FT mode to its parent");
	zassert_true(relay_announcements_checked > 0);
	zassert_true(atomic_get(&test_peer_responses) >= 2);
	zassert_equal(atomic_get(&test_peer_response_misses), 0);
	zassert_true(atomic_get(&test_peer_beacons_received) >= 2,
		     "Parent tracking never received a periodic beacon");
	uint16_t searched[BAND2_CHANNELS + 1];
	uint16_t next_channel = parent.carrier == DECT_PHY_SUPPORTED_CHANNEL_BAND2_MAX ?
		DECT_PHY_SUPPORTED_CHANNEL_BAND2_MIN : parent.carrier + 1;
	bool next_searched = false;
	int searched_count;

	test_modem_capture_stop();
	test_modem_rx_watch_start(PARENT_TRACKING_HANDLE);
	test_modem_peer_stop();

	/* The threshold misses, then one band channel per beacon period before release. */
	/* The loss timing scales with the beacon period, 15 s and 60 s at 2000 ms */
	int period_ms = dect_common_settings_mac_cluster_beacon_period_get();

	for (int i = 0; i < 1500 * period_ms / 2000 && get_status().parent_count; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_equal(get_status().parent_count, 1, "Lost parent released without a search");
	for (int i = 0; i < 6000 * period_ms / 2000 && get_status().parent_count; i++) {
		k_sleep(K_MSEC(10));
	}
	searched_count = test_modem_rx_watch_stop(searched, ARRAY_SIZE(searched));
	status = get_status();
	zassert_equal(status.parent_count, 0, "Missed parent beacons did not release association");
	relay_parent_released = true;
	for (int i = 0; i < searched_count; i++) {
		next_searched |= searched[i] == next_channel;
	}
	zassert_true(next_searched, "Lost parent was not searched on channel %u", next_channel);
	/* TS 103 636-4 V2.2.1, clause 5.3.3: the timer dectRachResourceFailure, which the first
	 * missing HARQ feedback starts, releases the association after 10 s without a response
	 * or a Random Access Resource IE. That is before the search of all channels ends.
	 */
	zassert_true(searched_count > 0 && searched_count <= BAND2_CHANNELS,
		     "Lost parent search covered %d channels", searched_count);
	zassert_true(status.mesh.connection_requested);
	zassert_false(status.mesh.reachable);
	zassert_equal(status.mesh.route_cost, UINT8_MAX);
	zassert_true(status.cluster_running, "Parent loss stopped child service immediately");
	zassert_equal(status.child_count, 1);
	zassert_equal(status.child_associations[0].long_rd_id, 3);
	association_notification_check(1, DECT_NEIGHBOR_ROLE_PARENT, DECT_ASSOCIATION_RELEASED,
				       DECT_RELEASE_CAUSE_LONG_INACTIVITY);
	network_notification_check(DECT_NETWORK_STATUS_UNJOINED);
	/* A relay that keeps a child stays up and keeps its sink-based link address. */
	zassert_false(net_if_is_dormant(iface));
#if !defined(CONFIG_NET_L2_DECT_CDD_CLIENT_ADDRESSING_FROM_PROFILE)
	iface_ipv6_addr_check("fe80::1:0:2", true);
	iface_ipv6_addr_check("fe80::2:0:2", false);
#endif
	test_modem_capture_start();
	relay_tx_get(&tx, 1, &parent);
	beacon_check(&tx, 2, UINT8_MAX);
	test_modem_capture_stop();
	for (int i = 0; i < 1800; i++) {
		status = get_status();
		if (status.mesh.recovery == DECT_MESH_RECOVERY_DISCOVERY) {
			break;
		}
		k_sleep(K_MSEC(100));
	}
	zassert_equal(status.mesh.recovery, DECT_MESH_RECOVERY_DISCOVERY,
		      "Relay did not enter bounded full-scan recovery");
	zassert_false(status.cluster_running);
	zassert_equal(status.child_count, 1, "Recovery pause cleared children");
	zassert_true(status.mesh.recovery_remaining_ms > 0 &&
		     status.mesh.recovery_remaining_ms <= 30000);
	cluster_notification_check(false, 0);
	test_modem_capture_start();
	test_modem_peer_start(&parent, dect_common_settings_mac_cluster_beacon_period_get(),
			      TEST_MODEM_PEER_ACCEPT);
	zassert_ok(test_modem_tx_get(&tx, K_SECONDS(20)), "Recovery did not retry the parent");
	association_request_check(&tx, &parent, true);
	for (int i = 0; i < 2000; i++) {
		status = get_status();
		if (status.parent_count && status.mesh.reachable && status.cluster_running &&
		    status.mesh.recovery == DECT_MESH_RECOVERY_IDLE) {
			break;
		}
		k_sleep(K_MSEC(10));
	}
	zassert_equal(status.parent_count, 1);
	zassert_true(status.mesh.reachable);
	zassert_true(status.cluster_running);
	zassert_equal(status.mesh.recovery, DECT_MESH_RECOVERY_IDLE);
	zassert_equal(status.mesh.route_cost, 1);
	zassert_equal(status.child_count, 1);
	zassert_equal(status.child_associations[0].long_rd_id, 3);
	association_notification_check(1, DECT_NEIGHBOR_ROLE_PARENT, DECT_ASSOCIATION_CREATED, 0);
	network_notification_check(DECT_NETWORK_STATUS_JOINED);
	cluster_notification_check(true, status.cluster_channel);
	relay_tx_get(&tx, 1, &parent);
	beacon_check(&tx, 2, 1);
	test_modem_capture_stop();
	test_modem_peer_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	radio_operations_drain();
	network_notification_check(DECT_NETWORK_STATUS_UNJOINED);
	cluster_notification_check(false, 0);
	status = get_status();
	zassert_equal(status.parent_count, 0);
	zassert_equal(status.child_count, 0);
	zassert_false(status.mesh.connection_requested);
	zassert_false(status.mesh.enabled);
	zassert_false(status.mesh.scan_pending);
	zassert_equal(status.mesh.recovery, DECT_MESH_RECOVERY_IDLE);
	atomic_val_t operations = atomic_get(&test_radio_operations);

	k_sleep(K_SECONDS(3));
	zassert_equal(atomic_get(&test_radio_operations), operations,
		      "Explicit disconnect restarted automatic Mesh");
	zassert_equal(k_msgq_num_used_get(&network_notifications), 0,
		      "Unexpected or duplicate network notifications");
	zassert_false(atomic_get(&notification_overflow));
	atomic_clear(&record_notifications);
	mesh_feasibility_reset();
	original.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH | DECT_SETTINGS_WRITE_SCOPE_ASSOCIATION;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &original, sizeof(original)));
}

ZTEST(fullstack, test_mesh_setting_tree_mode)
{
	struct dect_settings settings;
	struct dect_settings original;

	stopped();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original,
			    sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = false;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_false(settings.mesh.enabled);

	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface),
		   "Mesh-disabled FT must retain ordinary network creation");
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running, "Tree-mode FT did not start its cluster");
	zassert_true(get_status().mesh.enabled);
	zassert_false(get_status().mesh.route_info_enabled);
	tx_get(&tree_beacon, 1);
	zassert_false(route_info_ie_present(&tree_beacon),
		      "Mesh-disabled FT beacon included a Route Info IE");
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	peer_ft_beacon_set(&tree_beacon);
	beacon_period_default_set(&tree_beacon);

	settings.device_type = DECT_DEVICE_TYPE_PT;
	settings.identities.transmitter_long_rd_id = 2;
	settings.network_join.target_ft_long_rd_id = 1;
	settings.cluster.beacon_period = original.cluster.beacon_period;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	k_sleep(K_MSEC(3500));
	test_modem_receive(tree_beacon.data, tree_beacon.length,
			   sys_get_be16((const uint8_t *)&tree_beacon.phy + 2));
	zassert_false(get_status().mesh.route_info_enabled);
	k_sleep(K_MSEC(700));
	struct test_modem_tx association;

	tx_get(&association, 2);
	zassert_equal(association.data[0], 2,
		      "Mesh-disabled PT did not associate to a direct tree parent");
	test_modem_capture_stop();
	zassert_ok(conn_mgr_if_disconnect(iface));
	stopped();
	settings = original;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &settings, sizeof(settings)));
	zassert_true(settings.mesh.enabled);
}

ZTEST(fullstack, test_status_and_unsupported_request)
{
	struct dect_status_info status;
	struct dect_cluster_reconfig_req_params reconfigure = {0};
	struct dect_nw_beacon_start_req_params beacon = {0};

	zassert_ok(net_mgmt(NET_REQUEST_DECT_STATUS_INFO_GET, iface, &status, sizeof(status)));
	zassert_equal(net_mgmt(NET_REQUEST_DECT_CLUSTER_RECONFIGURE, iface, &reconfigure,
			       sizeof(reconfigure)), -ENOTSUP);
	zassert_false(status.nw_beacon_running);
	/* The Network Beacon is a part of a running cluster */
	zassert_equal(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon, sizeof(beacon)),
		      -ENETDOWN);
	zassert_equal(net_mgmt(NET_REQUEST_DECT_NW_BEACON_STOP, iface, NULL, 0), -ENETDOWN);
}

static void network_beacon_requests_check(void)
{
	struct dect_nw_beacon_start_req_params beacon = {0};
	const bool by_default = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON);
	uint16_t channel = get_status().cluster_channel;

	zassert_equal(get_status().nw_beacon_running, by_default);
	/* A channel that is not on the band, and additional channels, are not supported */
	beacon.channel = 1;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon, sizeof(beacon)),
		      -ENOTSUP);
	beacon.channel = channel;
	beacon.additional_ch_count = 1;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon, sizeof(beacon)),
		      -ENOTSUP);
	beacon.additional_ch_count = 0;
	if (by_default) {
		zassert_equal(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon,
				       sizeof(beacon)), -EALREADY);
		zassert_ok(net_mgmt(NET_REQUEST_DECT_NW_BEACON_STOP, iface, NULL, 0));
		zassert_false(get_status().nw_beacon_running);
		zassert_equal(net_mgmt(NET_REQUEST_DECT_NW_BEACON_STOP, iface, NULL, 0), -EALREADY);
	}
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon, sizeof(beacon)));
	zassert_true(get_status().nw_beacon_running);
	/* The channel of the request is the channel of the Network Beacon */
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NW_BEACON_STOP, iface, NULL, 0));
	/* A channel of the band that is not the cluster channel */
	uint16_t band = dect_common_settings_ref_get()->common.band_nbr;

	for (beacon.channel = dect_common_utils_channel_min_on_band(band);
	     beacon.channel == channel ||
	     !dect_common_utils_channel_is_supported(band, beacon.channel, true);
	     beacon.channel++) {
	}
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon, sizeof(beacon)));
	zassert_true(get_status().nw_beacon_running);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NW_BEACON_STOP, iface, NULL, 0));
	beacon.channel = 0;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NW_BEACON_START, iface, &beacon, sizeof(beacon)));
	zassert_true(get_status().nw_beacon_running);
}

static void manual_activate(void)
{
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ACTIVATE, iface, NULL, 0));
	for (int i = 0; i < 300 && !get_status().mdm_activated; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().mdm_activated);
}

static void neighbor_list_check(uint32_t peer)
{
	struct dect_neighbor_list_evt event;
	bool found = false;

	zassert_ok(net_mgmt(NET_REQUEST_DECT_NEIGHBOR_LIST, iface, NULL, 0));
	zassert_ok(k_msgq_get(&neighbor_notifications, &event, K_SECONDS(3)));
	zassert_equal(event.status, DECT_STATUS_OK);
	for (int i = 0; i < event.neighbor_count; i++) {
		found |= event.neighbor_long_rd_ids[i] == peer;
		for (int j = 0; j < i; j++) {
			zassert_not_equal(event.neighbor_long_rd_ids[i],
					  event.neighbor_long_rd_ids[j]);
		}
	}
	zassert_true(found, "Neighbor list omitted %u", peer);
}

static void peer_release_check(uint32_t peer, enum dect_neighbor_role role,
			       enum dect_association_release_cause cause)
{
	struct dect_association_changed_evt event;

	zassert_ok(k_msgq_get(&association_notifications, &event, K_SECONDS(3)));
	zassert_equal(event.long_rd_id, peer);
	zassert_equal(event.neighbor_role, role);
	zassert_equal(event.association_change_type, DECT_ASSOCIATION_RELEASED);
	zassert_equal(event.association_released.release_cause, cause);
	zassert_true(event.association_released.neighbor_initiated);
}

static struct info_notification info_notification_get(uint64_t event)
{
	struct info_notification notification;

	zassert_ok(k_msgq_get(&info_notifications, &notification, K_SECONDS(10)),
		   "Missing event 0x%llx", event);
	zassert_equal(notification.event, event);
	return notification;
}

ZTEST(fullstack, test_manual_scan_and_info_requests)
{
	struct dect_settings settings, original;
	struct dect_cluster_start_req_params cluster = {.channel = DECT_CLUSTER_CHANNEL_ANY};
	struct dect_scan_params scan = {.channel_count = 1, .channel_scan_time_ms = 1000};
	struct dect_rssi_scan_params rssi = {.channel_count = 2, .frame_count_to_scan = 2};
	struct dect_neighbor_info_req_params neighbor = {.long_rd_id = 99};
	struct dect_associate_rel_params release = {.target_long_rd_id = 2};
	struct info_notification notification;
	struct test_modem_tx parent, tx;
	uint8_t rejected_request[sizeof(association_request)];
	uint16_t channel;

	stopped();
	mesh_feasibility_reset();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original, sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = false;
	settings.cluster.max_num_neighbors = 1;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH | DECT_SETTINGS_WRITE_SCOPE_CLUSTER;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	channel = dect_common_utils_channel_min_on_band(settings.band_nbr);
	scan.channel_list[0] = channel;
	rssi.channel_list[0] = channel;
	rssi.channel_list[1] = dect_common_utils_get_next_channel_in_band_range(
		settings.band_nbr, channel, true);

	/* Requests that are rejected before any radio operation */
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SCAN, iface, &scan, sizeof(scan)), -ENETDOWN);
	zassert_equal(net_mgmt(NET_REQUEST_DECT_CLUSTER_INFO, iface, NULL, 0), -ENOTCONN);
	manual_activate();
	notifications_start();
	scan.channel_scan_time_ms = 0;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SCAN, iface, &scan, sizeof(scan)), -EINVAL);
	scan.channel_scan_time_ms = 1000;
	scan.channel_list[0] = 42;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SCAN, iface, &scan, sizeof(scan)), -EINVAL);
	scan.channel_list[0] = channel;
	rssi.band = settings.band_nbr + 1;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_RSSI_SCAN, iface, &rssi, sizeof(rssi)), -EINVAL);
	rssi.band = 0;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NEIGHBOR_INFO, iface, &neighbor, sizeof(neighbor)));
	notification = info_notification_get(NET_EVENT_DECT_NEIGHBOR_INFO);
	zassert_equal(notification.neighbor.status, DECT_STATUS_RD_NOT_FOUND);
	zassert_equal(notification.neighbor.long_rd_id, 99);
	zassert_equal(notification.neighbor.valid_fields, 0);

	/* RSSI scan: one result per channel and then done; the test modem measures -100 dBm */
	zassert_ok(net_mgmt(NET_REQUEST_DECT_RSSI_SCAN, iface, &rssi, sizeof(rssi)));
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SCAN, iface, &scan, sizeof(scan)), -EBUSY);
	for (int i = 0; i < rssi.channel_count; i++) {
		notification = info_notification_get(NET_EVENT_DECT_RSSI_SCAN_RESULT);
		zassert_equal(notification.rssi.rssi_scan_result.channel, rssi.channel_list[i]);
		zassert_true(notification.rssi.rssi_scan_result.all_subslots_free);
		zassert_equal(notification.rssi.rssi_scan_result.free_subslot_cnt, 48);
		zassert_equal(notification.rssi.rssi_scan_result.busy_percentage, 0);
		zassert_equal(notification.rssi.rssi_scan_result.scan_suitable_percent, 100);
	}
	notification = info_notification_get(NET_EVENT_DECT_RSSI_SCAN_DONE);
	zassert_equal(notification.common.status, DECT_STATUS_OK);
	radio_operations_drain();

	/* Own cluster: cluster info counts the associated child */
	test_modem_capture_start();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)));
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running);
	cluster_notification_check(true, get_status().cluster_channel);
	tx_get(&parent, 1);
	network_beacon_requests_check();
	zassert_equal(net_mgmt(NET_REQUEST_DECT_SCAN, iface, &scan, sizeof(scan)), -EBUSY);
	test_modem_receive(association_request_get(), sizeof(association_request), 22);
	tx_get(&tx, 2);
	association_notification_check(2, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_CREATED, 0);
	memcpy(rejected_request, association_request_get(), sizeof(rejected_request));
	sys_put_be32(3, rejected_request + 7);
	test_modem_receive(rejected_request, sizeof(rejected_request), 33);
	tx_get(&tx, 2);
	zassert_equal(tx.data[11], 0x4b);
	zassert_equal(tx.data[13] >> 7, 0, "A second child must not be accepted at limit 1");
	zassert_equal(tx.data[14] >> 4, 1, "Reject cause: insufficient HW capacity");
	zassert_equal(get_status().child_count, 1);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_INFO, iface, NULL, 0));
	notification = info_notification_get(NET_EVENT_DECT_CLUSTER_INFO);
	zassert_equal(notification.cluster.status, DECT_STATUS_OK);
	zassert_true(notification.cluster.valid_fields & DECT_CLUSTER_INFO_VALID_ASSOCIATIONS);
	zassert_true(notification.cluster.valid_fields & DECT_CLUSTER_INFO_VALID_NEIGHBORS);
	zassert_false(notification.cluster.valid_fields & DECT_CLUSTER_INFO_VALID_RACH);
	zassert_equal(notification.cluster.status_info.num_neighbors, 1);
	zassert_true(notification.cluster.status_info.num_association_requests >= 2);
	zassert_true(notification.cluster.status_info.num_association_failures >= 1);
	zassert_equal(notification.cluster.status_info.rssi_result.channel,
		      get_status().cluster_channel);
	neighbor.long_rd_id = 2;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NEIGHBOR_INFO, iface, &neighbor, sizeof(neighbor)));
	notification = info_notification_get(NET_EVENT_DECT_NEIGHBOR_INFO);
	zassert_equal(notification.neighbor.status, DECT_STATUS_OK);
	zassert_true(notification.neighbor.associated);
	zassert_equal(notification.neighbor.channel, get_status().cluster_channel);
	zassert_equal(notification.neighbor.network_id, 0x12345678);
	zassert_true(notification.neighbor.valid_fields & DECT_NEIGHBOR_INFO_VALID_CHANNEL);
	zassert_false(notification.neighbor.valid_fields &
		(DECT_NEIGHBOR_INFO_VALID_RX_MCS | DECT_NEIGHBOR_INFO_VALID_BEACON_AVERAGES |
		 DECT_NEIGHBOR_INFO_VALID_BEACON_COUNTERS | DECT_NEIGHBOR_INFO_VALID_DATA_AVERAGES |
		 DECT_NEIGHBOR_INFO_VALID_DATA_COUNTERS | DECT_NEIGHBOR_INFO_VALID_INACTIVE_TIME));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ASSOCIATION_RELEASE, iface, &release,
			    sizeof(release)));
	peer_poll();
	association_notification_check(2, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_RELEASED,
				       DECT_RELEASE_CAUSE_CONNECTION_TERMINATION);
	test_modem_capture_stop();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_STOP, iface, NULL, 0));
	cluster_notification_check(false, 0);
	stopped();
	radio_operations_drain();

	/* Network scan as RD 2 finds the beacon of FT 1 once, and caches it as a neighbor */
	settings.identities.transmitter_long_rd_id = 2;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	manual_activate();
	peer_ft_beacon_set(&parent);
	test_modem_peer_start(&parent, 200, TEST_MODEM_PEER_SILENT);
	scan.channel_list[0] = parent.carrier;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SCAN, iface, &scan, sizeof(scan)));
	zassert_equal(net_mgmt(NET_REQUEST_DECT_RSSI_SCAN, iface, &rssi, sizeof(rssi)), -EBUSY);
	notification = info_notification_get(NET_EVENT_DECT_SCAN_RESULT);
	zassert_equal(notification.scan.beacon_type, DECT_SCAN_RESULT_TYPE_CLUSTER_BEACON);
	zassert_equal(notification.scan.channel, parent.carrier);
	zassert_equal(notification.scan.transmitter_long_rd_id, 1);
	zassert_equal(notification.scan.transmitter_short_rd_id, PEER_FT_SHORT_RD_ID);
	zassert_equal(notification.scan.network_id, 0x12345678);
	notification = info_notification_get(NET_EVENT_DECT_SCAN_DONE);
	zassert_equal(notification.status, DECT_STATUS_OK);
	test_modem_peer_stop();
	neighbor.long_rd_id = 1;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_NEIGHBOR_INFO, iface, &neighbor, sizeof(neighbor)));
	notification = info_notification_get(NET_EVENT_DECT_NEIGHBOR_INFO);
	zassert_equal(notification.neighbor.status, DECT_STATUS_OK);
	zassert_false(notification.neighbor.associated);
	zassert_true(notification.neighbor.ft_mode);
	zassert_equal(notification.neighbor.channel, parent.carrier);
	zassert_equal(notification.neighbor.network_id, 0x12345678);
	zassert_true(notification.neighbor.valid_fields & DECT_NEIGHBOR_INFO_VALID_LAST_SEEN);
	zassert_true(notification.neighbor.valid_fields & DECT_NEIGHBOR_INFO_VALID_RX_POWER);
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL)) {
		zassert_true(notification.neighbor.valid_fields & DECT_NEIGHBOR_INFO_VALID_RX_RSSI);
		zassert_true(notification.neighbor.valid_fields & DECT_NEIGHBOR_INFO_VALID_RX_SNR);
	}
	stopped();
	radio_operations_drain();
	zassert_false(atomic_get(&notification_overflow));
	atomic_clear(&record_notifications);
	original.cmd_params.write_scope_bitmap = settings.cmd_params.write_scope_bitmap;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &original, sizeof(original)));
}

ZTEST(fullstack, test_manual_hal_and_association_notifications)
{
	struct dect_settings settings, original;
	struct dect_cluster_start_req_params cluster = {0};
	struct dect_associate_req_params request = {.target_long_rd_id = 1};
	struct dect_associate_rel_params release = {.target_long_rd_id = 2};
	struct test_modem_tx parent, tx;
	struct dect_association_changed_evt event;
	static const uint8_t child_release[] = {
		2, 0, 3, 0, 0, 0, 1, 0, 0, 0, 2, 0x4c, 1, 0x10,
	};
	static const uint8_t parent_release[] = {
		2, 0, 4, 0, 0, 0, 2, 0, 0, 0, 1, 0x4c, 1, 0x70,
	};

	stopped();
	mesh_feasibility_reset();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original, sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = false;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	zassert_equal(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)),
		      -ENETDOWN);
	manual_activate();
	cluster.channel = 42;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)),
		      -EINVAL);
	cluster.channel = DECT_CLUSTER_CHANNEL_ANY;
	notifications_start();
	test_rssi_error = -EIO;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)));
	struct cluster_notification failure;
	int ret = k_msgq_get(&cluster_notifications, &failure, K_SECONDS(5));

	test_rssi_error = 0;
	zassert_ok(ret);
	zassert_true(failure.running);
	zassert_equal(failure.status, DECT_STATUS_FAIL);
	zassert_false(get_status().cluster_running);
	radio_operations_drain();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)));
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_STOP, iface, NULL, 0));
	zassert_ok(k_msgq_get(&cluster_notifications, &failure, K_SECONDS(5)));
	zassert_true(failure.running);
	zassert_equal(failure.status, DECT_STATUS_FAIL);
	cluster_notification_check(false, 0);
	radio_operations_drain();
	test_modem_capture_start();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)));
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running);
	cluster_notification_check(true, get_status().cluster_channel);
	tx_get(&parent, 1);
	zassert_false(get_status().mesh.connection_requested);
	zassert_equal(conn_mgr_if_connect(iface), -EBUSY,
		      "Managed connect must not take over manual roles");
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN)) {
		/* TS 103 636-4 V2.2.1, clause 5.8.5: a Beacon Nonce that the FT did not send is
		 * rejected with the security error.
		 */
		uint8_t unknown[sizeof(association_request)];

		printk("Manual FT: request with a Beacon Nonce that the FT never sent\n");
		memcpy(unknown, association_request_get(), sizeof(unknown));
		sys_put_be32(sys_get_be32(unknown + sizeof(unknown) - 4) + 1000,
			     unknown + sizeof(unknown) - 4);
		test_modem_receive(unknown, sizeof(unknown), 22);
		tx_get(&tx, 2);
		zassert_equal(tx.data[11], 0x4b);
		zassert_equal(tx.data[13] >> 7, 0, "A request with an unknown nonce is rejected");
		zassert_equal(tx.data[14] >> 4, 5, "Reject cause: security error");
		zassert_equal(get_status().child_count, 0);
	}
	printk("Manual FT: associating child\n");
	test_modem_receive(association_request_get(), sizeof(association_request), 22);
	tx_get(&tx, 2);
	association_notification_check(2, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_CREATED, 0);
	neighbor_list_check(2);
	zassert_equal(net_mgmt(NET_REQUEST_DECT_ASSOCIATION, iface, &request, sizeof(request)),
		      -EINVAL);
	request.target_long_rd_id = 2;
	zassert_equal(net_mgmt(NET_REQUEST_DECT_ASSOCIATION, iface, &request, sizeof(request)),
		      -EINVAL);
	request.target_long_rd_id = 1;
	int sock = zsock_socket(AF_PACKET, SOCK_DGRAM, htons(ETH_P_ALL));
	struct sockaddr_ll address = {
		.sll_family = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
		.sll_ifindex = net_if_get_by_iface(iface),
		.sll_halen = 4,
	};

	zassert_true(sock >= 0);
	sys_put_be32(2, address.sll_addr);
	packet_send(sock, &address, test_binary, sizeof(test_binary));
	tx_get(&tx, 0);
#if defined(CONFIG_NET_L2_DECT_CVG)
	/* The CVG Data EP header precedes the payload */
	zassert_mem_equal(tx.data + 16 + DECT_CVG_PDU_DATA_EP_HDR_LEN, test_binary,
			  sizeof(test_binary), "Manual cluster did not transmit socket data");
#else
	zassert_mem_equal(tx.data + 16, test_binary, sizeof(test_binary),
			  "Manual cluster did not transmit socket data");
#endif
	peer_poll();
	zassert_ok(zsock_close(sock));
	test_modem_receive(child_release, sizeof(child_release), 22);
	peer_release_check(2, DECT_NEIGHBOR_ROLE_CHILD, DECT_RELEASE_CAUSE_MOBILITY);
	zassert_equal(get_status().child_count, 0);
	printk("Manual FT: reassociating child after peer release\n");
	test_modem_capture_start();
	test_modem_receive(association_request_get(), sizeof(association_request), 22);
	tx_get(&tx, 2);
	association_notification_check(2, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_CREATED, 0);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ASSOCIATION_RELEASE, iface, &release,
			    sizeof(release)));
	peer_poll();
	association_notification_check(2, DECT_NEIGHBOR_ROLE_CHILD, DECT_ASSOCIATION_RELEASED,
				       DECT_RELEASE_CAUSE_CONNECTION_TERMINATION);
	test_modem_capture_stop();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_STOP, iface, NULL, 0));
	cluster_notification_check(false, 0);
	stopped();
	radio_operations_drain();

	settings.device_type = DECT_DEVICE_TYPE_PT | DECT_DEVICE_TYPE_FT;
	settings.identities.transmitter_long_rd_id = 2;
	settings.network_join.target_ft_long_rd_id = 1;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	test_modem_capture_start();
	zassert_ok(conn_mgr_if_connect(iface));
	struct dect_cluster_start_req_params manual_cluster = {0};

	zassert_equal(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &manual_cluster,
			       sizeof(manual_cluster)), -EBUSY);
	zassert_equal(net_mgmt(NET_REQUEST_DECT_ASSOCIATION, iface, &request, sizeof(request)),
		      -EBUSY);
	zassert_equal(net_mgmt(NET_REQUEST_DECT_ASSOCIATION_RELEASE, iface, &release,
			       sizeof(release)), -EBUSY);
	zassert_equal(net_mgmt(NET_REQUEST_DECT_CLUSTER_STOP, iface, NULL, 0), -EBUSY);
	parent.handle = 0;
	peer_ft_beacon_set(&parent);
	printk("Manual PT-FT: caching parent beacon through discovery\n");
	test_modem_peer_start(&parent, 2000, TEST_MODEM_PEER_SILENT);
	for (int i = 0; i < 500 && !atomic_get(&test_peer_beacons_received); i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(atomic_get(&test_peer_beacons_received));
	k_sleep(K_MSEC(100));
	neighbor_list_check(1);
	zassert_ok(conn_mgr_if_disconnect(iface));
	test_modem_capture_stop();
	stopped();
	radio_operations_drain();
	manual_activate();
	notifications_start();
	for (int attempt = 0; attempt < 4; attempt++) {
		enum test_modem_peer_response response = attempt == 0 ? TEST_MODEM_PEER_REJECT :
			attempt == 3 ? TEST_MODEM_PEER_ACCEPT : TEST_MODEM_PEER_SILENT;

		test_modem_peer_response_set(response);
		printk("Manual PT-FT: association notification attempt %d\n", attempt);
		test_modem_capture_start();
		test_tx_error = attempt == 2 ? -EIO : 0;
		zassert_ok(net_mgmt(NET_REQUEST_DECT_ASSOCIATION, iface, &request,
				    sizeof(request)));
		ret = k_msgq_get(&association_notifications, &event, K_SECONDS(10));
		test_tx_error = 0;
		zassert_ok(ret);
		zassert_equal(event.long_rd_id, 1);
		zassert_equal(event.neighbor_role, DECT_NEIGHBOR_ROLE_PARENT);
		if (attempt < 2) {
			zassert_equal(event.association_change_type, DECT_ASSOCIATION_REQ_REJECTED);
			zassert_equal(event.association_req_rejected.reject_cause,
				attempt == 0 ? DECT_ASSOCIATION_REJECT_CAUSE_NO_HW_CAPACITY :
					       DECT_ASSOCIATION_NO_RESPONSE);
			zassert_equal(event.association_req_rejected.reject_time,
				attempt == 0 ? DECT_ASSOCIATION_REJECT_TIME_30S :
					       DECT_ASSOCIATION_REJECT_TIME_0S);
		} else if (attempt == 2) {
			zassert_equal(event.association_change_type,
				       DECT_ASSOCIATION_REQ_FAILED_MDM);
			zassert_equal(event.association_req_failed_mdm.cause, DECT_STATUS_FAIL);
		} else {
			zassert_equal(event.association_change_type, DECT_ASSOCIATION_CREATED);
			zassert_equal(get_status().parent_count, 1);
			zassert_equal(net_mgmt(NET_REQUEST_DECT_ASSOCIATION, iface, &request,
					       sizeof(request)), -EALREADY);
			neighbor_list_check(1);
			tx_get(&tx, 2);
			association_request_check(&tx, &parent, true);
			struct test_modem_tx frame = peer_unicast(
				&tx, sys_get_be16((const uint8_t *)&parent.phy + 2),
				parent_release, sizeof(parent_release));

			frame.handle = 0;
			zassert_ok(test_modem_receive_frame(&frame, K_SECONDS(3)));
			peer_release_check(1, DECT_NEIGHBOR_ROLE_PARENT,
					    DECT_RELEASE_CAUSE_SECURITY_ERROR);
		}
		test_modem_capture_stop();
		radio_operations_drain();
		zassert_equal(get_status().parent_count, 0);
	}
	test_modem_peer_response_set(TEST_MODEM_PEER_ACCEPT);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ASSOCIATION, iface, &request, sizeof(request)));
	association_notification_check(1, DECT_NEIGHBOR_ROLE_PARENT, DECT_ASSOCIATION_CREATED, 0);
	release.target_long_rd_id = 1;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_ASSOCIATION_RELEASE, iface, &release,
			    sizeof(release)));
	association_notification_check(1, DECT_NEIGHBOR_ROLE_PARENT, DECT_ASSOCIATION_RELEASED,
				       DECT_RELEASE_CAUSE_CONNECTION_TERMINATION);
	test_modem_peer_stop();
	stopped();
	radio_operations_drain();
	zassert_equal(k_msgq_num_used_get(&association_notifications), 0);
	zassert_equal(k_msgq_num_used_get(&network_notifications), 0,
		      "Manual procedures must not emit managed connection results");
	zassert_false(atomic_get(&notification_overflow));
	atomic_clear(&record_notifications);
	original.cmd_params.write_scope_bitmap = settings.cmd_params.write_scope_bitmap;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &original, sizeof(original)));
}

#if !defined(CONFIG_NET_L2_DECT_CVG)
ZTEST(fullstack, test_sink_relays_link_local_data_of_child_without_mesh)
{
	/* Child 3 does not support Mesh, so it sends IPv6 without a routing header. The sink
	 * relays link-local unicast data as downlink data with only the destination address.
	 * Link-local multicast data is broadcast RD-to-RD data that carries child 3 as the
	 * source, hop count 1 and hop limit 16, followed by a sequence number that is not
	 * compared, and the sink also delivers it locally.
	 */
	static const struct {
		const char *destination;
		uint8_t route[8];
		uint8_t route_length;
		uint8_t compared;
		bool local;
	} relays[] = {
		{"fe80::1:0:2", {0, 0x1b, 0, 0, 0, 2}, 6, 6, false},
		{"ff02::1", {0, 0x8d, 0, 0, 0, 3, 1, 16}, 9, 8, true},
	};
	struct dect_settings settings, original;
	struct dect_cluster_start_req_params cluster = {.channel = DECT_CLUSTER_CHANNEL_ANY};
	struct sockaddr_in6 local = {.sin6_family = AF_INET6, .sin6_port = htons(4242)};
	uint8_t request[sizeof(association_request)];
	uint8_t release[] = {2, 0, 3, 0, 0, 0, 1, 0, 0, 0, 2, 0x4c, 1, 0x10};
	uint8_t ipv6[40 + 8 + 4] = {0x60};
	uint8_t pdu[15 + sizeof(ipv6)];
	uint8_t received[4];
	struct test_modem_tx tx;
	const uint8_t *dlc = tx.data + 5;
	int udp = zsock_socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
	struct zsock_pollfd pollfd = {.fd = udp, .events = ZSOCK_POLLIN};
	int ret;

	zassert_true(udp >= 0);
	zassert_ok(zsock_bind(udp, (struct sockaddr *)&local, sizeof(local)));
	stopped();
	mesh_feasibility_reset();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_READ, iface, &original, sizeof(original)));
	settings = original;
	settings.device_type = DECT_DEVICE_TYPE_FT;
	settings.identities.network_id = 0x12345678;
	settings.identities.transmitter_long_rd_id = 1;
	settings.network_join.target_ft_long_rd_id = 0;
	settings.rssi_scan.time_per_channel_ms = 10;
	/* The cluster start survey dwells for a beacon period, keep it short. */
	settings.cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
	settings.mesh.enabled = false;
	settings.cmd_params.write_scope_bitmap =
		DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
		DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE | DECT_SETTINGS_WRITE_SCOPE_IDENTITIES |
		DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN | DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN |
		DECT_SETTINGS_WRITE_SCOPE_MESH;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &settings, sizeof(settings)));
	manual_activate();
	notifications_start();
	test_modem_capture_start();
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_START, iface, &cluster, sizeof(cluster)));
	for (int i = 0; i < 2000 && !get_status().cluster_running; i++) {
		k_sleep(K_MSEC(10));
	}
	zassert_true(get_status().cluster_running);
	cluster_notification_check(true, get_status().cluster_channel);
	memcpy(request, association_request_get(), sizeof(request));
	for (uint32_t child = 2; child <= 3; child++) {
		/* Child 3 clears the Mesh bit of its RD Capability IE. */
		sys_put_be32(child, request + 7);
		request[21] = child == 2 ? 0x12 : 0x10;
		test_modem_receive(request, sizeof(request), child * 11);
		tx_get(&tx, 2);
		association_notification_check(child, DECT_NEIGHBOR_ROLE_CHILD,
					       DECT_ASSOCIATION_CREATED, 0);
	}
	test_modem_capture_stop();
	for (int i = 0; i < ARRAY_SIZE(relays); i++) {
		uint32_t sum = IPPROTO_UDP + sizeof(ipv6) - 40;

		sys_put_be16(sizeof(ipv6) - 40, ipv6 + 4);
		ipv6[6] = IPPROTO_UDP;
		ipv6[7] = 255;
		zassert_ok(net_addr_pton(AF_INET6, "fe80::1:0:3", ipv6 + 8));
		zassert_ok(net_addr_pton(AF_INET6, relays[i].destination, ipv6 + 24));
		sys_put_be16(4243, ipv6 + 40);
		sys_put_be16(4242, ipv6 + 42);
		sys_put_be16(sizeof(ipv6) - 40, ipv6 + 44);
		sys_put_be16(0, ipv6 + 46);
		sys_put_be32(0x72656c61 + i, ipv6 + 48);
		/* UDP checksum with the IPv6 pseudo-header, RFC 8200 section 8.1. */
		for (size_t j = 8; j < sizeof(ipv6); j += 2) {
			sum += sys_get_be16(ipv6 + j);
		}
		while (sum >> 16) {
			sum = (sum & 0xffff) + (sum >> 16);
		}
		sys_put_be16(sum == 0xffff ? 0xffff : ~sum, ipv6 + 46);
		memcpy(pdu, keep_alive, 11);
		sys_put_be16(0x200 + i, pdu + 1);
		sys_put_be32(3, pdu + 7);
		pdu[11] = 0x41;
		pdu[12] = 2 + sizeof(ipv6);
		pdu[13] = 0x30;
		pdu[14] = i;
		memcpy(pdu + 15, ipv6, sizeof(ipv6));
		printk("Relaying data of child 3 to %s\n", relays[i].destination);
		test_modem_capture_start();
		test_modem_receive(pdu, sizeof(pdu), 33);
		tx_get(&tx, 0);
		zassert_equal(sys_get_be16((const uint8_t *)&tx.phy + 5), 22,
			      "Relayed data must go to child 2 only");
		zassert_equal(tx.data[3], 0x41);
		zassert_equal(tx.data[4], 2 + relays[i].route_length + sizeof(ipv6));
		zassert_equal(dlc[0] & 0xfc, 0x20, "Child 2 supports Mesh, so data is routed");
		zassert_mem_equal(dlc + 2, relays[i].route, relays[i].compared,
				  "Unexpected relay routing header");
		zassert_mem_equal(dlc + 2 + relays[i].route_length, ipv6, sizeof(ipv6));
		peer_poll();
		while ((ret = test_modem_tx_get(&tx, K_MSEC(100))) == 0) {
			if (tx.data[0] == 0) {
				padding_check(tx.data + 3, tx.length - 3);
			} else {
				zassert_equal(tx.data[0], 1, "Extra or duplicate data PDU");
			}
		}
		zassert_true(ret == -EAGAIN || ret == -ENOMSG, "Capture failed: %d", ret);
		test_modem_capture_stop();
		zassert_equal(zsock_poll(&pollfd, 1, relays[i].local ? 1000 : 20),
			      relays[i].local, "Local delivery must match the destination scope");
		if (relays[i].local) {
			zassert_equal(zsock_recv(udp, received, sizeof(received), 0),
				      sizeof(received));
			zassert_mem_equal(received, ipv6 + 48, sizeof(received));
		}
	}
	for (uint32_t child = 2; child <= 3; child++) {
		sys_put_be32(child, release + 7);
		test_modem_receive(release, sizeof(release), child * 11);
		peer_release_check(child, DECT_NEIGHBOR_ROLE_CHILD, DECT_RELEASE_CAUSE_MOBILITY);
	}
	zassert_equal(get_status().child_count, 0);
	zassert_ok(net_mgmt(NET_REQUEST_DECT_CLUSTER_STOP, iface, NULL, 0));
	cluster_notification_check(false, 0);
	stopped();
	radio_operations_drain();
	zassert_false(atomic_get(&notification_overflow));
	atomic_clear(&record_notifications);
	zassert_ok(zsock_close(udp));
	original.cmd_params.write_scope_bitmap = settings.cmd_params.write_scope_bitmap;
	zassert_ok(net_mgmt(NET_REQUEST_DECT_SETTINGS_WRITE, iface, &original, sizeof(original)));
}
#endif

static void teardown(void *fixture)
{
	ARG_UNUSED(fixture);
	/* The tests above skip Network Beacons and check the fields of each one. */
	zassert_equal(atomic_get(&network_beacons_seen) > 0,
		      IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON),
		      "Network Beacons seen: %ld", atomic_get(&network_beacons_seen));
}

ZTEST(fullstack, test_l2_tx_stats_report_the_tx_buffer_pool_and_no_waits_without_overload)
{
	struct dect_phy_mac_sample_l2_tx_stats stats;

	dect_phy_mac_sample_l2_tx_stats_get(&stats);
	zassert_true(stats.tx_bufs_total > 0);
	zassert_true(stats.tx_bufs_free <= stats.tx_bufs_total);
	zassert_true(stats.tx_bufs_max_used <= stats.tx_bufs_total);
	zassert_equal(stats.giveups, 0);
	zassert_equal(stats.waits, 0);
	zassert_equal(stats.max_wait_ms, 0);
}

ZTEST_SUITE(fullstack, NULL, setup, NULL, NULL, teardown);
