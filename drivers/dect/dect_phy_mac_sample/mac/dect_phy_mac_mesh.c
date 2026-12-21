/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <string.h>
#include <zephyr/random/random.h>
#include <net/dect/dect_mesh_status.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_app_time.h"
#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_phy_api_scheduler.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_nwb.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_radio.h"

extern struct k_work_q dect_phy_ctrl_work_q;

#define MESH_CANDIDATE_LIFETIME_MS (3 * DECT_PHY_MAC_CLUSTER_BEACON_MAX_INTERVAL_MS)
#define MESH_RETRY_MS 30000
#define MESH_SCAN_MS 480
#define MESH_SCAN_MIN_MS 20
/* Sweep the longest supported period; shorter nondivisor periods also precess. */
#define MESH_SCAN_PERIOD_MS DECT_PHY_MAC_CLUSTER_BEACON_MAX_INTERVAL_MS
#define MESH_SCAN_FULL_MS (MESH_SCAN_PERIOD_MS + 2 * DECT_RADIO_FRAME_DURATION_MS)
#define MESH_SCAN_SETTLE_MS 50
/* A scan of the Network Beacon channel is repeated this often while the sweep goes on. */
#define MESH_NWB_RESCAN_MS 30000
#define MESH_TARGET_NWB_SEARCH_MS 60000
/* A scan for an announced Cluster Beacon starts two frames before it and ends three frames after
 * it, which covers the clock error between the RDs over the time to next.
 */
#define MESH_NWB_LEAD_FRAMES 2
#define MESH_NWB_SCAN_MS (5 * DECT_RADIO_FRAME_DURATION_MS)
#define MESH_GAP_SWEEP_SCANS DIV_ROUND_UP(MESH_SCAN_PERIOD_MS, MESH_SCAN_MS / 2)
#define MESH_RECOVERY_PAUSE_MS 30000
#define MESH_RECOVERY_DRAIN_WARN_MS 5000
#define MESH_STOP_RELEASE_TIMEOUT_MS 30000
#define MESH_SINK_HOLD_MS (CONFIG_DECT_PHY_MAC_SAMPLE_MESH_SINK_HOLD_TIME * MSEC_PER_SEC)
/* Valid Long RD IDs are 1 to this value minus one; 0xfffffffe is the backend and 0xffffffff
 * the broadcast identifier.
 */
#define MESH_RD_ID_RESERVED_MIN 0xfffffffdU
/* A route with this cost or more is not used. 255 means unreachable, and the limit keeps the
 * cost of this RD (parent cost plus one) below it.
 */
#define MESH_ROUTE_COST_LIMIT 254

BUILD_ASSERT(MESH_SINK_HOLD_MS > MESH_CANDIDATE_LIFETIME_MS,
	     "Sink hold time must exceed the Mesh candidate lifetime");

enum mesh_recovery_state {
	MESH_RECOVERY_IDLE,
	MESH_RECOVERY_DISCOVERY,
	MESH_RECOVERY_RESTORING,
};

static K_MUTEX_DEFINE(mesh_control);
static struct k_spinlock mesh_lock;
static struct {
	bool config_enabled;
	bool enabled;
	bool advertising;
	bool reachable;
	bool automatic;
	bool auto_band;
	bool auto_cluster_owned;
	bool auto_cluster_stopped;
	bool stopping;
	bool stop_children_started;
	bool stop_cluster;
	bool stop_cluster_requested;
	bool stop_parent_release;
	uint32_t stop_parent;
	int64_t stop_deadline;
	uint16_t band_cursor;
	uint16_t recovery_band_cursor;
	uint16_t last_parent_channel;
	bool last_parent_probe;
	uint64_t band_phase;
	bool band_phase_valid;
	int64_t cluster_retry_after;
	uint16_t channels[DECT_PHY_MAC_MESH_MAX_CHANNELS];
	uint8_t channel_count;
	uint8_t next_channel;
	bool scan_phase_valid[DECT_PHY_MAC_MESH_MAX_CHANNELS];
	uint64_t scan_phase[DECT_PHY_MAC_MESH_MAX_CHANNELS];
	struct dect_phy_mac_mesh_feasible feasible;
	dect_phy_mac_route_info_t route;
	uint32_t parent;
	uint32_t attempting;
	uint32_t owned_parent;
	bool scan_pending;
	bool scan_done;
	int64_t scan_ready;
	int scan_status;
	uint32_t scan_handle;
	int64_t scan_deadline;
	uint16_t scan_channel;
	uint64_t scan_start;
	uint16_t scan_duration_ms;
	uint32_t scans_scheduled;
	uint32_t scans_completed;
	uint32_t scan_beacons;
	/* The FT whose announced Cluster Beacon the scan in progress waits for, or 0 */
	uint32_t scan_nwb_peer;
	int64_t nwb_scan_after;
	int64_t target_nwb_search_until;
	enum mesh_recovery_state recovery;
	uint32_t gap_scans;
	uint32_t scan_failures;
	int64_t recovery_deadline;
	int64_t recovery_retry_after;
	int64_t drain_warning;
	uint64_t recovery_start;
	bool recovery_attempted;
	int64_t sink_hold_deadline;
	bool sink_hold_searched;
	struct {
		bool used;
		uint32_t peer;
		uint16_t short_id;
		uint16_t channel;
		uint64_t time;
		int64_t seen;
		int64_t retry_after;
		dect_phy_mac_route_info_t route;
		int16_t rssi_2;
		int8_t tx_power_dbm;
		uint8_t min_quality;
	} candidates[DECT_PHY_MAC_MAX_NEIGBORS];
} mesh;
static uint32_t next_mesh_handle = DECT_PHY_MAC_MESH_SCAN_HANDLE_START;
static atomic_t mesh_trace_pending;
/* ASN of the CDC served to children, kept across Mesh restarts; protected by mesh_lock. */
static uint8_t mesh_application_sequence;

static void mesh_worker(struct k_work *work);
static void mesh_stop_progress(void);
static bool mesh_route_is_feasible(const dect_phy_mac_route_info_t *route,
				  const struct dect_phy_mac_mesh_feasible *bound);
static K_WORK_DELAYABLE_DEFINE(mesh_work, mesh_worker);

bool dect_phy_mac_mesh_active(void)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	bool active = mesh.enabled || mesh.stopping || mesh.scan_pending ||
		mesh.recovery != MESH_RECOVERY_IDLE;

	k_spin_unlock(&mesh_lock, key);
	return active;
}

bool dect_phy_mac_mesh_stopping(void)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	bool stopping = mesh.stopping;

	k_spin_unlock(&mesh_lock, key);
	return stopping;
}

bool dect_phy_mac_mesh_route_get(dect_phy_mac_route_info_t *info)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	bool present = mesh.config_enabled && mesh.advertising;

	*info = mesh.route;
	if (!mesh.reachable) {
		info->cost = UINT8_MAX;
	}
	/* An FT advertises the sink and ASN of the CDC it holds,
	 * ETSI TS 103 636-5 V2.2.1, Annex C.2.1.1.
	 */
	info->application_sequence = mesh_application_sequence;
	k_spin_unlock(&mesh_lock, key);
	return present;
}

void dect_phy_mac_mesh_application_sequence_set(uint8_t application_sequence)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	mesh_application_sequence = application_sequence;
	k_spin_unlock(&mesh_lock, key);
}

bool dect_phy_mac_mesh_neighbor_route_get(uint32_t peer, dect_phy_mac_route_info_t *route)
{
	int64_t now = k_uptime_get();
	bool found = false;
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	for (int i = 0; peer && mesh.config_enabled && i < ARRAY_SIZE(mesh.candidates); i++) {
		if (mesh.candidates[i].used && mesh.candidates[i].peer == peer &&
		    now - mesh.candidates[i].seen <= MESH_CANDIDATE_LIFETIME_MS) {
			*route = mesh.candidates[i].route;
			found = true;
			break;
		}
	}
	k_spin_unlock(&mesh_lock, key);
	return found;
}

void dect_phy_mac_mesh_parent_lost(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	if (peer && mesh.parent == peer) {
		mesh.recovery_band_cursor = 0;
		mesh.last_parent_channel = 0;
		for (int i = 0; i < ARRAY_SIZE(mesh.candidates); i++) {
			if (mesh.candidates[i].used && mesh.candidates[i].peer == peer) {
				mesh.last_parent_channel = mesh.candidates[i].channel;
				break;
			}
		}
		mesh.last_parent_probe = mesh.last_parent_channel != 0;
		if (mesh.auto_band && dect_common_settings_mac_nw_join_target_get()) {
			mesh.target_nwb_search_until = k_uptime_get() + MESH_TARGET_NWB_SEARCH_MS;
		}
		mesh.reachable = false;
		mesh.parent = 0;
	}
	k_spin_unlock(&mesh_lock, key);
}

void dect_phy_mac_mesh_parent_associated(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	bool wake = peer && mesh.enabled;

	k_spin_unlock(&mesh_lock, key);
	/* Evaluate the new parent route now instead of at the next periodic run, because data
	 * to the parent is refused until the route is usable.
	 */
	if (wake) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work, K_NO_WAIT);
	}
}

void dect_phy_mac_mesh_parent_heard(uint16_t short_id)
{
	int64_t now = k_uptime_get();
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	for (int i = 0; mesh.enabled && mesh.parent && i < ARRAY_SIZE(mesh.candidates); i++) {
		if (mesh.candidates[i].used && mesh.candidates[i].peer == mesh.parent &&
		    mesh.candidates[i].short_id == short_id) {
			mesh.candidates[i].seen = now;
		}
	}
	k_spin_unlock(&mesh_lock, key);
}

bool dect_phy_mac_mesh_parent_route_usable(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	bool usable = !mesh.enabled || (mesh.reachable && mesh.parent == peer);

	k_spin_unlock(&mesh_lock, key);
	return usable;
}

void dect_phy_mac_mesh_parent_rejected(uint32_t peer, uint8_t reject_time)
{
	static const uint16_t seconds[] = {0, 5, 10, 30, 60, 120, 180, 300, 600};
	uint32_t wait_ms = reject_time < ARRAY_SIZE(seconds) ?
		seconds[reject_time] * MSEC_PER_SEC : 600 * MSEC_PER_SEC;

	if (reject_time >= ARRAY_SIZE(seconds)) {
		dect_mac_warn("Parent %u used reserved reject timer %u; waiting 600 seconds",
			  peer, reject_time);
	}
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	for (int i = 0; i < ARRAY_SIZE(mesh.candidates); i++) {
		if (mesh.enabled && mesh.candidates[i].used && mesh.candidates[i].peer == peer) {
			mesh.candidates[i].retry_after = k_uptime_get() +
				MAX(wait_ms, MESH_RETRY_MS);
		}
	}
	k_spin_unlock(&mesh_lock, key);
}

