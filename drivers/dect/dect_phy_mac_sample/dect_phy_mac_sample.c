/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/net/net_pkt.h>
#include <zephyr/sys/byteorder.h>
#include <net/dect/dect_net_l2_mgmt.h>
#include <net/dect/dect_utils.h>
#include <nrf_modem_dect_phy.h>
#if defined(CONFIG_MODEM_INFO)
#include <modem/modem_info.h>
#endif

#include "dect_phy_mac_sample.h"
#include "common/dect_common.h"
#include "common/dect_common_settings.h"
#include "common/dect_phy_mac_mem.h"
#include "common/dect_common_utils.h"
#include "common/dect_phy_mac_sample_events.h"
#include "common/dect_phy_mac_sample_log.h"
#include "common/dect_app_time.h"
#include "phy/dect_phy_ctrl.h"
#include "phy/dect_phy_scan.h"
#include "mac/dect_phy_mac_pdu.h"
#include "mac/dect_phy_mac_ctrl.h"
#include "mac/dect_phy_mac_client.h"
#include "mac/dect_phy_mac_radio.h"
#include "mac/dect_phy_mac_nbr.h"
#include "mac/dect_phy_mac_cluster_beacon.h"
#include "mac/dect_phy_mac_ft_assoc.h"
#include "mac/dect_phy_mac_link.h"
#include "mac/dect_phy_mac_mesh.h"
#include "mac/dect_phy_mac_rd_id.h"
#include "mac/dect_phy_mac_route.h"

#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(dect_phy_mac_sample_net, CONFIG_DECT_PHY_MAC_SAMPLE_LOG_LEVEL);

static struct {
	struct net_if *iface;
	struct dect_settings settings;
	uint8_t address[8];
	bool ready;
	bool activated;
	bool activate_pending;
	bool connect;
	bool connected;
	bool cluster;
	bool manual_cluster_start;
	bool manual_cluster_stop;
	uint32_t parent;
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint8_t child_count;
	uint32_t route_parent;
	uint32_t route_sink;
	uint8_t route_asn;
	int64_t deadline;
	int64_t parent_hold_deadline;
} driver;
static K_MUTEX_DEFINE(driver_lock);
static atomic_t connect_trace_pending;

K_MSGQ_DEFINE(association_events, sizeof(struct dect_association_changed_evt), 64, 4);

static void association_event_put(const struct dect_association_changed_evt *event)
{
	if (k_msgq_put(&association_events, event, K_NO_WAIT)) {
		LOG_ERR("Association event queue exhausted");
	}
}

static enum dect_association_release_cause release_cause(uint8_t cause)
{
	switch (cause) {
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION:
		return DECT_RELEASE_CAUSE_CONNECTION_TERMINATION;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_MOBILITY:
		return DECT_RELEASE_CAUSE_MOBILITY;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY:
		return DECT_RELEASE_CAUSE_LONG_INACTIVITY;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_INCOMPATIBLE_CONFIG:
		return DECT_RELEASE_CAUSE_INCOMPATIBLE_CONFIGURATION;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NO_HW_RESOURCES:
		return DECT_RELEASE_CAUSE_INSUFFICIENT_HW_RESOURCES;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NO_RADIO_RESOURCES:
		return DECT_RELEASE_CAUSE_INSUFFICIENT_RADIO_RESOURCES;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_BAD_RADIO_QUALITY:
		return DECT_RELEASE_CAUSE_BAD_RADIO_QUALITY;
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_SECURITY_ERROR:
		return DECT_RELEASE_CAUSE_SECURITY_ERROR;
	default:
		return DECT_RELEASE_CAUSE_OTHER_ERROR;
	}
}

void dect_phy_mac_sample_association_changed(uint32_t peer, bool parent, bool associated,
					   uint8_t cause, bool neighbor_initiated)
{
	struct dect_association_changed_evt event = {
		.long_rd_id = peer,
		.neighbor_role = parent ? DECT_NEIGHBOR_ROLE_PARENT : DECT_NEIGHBOR_ROLE_CHILD,
		.association_change_type = associated ? DECT_ASSOCIATION_CREATED :
						       DECT_ASSOCIATION_RELEASED,
		.association_released = {
			.release_cause = release_cause(cause),
			.neighbor_initiated = neighbor_initiated,
		},
	};

	association_event_put(&event);
}

void dect_phy_mac_sample_association_rejected(uint32_t peer, uint8_t cause, uint8_t retry)
{
	struct dect_association_changed_evt event = {
		.long_rd_id = peer,
		.neighbor_role = DECT_NEIGHBOR_ROLE_PARENT,
		.association_change_type = DECT_ASSOCIATION_REQ_REJECTED,
		.association_req_rejected = {.reject_cause = cause, .reject_time = retry},
	};

	association_event_put(&event);
}

void dect_phy_mac_sample_association_failed(uint32_t peer, int error)
{
	if (error == -ETIMEDOUT) {
		dect_phy_mac_sample_association_rejected(peer, DECT_ASSOCIATION_NO_RESPONSE,
							DECT_ASSOCIATION_REJECT_TIME_0S);
		return;
	}
	struct dect_association_changed_evt event = {
		.long_rd_id = peer,
		.neighbor_role = DECT_NEIGHBOR_ROLE_PARENT,
		.association_change_type = DECT_ASSOCIATION_REQ_FAILED_MDM,
		.association_req_failed_mdm.cause =
			error == -ENOMEM ? DECT_STATUS_NO_MEMORY : DECT_STATUS_FAIL,
	};

	association_event_put(&event);
}

static void network_status(enum dect_network_status status, int error)
{
	struct dect_network_status_evt evt = {
		.network_status = status,
		.dect_err_cause = error ? DECT_STATUS_OS_ERROR : DECT_STATUS_OK,
		.os_err_cause = error,
	};

	dect_mgmt_network_status_evt(driver.iface, evt);
}

/* ETSI TS 103 874-3 V1.2.1, clause 5.4.2: the IPv6 IID is the 32-bit Sink Long RD ID followed
 * by the device's own Long RD ID, and the link address carries the same pair. A Mesh parent can
 * be a relay, so the sink comes from the selected route. Without Mesh the network is a star and
 * the parent is the sink.
 */
/*
 * Network scan and RSSI scan requests. Both step one channel at a time from the service work,
 * so they run only while the MAC is idle (not connected, no cluster, no manual operations).
 */
enum scan_kind {
	SCAN_NONE,
	SCAN_BEACON,
	SCAN_RSSI,
};

static int manual_check(void);

#define SCAN_SEEN_MAX 16
/* Extra time for the modem to end a beacon scan RX before the scan is stopped */
#define SCAN_RX_MARGIN_MS 3000

static struct {
	enum scan_kind kind;
	uint8_t band;
	uint8_t count;
	uint8_t index;
	uint16_t list[DECT_MAX_CHANNELS_IN_NETWORK_SCAN_REQ];
	uint16_t channel;
	uint32_t time_ms;
	int64_t deadline;
	bool failed;
	dect_scan_result_cb_t cb;
	uint8_t seen_count;
	struct {
		uint32_t long_rd_id;
		uint16_t channel;
		bool network_beacon;
	} seen[SCAN_SEEN_MAX];
} scan;
static atomic_t scan_beacons_enabled;
static atomic_t rssi_scan_done;
static atomic_t rssi_scan_status;
K_MSGQ_DEFINE(scan_result_msgq, sizeof(struct dect_scan_result_evt), 8, 4);

void dect_phy_mac_sample_beacon_received(const struct dect_phy_mac_sample_beacon *beacon)
{
	struct dect_scan_result_evt evt = {
		.beacon_type = beacon->network_beacon ? DECT_SCAN_RESULT_TYPE_NW_BEACON
						      : DECT_SCAN_RESULT_TYPE_CLUSTER_BEACON,
		.channel = beacon->channel,
		.transmitter_short_rd_id = beacon->short_rd_id,
		.transmitter_long_rd_id = beacon->long_rd_id,
		.network_id = beacon->network_id,
		.rx_signal_info = {
			.mcs = beacon->mcs,
			.transmit_power = beacon->transmit_power,
			.rssi_2 = beacon->rssi_2 / 2,
			.snr = beacon->snr / 4,
		},
		.has_route_info = beacon->has_route_info,
		.route_info = {
			.route_cost = beacon->route_cost,
			.application_sequence_number = beacon->route_sequence,
			.sink_address = beacon->route_sink,
		},
	};

	if (!atomic_get(&scan_beacons_enabled)) {
		return;
	}
	if (beacon->network_beacon) {
		evt.network_beacon.current_cluster_channel = beacon->current_channel;
		evt.network_beacon.next_cluster_channel = beacon->next_channel;
		evt.network_beacon.num_network_beacon_channels =
			MIN(beacon->channel_count, DECT_MAX_ADDITIONAL_NW_BEACON_CHANNELS);
		for (int i = 0; i < evt.network_beacon.num_network_beacon_channels; i++) {
			evt.network_beacon.network_beacon_channels[i] = beacon->channels[i];
		}
	}
	/* Dropped when full; a beacon repeats every period */
	(void)k_msgq_put(&scan_result_msgq, &evt, K_NO_WAIT);
}

static void scan_results_flush(void)
{
	struct dect_scan_result_evt evt;

	while (k_msgq_get(&scan_result_msgq, &evt, K_NO_WAIT) == 0) {
		bool seen = false;

		for (int i = 0; i < scan.seen_count && !seen; i++) {
			seen = scan.seen[i].long_rd_id == evt.transmitter_long_rd_id &&
			       scan.seen[i].channel == evt.channel &&
			       scan.seen[i].network_beacon ==
				       (evt.beacon_type == DECT_SCAN_RESULT_TYPE_NW_BEACON);
		}
		if (seen) {
			continue;
		}
		if (scan.seen_count < SCAN_SEEN_MAX) {
			scan.seen[scan.seen_count].long_rd_id = evt.transmitter_long_rd_id;
			scan.seen[scan.seen_count].channel = evt.channel;
			scan.seen[scan.seen_count].network_beacon =
				evt.beacon_type == DECT_SCAN_RESULT_TYPE_NW_BEACON;
			scan.seen_count++;
		}
		scan.cb(driver.iface, DECT_STATUS_OK, &evt);
	}
}

static uint16_t scan_next_channel(void)
{
	if (scan.band) {
		return scan.channel ? dect_common_utils_get_next_channel_in_band_range(
					      scan.band, scan.channel, true)
				    : dect_common_utils_channel_min_on_band(scan.band);
	}
	return scan.index < scan.count ? scan.list[scan.index++] : 0;
}

static int scan_channels_set(uint8_t band, uint8_t count, const uint16_t *list, size_t list_max)
{
	if (band) {
		if (band != driver.settings.band_nbr) {
			return -EINVAL;
		}
		count = 0;
	} else if (count == 0 || count > list_max || count > ARRAY_SIZE(scan.list)) {
		return -EINVAL;
	}
	for (int i = 0; i < count; i++) {
		if (!dect_common_utils_channel_is_supported(driver.settings.band_nbr, list[i],
							    true)) {
			return -EINVAL;
		}
		scan.list[i] = list[i];
	}
	scan.band = band;
	scan.count = count;
	scan.index = 0;
	scan.channel = 0;
	scan.failed = false;
	scan.seen_count = 0;
	return 0;
}

static int scan_check(void)
{
	int ret = manual_check();

	if (ret) {
		return ret;
	}
	return dect_phy_mac_ctrl_is_active() ? -EBUSY : 0;
}

static void rssi_scan_completed(enum nrf_modem_dect_phy_err status)
{
	atomic_set(&rssi_scan_status, status);
	atomic_set(&rssi_scan_done, 1);
}

static void rssi_result_fill(const struct dect_phy_rssi_scan_data_result *res,
			     struct dect_rssi_scan_result_data *out)
{
	uint32_t free_cnt = res->subslot_count_type_results.free_subslot_count;
	uint32_t possible = res->subslot_count_type_results.possible_subslot_count;
	/* Saturated subslots are already counted as busy */
	uint32_t busy = res->subslot_count_type_results.busy_subslot_count;
	uint32_t measured = free_cnt + possible + busy;

	/* Per subslot verdicts are not stored by the scan, so they stay UNKNOWN */
	if (measured) {
		/* Scaled to the subslots of one frame */
		out->free_subslot_cnt = free_cnt * 48 / measured;
		out->possible_subslot_cnt = possible * 48 / measured;
		out->busy_subslot_cnt = busy * 48 / measured;
		out->busy_percentage = busy * 100 / measured;
		out->scan_suitable_percent = (free_cnt + possible) * 100 / measured;
		out->all_subslots_free = busy == 0 && possible == 0;
	}
}

static void rssi_scan_result_put(uint16_t channel)
{
	struct dect_phy_rssi_scan_data_result res;
	struct dect_rssi_scan_result_evt evt = {.rssi_scan_result.channel = channel};

	if (dect_phy_scan_rssi_results_get_by_channel(channel, &res)) {
		scan.failed = true;
		return;
	}
	rssi_result_fill(&res, &evt.rssi_scan_result);
	dect_mgmt_rssi_scan_result_evt(driver.iface, evt);
}

static void scan_finish(void)
{
	enum scan_kind kind = scan.kind;

	scan.kind = SCAN_NONE;
	if (kind == SCAN_BEACON) {
		atomic_set(&scan_beacons_enabled, 0);
		scan_results_flush();
		k_msgq_purge(&scan_result_msgq);
		scan.cb(driver.iface, scan.failed ? DECT_STATUS_FAIL : DECT_STATUS_OK, NULL);
	} else {
		dect_mgmt_rssi_scan_done_evt(driver.iface,
					     scan.failed ? DECT_STATUS_FAIL : DECT_STATUS_OK);
	}
}

static int scan_channel_start(uint16_t channel)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	if (scan.kind == SCAN_BEACON) {
		struct dect_phy_mac_beacon_scan_params params = {
			.channel = channel,
			/* RX command duration is in seconds */
			.duration_secs = DIV_ROUND_UP(scan.time_ms, MSEC_PER_SEC),
			.expected_rssi_level = current_settings->rx.expected_rssi_level,
			.busy_rssi_limit = current_settings->rssi_scan.busy_threshold,
			.free_rssi_limit = current_settings->rssi_scan.free_threshold,
		};

		scan.deadline = k_uptime_get() + params.duration_secs * MSEC_PER_SEC +
				SCAN_RX_MARGIN_MS;
		return dect_phy_mac_ctrl_beacon_scan_start(&params);
	}

	struct dect_phy_rssi_scan_params params = {
		.channel = channel,
		.scan_time_ms = scan.time_ms,
		.busy_rssi_limit = current_settings->rssi_scan.busy_threshold,
		.free_rssi_limit = current_settings->rssi_scan.free_threshold,
		.result_verdict_type = DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT,
		.type_subslots_params = current_settings->rssi_scan.type_subslots_params,
		.suspend_scheduler = true,
		.only_allowed_channels = true,
	};

	atomic_set(&rssi_scan_done, 0);
	scan.deadline = k_uptime_get() + scan.time_ms + SCAN_RX_MARGIN_MS;
	return dect_phy_ctrl_rssi_scan_start(&params, rssi_scan_completed);
}