static bool mesh_radio_quality_is_sufficient(int16_t rssi_2, uint8_t min_quality)
{
	/* ETSI TS 103 636-4 V2.2.1, clause 5.1.4: RSSI-2 >= sensitivity + MIN_QUALITY.
	 * Compare in half-dBm; MIN_QUALITY has 3 dB steps per Table 6.4.2.3-1.
	 */
	int threshold_2 = 2 * (dect_common_settings_mac_min_sensitivity_get() +
			       3 * min_quality);

	return rssi_2 != NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED && rssi_2 >= threshold_2;
}

/* The cost of the link to a candidate, which an RD adds to the route cost that the candidate
 * advertises to get its own route cost. ETSI TS 103 636-4 V2.2.1, clause 5.1.4 lets the RD
 * calculate its own route cost to each detected RD and select the lowest, and clause 6.4.3.2
 * leaves the calculation to the implementation, with the rule that every hop adds at least one.
 * The cost is 1 for a link that is at least CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_GOOD_MARGIN dB
 * over the minimum quality level of clause 5.1.4, and it grows by 1 for each started
 * CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_COST_STEP dB below that. A step of 0 uses 1 for every
 * link, which gives the hop count. The cost is also 1 when the RSSI-2 was not measured, because
 * there is nothing to rate.
 */
static uint32_t mesh_link_cost(int16_t rssi_2, uint8_t min_quality)
{
	const int step_2 = 2 * CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_COST_STEP;

	if (!step_2 || rssi_2 == NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED) {
		return 1;
	}

	int quality_2 = 2 * (dect_common_settings_mac_min_sensitivity_get() + 3 * min_quality);
	int missing_2 = 2 * CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_GOOD_MARGIN -
		(rssi_2 - quality_2);

	return missing_2 > 0 ? 1 + DIV_ROUND_UP(missing_2, step_2) : 1;
}

/* The bound for the selection of a parent by an RD that has none. The RD may also take a
 * candidate that advertises the cost of the bound, which is the advertised cost of the RD itself,
 * so a parent with a poor link can give way to the next best route. Such a candidate is no
 * descendant of the RD, because every hop adds at least one to the advertised cost (clause
 * 6.4.3.2), so the descendants advertise more than the bound. A parent that is tracked keeps
 * the strict bound.
 */
static struct dect_phy_mac_mesh_feasible mesh_selection_bound(
	const struct dect_phy_mac_mesh_feasible *bound)
{
	struct dect_phy_mac_mesh_feasible selection = *bound;

	if (selection.sink && selection.cost < UINT8_MAX) {
		selection.cost++;
	}
	return selection;
}

void dect_phy_mac_mesh_observe(uint32_t network, uint32_t peer, uint16_t short_id,
			       uint16_t channel, uint64_t time,
			       const dect_phy_mac_route_info_t *info,
			       int16_t rssi_2, uint8_t min_quality, int8_t tx_power_dbm)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	dect_phy_mac_route_info_t direct_route = {.sink = peer, .cost = 0};
	const struct dect_phy_mac_mesh_feasible no_bound = {0};
	int64_t now = k_uptime_get();
	int slot = -1;
	bool report = false;
	bool feasible = false;
	bool cooling_down = false;
	bool wake = false;
	bool withdrawn = false;
	uint32_t bound_sink = 0;
	uint8_t bound_cost = 0;
	bool quality_sufficient = mesh_radio_quality_is_sufficient(rssi_2, min_quality);
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	const dect_phy_mac_route_info_t *route = mesh.config_enabled ? info : &direct_route;

	if (!mesh.enabled || network != settings->common.network_id || !peer ||
	    peer >= 0xfffffffdU || peer == settings->common.transmitter_id ||
	    !short_id || short_id == UINT16_MAX || !route) {
		goto exit;
	}
	bool allowed = mesh.auto_band &&
		dect_common_utils_channel_is_supported(settings->common.band_nbr, channel, true);

	for (int i = 0; i < mesh.channel_count; i++) {
		allowed |= mesh.channels[i] == channel;
	}
	if (!allowed) {
		goto exit;
	}
	for (int i = 0; i < ARRAY_SIZE(mesh.candidates); i++) {
		if (mesh.candidates[i].used && mesh.candidates[i].peer == peer) {
			slot = i;
			break;
		}
		if (slot < 0 && (!mesh.candidates[i].used ||
		    (now - mesh.candidates[i].seen > MESH_CANDIDATE_LIFETIME_MS &&
		     now >= mesh.candidates[i].retry_after))) {
			slot = i;
		}
	}
	if (slot < 0 || (mesh.candidates[slot].used &&
	    mesh.candidates[slot].peer == peer && mesh.candidates[slot].time >= time)) {
		goto exit;
	}
	report = !mesh.candidates[slot].used || mesh.candidates[slot].peer != peer ||
		mesh.candidates[slot].route.sink != route->sink ||
		mesh.candidates[slot].route.cost != route->cost ||
		mesh_radio_quality_is_sufficient(mesh.candidates[slot].rssi_2,
						mesh.candidates[slot].min_quality) !=
			quality_sufficient ||
		now - mesh.candidates[slot].seen > MESH_CANDIDATE_LIFETIME_MS;
	if (mesh.candidates[slot].peer != peer) {
		memset(&mesh.candidates[slot], 0, sizeof(mesh.candidates[slot]));
	}
	mesh.candidates[slot].used = true;
	mesh.candidates[slot].peer = peer;
	mesh.candidates[slot].short_id = short_id;
	mesh.candidates[slot].channel = channel;
	mesh.candidates[slot].time = time;
	mesh.candidates[slot].seen = now;
	mesh.candidates[slot].route = *route;
	mesh.candidates[slot].rssi_2 = rssi_2;
	mesh.candidates[slot].min_quality = min_quality;
	mesh.candidates[slot].tx_power_dbm = tx_power_dbm;
	/* A configured join target is followed whatever its route is, see mesh_run() */
	const struct dect_phy_mac_mesh_feasible selection_bound =
		mesh_selection_bound(&mesh.feasible);

	feasible = !mesh.config_enabled ||
		(mesh_route_is_feasible(route, dect_common_settings_mac_nw_join_target_get() ?
					&no_bound : mesh.parent ? &mesh.feasible :
					&selection_bound) &&
		 (route->cost || route->sink == peer));
	cooling_down = now < mesh.candidates[slot].retry_after;
	if (mesh.scan_pending && time >= mesh.scan_start &&
	    time - mesh.scan_start < MS_TO_MODEM_TICKS(mesh.scan_duration_ms)) {
		mesh.scan_beacons++;
	}
	/* Withdraw promptly when a tracked parent withdraws or violates feasibility. */
	if (peer == mesh.parent &&
	    mesh.config_enabled &&
	    (route->sink != mesh.feasible.sink || route->cost >= mesh.feasible.cost)) {
		withdrawn = mesh.reachable;
		bound_sink = mesh.feasible.sink;
		bound_cost = mesh.feasible.cost;
		mesh.reachable = false;
	}
	wake = feasible && !cooling_down;
exit:
	k_spin_unlock(&mesh_lock, key);
	if (withdrawn) {
		dect_mac_warn("Mesh parent %u withdrew its route: sink %u, cost %u "
			      "(bound: sink %u, cost below %u)", peer, route->sink, route->cost,
			      bound_sink, bound_cost);
	}
	if (wake) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work, K_NO_WAIT);
	}
	if (report) {
		dect_mac_print("Mesh candidate %u: channel %u, sink %u, cost %u, "
			   "feasible %s, retry wait %s, radio quality %s",
			   peer, channel, route->sink, route->cost,
			   feasible ? "yes" : "no", cooling_down ? "yes" : "no",
			   quality_sufficient ? "yes" : "no");
	}
}

static void mesh_scan_complete(struct dect_phy_common_op_completed_params *params,
				uint64_t frame_time)
{
	bool wake = false;
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	if (mesh.scan_pending && mesh.scan_handle == params->handle) {
		mesh.scan_done = true;
		mesh.scan_status = params->status;
		mesh.scan_ready = k_uptime_get() + MESH_SCAN_SETTLE_MS;
		wake = mesh.enabled;
	}
	k_spin_unlock(&mesh_lock, key);
	dect_mac_connect_trace("Mesh RX completion: handle %u, status %d, wake %d",
			       params->handle, params->status, wake);
	if (wake) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work,
					   K_MSEC(MESH_SCAN_SETTLE_MS));
	}
}

static void mesh_scan_cancel(uint32_t handle)
{
	dect_phy_api_scheduler_list_item_remove_dealloc_by_phy_op_handle(handle);
	int ret = nrf_modem_dect_phy_cancel(handle);

	if (ret) {
		dect_mac_warn("Mesh scan %u cancellation not accepted: %d", handle, ret);
	}
}

/* Schedules a scan. A target_time is the start of an announced Cluster Beacon of target_peer, and
 * the scan then covers only that Cluster Beacon, at the exact time. A force_full scan covers the
 * longest cluster period, for the Network Beacon channel.
 */