/* Called from the service work with the driver lock held */
static void scan_service(void)
{
	uint16_t channel;

	if (scan.kind == SCAN_NONE) {
		return;
	}
	if (scan.kind == SCAN_BEACON) {
		scan_results_flush();
	}
	if (scan.channel) {
		bool done = scan.kind == SCAN_BEACON ? !dect_phy_ctrl_rx_is_ongoing()
						     : atomic_get(&rssi_scan_done);

		if (!done && k_uptime_get() < scan.deadline) {
			return;
		}
		if (!done) {
			LOG_WRN("Scan on channel %d timed out", scan.channel);
			scan.failed = true;
			if (scan.kind == SCAN_BEACON) {
				dect_phy_ctrl_rx_stop();
			} else {
				dect_phy_ctrl_rssi_scan_stop();
			}
			scan_finish();
			return;
		}
		if (scan.kind == SCAN_RSSI) {
			if (atomic_get(&rssi_scan_status) == NRF_MODEM_DECT_PHY_SUCCESS) {
				rssi_scan_result_put(scan.channel);
			} else {
				scan.failed = true;
			}
			/* A one-shot scan stays a running command, which blocks other operations */
			dect_phy_ctrl_rssi_scan_stop();
		}
	}
	channel = scan_next_channel();
	if (!channel) {
		scan_finish();
		return;
	}
	scan.channel = channel;
	if (scan_channel_start(channel)) {
		LOG_WRN("Scan start on channel %d failed", channel);
		scan.failed = true;
		scan_finish();
	}
}

static uint32_t parent_sink_get(uint32_t parent)
{
	dect_phy_mac_route_info_t route;

	if (!dect_phy_mac_mesh_active()) {
		return parent;
	}
	(void)dect_phy_mac_mesh_route_get(&route);
	return route.sink ? route.sink : parent;
}

static int address_apply(void)
{
	uint32_t own = driver.settings.identities.transmitter_long_rd_id;

	sys_put_be32(own, driver.address);
	sys_put_be32(own, driver.address + 4);
	return net_if_set_link_addr(driver.iface, driver.address, sizeof(driver.address),
				    NET_LINK_UNKNOWN);
}

/* Project-specific: with Mesh, data to a new parent is refused until Mesh has evaluated the
 * parent route. Hold the parent association event at the head of the queue until then, so L2
 * does not send its first CDD request to an unusable route. The hold is bounded so that a
 * route that never becomes usable cannot block later association events.
 */
#define PARENT_ROUTE_HOLD_MS 1000

static bool parent_event_hold(const struct dect_association_changed_evt *event, uint32_t parent)
{
	int64_t now = k_uptime_get();

	if (event->association_change_type != DECT_ASSOCIATION_CREATED ||
	    event->neighbor_role != DECT_NEIGHBOR_ROLE_PARENT || event->long_rd_id != parent ||
	    dect_phy_mac_mesh_parent_route_usable(parent)) {
		driver.parent_hold_deadline = 0;
		return false;
	}
	if (!driver.parent_hold_deadline) {
		driver.parent_hold_deadline = now + PARENT_ROUTE_HOLD_MS;
	}
	if (now < driver.parent_hold_deadline) {
		return true;
	}
	driver.parent_hold_deadline = 0;
	LOG_WRN("Mesh route to parent %u not usable after %d ms", parent, PARENT_ROUTE_HOLD_MS);
	return false;
}

static void associations_update(void)
{
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	int parent_count = dect_phy_mac_client_parent_ids_get(parents);
	int count = dect_phy_mac_ft_assoc_long_rd_ids_get(children, ARRAY_SIZE(children));
	uint32_t parent = parent_count > 0 ? parents[0] : 0;
	struct dect_association_changed_evt event;
	bool held = false;

	/* The service is the only reader, so a peeked event is the one taken next */
	while (!k_msgq_peek(&association_events, &event)) {
		held = parent_event_hold(&event, parent);
		if (held) {
			break;
		}
		(void)k_msgq_get(&association_events, &event, K_NO_WAIT);
		if (event.association_change_type == DECT_ASSOCIATION_RELEASED) {
			dect_net_l2_association_removed(
				driver.iface, event.long_rd_id,
				event.association_released.release_cause,
				event.association_released.neighbor_initiated);
		} else if (event.association_change_type != DECT_ASSOCIATION_CREATED) {
			dect_mgmt_association_changed_evt(driver.iface, event);
		} else if (event.neighbor_role == DECT_NEIGHBOR_ROLE_PARENT) {
			struct dect_net_ipv6_prefix_config prefix = {0};

			sys_put_be32(parent_sink_get(event.long_rd_id), driver.address);
			net_if_set_link_addr(driver.iface, driver.address, sizeof(driver.address),
					     NET_LINK_UNKNOWN);
			dect_net_l2_parent_association_created(driver.iface, event.long_rd_id,
							     &prefix);
		} else {
			if (dect_net_l2_child_association_created(driver.iface, event.long_rd_id)) {
				dect_phy_mac_ft_assoc_release_start(
					event.long_rd_id, driver.settings.tx.max_mcs,
					driver.settings.tx.max_power_dbm);
			}
		}
	}
	/* Without associations the sink part of the link address is stale. Zephyr changes the
	 * link address only while the interface is not running, and L2 sets it dormant when
	 * the last association is removed.
	 */
	if (!parent_count && !count && net_if_is_dormant(driver.iface) &&
	    sys_get_be32(net_if_get_link_addr(driver.iface)->addr) !=
		    driver.settings.identities.transmitter_long_rd_id &&
	    !address_apply()) {
		dect_net_l2_settings_changed(driver.iface, &driver.settings);
	}
	driver.parent = held ? 0 : parent;
	driver.child_count = count;
	memcpy(driver.children, children, count * sizeof(children[0]));
}

/* ETSI TS 103 636-5 V2.2.1, Annex C.2.1: an FT advertises the sink and ASN of the CDC it holds,
 * and an RD requests the CDC again when its parent advertises a different sink or ASN. Only the
 * sink or a device with a parent holds a CDC to advertise.
 */
static void route_info_update(void)
{
	dect_phy_mac_route_info_t route;
	uint8_t asn = 0U;

	if (driver.parent || dect_common_settings_mac_backend_get()) {
		asn = dect_net_l2_cdd_application_sequence_get(driver.iface);
	}
	dect_phy_mac_mesh_application_sequence_set(asn);

	if (driver.parent != driver.route_parent) {
		driver.route_parent = driver.parent;
		driver.route_sink = 0U;
		driver.route_asn = 0U;
	}
	if (!driver.parent || !dect_phy_mac_mesh_neighbor_route_get(driver.parent, &route) ||
	    (route.sink == driver.route_sink && route.application_sequence == driver.route_asn)) {
		return;
	}
	driver.route_sink = route.sink;
	driver.route_asn = route.application_sequence;

	struct dect_route_info info = {
		.route_cost = route.cost,
		.application_sequence_number = route.application_sequence,
		.sink_address = route.sink,
	};

	dect_net_l2_parent_route_info_changed(driver.iface, driver.parent, &info);
}