static int mesh_scan_schedule(uint16_t channel, uint64_t target_time, uint32_t target_peer,
			      bool force_full)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	bool trace = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE) &&
		mesh.scans_scheduled == 0;

	if (trace) {
		dect_mac_connect_trace("discovery: latency/time snapshot begin, channel %u",
				       channel);
	}
	uint64_t now = dect_app_modem_time_now();
	uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
			      dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
	if (trace) {
		dect_mac_connect_trace("discovery: entropy begin");
	}
	uint32_t jitter_ms = sys_rand32_get() % 200;

	if (trace) {
		dect_mac_connect_trace("discovery: entropy complete");
	}
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_DISCOVERY, .generation = next_mesh_handle},
		.start = now + MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS) +
			MS_TO_MODEM_TICKS(jitter_ms) +
			dect_phy_ctrl_modem_latency_for_next_op_get(false) +
			US_TO_MODEM_TICKS(settings->scheduler.scheduling_delay_us),
		.duration = MS_TO_MODEM_TICKS(MESH_SCAN_MS),
		.channel = channel,
	};
	dect_phy_mac_radio_token_t token;
	struct dect_phy_api_scheduler_list_item_config *conf;
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	int channel_slot = -1;
	uint16_t duration_ms = MESH_SCAN_MS;
	uint64_t requested_start;
	uint64_t period = MS_TO_MODEM_TICKS(MESH_SCAN_PERIOD_MS);
	k_spinlock_key_t key;
	int ret;

	if (margin > UINT32_MAX || window.start < now) {
		return -ERANGE;
	}
	window.before = margin;
	window.after = margin;
	if (trace) {
		dect_mac_connect_trace("discovery: parent snapshot and radio availability begin");
	}
	bool full_scan = !dect_phy_mac_cluster_beacon_is_running() &&
		!dect_phy_mac_cluster_beacon_direct_active() &&
		dect_phy_mac_client_parent_ids_get(parents) == 0;

	if (target_time) {
		/* The exact time: another time would miss the Cluster Beacon. */
		uint64_t lead = MESH_NWB_LEAD_FRAMES * DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

		/* The random delay of the sweep is not needed for an exact time. */
		if (target_time < window.start - MS_TO_MODEM_TICKS(jitter_ms) + lead) {
			return -ETIME;
		}
		window.start = target_time - lead;
		duration_ms = MESH_NWB_SCAN_MS;
		window.duration = MS_TO_MODEM_TICKS(duration_ms);
		requested_start = window.start;
		full_scan = false;
		goto reserve;
	}
	full_scan = full_scan || force_full;
	if (full_scan || mesh.recovery == MESH_RECOVERY_DISCOVERY) {
		window.duration = MS_TO_MODEM_TICKS(MESH_SCAN_FULL_MS);
		full_scan = mesh.recovery == MESH_RECOVERY_DISCOVERY ||
			dect_phy_mac_radio_available(&window);
		if (!full_scan) {
			window.duration = MS_TO_MODEM_TICKS(MESH_SCAN_MS);
		}
	}
	if (trace) {
		dect_mac_connect_trace("discovery: radio availability complete; phase lock begin");
	}
	key = k_spin_lock(&mesh_lock);

	for (int i = 0; i < mesh.channel_count; i++) {
		if (mesh.channels[i] == channel) {
			channel_slot = i;
			break;
		}
	}

	if (window.start > UINT64_MAX - 2 * period) {
		k_spin_unlock(&mesh_lock, key);
		return -ERANGE;
	}
	if (!full_scan && channel_slot >= 0 && mesh.scan_phase_valid[channel_slot]) {
		uint64_t phase = window.start % period;
		uint64_t target = mesh.scan_phase[channel_slot];

		window.start += target >= phase ? target - phase : period - (phase - target);
	}
	k_spin_unlock(&mesh_lock, key);
	if (trace) {
		dect_mac_connect_trace("discovery: phase lock released");
	}
	requested_start = window.start;
	duration_ms = full_scan ? MESH_SCAN_FULL_MS : MESH_SCAN_MS;

	/* Keep the requested phase when a shorter RX fits the remaining gap. */
	while (!full_scan && !dect_phy_mac_radio_available(&window) &&
	       duration_ms > MESH_SCAN_MIN_MS) {
		duration_ms -= DECT_RADIO_FRAME_DURATION_MS;
		window.duration = MS_TO_MODEM_TICKS(duration_ms);
	}
	if (!full_scan && !dect_phy_mac_radio_available(&window)) {
		/* A full scan may not fit anywhere at short cluster periods. Find a
		 * minimum-sized gap first, then use as much of that gap as possible.
		 */
		uint64_t latest = window.start + period;

		while (window.start < latest && !dect_phy_mac_radio_available(&window)) {
			window.start += DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
		}
		duration_ms = MESH_SCAN_MS;
		window.duration = MS_TO_MODEM_TICKS(duration_ms);
		while (duration_ms > MESH_SCAN_MIN_MS &&
		       !dect_phy_mac_radio_available(&window)) {
			duration_ms -= DECT_RADIO_FRAME_DURATION_MS;
			window.duration = MS_TO_MODEM_TICKS(duration_ms);
		}
	}

reserve:
	/* Availability is advisory; atomic admission still protects accepted airtime. */
	if (trace) {
		dect_mac_connect_trace("discovery: radio reservation begin");
	}
	if (target_time) {
		ret = dect_phy_mac_radio_reserve(&window, &token);
	} else {
		ret = dect_phy_mac_radio_reserve_next(&window,
			window.start + period, DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS,
			&token);
	}
	if (trace) {
		dect_mac_connect_trace("discovery: radio reservation returned %d", ret);
	}
	if (ret) {
		return ret;
	}
	if (trace) {
		dect_mac_connect_trace("discovery: scheduler allocation begin");
	}
	struct dect_phy_api_scheduler_list_item *item =
		dect_phy_api_scheduler_list_item_alloc_rx_element(&conf);

	if (trace) {
		dect_mac_connect_trace("discovery: scheduler allocation %s",
				       item ? "complete" : "failed");
	}
	if (!item) {
		dect_phy_mac_radio_release(token);
		return -ENOMEM;
	}
	/* Same value as the radio owner generation: next_mesh_handle stays in range */
	item->phy_op_handle = dect_phy_ops_handle_next(&next_mesh_handle,
						       DECT_PHY_MAC_MESH_SCAN_HANDLE_START,
						       DECT_PHY_MAC_MESH_SCAN_HANDLE_END);
	uint32_t handle = item->phy_op_handle;

	conf->frame_time = window.start;
	conf->channel = channel;
	conf->subslot_used = true;
	conf->length_subslots = duration_ms / 10 * DECT_RADIO_FRAME_SUBSLOT_COUNT;
	conf->rx.mode = NRF_MODEM_DECT_PHY_RX_MODE_CONTINUOUS;
	conf->rx.network_id = settings->common.network_id;
	conf->rx.filter.is_short_network_id_used = true;
	conf->rx.filter.short_network_id = settings->common.network_id & 0xff;
	conf->rx.filter.receiver_identity = settings->common.short_rd_id;
	conf->rx.expected_rssi_level = settings->rx.expected_rssi_level;
	conf->duration = window.duration;
	conf->cb_op_completed = mesh_scan_complete;
	conf->radio_reservation = token;
	conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
	conf->cb_radio_retire = dect_phy_mac_radio_retire;
	conf->cb_radio_release = dect_phy_mac_radio_release;
	if (trace) {
		dect_mac_connect_trace("discovery: scan state lock begin");
	}
	key = k_spin_lock(&mesh_lock);

	mesh.scan_handle = item->phy_op_handle;
	mesh.scan_pending = true;
	mesh.scan_done = false;
	mesh.scan_channel = channel;
	mesh.scan_start = window.start;
	mesh.scan_duration_ms = duration_ms;
	mesh.scan_beacons = 0;
	mesh.scan_nwb_peer = target_peer;
	mesh.scan_deadline = k_uptime_get() +
		MODEM_TICKS_TO_MS(window.start - now) + duration_ms + 2000;
	k_spin_unlock(&mesh_lock, key);
	if (trace) {
		dect_mac_connect_trace("discovery: state published; scheduler add begin");
	}
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		key = k_spin_lock(&mesh_lock);
		mesh.scan_pending = false;
		k_spin_unlock(&mesh_lock, key);
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -EBUSY;
	}
	if (trace) {
		dect_mac_connect_trace("discovery: scheduler add complete");
	}
	key = k_spin_lock(&mesh_lock);
	if (!full_scan && channel_slot >= 0) {
		/* Advance from the admitted phase, not repeatedly from the start of a gap. */
		mesh.scan_phase[channel_slot] =
			(window.start + MS_TO_MODEM_TICKS(duration_ms / 2)) % period;
		mesh.scan_phase_valid[channel_slot] = true;
	}
	mesh.scans_scheduled++;
	k_spin_unlock(&mesh_lock, key);
	dect_mac_print("Mesh scan %u: channel %u, start %llu, duration %u ms, "
		   "admission shift %llu ms%s",
		   handle, channel, window.start, duration_ms,
		   (uint64_t)MODEM_TICKS_TO_MS(window.start - requested_start),
		   target_time ? ", announced Cluster Beacon" : "");
	return 0;
}

/* Loop-prevention check, project-specific: the route needs a valid sink that is not this RD and
 * a cost below MESH_ROUTE_COST_LIMIT. With a bound, the sink must stay
 * the same and the advertised cost must be below the bound, which is the cost of this RD (the
 * cost of its parent plus one), so only a route that is strictly closer to the sink is accepted.
 * An empty bound (sink 0) accepts any valid route. A route with the cost 0 must also come from
 * the sink itself, which the callers check because they know the advertising RD.
 */
static bool mesh_route_is_feasible(const dect_phy_mac_route_info_t *route,
			   const struct dect_phy_mac_mesh_feasible *bound)
{
	uint32_t local = dect_common_settings_ref_get()->common.transmitter_id;

	return route->sink && route->sink < MESH_RD_ID_RESERVED_MIN && route->sink != local &&
		route->cost < MESH_ROUTE_COST_LIMIT &&
		(!bound->sink || (route->sink == bound->sink && route->cost < bound->cost));
}

static void mesh_recovery_restore(int64_t now)
{
	if (dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_DISCOVERY) ||
	    dect_phy_mac_cluster_beacon_direct_active()) {
		if (now >= mesh.drain_warning) {
			dect_mac_warn("Mesh cluster restore waiting for accepted radio operations");
			mesh.drain_warning = now + MESH_RECOVERY_DRAIN_WARN_MS;
		}
		return;
	}
	int ret = dect_phy_mac_cluster_beacon_resume();

	if (ret && ret != -EALREADY) {
		if (now >= mesh.drain_warning) {
			dect_mac_error("Mesh cluster restore deferred: %d", ret);
			mesh.drain_warning = now + MESH_RECOVERY_DRAIN_WARN_MS;
		}
		/* If the newly acquired parent prevents any cluster phase, prefer the children. */
		uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
		int count = dect_phy_mac_client_parent_ids_get(parents);

		for (int i = 0; ret == -EBUSY && i < count; i++) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = parents[i],
			};

			(void)dect_phy_mac_ctrl_dissociate(&params);
		}
		return;
	}
	dect_mac_print("Mesh cluster recovery %s",
		   ret == -EALREADY ? "ended by explicit beacon stop" : "resumed");
	if (!ret) {
		dect_phy_mac_client_cluster_state_changed();
	}
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	mesh.recovery = MESH_RECOVERY_IDLE;
	mesh.recovery_retry_after = now + MESH_RETRY_MS;
	mesh.gap_scans = 0;
	mesh.scan_failures = 0;
	mesh.attempting = 0;
	k_spin_unlock(&mesh_lock, key);
	if (!mesh.enabled) {
		dect_phy_mac_ctrl_callbacks_stop_if_idle();
	}
}

static void mesh_recovery_end(int64_t now, const char *reason)
{
	uint32_t handle = mesh.scan_pending && !mesh.scan_done ? mesh.scan_handle : 0;
	uint32_t attempting = mesh.attempting;

	dect_mac_print("Mesh restoring local cluster: %s", reason);
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	if (handle && mesh.auto_band && mesh.recovery == MESH_RECOVERY_DISCOVERY &&
	    mesh.scan_channel != mesh.last_parent_channel) {
		mesh.recovery_band_cursor = mesh.scan_channel;
	}
	mesh.recovery = MESH_RECOVERY_RESTORING;
	mesh.scan_pending = false;
	mesh.attempting = 0;
	mesh.sink_hold_searched = true;
	mesh.drain_warning = now + MESH_RECOVERY_DRAIN_WARN_MS;
	k_spin_unlock(&mesh_lock, key);
	if (handle) {
		mesh_scan_cancel(handle);
	}
	if (attempting && dect_phy_mac_client_association_exists(attempting) &&
	    !dect_phy_mac_client_associated_by_target_long_rd_id(attempting)) {
		struct dect_phy_mac_associate_params params = {.target_long_rd_id = attempting};
		int ret = dect_phy_mac_ctrl_dissociate(&params);

		if (ret) {
			dect_mac_error("Cannot cancel paused Mesh parent acquisition: %d", ret);
		}
	}
	mesh_recovery_restore(now);
}

static void mesh_auto_cluster_start(int64_t now)
{
	if (!mesh.automatic || mesh.auto_cluster_stopped ||
	    !(dect_common_settings_mac_device_type_get() & DECT_PHY_MAC_DEVICE_TYPE_FT) ||
	    mesh.recovery != MESH_RECOVERY_IDLE || mesh.scan_pending ||
	    now < mesh.cluster_retry_after || dect_phy_mac_ctrl_cluster_is_active() ||
	    dect_phy_mac_cluster_beacon_direct_active()) {
		return;
	}
	struct dect_phy_mac_beacon_start_params params = {
		.tx_power_dbm = dect_common_settings_mac_cluster_beacon_tx_power_get(),
		.cluster_max_tx_power_dbm = dect_common_settings_mac_cluster_max_tx_power_get(),
	};
	int ret = dect_phy_mac_ctrl_cluster_beacon_start(&params);

	mesh.cluster_retry_after = now + MESH_RETRY_MS;
	if (ret) {
		dect_mac_warn("Mesh automatic cluster start deferred: %d", ret);
	} else {
		mesh.auto_cluster_owned = true;
		dect_mac_print("Mesh starting local cluster with automatic channel selection");
	}
}

static uint16_t mesh_band_channel_next(void)
{
	uint16_t band = dect_common_settings_ref_get()->common.band_nbr;
	uint16_t minimum = dect_common_utils_channel_min_on_band(band);
	uint16_t maximum = dect_common_utils_channel_max_on_band(band);
	uint16_t *cursor = mesh.recovery == MESH_RECOVERY_DISCOVERY ?
		&mesh.recovery_band_cursor : &mesh.band_cursor;
	uint16_t channel = *cursor ? *cursor : minimum;

	if (channel > maximum) {
		channel = minimum;
		if (mesh.recovery == MESH_RECOVERY_IDLE && mesh.band_phase_valid) {
			mesh.band_phase = (mesh.band_phase +
				MS_TO_MODEM_TICKS(MESH_SCAN_MS / 2)) %
				MS_TO_MODEM_TICKS(MESH_SCAN_PERIOD_MS);
		}
	}
	while (!dect_common_utils_channel_is_supported(band, channel, true)) {
		channel++;
	}
	*cursor = channel + 1;
	while (*cursor <= maximum &&
	       !dect_common_utils_channel_is_supported(band, *cursor, true)) {
		(*cursor)++;
	}
	mesh.channels[0] = channel;
	mesh.scan_phase_valid[0] = mesh.band_phase_valid;
	mesh.scan_phase[0] = mesh.band_phase;
	return channel;
}

static void mesh_stop_progress(void)
{
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint32_t parent;
	int child_count;
	bool start_children;
	bool stop_cluster;
	bool stop_cluster_requested;
	bool release_parent;
	int64_t deadline;
	const uint8_t release_cause =
		DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION;
	const enum dect_phy_mac_ctrl_beacon_stop_cause stop_cause =
		DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED;
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	if (!mesh.stopping) {
		k_spin_unlock(&mesh_lock, key);
		return;
	}
	start_children = !mesh.stop_children_started;
	mesh.stop_children_started = true;
	stop_cluster = mesh.stop_cluster;
	stop_cluster_requested = mesh.stop_cluster_requested;
	parent = mesh.stop_parent;
	release_parent = mesh.stop_parent_release;
	deadline = mesh.stop_deadline;
	k_spin_unlock(&mesh_lock, key);

	if (start_children) {
		child_count = dect_phy_mac_ft_assoc_long_rd_ids_get(
			children, ARRAY_SIZE(children));
		for (int i = 0; i < child_count; i++) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = children[i],
			};
			int ret = dect_phy_mac_ctrl_dissociate(&params);

			if (ret && ret != -EALREADY && ret != -ENOENT) {
				dect_mac_warn("Child %u release failed: %d; removing locally",
					      children[i], ret);
				dect_phy_mac_ft_assoc_pt_remove_reason(
					children[i], release_cause, false);
			}
		}
		if (child_count) {
			dect_phy_mac_cluster_beacon_update();
			dect_mac_print("Mesh disconnect: releasing %d children",
				       child_count);
		}
	}

	child_count = dect_phy_mac_ft_assoc_long_rd_ids_get(
		children, ARRAY_SIZE(children));
	if (child_count && k_uptime_get() < deadline) {
		return;
	}
	if (child_count) {
		dect_mac_warn("Disconnect timed out; removing %d children locally",
			      child_count);
		for (int i = 0; i < child_count; i++) {
			dect_phy_mac_ft_assoc_pt_remove_reason(
				children[i], release_cause, false);
		}
	}

	if (stop_cluster && dect_phy_mac_ctrl_cluster_is_active()) {
		if (!stop_cluster_requested) {
			key = k_spin_lock(&mesh_lock);
			mesh.stop_cluster_requested = true;
			k_spin_unlock(&mesh_lock, key);
			dect_phy_mac_ctrl_cluster_beacon_stop(stop_cause);
		}
		return;
	}

	if (release_parent && parent &&
	    dect_phy_mac_client_association_exists(parent)) {
		struct dect_phy_mac_associate_params params = {
			.target_long_rd_id = parent,
		};
		int ret = dect_phy_mac_ctrl_dissociate(&params);

		if (ret) {
			dect_mac_error("Parent %u release err %d", parent, ret);
		}
	}

	key = k_spin_lock(&mesh_lock);
	mesh.stopping = false;
	mesh.stop_children_started = false;
	mesh.stop_cluster = false;
	mesh.stop_cluster_requested = false;
	mesh.stop_parent_release = false;
	mesh.stop_parent = 0;
	mesh.stop_deadline = 0;
	mesh.auto_cluster_owned = false;
	k_spin_unlock(&mesh_lock, key);
	dect_phy_mac_ctrl_callbacks_stop_if_idle();
	dect_mac_print("Mesh disconnect shutdown complete");
}

static void mesh_sink_release(uint32_t sink)
{
	const struct dect_phy_mac_mesh_feasible empty = {.cost = UINT8_MAX};
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	int child_count;
	int ret = dect_common_settings_mesh_feasible_set(&empty);
	k_spinlock_key_t key;

	if (ret) {
		dect_mac_error("Cannot clear Mesh sink %u: %d", sink, ret);
		return;
	}
	key = k_spin_lock(&mesh_lock);
	mesh.feasible = empty;
	mesh.route.sink = 0;
	k_spin_unlock(&mesh_lock, key);
	dect_mac_warn("Mesh sink %u lost for %d s; releasing children, selecting a new sink",
		      sink, CONFIG_DECT_PHY_MAC_SAMPLE_MESH_SINK_HOLD_TIME);

	/* Children keep the old bound and must reassociate after their own hold-down. */
	child_count = dect_phy_mac_ft_assoc_long_rd_ids_get(children, ARRAY_SIZE(children));
	for (int i = 0; i < child_count; i++) {
		struct dect_phy_mac_associate_params params = {
			.target_long_rd_id = children[i],
		};

		ret = dect_phy_mac_ctrl_dissociate(&params);
		if (ret && ret != -EALREADY && ret != -ENOENT) {
			dect_mac_warn("Child %u release failed: %d; removing locally", children[i],
				      ret);
			dect_phy_mac_ft_assoc_pt_remove_reason(
				children[i], DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION,
				false);
		}
	}
	if (child_count) {
		dect_phy_mac_cluster_beacon_update();
	}
}