static void service(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(service_work, service);

static enum nrf_modem_dect_phy_radio_mode configured_radio_mode(void)
{
	return dect_common_settings_ref_get()->common.startup_radio_mode;
}

static void service(struct k_work *work)
{
	int ret;
	bool trace = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE) &&
		atomic_cas(&connect_trace_pending, 1, 0);

	ARG_UNUSED(work);
	if (trace) {
		dect_mac_connect_trace("service: waiting for driver lock");
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	if (trace) {
		dect_mac_connect_trace("service: lock acquired, ready %d, activated %d, connect %d",
				       driver.ready, driver.activated, driver.connect);
	}
	if (!driver.ready) {
		goto again;
	}
	if (driver.connect && driver.deadline && k_uptime_get() >= driver.deadline) {
		driver.connect = false;
		driver.activate_pending = false;
		driver.deadline = 0;
		dect_phy_mac_mesh_stop();
		network_status(DECT_NETWORK_STATUS_FAILURE, -ETIMEDOUT);
	}
	if (!dect_phy_ctrl_runtime_ready()) {
		goto again;
	}
	if (driver.activate_pending && !driver.activated) {
		driver.activate_pending = false;
		dect_mac_connect_trace("service: radio activation begin");
		ret = dect_phy_ctrl_activate_cmd(configured_radio_mode());
		dect_mac_connect_trace("service: radio activation returned %d", ret);
		if (ret) {
			driver.connect = false;
			dect_mgmt_activate_done_evt(driver.iface, DECT_STATUS_OS_ERROR);
			network_status(DECT_NETWORK_STATUS_FAILURE, ret);
			goto again;
		}
		driver.activated = true;
		net_if_carrier_on(driver.iface);
		dect_mgmt_activate_done_evt(driver.iface, DECT_STATUS_OK);
	}
	if (driver.connect && driver.activated && !dect_phy_mac_mesh_active()) {
		dect_mac_connect_trace("service: Mesh start begin");
		ret = dect_phy_mac_mesh_start_auto(NULL, 0);
		dect_mac_connect_trace("service: Mesh start returned %d", ret);
		if (ret && ret != -EALREADY) {
			driver.connect = false;
			network_status(DECT_NETWORK_STATUS_FAILURE, ret);
		}
	}
	if (driver.activated) {
		scan_service();
	}
	if (trace) {
		dect_mac_connect_trace("service: association snapshot begin");
	}
	associations_update();
	route_info_update();
	if (trace) {
		dect_mac_connect_trace("service: association snapshot complete");
	}
	bool cluster = dect_phy_mac_cluster_beacon_is_running();

	if (driver.manual_cluster_start) {
		if (cluster) {
			driver.manual_cluster_start = false;
		} else if (!dect_phy_mac_ctrl_cluster_is_active()) {
			struct dect_cluster_start_resp_evt evt = {.status = DECT_STATUS_FAIL};

			driver.manual_cluster_start = false;
			dect_mgmt_cluster_created_evt(driver.iface, evt);
		}
	}
	if (cluster != driver.cluster) {
		driver.cluster = cluster;
		if (cluster) {
			struct dect_cluster_start_resp_evt evt = {
				.status = DECT_STATUS_OK,
				.cluster_channel = dect_phy_mac_cluster_beacon_channel_get(),
			};

			dect_mgmt_cluster_created_evt(driver.iface, evt);
		} else {
			driver.manual_cluster_stop = false;
			dect_mgmt_cluster_stopped_evt(driver.iface, DECT_STATUS_OK);
		}
	}
	if (driver.manual_cluster_stop && !cluster && !dect_phy_mac_ctrl_cluster_is_active()) {
		driver.manual_cluster_stop = false;
		dect_mgmt_cluster_stopped_evt(driver.iface, DECT_STATUS_OK);
	}
	bool connected = driver.connect &&
			 ((driver.settings.device_type & DECT_DEVICE_TYPE_PT) ? driver.parent != 0
									      : cluster);

	if (connected != driver.connected) {
		driver.connected = connected;
		if (connected) {
			driver.deadline = 0;
			network_status(driver.settings.device_type & DECT_DEVICE_TYPE_PT
					       ? DECT_NETWORK_STATUS_JOINED
					       : DECT_NETWORK_STATUS_CREATED,
				       0);
		} else {
			network_status(driver.settings.device_type & DECT_DEVICE_TYPE_PT
					       ? DECT_NETWORK_STATUS_UNJOINED
					       : DECT_NETWORK_STATUS_REMOVED,
				       0);
		}
	}
again:
	k_mutex_unlock(&driver_lock);
	if (trace) {
		dect_mac_connect_trace("service: driver lock released");
	}
	k_work_reschedule(&service_work, K_MSEC(100));
}

static int settings_read(const struct device *dev, struct dect_settings *out)
{
	ARG_UNUSED(dev);
	if (!out) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	*out = driver.settings;
	k_mutex_unlock(&driver_lock);
	return driver.ready ? 0 : -EIO;
}

static int settings_write(const struct device *dev, struct dect_settings *in)
{
	struct dect_settings next;
	bool mesh_active;
	bool mac_active;
	bool reactivate;
	int ret;

	ARG_UNUSED(dev);
	if (!in) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	in->cmd_params.failure_scope_bitmap_out = 0;
	mesh_active = dect_phy_mac_mesh_active();
	mac_active = driver.manual_cluster_start || driver.manual_cluster_stop ||
		     dect_phy_mac_ctrl_is_active();
	if (driver.activate_pending || driver.connect || mesh_active || mac_active) {
		ret = -EBUSY;
		LOG_WRN("Stop Mesh and radio operations before changing settings "
			"(activation pending %d, connection %d, Mesh %d, MAC %d)",
			driver.activate_pending, driver.connect, mesh_active, mac_active);
		if (mac_active) {
			struct dect_phy_mac_radio_status radio;

			dect_phy_mac_radio_status_get(&radio);
			LOG_WRN("MAC activity: client %d, external command %d, RX %d, "
				"radio reservations %u, operations %u, submitted %u, "
				"cancel pending %u",
				dect_phy_mac_client_is_active(),
				dect_phy_ctrl_ext_command_is_running(),
				dect_phy_ctrl_rx_is_ongoing(), radio.reservations,
				radio.operations, radio.submitted, radio.cancel_pending);
		}
		goto failed;
	}
	ret = dect_phy_mac_sample_settings_prepare(&driver.settings, in, &next);
	if (ret) {
		goto out;
	}
	reactivate = driver.activated &&
		     (next.band_nbr != driver.settings.band_nbr ||
		      next.performance_profile != driver.settings.performance_profile);
	if (reactivate) {
		ret = dect_phy_ctrl_deactivate_cmd();
		if (ret) {
			LOG_ERR("Cannot deactivate idle radio for settings update: %d", ret);
			goto failed;
		}
		driver.activated = false;
		net_if_carrier_off(driver.iface);
		dect_mgmt_deactivate_done_evt(driver.iface, DECT_STATUS_OK);
	}
	ret = dect_phy_mac_sample_settings_commit(&driver.settings, &next);
	if (!ret) {
		address_apply();
		dect_net_l2_settings_changed(driver.iface, &driver.settings);
	} else {
		LOG_ERR("Cannot persist settings: %d", ret);
	}
	if (reactivate) {
		/* If persistence failed, reactivate with the unchanged settings. */
		int activate_ret = dect_phy_ctrl_activate_cmd(configured_radio_mode());

		if (!activate_ret) {
			driver.activated = true;
			net_if_carrier_on(driver.iface);
		} else {
			LOG_ERR("Cannot reactivate radio after settings update: %d", activate_ret);
		}
		dect_mgmt_activate_done_evt(driver.iface,
					    activate_ret ? DECT_STATUS_OS_ERROR : DECT_STATUS_OK);
		if (!ret) {
			ret = activate_ret;
		}
	}
	if (ret) {
		goto failed;
	}
	goto out;
failed:
	in->cmd_params.failure_scope_bitmap_out = in->cmd_params.reset_to_driver_defaults
							 ? DECT_SETTINGS_WRITE_SCOPE_ALL
							 : in->cmd_params.write_scope_bitmap;
out:
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int activate(const struct device *dev)
{
	ARG_UNUSED(dev);
	k_mutex_lock(&driver_lock, K_FOREVER);
	if (!driver.ready) {
		k_mutex_unlock(&driver_lock);
		return -EIO;
	}
	driver.activate_pending = !driver.activated;
	k_mutex_unlock(&driver_lock);
	k_work_reschedule(&service_work, K_NO_WAIT);
	return 0;
}

static int connect(const struct device *dev)
{
	ARG_UNUSED(dev);
	dect_mac_connect_trace("connect: waiting for driver lock");
	k_mutex_lock(&driver_lock, K_FOREVER);
	dect_mac_connect_trace("connect: driver lock acquired");
	if (!driver.ready) {
		k_mutex_unlock(&driver_lock);
		return -EIO;
	}
	if (!driver.connect) {
		if (driver.manual_cluster_start || driver.manual_cluster_stop ||
		    scan.kind != SCAN_NONE || dect_phy_mac_ctrl_is_active()) {
			k_mutex_unlock(&driver_lock);
			return -EBUSY;
		}
		driver.connect = true;
		driver.activate_pending = !driver.activated;
		driver.deadline =
			CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TIMEOUT_SECONDS
				? k_uptime_get() +
					  CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TIMEOUT_SECONDS * 1000
				: 0;
	}
	k_mutex_unlock(&driver_lock);
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE)) {
		atomic_set(&connect_trace_pending, 1);
	}
	dect_mac_connect_trace("connect: scheduling service");
	k_work_reschedule(&service_work, K_NO_WAIT);
	dect_mac_connect_trace("connect: service queued");
	return 0;
}