static void mesh_run(void)
{
	bool trace = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE) &&
		mesh.scans_scheduled == 0 && !dect_common_settings_mac_backend_get();
	int64_t now = k_uptime_get();
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	uint32_t selected = 0;
	uint32_t target = dect_common_settings_mac_nw_join_target_get();
	dect_phy_mac_route_info_t selected_route = {0};
	uint64_t selected_time = 0;
	uint16_t selected_short_id = 0;
	uint16_t selected_channel = 0;
	uint32_t selected_cost = 0;
	int16_t selected_rssi_2 = 0;
	int selected_slot = -1;
	const struct dect_phy_mac_mesh_feasible no_bound = {0};
	struct dect_phy_mac_mesh_feasible bound;
	bool bound_follow = false;
	bool config_enabled;
	bool feasible_seen = false;
	bool sink_hold_started = false;
	bool sink_hold_expired = false;
	bool was_reachable = false;
	int64_t lost_age = 0;
	uint8_t lost_cost = 0;

	if (trace) {
		dect_mac_connect_trace("Mesh worker: parent snapshot begin");
	}
	int count = dect_phy_mac_client_parent_ids_get(parents);
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];

	if (trace) {
		dect_mac_connect_trace("Mesh worker: child snapshot begin");
	}
	int child_count = dect_phy_mac_ft_assoc_long_rd_ids_get(children, ARRAY_SIZE(children));

	if (trace) {
		dect_mac_connect_trace("Mesh worker: association state begin");
	}
	bool associating = dect_phy_mac_client_association_ongoing();
	bool parent_withdrawn = false;

	if (trace) {
		dect_mac_connect_trace("Mesh worker: state lock begin");
	}
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	config_enabled = mesh.config_enabled;

	if (mesh.stopping) {
		k_spin_unlock(&mesh_lock, key);
		mesh_stop_progress();
		return;
	}
	if (mesh.recovery == MESH_RECOVERY_RESTORING) {
		k_spin_unlock(&mesh_lock, key);
		mesh_recovery_restore(now);
		return;
	}
	if (mesh.recovery == MESH_RECOVERY_DISCOVERY &&
	    (!mesh.enabled || now >= mesh.recovery_deadline || count ||
	     (mesh.recovery_attempted && !associating))) {
		k_spin_unlock(&mesh_lock, key);
		mesh_recovery_end(now, count ? "parent acquired" :
			(now >= mesh.recovery_deadline ? "pause deadline" : "acquisition ended"));
		return;
	}
	if (!mesh.enabled) {
		k_spin_unlock(&mesh_lock, key);
		return;
	}
	if (count || associating) {
		mesh.scan_failures = 0;
	}
	if (count) {
		mesh.target_nwb_search_until = 0;
	}
	if (mesh.scan_pending && !mesh.scan_done) {
		uint32_t handle = mesh.scan_handle;
		bool timeout = now >= mesh.scan_deadline;

		if (timeout) {
			mesh.enabled = false;
			mesh.reachable = false;
			mesh.scan_pending = false;
			mesh.scan_status = -ETIMEDOUT;
		}
		k_spin_unlock(&mesh_lock, key);
		if (timeout) {
			dect_mac_error("Mesh scan %u completion missing; Mesh stopped", handle);
			mesh_scan_cancel(handle);
			if (mesh.automatic) {
				dect_phy_mac_mesh_stop();
				return;
			}
			if (mesh.recovery != MESH_RECOVERY_IDLE) {
				mesh_recovery_end(now, "scan completion missing");
			}
			dect_phy_mac_ctrl_callbacks_stop_if_idle();
		}
		return;
	}
	if (mesh.scan_pending) {
		if (now < mesh.scan_ready) {
			k_spin_unlock(&mesh_lock, key);
			return;
		}
		int status = mesh.scan_status;
		uint32_t handle = mesh.scan_handle;
		uint32_t beacons = mesh.scan_beacons;
		uint32_t nwb_peer = mesh.scan_nwb_peer;

		mesh.scan_nwb_peer = 0;
		mesh.scan_pending = false;
		mesh.scans_completed++;
		if (!status) {
			mesh.scan_failures = 0;
			if (mesh.recovery == MESH_RECOVERY_IDLE &&
			    dect_phy_mac_cluster_beacon_is_running()) {
				mesh.gap_scans++;
			}
		} else if (!count && !associating && mesh.recovery == MESH_RECOVERY_IDLE &&
			   dect_phy_mac_cluster_beacon_is_running()) {
			mesh.scan_failures = MIN(mesh.scan_failures + 1, MESH_GAP_SWEEP_SCANS);
		}
		k_spin_unlock(&mesh_lock, key);
		dect_mac_print("Mesh scan %u completed: status %d, cluster beacons %u",
			   handle, status, beacons);
		if (nwb_peer && !status && !beacons) {
			/* The announced Cluster Beacon was not there. */
			dect_mac_warn("Mesh did not find the Cluster Beacon of %u that its Network "
				      "Beacon announced", nwb_peer);
			dect_phy_mac_nwb_target_failed(nwb_peer);
		} else if (nwb_peer && !status) {
			dect_phy_mac_nwb_target_scanned(nwb_peer);
		}
		if (status) {
			if (mesh.auto_band) {
				if (mesh.scan_channel == mesh.last_parent_channel) {
					mesh.last_parent_probe = true;
				} else if (mesh.recovery == MESH_RECOVERY_DISCOVERY) {
					mesh.recovery_band_cursor = mesh.scan_channel;
				} else {
					mesh.band_cursor = mesh.scan_channel;
				}
			}
			dect_mac_warn("Mesh scan failed with modem status %d", status);
			return;
		}
		key = k_spin_lock(&mesh_lock);
	}
	if (dect_common_settings_mac_backend_get()) {
		mesh.route = (dect_phy_mac_route_info_t) {
			.sink = dect_common_settings_ref_get()->common.transmitter_id,
			.cost = 0,
		};
		mesh.reachable = true;
		k_spin_unlock(&mesh_lock, key);
		mesh_auto_cluster_start(now);
		return;
	}
	if (mesh.automatic &&
	    dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_FT) {
		k_spin_unlock(&mesh_lock, key);
		mesh_auto_cluster_start(now);
		return;
	}
	if (mesh.recovery == MESH_RECOVERY_DISCOVERY &&
	    dect_phy_mac_cluster_beacon_direct_active()) {
		k_spin_unlock(&mesh_lock, key);
		if (now >= mesh.drain_warning) {
			dect_mac_warn("Mesh paused discovery waiting for accepted cluster operations");
			mesh.drain_warning = now + MESH_RECOVERY_DRAIN_WARN_MS;
		}
		return;
	}
	was_reachable = mesh.reachable;
	mesh.reachable = false;
	mesh.parent = count == 1 ? parents[0] : 0;
	bound = mesh.feasible;
	/* A configured join target is the parent to follow, so the bound does not limit the
	 * choice, and the bound follows the route of the parent instead of holding the sink.
	 */
	const struct dect_phy_mac_mesh_feasible *limit = target ? &no_bound : &bound;
	const struct dect_phy_mac_mesh_feasible selection_bound = mesh_selection_bound(&bound);
	const struct dect_phy_mac_mesh_feasible *select_limit =
		target || count ? limit : &selection_bound;

	for (int i = 0; i < ARRAY_SIZE(mesh.candidates); i++) {
		bool child = false;

		for (int j = 0; j < child_count; j++) {
			child |= children[j] == mesh.candidates[i].peer;
		}
		if (config_enabled && count == 1 && mesh.candidates[i].used &&
		    mesh.candidates[i].peer == parents[0] &&
		    mesh.candidates[i].route.cost != UINT8_MAX &&
		    now - mesh.candidates[i].seen <= MESH_CANDIDATE_LIFETIME_MS &&
		    (!mesh_route_is_feasible(&mesh.candidates[i].route, limit) ||
		     (!mesh.candidates[i].route.cost &&
		      mesh.candidates[i].route.sink != mesh.candidates[i].peer))) {
			parent_withdrawn = true;
		}
		if (!mesh.candidates[i].used ||
		    (target && mesh.candidates[i].peer != target) ||
		    child || (!mesh.candidates[i].route.cost &&
			      mesh.candidates[i].route.sink != mesh.candidates[i].peer) ||
		    now - mesh.candidates[i].seen > MESH_CANDIDATE_LIFETIME_MS ||
		    (!count && !mesh_radio_quality_is_sufficient(mesh.candidates[i].rssi_2,
								mesh.candidates[i].min_quality)) ||
		    (config_enabled &&
		     !mesh_route_is_feasible(&mesh.candidates[i].route, select_limit))) {
			continue;
		}
		/* The own route cost: the advertised cost and the cost of the link */
		uint32_t own_cost = mesh.candidates[i].route.cost + (config_enabled ?
			mesh_link_cost(mesh.candidates[i].rssi_2, mesh.candidates[i].min_quality) :
			1);

		if (!count && !target && own_cost > MESH_ROUTE_COST_LIMIT) {
			continue;
		}
		feasible_seen = true;
		if (mesh.recovery == MESH_RECOVERY_DISCOVERY &&
		    mesh.candidates[i].time < mesh.recovery_start) {
			continue;
		}
		if (count) {
			mesh.gap_scans = 0;
			if (target && config_enabled && count == 1 &&
			    mesh.candidates[i].peer == parents[0]) {
				struct dect_phy_settings *settings = dect_common_settings_ref_get();
				struct dect_phy_mac_mesh_feasible followed = {
					.network = settings->common.network_id,
					.local = settings->common.transmitter_id,
					.sink = mesh.candidates[i].route.sink,
					.cost = mesh.candidates[i].route.cost + 1,
				};

				if (followed.sink != bound.sink || followed.cost != bound.cost) {
					bound = followed;
					bound_follow = true;
				}
			}
			if (count == 1 && mesh.candidates[i].peer == parents[0] &&
			    (!config_enabled || bound.sink)) {
				mesh.route = mesh.candidates[i].route;
				mesh.route.cost = config_enabled ? bound.cost : 1;
				mesh.reachable = true;
			}
			continue;
		}
		if (now < mesh.candidates[i].retry_after) {
			continue;
		}
		/* ETSI TS 103 636-4 V2.2.1, clause 5.1.4: the lowest own route cost, then the
		 * highest RSSI-2. The Long RD ID as the last key is project-specific. The RSSI of
		 * a candidate was measured, because it passed the radio quality check above.
		 */
		if (selected_slot < 0 || own_cost < selected_cost ||
		    (own_cost == selected_cost &&
		     (mesh.candidates[i].rssi_2 > selected_rssi_2 ||
		      (mesh.candidates[i].rssi_2 == selected_rssi_2 &&
		       mesh.candidates[i].peer < selected)))) {
			selected_cost = own_cost;
			selected_rssi_2 = mesh.candidates[i].rssi_2;
			selected = mesh.candidates[i].peer;
			selected_route = mesh.candidates[i].route;
			selected_time = mesh.candidates[i].time;
			selected_short_id = mesh.candidates[i].short_id;
			selected_channel = mesh.candidates[i].channel;
			selected_slot = i;
		}
	}
	bool reachable = mesh.reachable;

	if (was_reachable && !reachable) {
		/* The route is advertised as unreachable until the next evaluation finds it */
		lost_age = -1;
		for (int i = 0; count == 1 && i < ARRAY_SIZE(mesh.candidates); i++) {
			if (mesh.candidates[i].used && mesh.candidates[i].peer == parents[0]) {
				lost_age = now - mesh.candidates[i].seen;
				lost_cost = mesh.candidates[i].route.cost;
			}
		}
	}

	/* Project-specific hold-down: a parentless node keeps its sink while no feasible
	 * neighbor advertises it, then drops the bound so another sink can be selected.
	 * A node serving children first completes one bounded recovery discovery.
	 * A configured join target is the only parent, so there is no other sink to hold for.
	 */
	if (count || target || !config_enabled || !bound.sink || feasible_seen) {
		mesh.sink_hold_deadline = 0;
	} else if (!associating) {
		if (!mesh.sink_hold_deadline) {
			mesh.sink_hold_deadline = now + MESH_SINK_HOLD_MS;
			mesh.sink_hold_searched = false;
			sink_hold_started = true;
		} else if (now >= mesh.sink_hold_deadline &&
			   mesh.recovery == MESH_RECOVERY_IDLE &&
			   (mesh.sink_hold_searched || !dect_phy_mac_cluster_beacon_is_running())) {
			mesh.sink_hold_deadline = 0;
			sink_hold_expired = true;
		}
	}
	k_spin_unlock(&mesh_lock, key);
	if (was_reachable && !reachable) {
		dect_mac_warn("Mesh route to sink %u lost: %d parents, parent beacon seen %d ms ago "
			      "(cost %u), parent withdrawn %d", bound.sink, count, (int)lost_age,
			      lost_cost, parent_withdrawn);
	}
	if (bound_follow) {
		int ret = dect_common_settings_mesh_feasible_set(&bound);

		if (ret) {
			dect_mac_error("Cannot store the route of the target parent %u: %d",
				       target, ret);
		} else {
			key = k_spin_lock(&mesh_lock);
			mesh.feasible = bound;
			k_spin_unlock(&mesh_lock, key);
			dect_mac_print("Mesh target parent %u: sink %u, cost %u", target,
				       bound.sink, bound.cost);
		}
	}
	if (count) {
		if (!reachable && parent_withdrawn && !associating) {
			struct dect_phy_mac_associate_params params = {
				.target_long_rd_id = parents[0],
			};

			dect_mac_warn("Mesh parent %u withdrew its feasible route; releasing",
				  parents[0]);
			int ret = dect_phy_mac_ctrl_dissociate(&params);

			if (ret) {
				dect_mac_error("Cannot release Mesh parent %u: %d", parents[0],
					       ret);
			}
		} else if (reachable) {
			mesh_auto_cluster_start(now);
		}
		return;
	}
	if (sink_hold_started) {
		dect_mac_warn("Mesh sink %u not reachable; holding it for %d s", bound.sink,
			      CONFIG_DECT_PHY_MAC_SAMPLE_MESH_SINK_HOLD_TIME);
	}
	if (sink_hold_expired) {
		mesh_sink_release(bound.sink);
		return;
	}
	if (associating) {
		return;
	}
	if (selected_slot >= 0 && !dect_phy_mac_ft_assoc_pt_is_associated(selected)) {
		struct dect_phy_mac_nbr_info_list_item nbr;
		struct dect_phy_settings *settings = dect_common_settings_ref_get();
		struct dect_phy_mac_mesh_feasible next = {
			.network = settings->common.network_id,
			.local = settings->common.transmitter_id,
			.sink = selected_route.sink,
			/* A configured target is followed whatever its link is, and its bound
			 * follows its route in hops, so that the link does not change it.
			 */
			.cost = target ? selected_route.cost + 1 : selected_cost,
		};

		/* Do not associate using an advertisement replaced by another network or reboot. */
		if (!dect_phy_mac_nbr_info_snapshot(selected, &nbr) ||
		    nbr.time_rcvd_mdm_ticks != selected_time ||
		    nbr.short_rd_id != selected_short_id || nbr.channel != selected_channel ||
		    nbr.nw_id_32bit != settings->common.network_id) {
			return;
		}
		int ret = 0;

		if (config_enabled && (next.sink != bound.sink || next.cost != bound.cost)) {
			ret = dect_common_settings_mesh_feasible_set(&next);
		}
		key = k_spin_lock(&mesh_lock);
		mesh.candidates[selected_slot].retry_after = now + MESH_RETRY_MS;
		if (!ret) {
			mesh.feasible = next;
			mesh.route.sink = next.sink;
			mesh.attempting = selected;
			if (mesh.automatic) {
				mesh.owned_parent = selected;
			}
		}
		k_spin_unlock(&mesh_lock, key);
		if (ret) {
			return;
		}
		struct dect_phy_mac_associate_params params = {
			.target_long_rd_id = selected,
			.mcs = settings->tx.mcs,
			.tx_power_dbm = settings->tx.power_dbm,
		};

		dect_mac_print("Mesh selecting parent %u: sink %u, feasible cost %u",
			   selected, next.sink, next.cost);
		ret = dect_phy_mac_ctrl_associate(&params);
		if (mesh.recovery == MESH_RECOVERY_DISCOVERY) {
			mesh.recovery_attempted = true;
		}
		if (ret) {
			dect_mac_warn("Mesh parent %u association could not start: %d", selected,
				      ret);
			if (mesh.recovery == MESH_RECOVERY_DISCOVERY) {
				mesh_recovery_end(now, "association could not start");
			}
		}
		return;
	}
	if (mesh.recovery == MESH_RECOVERY_IDLE &&
	    (mesh.gap_scans >= MESH_GAP_SWEEP_SCANS * mesh.channel_count ||
	     mesh.scan_failures >= MESH_GAP_SWEEP_SCANS) &&
	    now >= mesh.recovery_retry_after && dect_phy_mac_cluster_beacon_is_running()) {
		struct dect_phy_mac_beacon_start_params saved;

		if (mesh.scan_failures >= MESH_GAP_SWEEP_SCANS) {
			dect_mac_warn("Mesh discovery repeatedly failed; attempting local cluster pause");
		}
		int ret = dect_phy_mac_cluster_beacon_pause(&saved);

		mesh.gap_scans = 0;
		mesh.scan_failures = 0;
		if (ret) {
			mesh.recovery_retry_after = now + MESH_RETRY_MS;
			dect_mac_warn("Mesh cannot pause local cluster for recovery: %d", ret);
		} else {
			mesh.recovery = MESH_RECOVERY_DISCOVERY;
			mesh.recovery_deadline = now + MESH_RECOVERY_PAUSE_MS;
			mesh.drain_warning = now + MESH_RECOVERY_DRAIN_WARN_MS;
			mesh.recovery_start = dect_app_modem_time_now();
			mesh.recovery_attempted = false;
			mesh.last_parent_probe = mesh.last_parent_channel != 0;
			dect_mac_print(
				"Mesh paused local cluster for bounded parent discovery (%u ms)",
				MESH_RECOVERY_PAUSE_MS);
		}
	}
	if (mesh.recovery == MESH_RECOVERY_DISCOVERY &&
	    dect_phy_mac_cluster_beacon_direct_active()) {
		if (now >= mesh.drain_warning) {
			dect_mac_warn("Mesh paused discovery waiting for accepted cluster operations");
			mesh.drain_warning = now + MESH_RECOVERY_DRAIN_WARN_MS;
		}
		return;
	}
	if (trace) {
		dect_mac_connect_trace("Mesh worker: discovery channel selection begin, band %u",
				       dect_common_settings_ref_get()->common.band_nbr);
	}
	uint64_t modem_now = dect_app_modem_time_now();

	key = k_spin_lock(&mesh_lock);
	uint16_t previous_cursor = mesh.band_cursor;
	uint16_t previous_recovery_cursor = mesh.recovery_band_cursor;
	uint64_t previous_phase = mesh.band_phase;
	uint16_t channel = 0;
	uint16_t nwb_channel = dect_phy_mac_nwb_channel_get();
	uint64_t nwb_time = 0;
	uint32_t nwb_peer = 0;
	bool nwb_full = false;
	bool probe_scheduled = false;
	bool parent_probe = mesh.auto_band && mesh.last_parent_probe &&
		dect_common_utils_channel_is_supported(
			dect_common_settings_ref_get()->common.band_nbr,
			mesh.last_parent_channel, true);

	if (mesh.auto_band && target && nwb_channel && now < mesh.target_nwb_search_until) {
		uint16_t announced;

		if (dect_phy_mac_nwb_target_get(modem_now +
				MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS + 300),
				now, target, &announced, &nwb_time, &nwb_peer)) {
			channel = announced;
		} else {
			channel = nwb_channel;
			nwb_full = true;
		}
	}
	if (!channel && parent_probe) {
		channel = mesh.last_parent_channel;
		probe_scheduled = true;
	} else if (!channel && target) {
		for (int i = 0; i < ARRAY_SIZE(mesh.candidates); i++) {
			if (mesh.candidates[i].used && mesh.candidates[i].peer == target &&
			    now - mesh.candidates[i].seen <= MESH_CANDIDATE_LIFETIME_MS) {
				channel = mesh.candidates[i].channel;
				break;
			}
		}
	}
	/* A fixed Network Beacon channel: the network tells where its clusters are. A Network
	 * Beacon that was heard gives the channel and the time of a Cluster Beacon, and otherwise
	 * the Network Beacon channel is scanned for the longest Network Beacon period, now and
	 * then.
	 */
	if (!channel && mesh.auto_band && nwb_channel &&
	    (mesh.recovery == MESH_RECOVERY_IDLE ||
	     (mesh.recovery == MESH_RECOVERY_DISCOVERY && target))) {
		uint16_t announced;

		/* A configured target parent is the only cluster to go to: another cluster is no
		 * use, and a scan of it would be repeated every time, since it comes first.
		 * Without a target, the strongest Network Beacon selects the cluster, and a cluster
		 * below the minimum RX sensitivity (association.min_sensitivity_dbm, see
		 * mesh_radio_quality_is_sufficient()) is skipped.
		 */
		if (dect_phy_mac_nwb_target_get(modem_now +
				MS_TO_MODEM_TICKS(DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS + 300),
				now, target, &announced, &nwb_time, &nwb_peer)) {
			channel = announced;
		} else if (now >= mesh.nwb_scan_after) {
			channel = nwb_channel;
			nwb_full = true;
			mesh.nwb_scan_after = now + MESH_NWB_RESCAN_MS;
		}
	}
	if (!channel) {
		channel = mesh.auto_band ? mesh_band_channel_next() :
			mesh.channels[mesh.next_channel++ % mesh.channel_count];
	} else if (mesh.auto_band && mesh.channels[0] != channel) {
		mesh.channels[0] = channel;
		mesh.scan_phase_valid[0] = false;
	}

	k_spin_unlock(&mesh_lock, key);
	if (trace) {
		dect_mac_connect_trace("Mesh worker: channel %u selected; callbacks begin",
				       channel);
	}
	int ret = dect_phy_mac_ctrl_callbacks_start();

	if (trace) {
		dect_mac_connect_trace("Mesh worker: callbacks returned %d", ret);
	}
	if (!ret) {
		ret = mesh_scan_schedule(channel, nwb_time, nwb_peer, nwb_full);
	}
	if (ret) {
		key = k_spin_lock(&mesh_lock);
		mesh.scan_status = ret;
		if (!count && !associating && mesh.recovery == MESH_RECOVERY_IDLE &&
		    dect_phy_mac_cluster_beacon_is_running()) {
			mesh.scan_failures = MIN(mesh.scan_failures + 1, MESH_GAP_SWEEP_SCANS);
		}
		k_spin_unlock(&mesh_lock, key);
		if (mesh.auto_band) {
			mesh.band_cursor = previous_cursor;
			mesh.recovery_band_cursor = previous_recovery_cursor;
			mesh.band_phase = previous_phase;
		}
		dect_mac_warn("Mesh discovery on channel %u deferred: %d", channel, ret);
		if (nwb_peer) {
			/* Do not try the same announced Cluster Beacon again and again. */
			dect_phy_mac_nwb_target_failed(nwb_peer);
		}
	} else {
		if (probe_scheduled) {
			mesh.last_parent_probe = false;
		}
		if (mesh.auto_band && !mesh.band_phase_valid) {
			mesh.band_phase = mesh.scan_start % MS_TO_MODEM_TICKS(MESH_SCAN_PERIOD_MS);
			mesh.band_phase_valid = true;
		}
	}
}

static void mesh_worker(struct k_work *work)
{
	bool trace = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE) &&
		atomic_cas(&mesh_trace_pending, 1, 0);

	if (trace) {
		dect_mac_connect_trace("Mesh worker: waiting for control lock");
	}
	k_mutex_lock(&mesh_control, K_FOREVER);
	if (trace) {
		dect_mac_connect_trace("Mesh worker: control lock acquired");
	}
	mesh_run();
	if (trace) {
		dect_mac_connect_trace("Mesh worker: first run complete");
	}
	if (dect_phy_mac_mesh_active()) {
		k_spinlock_key_t key = k_spin_lock(&mesh_lock);
		int64_t delay = mesh.scan_pending && mesh.scan_done ?
			MAX(1, mesh.scan_ready - k_uptime_get()) : 250;

		k_spin_unlock(&mesh_lock, key);
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work, K_MSEC(delay));
	}
	k_mutex_unlock(&mesh_control);
	if (trace) {
		dect_mac_connect_trace("Mesh worker: control lock released");
	}
}

static int mesh_start(const uint16_t *channels, uint8_t count, bool automatic)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	struct dect_phy_mac_mesh_feasible bound;
	bool config_enabled;
	int ret = 0;

	dect_mac_connect_trace("Mesh start: waiting for control lock");
	k_mutex_lock(&mesh_control, K_FOREVER);
	dect_mac_connect_trace("Mesh start: control lock acquired; checking MAC activity");
	config_enabled = mesh.config_enabled;
	if (mesh.stopping) {
		ret = -EBUSY;
		goto exit;
	}
	if (!automatic && !config_enabled) {
		ret = -EACCES;
		goto exit;
	}
	if (dect_phy_mac_ctrl_is_active()) {
		ret = -EBUSY;
		goto exit;
	}
	if (!settings->common.transmitter_id || settings->common.transmitter_id >= 0xfffffffdU ||
	    count > DECT_PHY_MAC_MESH_MAX_CHANNELS || (count && !channels) ||
	    (!automatic && !dect_common_settings_mac_backend_get() && !count)) {
		ret = -EINVAL;
		goto exit;
	}
	if (!automatic && !dect_common_settings_mac_backend_get() &&
	    !(dect_common_settings_mac_device_type_get() & DECT_PHY_MAC_DEVICE_TYPE_PT)) {
		ret = -EACCES;
		goto exit;
	}
	for (int i = 0; i < count; i++) {
		if (!dect_common_utils_channel_is_supported(settings->common.band_nbr,
							   channels[i], true)) {
			ret = -EINVAL;
			goto exit;
		}
	}
	bool auto_band = automatic && !count && !dect_common_settings_mac_backend_get() &&
		(dect_common_settings_mac_device_type_get() & DECT_PHY_MAC_DEVICE_TYPE_PT);

	if (!dect_common_settings_mac_backend_get() &&
	    dect_common_settings_mac_nw_join_target_get() == settings->common.transmitter_id) {
		ret = -EINVAL;
		goto exit;
	}
	if (automatic && !count) {
		uint16_t minimum =
			dect_common_utils_channel_min_on_band(settings->common.band_nbr);
		uint16_t maximum =
			dect_common_utils_channel_max_on_band(settings->common.band_nbr);
		bool supported = false;

		for (uint32_t channel = minimum; channel && channel <= maximum; channel++) {
			supported |= dect_common_utils_channel_is_supported(
				settings->common.band_nbr, channel, true);
		}
		if (!supported) {
			ret = -EINVAL;
			goto exit;
		}
	}
	dect_mac_connect_trace("Mesh start: settings validated; feasibility snapshot begin");
	ret = dect_common_settings_mesh_feasible_get(&bound);
	dect_mac_connect_trace("Mesh start: feasibility snapshot returned %d", ret);
	if (ret) {
		goto exit;
	}
	if (!config_enabled) {
		bound = (struct dect_phy_mac_mesh_feasible){0};
	}
	if (bound.sink && (bound.network != settings->common.network_id ||
			  bound.local != settings->common.transmitter_id)) {
		/* The bound belongs to another network or another identity of this RD, so it
		 * protects nothing here: start without it.
		 */
		const struct dect_phy_mac_mesh_feasible empty = {.cost = UINT8_MAX};

		dect_mac_warn("Clearing the stored Mesh feasibility of network %u, local long RD "
			      "ID %u: current network %u, local long RD ID %u",
			      bound.network, bound.local, settings->common.network_id,
			      settings->common.transmitter_id);
		ret = dect_common_settings_mesh_feasible_set(&empty);
		if (ret) {
			goto exit;
		}
		bound = empty;
	}
	dect_mac_connect_trace("Mesh start: callbacks begin");
	ret = dect_phy_mac_ctrl_callbacks_start();
	dect_mac_connect_trace("Mesh start: callbacks returned %d", ret);
	if (ret) {
		goto exit;
	}
	dect_mac_connect_trace("Mesh start: state lock begin");
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	memset(&mesh, 0, sizeof(mesh));
	mesh.config_enabled = config_enabled;
	mesh.enabled = true;
	mesh.automatic = automatic;
	mesh.auto_band = auto_band;
	mesh.advertising = config_enabled;
	mesh.feasible = bound;
	mesh.route.sink = bound.sink;
	mesh.route.cost = UINT8_MAX;
	mesh.channel_count = mesh.auto_band ? 1 : count;
	if (count) {
		memcpy(mesh.channels, channels, count * sizeof(*channels));
	}
	if (dect_common_settings_mac_backend_get()) {
		mesh.reachable = true;
		mesh.route.sink = settings->common.transmitter_id;
		mesh.route.cost = 0;
	}
	k_spin_unlock(&mesh_lock, key);
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE)) {
		atomic_set(&mesh_trace_pending, 1);
	}
	dect_mac_connect_trace("Mesh start: state initialized; scheduling worker");
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work, K_NO_WAIT);
exit:
	k_mutex_unlock(&mesh_control);
	dect_mac_connect_trace("Mesh start: control lock released, result %d", ret);
	if (ret) {
		dect_mac_error("Cannot start experimental Mesh: %d", ret);
	}
	return ret;
}