static int disconnect(const struct device *dev)
{
	ARG_UNUSED(dev);
	k_mutex_lock(&driver_lock, K_FOREVER);
	driver.connect = false;
	driver.deadline = 0;
	driver.activate_pending = false;
	dect_phy_mac_mesh_stop();
	k_mutex_unlock(&driver_lock);
	k_work_reschedule(&service_work, K_NO_WAIT);
	return 0;
}

static int deactivate(const struct device *dev)
{
	int ret = disconnect(dev);

	if (ret) {
		return ret;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	if (driver.manual_cluster_start || driver.manual_cluster_stop ||
	    scan.kind != SCAN_NONE || dect_phy_mac_ctrl_is_active()) {
		ret = -EBUSY;
	} else if (driver.activated) {
		ret = dect_phy_ctrl_deactivate_cmd();
		if (!ret) {
			driver.activated = false;
			net_if_carrier_off(driver.iface);
			dect_mgmt_deactivate_done_evt(driver.iface, DECT_STATUS_OK);
		}
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int manual_check(void)
{
	if (!driver.ready) {
		return -EIO;
	}
	if (driver.connect || scan.kind != SCAN_NONE || dect_phy_mac_mesh_active()) {
		return -EBUSY;
	}
	return driver.activated ? 0 : -ENETDOWN;
}

static int associate(const struct device *dev, struct dect_associate_req_params *params)
{
	struct dect_phy_mac_nbr_info_list_item neighbor;
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	int ret;

	ARG_UNUSED(dev);
	if (!params || !params->target_long_rd_id || params->target_long_rd_id >= 0xfffffffdU) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = manual_check();
	if (!ret && (params->target_long_rd_id ==
			     driver.settings.identities.transmitter_long_rd_id ||
		     dect_phy_mac_ft_assoc_pt_is_associated(params->target_long_rd_id))) {
		ret = -EINVAL;
	}
	if (!ret && dect_phy_mac_client_association_ongoing()) {
		ret = -EBUSY;
	}
	if (!ret && dect_phy_mac_client_parent_ids_get(parents)) {
		ret = dect_phy_mac_client_associated_by_target_long_rd_id(
			      params->target_long_rd_id) ? -EALREADY : -EBUSY;
	}
	if (!ret && (!dect_phy_mac_nbr_info_snapshot(params->target_long_rd_id, &neighbor) ||
		     neighbor.nw_id_32bit != driver.settings.identities.network_id)) {
		ret = -ENOENT;
	}
	if (!ret) {
		struct dect_phy_mac_associate_params request = {
			.target_long_rd_id = params->target_long_rd_id,
			.mcs = driver.settings.tx.max_mcs,
			.tx_power_dbm = driver.settings.tx.max_power_dbm,
		};

		ret = dect_phy_mac_ctrl_associate(&request);
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int association_release(const struct device *dev, struct dect_associate_rel_params *params)
{
	int ret;

	ARG_UNUSED(dev);
	if (!params || !params->target_long_rd_id || params->target_long_rd_id >= 0xfffffffdU) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = manual_check();
	if (!ret) {
		struct dect_phy_mac_associate_params request = {
			.target_long_rd_id = params->target_long_rd_id,
			.mcs = driver.settings.tx.max_mcs,
			.tx_power_dbm = driver.settings.tx.max_power_dbm,
		};

		ret = dect_phy_mac_ctrl_dissociate(&request);
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int cluster_start(const struct device *dev, struct dect_cluster_start_req_params *params)
{
	int ret;

	ARG_UNUSED(dev);
	if (!params) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = manual_check();
	if (!ret && params->channel && !dect_common_utils_channel_is_supported(
		    driver.settings.band_nbr, params->channel, true)) {
		ret = -EINVAL;
	}
	if (!ret && (driver.manual_cluster_start || driver.manual_cluster_stop)) {
		ret = -EBUSY;
	}
	if (!ret) {
		struct dect_phy_mac_beacon_start_params request = {
			.beacon_channel = params->channel,
			.tx_power_dbm = dect_common_settings_mac_cluster_beacon_tx_power_get(),
			.cluster_max_tx_power_dbm =
				dect_common_settings_mac_cluster_max_tx_power_get(),
		};

		ret = dect_phy_mac_ctrl_cluster_beacon_start(&request);
		if (!ret) {
			driver.manual_cluster_start = true;
		}
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int cluster_stop(const struct device *dev, struct dect_cluster_stop_req_params *params)
{
	int ret;

	ARG_UNUSED(dev);
	ARG_UNUSED(params);
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = manual_check();
	if (!ret && (driver.manual_cluster_stop || !dect_phy_mac_ctrl_cluster_is_active())) {
		ret = -EALREADY;
	}
	if (!ret) {
		driver.manual_cluster_stop = true;
		dect_phy_mac_ctrl_cluster_beacon_stop(
			DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

/* The channel of the request is the Network Beacon channel, and 0 takes the channel of the
 * configuration (Kconfig and the nw_beacon.channel setting), see dect_phy_mac_nwb.h. A modem MAC
 * can also send the Network Beacon on additional channels, which this MAC does not.
 */
static int nw_beacon_start(const struct device *dev, struct dect_nw_beacon_start_req_params *params)
{
	int ret;

	ARG_UNUSED(dev);
	if (!params) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = manual_check();
	if (!ret && !dect_phy_mac_cluster_beacon_channel_get()) {
		ret = -EINVAL;
	}
	if (!ret && (params->additional_ch_count ||
		     (params->channel &&
		      !dect_common_utils_channel_is_supported(
			      dect_common_settings_ref_get()->common.band_nbr, params->channel,
			      true)))) {
		ret = -ENOTSUP;
	}
	if (!ret) {
		ret = dect_phy_mac_cluster_beacon_nw_start(params->channel);
	}
	k_mutex_unlock(&driver_lock);
	if (!ret) {
		dect_mgmt_nw_beacon_start_evt(driver.iface, DECT_STATUS_OK);
	}
	return ret;
}

static int nw_beacon_stop(const struct device *dev, struct dect_nw_beacon_stop_req_params *params)
{
	int ret;

	ARG_UNUSED(dev);
	ARG_UNUSED(params);
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = manual_check();
	if (!ret) {
		ret = dect_phy_mac_cluster_beacon_nw_stop();
	}
	k_mutex_unlock(&driver_lock);
	if (!ret) {
		dect_mgmt_nw_beacon_stop_evt(driver.iface, DECT_STATUS_OK);
	}
	return ret;
}

static int neighbor_list(const struct device *dev)
{
	struct dect_neighbor_list_evt event = {.status = DECT_STATUS_OK};
	uint32_t ids[2 * DECT_PHY_MAC_MAX_NEIGBORS + DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	int count;

	ARG_UNUSED(dev);
	k_mutex_lock(&driver_lock, K_FOREVER);
	if (!driver.ready) {
		k_mutex_unlock(&driver_lock);
		return -EIO;
	}
	count = dect_phy_mac_nbr_ids_get(ids);
	count += dect_phy_mac_client_parent_ids_get(ids + count);
	count += dect_phy_mac_ft_assoc_long_rd_ids_get(ids + count, DECT_PHY_MAC_FT_ASSOC_MAX_PTS);
	BUILD_ASSERT(ARRAY_SIZE(ids) <= ARRAY_SIZE(event.neighbor_long_rd_ids));
	for (int i = 0; i < count; i++) {
		bool duplicate = false;

		for (int j = 0; j < event.neighbor_count; j++) {
			duplicate |= ids[i] == event.neighbor_long_rd_ids[j];
		}
		if (!duplicate) {
			event.neighbor_long_rd_ids[event.neighbor_count++] = ids[i];
		}
	}
	k_mutex_unlock(&driver_lock);
	dect_mgmt_neighbor_list_evt(driver.iface, event);
	return 0;
}

static int scan_req(const struct device *dev, struct dect_scan_params *params,
		    dect_scan_result_cb_t cb)
{
	int ret;

	ARG_UNUSED(dev);
	if (!params || !cb || params->channel_scan_time_ms == 0 ||
	    params->channel_scan_time_ms > 60000) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = scan_check();
	if (!ret) {
		ret = scan_channels_set(params->band, params->channel_count, params->channel_list,
					ARRAY_SIZE(params->channel_list));
	}
	if (!ret) {
		k_msgq_purge(&scan_result_msgq);
		scan.time_ms = params->channel_scan_time_ms;
		scan.cb = cb;
		scan.kind = SCAN_BEACON;
		atomic_set(&scan_beacons_enabled, 1);
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int rssi_scan_req(const struct device *dev, struct dect_rssi_scan_params *params)
{
	int ret;

	ARG_UNUSED(dev);
	if (!params || params->frame_count_to_scan == 0) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	ret = scan_check();
	if (!ret) {
		ret = scan_channels_set(params->band, params->channel_count, params->channel_list,
					ARRAY_SIZE(params->channel_list));
	}
	if (!ret) {
		/* One frame is 10 ms */
		scan.time_ms = params->frame_count_to_scan * 10;
		scan.kind = SCAN_RSSI;
	}
	k_mutex_unlock(&driver_lock);
	return ret;
}

static int neighbor_info(const struct device *dev, struct dect_neighbor_info_req_params *params)
{
	struct dect_neighbor_info_evt evt = {.status = DECT_STATUS_RD_NOT_FOUND};
	struct dect_phy_mac_nbr_info_list_item nbr;
	struct dect_phy_mac_link_peer_info link;
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	bool cached, parent, child;

	ARG_UNUSED(dev);
	if (!params) {
		return -EINVAL;
	}
	evt.long_rd_id = params->long_rd_id;
	k_mutex_lock(&driver_lock, K_FOREVER);
	if (!driver.ready) {
		k_mutex_unlock(&driver_lock);
		return -EIO;
	}
	cached = dect_phy_mac_nbr_info_snapshot(params->long_rd_id, &nbr);
	parent = dect_phy_mac_client_associated_by_target_long_rd_id(params->long_rd_id);
	child = dect_phy_mac_ft_assoc_pt_is_associated(params->long_rd_id);
	if (cached || parent || child) {
		evt.status = DECT_STATUS_OK;
		evt.associated = parent || child;
		/* Beacons, so a cached neighbor or a parent, come only from FT-mode devices */
		evt.ft_mode = cached || parent || dect_phy_mac_ft_assoc_peer_is_ft(evt.long_rd_id);
		if (cached) {
			uint64_t now = dect_app_modem_time_now();

			evt.channel = nbr.channel;
			evt.network_id = nbr.nw_id_32bit;
			evt.time_since_last_rx_ms =
				now > nbr.time_rcvd_mdm_ticks
					? (uint32_t)MODEM_TICKS_TO_MS(now - nbr.time_rcvd_mdm_ticks)
					: 0;
			evt.last_rx_signal_info.transmit_power =
				dect_common_utils_dbm_to_phy_tx_power(nbr.beacon_tx_power_dbm);
			evt.valid_fields |= DECT_NEIGHBOR_INFO_VALID_LAST_SEEN |
					    DECT_NEIGHBOR_INFO_VALID_RX_POWER;
		} else {
			if (child && !evt.ft_mode) {
				evt.channel = dect_phy_mac_cluster_beacon_channel_get();
			}
			evt.network_id = current_settings->common.network_id;
		}
		if (evt.channel) {
			evt.valid_fields |= DECT_NEIGHBOR_INFO_VALID_CHANNEL;
		}
		if (dect_phy_mac_link_peer_info_get(evt.long_rd_id, &link)) {
			if (!cached || link.rx_age_ms <= evt.time_since_last_rx_ms) {
				evt.time_since_last_rx_ms = link.rx_age_ms;
				evt.last_rx_signal_info.transmit_power =
					dect_common_utils_dbm_to_phy_tx_power(link.peer_tx_dbm);
			}
			evt.valid_fields |= DECT_NEIGHBOR_INFO_VALID_LAST_SEEN |
					    DECT_NEIGHBOR_INFO_VALID_RX_POWER;
			if (link.rssi_valid) {
				evt.last_rx_signal_info.rssi_2 = link.rssi_2 / 2;
				evt.valid_fields |= DECT_NEIGHBOR_INFO_VALID_RX_RSSI;
			}
			if (link.snr_valid) {
				evt.last_rx_signal_info.snr = link.snr_x4 / 4;
				evt.valid_fields |= DECT_NEIGHBOR_INFO_VALID_RX_SNR;
			}
		}
	}
	k_mutex_unlock(&driver_lock);
	dect_mgmt_neighbor_info_evt(driver.iface, evt);
	return 0;
}

static int cluster_info(const struct device *dev)
{
	struct dect_cluster_info_evt evt = {
		.status = DECT_STATUS_OK,
		.valid_fields = DECT_CLUSTER_INFO_VALID_ASSOCIATIONS |
				DECT_CLUSTER_INFO_VALID_NEIGHBORS,
	};
	struct dect_cluster_status_info *info = &evt.status_info;
	struct dect_phy_rssi_scan_data_result res;
	uint32_t ids[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint32_t requests, failures;
	uint16_t channel;
	int count;

	ARG_UNUSED(dev);
	k_mutex_lock(&driver_lock, K_FOREVER);
	if (!driver.ready) {
		k_mutex_unlock(&driver_lock);
		return -EIO;
	}
	if (!dect_phy_mac_cluster_beacon_is_running()) {
		k_mutex_unlock(&driver_lock);
		return -ENOTCONN;
	}
	channel = dect_phy_mac_cluster_beacon_channel_get();
	count = dect_phy_mac_ft_assoc_long_rd_ids_get(ids, ARRAY_SIZE(ids));
	info->num_neighbors = count;
	for (int i = 0; i < count; i++) {
		info->num_ftpt_neighbors += dect_phy_mac_ft_assoc_peer_is_ft(ids[i]) ? 1 : 0;
	}
	dect_phy_mac_cluster_beacon_association_stats_get(&requests, &failures);
	info->num_association_requests = MIN(requests, UINT16_MAX);
	info->num_association_failures = MIN(failures, UINT16_MAX);
	info->rssi_result.channel = channel;
	if (!dect_phy_scan_rssi_results_get_by_channel(channel, &res)) {
		rssi_result_fill(&res, &info->rssi_result);
		evt.valid_fields |= DECT_CLUSTER_INFO_VALID_RSSI;
	}
	k_mutex_unlock(&driver_lock);
	dect_mgmt_cluster_info_evt(driver.iface, evt);
	return 0;
}

/* L2 keeps a direct child as the link-layer source when it relays data that the child sent
 * without a routing header.
 */
static uint32_t relay_source_get(struct net_pkt *pkt)
{
	const struct net_linkaddr *src = net_pkt_lladdr_src(pkt);
	uint32_t source;

	if (src->len != sizeof(source)) {
		return 0;
	}
	source = sys_get_be32(src->addr);
	return dect_phy_mac_ft_assoc_pt_is_associated(source) ? source : 0;
}

/* A full TX queue or MAC heap is a short overload of the radio. The sender is a network stack
 * thread, so it waits for room, which lets the TX packet pools of the stack fill and the
 * application feel the radio limit. MAC threads must not wait and get the error at once.
 */
extern struct k_work_q dect_phy_ctrl_work_q;

#define L2_TX_WAIT_COUNT 40U
#define L2_TX_WAIT_MS 5U

static struct {
	uint32_t waits;
	uint32_t giveups;
	uint32_t max_wait_ms;
} l2_tx_stats;

void dect_phy_mac_sample_l2_tx_stats_get(struct dect_phy_mac_sample_l2_tx_stats *out)
{
	struct net_buf_pool *tx_data = NULL;

	out->waits = l2_tx_stats.waits;
	out->giveups = l2_tx_stats.giveups;
	out->max_wait_ms = l2_tx_stats.max_wait_ms;
	net_pkt_get_info(NULL, NULL, NULL, &tx_data);
	out->tx_bufs_total = tx_data ? tx_data->buf_count : 0;
#if defined(CONFIG_NET_BUF_POOL_USAGE)
	out->tx_bufs_free = tx_data ? net_buf_get_available(tx_data) : 0;
	out->tx_bufs_max_used = tx_data ? net_buf_get_max_used(tx_data) : 0;
#else
	out->tx_bufs_free = out->tx_bufs_total;
	out->tx_bufs_max_used = 0;
#endif
}

static int send(const struct device *dev, struct net_pkt *pkt)
{
	uint8_t *buf;
	uint8_t *data;
	uint32_t destination;
	uint32_t source;
	size_t length;
	int ret;
	bool direct_parent;
	uint32_t attempt = 0U;

	ARG_UNUSED(dev);
	if (!pkt) {
		return -EINVAL;
	}
	length = net_pkt_get_len(pkt);
	if (!length || length > DECT_L2_SDU_MAX) {
		return -EMSGSIZE;
	}
	destination = dect_utils_lib_dst_long_rd_id_get_from_pkt_dst_addr(pkt);
	if (!destination) {
		return -EDESTADDRREQ;
	}
	source = relay_source_get(pkt);

again:
	k_mutex_lock(&driver_lock, K_FOREVER);
	/* With CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER only a parent without Mesh
	 * support gets data without a routing header. A Mesh parent gets the routing header of
	 * TS 103 636-5 V2.2.1 clause 5.2.8.4.1 and Annex C.2.2.1, also for data addressed to the
	 * parent itself. Without the option, data addressed to the parent is always direct.
	 */
	direct_parent = !source && driver.parent &&
			!dect_common_settings_mac_backend_get() &&
			((destination == DECT_PHY_MAC_ROUTE_BACKEND_ID &&
			  dect_phy_mac_mesh_parent_route_usable(driver.parent) &&
			  !dect_phy_mac_client_parent_mesh(driver.parent)) ||
			 (destination == driver.parent &&
			  (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER) ||
			   !dect_phy_mac_client_parent_mesh(driver.parent))));
	/* Headroom lets the route and SSR headers be written in place without another copy. */
	buf = dect_phy_mac_mem_alloc(direct_parent ?
				     length : DECT_PHY_MAC_ROUTE_TX_HEADROOM + length);
	if (!buf) {
		LOG_ERR("Cannot allocate TX packet copy (%zu bytes)", length);
		ret = -ENOMEM;
		goto exit;
	}
	data = direct_parent ? buf : buf + DECT_PHY_MAC_ROUTE_TX_HEADROOM;
	net_pkt_cursor_init(pkt);
	ret = net_pkt_read(pkt, data, length);
	if (ret) {
		goto exit;
	}
	if (!driver.activated || !(driver.connect || driver.parent || driver.cluster)) {
		ret = -ENETDOWN;
	} else if (dect_common_settings_mac_backend_get() &&
		   destination == DECT_PHY_MAC_ROUTE_BACKEND_ID) {
		/* The sink is the backend end point; do not loop off-net data back. */
		ret = -ENETUNREACH;
	} else if (dect_common_settings_mac_backend_get() && net_pkt_forwarding(pkt)) {
		ret = dect_phy_mac_route_downlink_tx_in_place(destination, data, length);
	} else if (source) {
		ret = dect_phy_mac_route_relay_tx_in_place(source, destination, data, length, 16);
	} else if (direct_parent) {
		ret = dect_phy_mac_ctrl_direct_tx(driver.parent, data, length);
		if (!ret && IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
			dect_phy_mac_cluster_beacon_harq_tx_prepare();
		}
	} else {
		ret = dect_phy_mac_route_tx_in_place(destination, data, length, 16);
	}
exit:
	dect_phy_mac_mem_free(buf);
	k_mutex_unlock(&driver_lock);
	if ((ret == -ENOBUFS || ret == -ENOMEM) && !k_is_in_isr() &&
	    k_current_get() != k_work_queue_thread_get(&dect_phy_ctrl_work_q)) {
		if (attempt == 0U) {
			l2_tx_stats.waits++;
		}
		if (attempt < L2_TX_WAIT_COUNT) {
			attempt++;
			k_sleep(K_MSEC(L2_TX_WAIT_MS));
			l2_tx_stats.max_wait_ms = MAX(l2_tx_stats.max_wait_ms,
						      attempt * L2_TX_WAIT_MS);
			goto again;
		}
		l2_tx_stats.giveups++;
	}
	return ret;
}

/* Time that the delivery of a received SDU waits for the network buffers. SDUs that were held for
 * the in-order delivery, for example behind a retransmitted PDU, come out together, and the
 * network stack frees the buffers of the first ones while the next one waits.
 */
#define L2_RX_ALLOC_WAIT_MS 30U

void dect_phy_mac_sample_recv(uint32_t source, uint32_t destination, const uint8_t *data,
			      uint16_t length)
{
	struct net_linkaddr src, dst;
	struct net_pkt *pkt;

	if (!driver.ready || !driver.activated || !length || length > DECT_L2_SDU_MAX) {
		return;
	}
	pkt = net_pkt_rx_alloc_with_buffer(driver.iface, length, AF_UNSPEC, 0,
					   k_is_in_isr() ? K_NO_WAIT : K_MSEC(L2_RX_ALLOC_WAIT_MS));
	if (!pkt) {
		return;
	}
	if (net_pkt_write(pkt, data, length)) {
		net_pkt_unref(pkt);
		return;
	}
	/* Group data keeps its group address, so that L2 does not relay it as data to this RD. */
	if (destination != DECT_PHY_MAC_ROUTE_BROADCAST_ID &&
	    !dect_phy_mac_route_is_mcast(destination)) {
		destination = driver.settings.identities.transmitter_long_rd_id;
	}
	dect_utils_lib_net_linkaddr_set_from_long_rd_id(&src, source);
	dect_utils_lib_net_linkaddr_set_from_long_rd_id(&dst, destination);
	net_linkaddr_set(net_pkt_lladdr_src(pkt), src.addr, src.len);
	net_linkaddr_set(net_pkt_lladdr_dst(pkt), dst.addr, dst.len);
	if (net_recv_data(driver.iface, pkt) < 0) {
		net_pkt_unref(pkt);
	}
}

void dect_phy_mac_sample_cdd_request_queued(uint32_t parent_long_rd_id)
{
	dect_phy_mac_client_cdd_request_queued(parent_long_rd_id);
}

static int status(const struct device *dev, struct dect_status_info *out)
{
	ARG_UNUSED(dev);
	if (!out) {
		return -EINVAL;
	}
	k_mutex_lock(&driver_lock, K_FOREVER);
	memset(out, 0, sizeof(*out));
	out->mdm_activated = driver.activated;
	out->cluster_channel = dect_phy_mac_cluster_beacon_channel_get();
	out->cluster_running = out->cluster_channel != 0;
	out->nw_beacon_running = dect_phy_mac_cluster_beacon_nw_running();
	out->parent_count = driver.parent ? 1 : 0;
	out->parent_associations[0].long_rd_id = driver.parent;
	out->child_count = MIN(driver.child_count, ARRAY_SIZE(out->child_associations));
	for (int i = 0; i < out->child_count; i++) {
		out->child_associations[i].long_rd_id = driver.children[i];
	}
	dect_phy_mac_mesh_status_get(&out->mesh);
	out->mesh.connection_requested = driver.connect;
	out->mesh.target_parent_long_rd_id = driver.settings.network_join.target_ft_long_rd_id;
	k_mutex_unlock(&driver_lock);

	struct dect_phy_mac_rd_id_stats rd_id;

	dect_phy_mac_rd_id_stats_get(&rd_id);
	out->rd_id.supported = true;
	out->rd_id.long_rd_id_conflicts = rd_id.long_conflicts;
	out->rd_id.last_long_rd_id = rd_id.last_long_rd_id;
	out->rd_id.last_short_rd_id = rd_id.last_short_rd_id;
	out->rd_id.last_channel = rd_id.last_channel;
	out->rd_id.short_rd_id_conflicts = rd_id.short_conflicts;
	out->rd_id.short_rd_id_regenerations = rd_id.short_regenerations;
	strcpy(out->fw_version_str, "Not available");
#if defined(CONFIG_MODEM_INFO)
	char version[MODEM_INFO_MAX_RESPONSE_SIZE + 1];
	int ret = modem_info_string_get(MODEM_INFO_FW_VERSION, version, sizeof(version));

	if (ret >= 0 && strlen(version) < sizeof(out->fw_version_str)) {
		strcpy(out->fw_version_str, version);
	}
#endif
	return 0;
}

static void iface_init(struct net_if *iface)
{
	int ret;

	driver.iface = iface;
	ret = dect_common_settings_init();
	if (!ret) {
		ret = dect_phy_mac_sample_settings_init(&driver.settings);
	}
	if (ret) {
		LOG_ERR("Settings initialization failed: %d", ret);
		return;
	}
	address_apply();
	net_if_set_name(iface, CONFIG_DECT_DEVICE_NAME);
	net_if_carrier_off(iface);
	net_if_dormant_on(iface);
	dect_net_l2_init(iface, &driver.settings);
	driver.ready = true;
	driver.activate_pending = driver.settings.auto_start.activate;
	k_work_reschedule(&service_work, K_MSEC(100));
}

static const struct dect_nr_hal_api api = {
	.iface_api.init = iface_init,
	.settings_read = settings_read,
	.settings_write = settings_write,
	.activate_req = activate,
	.deactivate_req = deactivate,
	.send = send,
	.status_info_get = status,
	.associate_req = associate,
	.associate_release = association_release,
	.cluster_start_req = cluster_start,
	.cluster_stop_req = cluster_stop,
	.nw_beacon_start_req = nw_beacon_start,
	.nw_beacon_stop_req = nw_beacon_stop,
	.neighbor_list_req = neighbor_list,
	.network_create_req = connect,
	.network_join_req = connect,
	.network_remove_req = disconnect,
	.network_unjoin_req = disconnect,
	.scan = scan_req,
	.rssi_scan = rssi_scan_req,
	.neighbor_info_req = neighbor_info,
	.cluster_info_req = cluster_info,
};

NET_DEVICE_INIT(dect_phy_mac_sample, CONFIG_DECT_DEVICE_NAME, NULL, NULL, NULL, NULL,
		CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &api, DECT_L2, NET_L2_GET_CTX_TYPE(DECT_L2),
		DECT_MTU);

#if defined(CONFIG_NET_CONNECTION_MANAGER)
#include <net/dect/dect_net_l2_conn_mgr.h>
CONNECTIVITY_DECT_MGMT_BIND(dect_phy_mac_sample);
#endif