int dect_phy_mac_mesh_start(const uint16_t *channels, uint8_t count)
{
	return mesh_start(channels, count, false);
}

int dect_phy_mac_mesh_start_auto(const uint16_t *channels, uint8_t count)
{
	return mesh_start(channels, count, true);
}

int dect_phy_mac_mesh_settings_set(bool enabled)
{
	int ret = 0;

	k_mutex_lock(&mesh_control, K_FOREVER);
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	if (!enabled && (mesh.enabled || mesh.stopping || mesh.scan_pending ||
			 mesh.recovery != MESH_RECOVERY_IDLE)) {
		ret = -EBUSY;
	} else {
		mesh.config_enabled = enabled;
	}
	k_spin_unlock(&mesh_lock, key);
	k_mutex_unlock(&mesh_control);
	return ret;
}

void dect_phy_mac_mesh_stop(void)
{
	uint32_t handle;
	uint32_t attempting;
	bool automatic;
	bool stop_cluster;
	bool graceful_stop;
	bool release_parent;
	k_spinlock_key_t key;

	k_mutex_lock(&mesh_control, K_FOREVER);
	key = k_spin_lock(&mesh_lock);
	if (mesh.stopping) {
		k_spin_unlock(&mesh_lock, key);
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work,
					    K_NO_WAIT);
		k_mutex_unlock(&mesh_control);
		return;
	}
	handle = mesh.scan_pending ? mesh.scan_handle : 0;
	attempting = mesh.owned_parent ? mesh.owned_parent : mesh.attempting;
	automatic = mesh.automatic;
	stop_cluster = automatic && mesh.auto_cluster_owned;
	k_spin_unlock(&mesh_lock, key);

	graceful_stop = stop_cluster &&
		dect_phy_mac_cluster_beacon_is_running();
	release_parent = attempting &&
		dect_phy_mac_client_association_exists(attempting) &&
		(automatic ||
		 !dect_phy_mac_client_associated_by_target_long_rd_id(
			 attempting));

	key = k_spin_lock(&mesh_lock);
	mesh.enabled = false;
	mesh.automatic = false;
	mesh.reachable = false;
	mesh.scan_pending = false;
	mesh.owned_parent = 0;
	if (graceful_stop) {
		mesh.stopping = true;
		mesh.stop_children_started = false;
		mesh.stop_cluster = true;
		mesh.stop_cluster_requested = false;
		mesh.stop_parent_release = release_parent;
		mesh.stop_parent = attempting;
		mesh.stop_deadline = k_uptime_get() +
			MESH_STOP_RELEASE_TIMEOUT_MS;
		mesh.recovery = MESH_RECOVERY_IDLE;
	} else {
		mesh.auto_cluster_owned = false;
	}
	k_spin_unlock(&mesh_lock, key);
	k_work_cancel_delayable(&mesh_work);
	if (handle) {
		mesh_scan_cancel(handle);
	}
	if (graceful_stop) {
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work,
					    K_NO_WAIT);
		k_mutex_unlock(&mesh_control);
		dect_mac_print("Mesh disconnect: waiting for child releases");
		return;
	}
	if (stop_cluster) {
		dect_phy_mac_ctrl_cluster_beacon_stop(
			DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_USER_INITIATED);
	}
	if (release_parent) {
		struct dect_phy_mac_associate_params params = {.target_long_rd_id = attempting};
		int ret = dect_phy_mac_ctrl_dissociate(&params);

		if (ret) {
			dect_mac_error("Cannot release Mesh-owned parent %u: %d", attempting, ret);
		}
	}
	if (stop_cluster && mesh.recovery != MESH_RECOVERY_IDLE) {
		mesh.recovery = MESH_RECOVERY_IDLE;
	} else if (mesh.recovery != MESH_RECOVERY_IDLE) {
		mesh_recovery_end(k_uptime_get(), "Mesh stopped");
		if (dect_phy_mac_mesh_active()) {
			k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work,
						   K_MSEC(250));
		}
	}
	dect_phy_mac_ctrl_callbacks_stop_if_idle();
	k_mutex_unlock(&mesh_control);
	dect_mac_print(automatic ? "Mesh stopped; owned roles stopping" :
		   "Mesh automatic parent management stopped; established links retained");
}

void dect_phy_mac_mesh_cluster_stopped(bool explicit_stop)
{
	k_mutex_lock(&mesh_control, K_FOREVER);
	mesh.auto_cluster_owned = false;
	if (explicit_stop) {
		mesh.auto_cluster_stopped = true;
		if (mesh.recovery != MESH_RECOVERY_IDLE) {
			mesh_recovery_end(k_uptime_get(), "explicit beacon stop");
		}
	} else if (mesh.automatic && !mesh.auto_cluster_stopped && !mesh.stopping) {
		mesh.cluster_retry_after = k_uptime_get() + MESH_RETRY_MS;
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &mesh_work,
					    K_MSEC(MESH_RETRY_MS));
	}
	k_mutex_unlock(&mesh_control);
}

int dect_phy_mac_mesh_reset(void)
{
	const struct dect_phy_mac_mesh_feasible empty = {.cost = UINT8_MAX};
	int ret;

	k_mutex_lock(&mesh_control, K_FOREVER);
	ret = (mesh.stopping || dect_phy_mac_ctrl_is_active()) ? -EBUSY :
		dect_common_settings_mesh_feasible_set(&empty);
	k_mutex_unlock(&mesh_control);
	if (ret) {
		dect_mac_error("Cannot reset Mesh feasibility: %d", ret);
	}
	return ret;
}

void dect_phy_mac_mesh_status_get(struct dect_mesh_status *status)
{
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);

	*status = (struct dect_mesh_status){
		.supported = true,
		.enabled = mesh.enabled,
		.route_info_enabled = mesh.config_enabled,
		.automatic = mesh.automatic,
		.auto_band = mesh.auto_band,
		.cluster_owned = mesh.auto_cluster_owned,
		.reachable = mesh.reachable,
		.attempting_parent_long_rd_id = mesh.attempting,
		.sink_long_rd_id = mesh.route.sink,
		.route_cost = mesh.reachable ? mesh.route.cost : UINT8_MAX,
		.scan_pending = mesh.scan_pending,
		.scan_channel = mesh.scan_channel,
		.scan_duration_ms = mesh.scan_duration_ms,
		.scans_scheduled = mesh.scans_scheduled,
		.scans_completed = mesh.scans_completed,
		.scan_status = mesh.scan_status,
		.recovery = mesh.recovery == MESH_RECOVERY_DISCOVERY ?
			DECT_MESH_RECOVERY_DISCOVERY :
			(mesh.recovery == MESH_RECOVERY_RESTORING ?
			 DECT_MESH_RECOVERY_RESTORING : DECT_MESH_RECOVERY_IDLE),
		.recovery_remaining_ms = mesh.recovery == MESH_RECOVERY_DISCOVERY ?
			MAX(0, mesh.recovery_deadline - k_uptime_get()) : 0,
	};
	k_spin_unlock(&mesh_lock, key);
}

void dect_phy_mac_mesh_status_print(dect_phy_mac_print_fn print, const void *context)
{
	struct dect_phy_mac_mesh_feasible stored;
	int ret = dect_common_settings_mesh_feasible_get(&stored);
	k_spinlock_key_t key = k_spin_lock(&mesh_lock);
	bool enabled = mesh.enabled;
	bool automatic = mesh.automatic;
	bool auto_band = mesh.auto_band;
	bool cluster_owned = mesh.auto_cluster_owned;
	bool reachable = mesh.reachable;
	uint32_t parent = mesh.parent;
	uint32_t sink = mesh.route.sink;
	uint8_t cost = reachable ? mesh.route.cost : UINT8_MAX;
	uint8_t feasible = ret ? UINT8_MAX : stored.cost;
	uint32_t scan = mesh.scan_pending ? mesh.scan_handle : 0;
	uint16_t channel = mesh.scan_channel;
	uint64_t start = mesh.scan_start;
	uint16_t duration = mesh.scan_duration_ms;
	uint32_t scheduled = mesh.scans_scheduled;
	uint32_t completed = mesh.scans_completed;
	int status = mesh.scan_status;
	enum mesh_recovery_state recovery = mesh.recovery;
	int64_t pause_left = recovery == MESH_RECOVERY_DISCOVERY ?
		MAX(0, mesh.recovery_deadline - k_uptime_get()) : 0;
	struct dect_phy_mac_mesh_feasible bound = mesh.feasible;
	const struct dect_phy_mac_mesh_feasible no_bound = {0};
	int64_t hold_left = mesh.sink_hold_deadline ?
		MAX(0, mesh.sink_hold_deadline - k_uptime_get()) : 0;
	bool hold = mesh.sink_hold_deadline != 0;

	k_spin_unlock(&mesh_lock, key);
	if (!enabled) {
		return;
	}
	print(context, "Mesh:");
	print(context, "  Mode: %s; local cluster: %s",
		   automatic ? "automatic" : "manual",
		   cluster_owned ? "Mesh-managed" : "not Mesh-managed");
	print(context, "  Upstream: %s", reachable ? (parent ? "reachable" : "root") :
		   (parent ? "parent connected, route unavailable" : "no parent"));
	if (sink) {
		print(context, "  Sink long RD ID: %u (0x%08x)", sink, sink);
	}
	if (hold_left) {
		print(context, "  Sink hold: %lld ms remaining before selecting a new sink",
		      hold_left);
	} else if (hold) {
		print(context, "  Sink hold: expired; waiting for recovery discovery to end");
	}
	if (reachable) {
		print(context, "  Route cost: %u", cost);
	} else {
		print(context, "  Route cost: unavailable");
	}
	uint32_t target = dect_common_settings_mac_nw_join_target_get();

	if (target) {
		print(context, "  Target parent long RD ID: %u (0x%08x)", target, target);
	} else {
		print(context, "  Target parent: any eligible");
	}
	if (scan) {
		print(context, "  Discovery: scanning channel %u (%u ms); scope: %s",
			   channel, duration, auto_band ? "configured band" : "explicit channels");
	} else {
		print(context, "  Discovery: %s; scope: %s",
			   reachable || parent ? "idle" : "waiting",
			   auto_band ? "configured band" : "explicit channels");
	}
	if (recovery == MESH_RECOVERY_DISCOVERY) {
		print(context, "  Recovery: cluster paused, %lld ms remaining", pause_left);
	} else {
		print(context, "  Recovery: %s",
			   recovery == MESH_RECOVERY_IDLE ? "idle" : "restoring cluster");
	}
	if (ret) {
		print(context, "Stored Mesh feasibility is invalid: %d; coordinated reset required",
			   ret);
	} else if (stored.sink) {
		print(context, "  Feasible route bound: sink long RD ID %u, maximum cost %u",
			   stored.sink, feasible);
	}
	if (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		return;
	}
	print(context, "  Discovery diagnostics: scheduled %u, completed %u, last channel %u, "
		   "start %llu, duration %u ms, status %d",
		   scheduled, completed, channel, start, duration, status);
	for (int i = 0; i < ARRAY_SIZE(mesh.candidates); i++) {
		key = k_spin_lock(&mesh_lock);
		bool used = mesh.candidates[i].used;
		uint32_t peer = mesh.candidates[i].peer;
		uint16_t candidate_channel = mesh.candidates[i].channel;
		dect_phy_mac_route_info_t route = mesh.candidates[i].route;
		int64_t age = k_uptime_get() - mesh.candidates[i].seen;
		int64_t wait = MAX(0, mesh.candidates[i].retry_after - k_uptime_get());

		k_spin_unlock(&mesh_lock, key);
		if (!used) {
			continue;
		}
		const char *reason = "eligible";

		if (dect_phy_mac_ft_assoc_pt_is_associated(peer)) {
			reason = "local child";
		} else if (age > MESH_CANDIDATE_LIFETIME_MS) {
			reason = "stale";
		} else if (!mesh_route_is_feasible(&route, target ? &no_bound : &bound) ||
			   (!route.cost && route.sink != peer)) {
			reason = "infeasible route";
		} else if (wait) {
			reason = "retry cooldown";
		}
		print(context, "  Candidate long RD ID %u: channel %u, sink long RD ID %u, "
			   "cost %u, age %lld ms, "
			   "retry %lld ms, %s",
			   peer, candidate_channel, route.sink, route.cost, age, wait, reason);
	}
	if (!ret && stored.sink) {
		print(context, "Stored Mesh feasibility: network %u, local long RD ID %u, "
			   "sink long RD ID %u, cost %u",
			   stored.network, stored.local, stored.sink, stored.cost);
	}
}
