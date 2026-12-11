/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <string.h>
#include <nrf_modem_dect_phy.h>

#include "dect_phy_mac_sample_log.h"

#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_phy_ops.h"

#include "dect_phy_mac_capability.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_dlc.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_sample_events.h"
#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_link.h"
#include "dect_phy_mac_liveness.h"
#include "dect_phy_mac_rd_id.h"
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#include "dect_phy_mac_sa.h"
#endif

struct dect_phy_mac_ft_assoc_pt {
	bool in_use;
	uint32_t long_rd_id;
	uint16_t short_rd_id;

	uint8_t tx_mcs;
	uint8_t peer_max_mcs;
	int8_t tx_power_dbm;
	/* Mesh bit of the RD Capability IE in the association request */
	bool peer_mesh;
	/* RD Capability IE of the association request, for the status */
	dect_phy_mac_rd_capability_ie_t capability;
	bool capability_valid;
	/* The association request had no Beacon Nonce and was accepted as a Release 1 request */
	bool nonce_waived;

	/* MAC MUX IE type of the flow that the PT requested in its association request */
	uint8_t tx_flow_ie_type;
	dect_phy_mac_association_req_t operating_mode;

	/* Consecutive cluster beacons in which the PT has been paged without a response */
	uint8_t paging_count;
	uint32_t paging_fail_count;
	uint32_t tx_occasion_count;
	bool releasing;
	/* Release cause (enum dect_phy_mac_association_rel_cause) of a Release started by the FT */
	uint8_t release_cause;
	/* Uptime in milliseconds when the PT was last heard */
	uint32_t last_heard_ms;
	/* ULPeriod of the PT in milliseconds, 0 when not given in the association request */
	uint32_t ul_period_ms;
	bool tx_preparing;
	/* Encoded bytes taken from tx_queue by the TX occasion and not yet stored in HARQ */
	uint16_t tx_preparing_bytes;
	bool peer_mcs_update_pending;
	uint16_t release_rounds;
	uint8_t release_failures;
	uint32_t release_handle;
	bool release_submitting;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	/* Resource Allocation IEs queued/in-flight for this PT, awaiting confirmed HARQ delivery */
	bool sa_announce_pending;
	/* Delivery failed (paging timeout or HARQ failure); cluster work must re-queue IEs */
	bool sa_announce_retry;
#endif

	struct dect_phy_mac_dlc_tx_queue tx_queue;
};

static struct dect_phy_mac_ft_assoc_data {
	struct dect_phy_mac_ft_assoc_pt pts[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint8_t next_paging_index;
	uint8_t round_start_index;
	struct k_spinlock lock;
} ft_assoc_data;

static uint32_t next_release_handle = DECT_PHY_MAC_CHILD_RELEASE_HANDLE_START;
extern struct k_work_q dect_phy_ctrl_work_q;

enum child_release_report_cause {
	CHILD_RELEASE_TX_COMPLETED,
	CHILD_RELEASE_TX_FAILED,
};

struct child_release_report {
	uint32_t long_rd_id;
	enum child_release_report_cause cause;
};

K_MSGQ_DEFINE(child_release_reports, sizeof(struct child_release_report), 8, 4);
static atomic_t child_release_reports_dropped;

static void child_release_report_worker(struct k_work *work)
{
	struct child_release_report report;
	atomic_val_t dropped = atomic_set(&child_release_reports_dropped, 0);

	if (dropped) {
		dect_mac_warn("Child release: dropped %ld reports", (long)dropped);
	}
	while (k_msgq_get(&child_release_reports, &report, K_NO_WAIT) == 0) {
		dect_mac_print("Child %u removed: %s; peer receipt not confirmed",
			   report.long_rd_id,
			   report.cause == CHILD_RELEASE_TX_COMPLETED ?
				   "Release modem TX completed" :
				   "local cleanup after TX failures");
	}
}

static K_WORK_DEFINE(child_release_report_work, child_release_report_worker);

static void child_release_report_submit(uint32_t long_rd_id,
				       enum child_release_report_cause cause)
{
	struct child_release_report report = {
		.long_rd_id = long_rd_id,
		.cause = cause,
	};

	if (k_msgq_put(&child_release_reports, &report, K_NO_WAIT)) {
		atomic_inc(&child_release_reports_dropped);
	}
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &child_release_report_work);
}

/**************************************************************************************************/

static struct dect_phy_mac_ft_assoc_pt *dect_phy_mac_ft_assoc_pt_get(uint32_t long_rd_id)
{
	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		if (ft_assoc_data.pts[i].in_use && ft_assoc_data.pts[i].long_rd_id == long_rd_id) {
			return &ft_assoc_data.pts[i];
		}
	}
	return NULL;
}

static bool capacity_available_locked(void)
{
	uint16_t count = 0;

	for (int i = 0; i < ARRAY_SIZE(ft_assoc_data.pts); i++) {
		count += ft_assoc_data.pts[i].in_use;
	}
	return count < MIN(dect_common_settings_mac_max_neighbors_get(),
			   DECT_PHY_MAC_FT_ASSOC_MAX_PTS);
}

bool dect_phy_mac_ft_assoc_pt_add_allowed(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	bool allowed = dect_phy_mac_ft_assoc_pt_get(long_rd_id) != NULL ||
		       capacity_available_locked();

	k_spin_unlock(&ft_assoc_data.lock, key);
	return allowed;
}

int dect_phy_mac_ft_assoc_pt_add_negotiated(uint32_t long_rd_id, uint16_t short_rd_id,
					  uint8_t flow_id, uint8_t peer_max_mcs, bool peer_mesh,
					  uint8_t harq_tx, uint8_t harq_rx)
{
	struct dect_phy_mac_ft_assoc_pt *pt;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	int ret = 0;

	if (flow_id < DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1 ||
	    flow_id > DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4) {
		flow_id = DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1;
	}

	pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	dect_phy_mac_route_peer_reset(long_rd_id);
	if (pt != NULL) {
		/* Re-association, as in the reference MAC: the queued data and the HARQ state are
		 * kept, also when the short RD ID changes.
		 */
		uint16_t old_short_rd_id = pt->short_rd_id;

		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
			dect_phy_mac_harq_resp_retire(long_rd_id);
		}
		pt->short_rd_id = short_rd_id;
		pt->tx_flow_ie_type = flow_id;
		pt->peer_max_mcs = peer_max_mcs;
		pt->peer_mesh = peer_mesh;
		pt->paging_count = 0;
		pt->releasing = false;
		pt->peer_mcs_update_pending = false;
		pt->release_handle = 0;
		pt->release_submitting = false;
		k_spin_unlock(&ft_assoc_data.lock, key);
		/* A peer that still transmits with the earlier Short RD ID shares the Long RD ID
		 * with this peer.
		 */
		if (old_short_rd_id != short_rd_id) {
			dect_phy_mac_rd_id_retire(long_rd_id, old_short_rd_id);
		}
		dect_phy_mac_rd_id_in_use(short_rd_id);
		return 0;
	}

	if (!capacity_available_locked()) {
		ret = -ENOMEM;
		goto exit;
	}
	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		if (!ft_assoc_data.pts[i].in_use) {
			pt = &ft_assoc_data.pts[i];
			break;
		}
	}
	if (pt == NULL) {
		ret = -ENOMEM;
		goto exit;
	}
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		dect_phy_mac_harq_peer_reset(long_rd_id);
		if (harq_tx > 1 || harq_rx > 1) {
			ret = dect_phy_mac_harq_peer_limits_set(long_rd_id, harq_tx, harq_rx);
			if (ret) {
				goto exit;
			}
		}
	}
	memset(pt, 0, sizeof(*pt));
	pt->in_use = true;
	pt->last_heard_ms = k_uptime_get_32();
	pt->long_rd_id = long_rd_id;
	pt->short_rd_id = short_rd_id;
	pt->tx_flow_ie_type = flow_id;
	pt->peer_max_mcs = peer_max_mcs;
	pt->peer_mesh = peer_mesh;
	dect_phy_mac_sample_association_changed(long_rd_id, false, true, 0, false);
	dect_phy_mac_dlc_tx_queue_init(&pt->tx_queue);
exit:
	k_spin_unlock(&ft_assoc_data.lock, key);
	if (!ret) {
		dect_phy_mac_rd_id_in_use(short_rd_id);
	}
	return ret;
}

int dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(uint32_t long_rd_id, uint16_t short_rd_id,
						uint8_t flow_id, uint8_t peer_max_mcs,
						bool peer_mesh)
{
	return dect_phy_mac_ft_assoc_pt_add_negotiated(long_rd_id, short_rd_id, flow_id,
						      peer_max_mcs, peer_mesh, 1, 1);
}

int dect_phy_mac_ft_assoc_pt_add(uint32_t long_rd_id, uint16_t short_rd_id, uint8_t flow_id)
{
	return dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(long_rd_id, short_rd_id, flow_id,
							    UINT8_MAX, true);
}

int dect_phy_mac_ft_assoc_peer_mcs_update_begin(uint32_t long_rd_id, uint8_t peer_max_mcs)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	int ret = 0;

	if (pt && peer_max_mcs < pt->peer_max_mcs) {
		if (pt->peer_mcs_update_pending || pt->tx_preparing) {
			ret = -EBUSY;
		}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		else if (dect_phy_mac_harq_tx_pending(long_rd_id)) {
			ret = -EBUSY;
		}
#endif
		else {
			pt->peer_mcs_update_pending = true;
			ret = 1;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

void dect_phy_mac_ft_assoc_peer_mcs_update_complete(uint32_t long_rd_id, uint16_t short_rd_id,
						    uint8_t peer_max_mcs)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt && pt->short_rd_id == short_rd_id) {
		pt->peer_max_mcs = peer_max_mcs;
		pt->peer_mcs_update_pending = false;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

void dect_phy_mac_ft_assoc_peer_mcs_update_cancel(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt) {
		pt->peer_mcs_update_pending = false;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

void dect_phy_mac_ft_assoc_tx_occasion_complete(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt) {
		pt->tx_preparing = false;
		pt->tx_preparing_bytes = 0;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

int dect_phy_mac_ft_assoc_mode_update(uint32_t long_rd_id, uint16_t short_rd_id,
				    const dect_phy_mac_association_req_t *request)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	int ret = -ENOENT;

	if (pt && pt->short_rd_id == short_rd_id && !pt->releasing) {
		pt->operating_mode = *request;
		ret = 0;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (!ret && request->ft_mode_bit) {
		/* A relay gets a part of the share only */
		dect_phy_mac_cluster_beacon_sa_allocate_request();
	}
#endif
	return ret;
}

static void dect_phy_mac_ft_assoc_pt_remove_locked(struct dect_phy_mac_ft_assoc_pt *pt,
						  uint8_t cause, bool neighbor_initiated)
{
	dect_phy_mac_sample_association_changed(pt->long_rd_id, false, false, cause,
					       neighbor_initiated);
	dect_phy_mac_route_peer_reset(pt->long_rd_id);
	dect_phy_mac_dlc_tx_queue_flush(&pt->tx_queue);
	pt->in_use = false;
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		dect_phy_mac_harq_peer_reset(pt->long_rd_id);
	}
	dect_phy_mac_link_peer_reset(pt->long_rd_id);
	dect_phy_mac_security_peer_retire(pt->long_rd_id);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_sa_table_release(pt->long_rd_id);
	dect_phy_mac_cluster_beacon_sa_allocate_request();
#endif
}

void dect_phy_mac_ft_assoc_pt_remove(uint32_t long_rd_id)
{
	dect_phy_mac_ft_assoc_pt_remove_reason(long_rd_id,
		DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION, false);
}

void dect_phy_mac_ft_assoc_pt_remove_reason(uint32_t long_rd_id, uint8_t cause,
					   bool neighbor_initiated)
{
	struct dect_phy_mac_ft_assoc_pt *pt;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);

	pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	if (pt != NULL) {
		dect_phy_mac_ft_assoc_pt_remove_locked(pt, cause, neighbor_initiated);
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

static void dect_phy_mac_ft_assoc_release_begin_locked(struct dect_phy_mac_ft_assoc_pt *pt,
						       uint8_t mcs, int8_t power_dbm,
						       uint8_t cause)
{
	pt->releasing = true;
	pt->release_cause = cause;
	pt->release_rounds = 0;
	pt->release_failures = 0;
	pt->release_handle = 0;
	pt->release_submitting = false;
	pt->paging_count = 0;
	pt->tx_mcs = mcs;
	pt->tx_power_dbm = power_dbm;
	dect_phy_mac_dlc_tx_queue_flush(&pt->tx_queue);
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
		dect_phy_mac_harq_peer_reset(pt->long_rd_id);
	}
}

int dect_phy_mac_ft_assoc_release_start(uint32_t long_rd_id, uint8_t mcs, int8_t power_dbm)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	int ret = -ENOENT;

	if (pt) {
		ret = pt->releasing ? -EALREADY : 0;
		if (!ret) {
			dect_phy_mac_ft_assoc_release_begin_locked(
				pt, mcs, power_dbm,
				DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION);
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

int dect_phy_mac_ft_assoc_release_claim(uint32_t long_rd_id,
				      struct dect_phy_mac_ft_assoc_tx_info *info,
				      uint32_t *handle)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	int ret = -ENODATA;

	*handle = 0;
	if (pt && pt->releasing) {
		if (pt->release_handle) {
			ret = -EBUSY;
		} else {
			pt->release_handle = dect_phy_ops_handle_next(&next_release_handle,
				DECT_PHY_MAC_CHILD_RELEASE_HANDLE_START,
				DECT_PHY_MAC_CHILD_RELEASE_HANDLE_END);
			*handle = pt->release_handle;
			*info = (struct dect_phy_mac_ft_assoc_tx_info) {
				.short_rd_id = pt->short_rd_id,
				.mcs = pt->tx_mcs,
				.tx_power_dbm = pt->tx_power_dbm,
				.release_cause = pt->release_cause,
				.queue_empty = true,
			};
			ret = 0;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

void dect_phy_mac_ft_assoc_release_complete(uint32_t handle, bool success)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	uint32_t removed = 0;
	bool completed = false;

	for (int i = 0; i < ARRAY_SIZE(ft_assoc_data.pts); i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		if (!pt->in_use || !pt->releasing || !handle || pt->release_handle != handle) {
			continue;
		}
		pt->release_handle = 0;
		pt->release_submitting = false;
		if (success || ++pt->release_failures >= DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES) {
			removed = pt->long_rd_id;
			completed = true;
			dect_phy_mac_ft_assoc_pt_remove_locked(pt, pt->release_cause, false);
		}
		break;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	if (completed) {
		child_release_report_submit(removed, success ? CHILD_RELEASE_TX_COMPLETED :
							      CHILD_RELEASE_TX_FAILED);
	}
}

bool dect_phy_mac_ft_assoc_release_is_current(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	bool current = false;

	for (int i = 0; i < ARRAY_SIZE(ft_assoc_data.pts); i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		if (pt->in_use && pt->releasing && handle && pt->release_handle == handle) {
			current = true;
			break;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return current;
}

bool dect_phy_mac_ft_assoc_release_submitting(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	bool current = false;

	for (int i = 0; i < ARRAY_SIZE(ft_assoc_data.pts); i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		if (pt->in_use && pt->releasing && handle && pt->release_handle == handle) {
			pt->release_submitting = true;
			current = true;
			break;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return current;
}

void dect_phy_mac_ft_assoc_clear_all(void)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);

	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		if (ft_assoc_data.pts[i].in_use) {
			dect_phy_mac_ft_assoc_pt_remove_locked(&ft_assoc_data.pts[i],
				DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION, false);
		}
	}
	ft_assoc_data.next_paging_index = 0;
	k_spin_unlock(&ft_assoc_data.lock, key);
}

bool dect_phy_mac_ft_assoc_pt_is_associated(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	bool associated = (dect_phy_mac_ft_assoc_pt_get(long_rd_id) != NULL);

	k_spin_unlock(&ft_assoc_data.lock, key);
	return associated;
}

bool dect_phy_mac_ft_assoc_peer_matches(uint32_t id, uint16_t short_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(id);
	bool matches = pt && !pt->releasing && pt->short_rd_id == short_id;

	k_spin_unlock(&ft_assoc_data.lock, key);
	return matches;
}

bool dect_phy_mac_ft_assoc_peer_is_ft(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(id);
	bool is_ft = pt && !pt->releasing && pt->operating_mode.ft_mode_bit;

	k_spin_unlock(&ft_assoc_data.lock, key);
	return is_ft;
}

bool dect_phy_mac_ft_assoc_peer_relay_capable(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(id);
	bool relay = pt && !pt->releasing &&
		     (pt->operating_mode.ft_mode_bit ||
		      (pt->capability_valid &&
		       pt->capability.operating_mode ==
			       DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_AND_FT));

	k_spin_unlock(&ft_assoc_data.lock, key);
	return relay;
}

void dect_phy_mac_ft_assoc_peer_capability_set(uint32_t long_rd_id,
					       const dect_phy_mac_rd_capability_ie_t *capability,
					       bool nonce_waived)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt) {
		pt->capability = *capability;
		pt->capability_valid = true;
		pt->nonce_waived = nonce_waived;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

bool dect_phy_mac_ft_assoc_peer_mesh(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(id);
	bool mesh = pt && !pt->releasing && pt->peer_mesh;

	k_spin_unlock(&ft_assoc_data.lock, key);
	return mesh;
}

int dect_phy_mac_ft_assoc_long_rd_ids_get(uint32_t *long_rd_ids, int max_count)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	int count = 0;

	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS && count < max_count; i++) {
		if (ft_assoc_data.pts[i].in_use) {
			long_rd_ids[count++] = ft_assoc_data.pts[i].long_rd_id;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return count;
}

int dect_phy_mac_ft_assoc_long_rd_id_get(uint16_t short_rd_id, uint32_t *long_rd_id_out)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	int ret = -ENOENT;

	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		if (pt->in_use && pt->short_rd_id == short_rd_id) {
			*long_rd_id_out = pt->long_rd_id;
			ret = 0;
			break;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
int dect_phy_mac_ft_assoc_harq_tx_prepare(uint32_t long_rd_id, const uint8_t *data,
					uint16_t length,
					union nrf_modem_dect_phy_hdr *header)
{
	return dect_phy_mac_ft_assoc_harq_tx_prepare_epoch(
		long_rd_id, data, length, header, 0);
}

int dect_phy_mac_ft_assoc_harq_tx_prepare_epoch(uint32_t long_rd_id, const uint8_t *data,
					      uint16_t length,
					      union nrf_modem_dect_phy_hdr *header, uint32_t epoch)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	int ret = -ESHUTDOWN;

	if (pt && !pt->releasing && !pt->peer_mcs_update_pending) {
		int process = dect_phy_mac_harq_tx_free_process_get(long_rd_id);

		ret = process < 0 ? process : dect_phy_mac_harq_tx_prepare_process(
			long_rd_id, process, data, length, header, epoch);
	}
	if (pt) {
		/* Stored in HARQ or discarded */
		pt->tx_preparing_bytes = 0;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

int dect_phy_mac_ft_assoc_harq_pcc_handle(
	uint16_t short_rd_id, uint64_t stf_start_time,
	const struct dect_phy_header_type2_format0_t *header, uint32_t *long_rd_id_out,
	uint32_t *handle, enum dect_phy_mac_harq_tx_result *result)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	int ret = -ENOENT;

	*result = DECT_PHY_MAC_HARQ_TX_RESULT_NONE;
	*handle = 0;
	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		if (pt->in_use && pt->short_rd_id == short_rd_id) {
			*long_rd_id_out = pt->long_rd_id;
			pt->last_heard_ms = k_uptime_get_32();
			ret = 0;
			if (header->format == DECT_PHY_HEADER_FORMAT_000) {
				uint8_t tx_limit, rx_limit;

				dect_phy_mac_harq_peer_limits_get(pt->long_rd_id, &tx_limit,
								&rx_limit);
				if (header->df_harq_process_number >= rx_limit) {
					ret = -EINVAL;
					break;
				}
				ret = dect_phy_mac_harq_resp_reserve(pt->long_rd_id, handle);
				if (ret) {
					break;
				}
				pt->paging_count = 0;
				dect_phy_mac_harq_rx_pcc_handle(stf_start_time, pt->long_rd_id,
							      header);
			}
			bool pipelined = dect_phy_mac_harq_tx_pipeline_enabled(pt->long_rd_id);

			if (header->feedback.format1.format == 1 ||
			    (!pipelined && header->format == DECT_PHY_HEADER_FORMAT_000)) {
				*result = dect_phy_mac_harq_tx_feedback_handle(
					pt->long_rd_id, header->feedback.format1.format == 1
						? &header->feedback : NULL);
			}
			if (pipelined && *handle) {
				enum dect_phy_mac_harq_tx_result expired =
					dect_phy_mac_harq_ft_feedback_expire(pt->long_rd_id,
									   k_uptime_get());

				if (*result == DECT_PHY_MAC_HARQ_TX_RESULT_NONE ||
				    (expired == DECT_PHY_MAC_HARQ_TX_RESULT_FAILED &&
				     *result == DECT_PHY_MAC_HARQ_TX_RESULT_RETX)) {
					*result = expired;
				}
			}
			break;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

uint32_t dect_phy_mac_ft_assoc_tx_queue_bytes_get(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	uint32_t bytes = 0;

	if (pt && !pt->releasing) {
		bytes = dect_phy_mac_dlc_tx_queue_byte_count(&pt->tx_queue);
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return bytes;
}

uint32_t dect_phy_mac_ft_assoc_tx_buffered_bytes_get(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	uint32_t bytes = 0;

	if (pt && !pt->releasing) {
		bytes = dect_phy_mac_dlc_tx_queue_byte_count(&pt->tx_queue) +
			pt->tx_preparing_bytes + dect_phy_mac_harq_tx_unsent_bytes_get(long_rd_id);
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return bytes;
}
#endif

uint8_t dect_phy_mac_ft_assoc_tx_queue_fill_percent(void)
{
	uint32_t fill = 0;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);

	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];
		uint32_t sdus, bytes;

		if (!pt->in_use || pt->releasing) {
			continue;
		}
		sdus = dect_phy_mac_dlc_tx_queue_sdu_count(&pt->tx_queue) * 100U /
		       CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS;
		bytes = dect_phy_mac_dlc_tx_queue_byte_count(&pt->tx_queue) * 100U /
			CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES;
		fill = MAX(fill, MAX(sdus, bytes));
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return MIN(fill, 100U);
}

void dect_phy_mac_ft_assoc_paging_reset(uint32_t long_rd_id)
{
	struct dect_phy_mac_ft_assoc_pt *pt;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);

	pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	if (pt != NULL) {
		pt->paging_count = 0;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

static bool dect_phy_mac_ft_assoc_pt_tx_pending(struct dect_phy_mac_ft_assoc_pt *pt);

enum ft_assoc_tx_kind {
	FT_ASSOC_TX_PLAIN,
	FT_ASSOC_TX_ROUTED,
	FT_ASSOC_TX_EXTENSION,
	FT_ASSOC_TX_RESOURCE_ALLOC,
};

static int ft_assoc_tx_data_add(uint32_t long_rd_id, const void *data, uint16_t data_len,
				uint8_t mcs, int8_t tx_power_dbm, enum ft_assoc_tx_kind kind)
{
	struct dect_phy_mac_ft_assoc_pt *pt;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	bool page = false;
	int ret;

	pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	if (pt == NULL) {
		ret = -ENOENT;
	} else if (pt->releasing) {
		ret = -ESHUTDOWN;
	} else {
		/* Project-specific: the next beacon was encoded when the previous one ended.
		 * Page a PT with new data already in that beacon, not one period later.
		 */
		page = !dect_phy_mac_ft_assoc_pt_tx_pending(pt);
		pt->tx_mcs = mcs;
		pt->tx_power_dbm = tx_power_dbm;
		switch (kind) {
		case FT_ASSOC_TX_EXTENSION:
			ret = dect_phy_mac_dlc_tx_queue_add_extension(&pt->tx_queue, data,
								      data_len);
			break;
		case FT_ASSOC_TX_ROUTED:
			ret = dect_phy_mac_dlc_tx_queue_add_routed(&pt->tx_queue, data, data_len);
			break;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		case FT_ASSOC_TX_RESOURCE_ALLOC:
			page = true;
			ret = dect_phy_mac_dlc_tx_queue_add_resource_alloc(&pt->tx_queue, data);
			if (!ret) {
				pt->sa_announce_pending = true;
				pt->sa_announce_retry = false;
			}
			break;
#endif
		default:
			ret = dect_phy_mac_dlc_tx_queue_add(&pt->tx_queue, data, data_len);
			break;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	if (!ret && page) {
		dect_phy_mac_cluster_beacon_paging_refresh();
	}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
	if (!ret) {
		dect_phy_mac_cluster_beacon_harq_tx_prepare();
	}
#endif
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (!ret) {
		dect_phy_mac_cluster_beacon_sa_dl_wake();
	}
#endif
	return ret;
}

int dect_phy_mac_ft_assoc_tx_data_add(uint32_t id, const uint8_t *data, uint16_t length,
				     uint8_t mcs, int8_t power_dbm)
{
	return ft_assoc_tx_data_add(id, data, length, mcs, power_dbm, FT_ASSOC_TX_PLAIN);
}

int dect_phy_mac_ft_assoc_tx_routed_data_add(uint32_t id, const uint8_t *data, uint16_t length,
					   uint8_t mcs, int8_t power_dbm)
{
	return ft_assoc_tx_data_add(id, data, length, mcs, power_dbm, FT_ASSOC_TX_ROUTED);
}

int dect_phy_mac_ft_assoc_tx_extension_add(uint32_t id, const uint8_t *data, uint16_t length,
					 uint8_t mcs, int8_t power_dbm)
{
	return ft_assoc_tx_data_add(id, data, length, mcs, power_dbm, FT_ASSOC_TX_EXTENSION);
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
int dect_phy_mac_ft_assoc_tx_resource_alloc_add(uint32_t id,
						const dect_phy_mac_resource_alloc_ie_t *ie,
						uint8_t mcs, int8_t power_dbm)
{
	return ft_assoc_tx_data_add(id, ie, sizeof(*ie), mcs, power_dbm,
				    FT_ASSOC_TX_RESOURCE_ALLOC);
}
#endif

/**************************************************************************************************/

/* Queued data, or HARQ data waiting for feedback or retransmission */
static bool dect_phy_mac_ft_assoc_pt_tx_pending(struct dect_phy_mac_ft_assoc_pt *pt)
{
	if (pt->releasing) {
		return !pt->release_handle;
	}
	if (dect_phy_mac_dlc_tx_queue_sdu_count(&pt->tx_queue) > 0) {
		return true;
	}
	return IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) &&
	       dect_phy_mac_harq_tx_pending(pt->long_rd_id);
}

static bool dect_phy_mac_ft_assoc_pt_inactive_locked(const struct dect_phy_mac_ft_assoc_pt *pt,
						     uint32_t now_ms)
{
	uint32_t timeout = dect_phy_mac_ft_inactivity_timeout_ms(
		dect_common_settings_mac_neighbor_inactivity_get(), pt->ul_period_ms,
		dect_common_settings_dlc_release_window_ms_get());

	return timeout && (now_ms - pt->last_heard_ms) >= timeout;
}

void dect_phy_mac_ft_assoc_pt_heard(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt) {
		pt->last_heard_ms = k_uptime_get_32();
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

void dect_phy_mac_ft_assoc_pt_ul_period_set(uint32_t long_rd_id, uint32_t ul_period_ms)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt) {
		pt->ul_period_ms = ul_period_ms;
		pt->last_heard_ms = k_uptime_get_32();
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static bool ft_assoc_pt_harq_dl_pending_locked(struct dect_phy_mac_ft_assoc_pt *pt)
{
	if (dect_phy_mac_dlc_tx_queue_has_resource_alloc(&pt->tx_queue)) {
		return true;
	}
	return IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) &&
	       dect_phy_mac_harq_tx_pending(pt->long_rd_id);
}

bool dect_phy_mac_ft_assoc_pt_harq_dl_pending(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	bool pending = pt && ft_assoc_pt_harq_dl_pending_locked(pt);

	k_spin_unlock(&ft_assoc_data.lock, key);
	return pending;
}

void dect_phy_mac_ft_assoc_sa_announce_harq_done(uint32_t long_rd_id, bool acked)
{
	bool retry = false;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt && pt->sa_announce_pending) {
		if (!acked) {
			pt->sa_announce_pending = false;
			pt->sa_announce_retry = true;
			retry = true;
		} else if (!dect_phy_mac_dlc_tx_queue_has_resource_alloc(&pt->tx_queue) &&
			   (!IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) ||
			    !dect_phy_mac_harq_tx_pending(pt->long_rd_id))) {
			pt->sa_announce_pending = false;
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	if (retry) {
		dect_phy_mac_cluster_beacon_sa_announce_request();
	}
}

bool dect_phy_mac_ft_assoc_sa_announce_retry_take(uint32_t long_rd_id)
{
	bool retry = false;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);

	if (pt && pt->sa_announce_retry) {
		pt->sa_announce_retry = false;
		retry = true;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);
	return retry;
}

/* True when the data of the PT goes in its downlink places, so the PT is not paged for it.
 * Resource Allocation IEs and pending HARQ PDUs still use paging and HARQ so the PT reliably
 * receives updated places before burst DL uses them.
 */
static bool ft_assoc_pt_dl_burst(struct dect_phy_mac_ft_assoc_pt *pt)
{
	const struct dect_phy_mac_sa_entry *entry;

	if (pt->releasing || !dect_phy_mac_sa_burst_enabled() ||
	    ft_assoc_pt_harq_dl_pending_locked(pt)) {
		return false;
	}
	entry = dect_phy_mac_sa_table_get(pt->long_rd_id);

	return entry && entry->allocated && entry->announced && entry->place_count;
}
#endif

int dect_phy_mac_ft_assoc_paging_rd_ids_get(uint16_t *short_rd_ids, int max_count,
					    bool new_round)
{
	uint32_t failed_long_rd_ids[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint32_t removed_long_rd_ids[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint32_t inactive_long_rd_ids[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	uint32_t now_ms = k_uptime_get_32();
	int inactive_count = 0;
	int failed_count = 0;
	int removed_count = 0;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	bool sa_announce_retry = false;
#endif
	int count = 0;
	int first_skipped = -1;
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);

	if (new_round) {
		ft_assoc_data.round_start_index = ft_assoc_data.next_paging_index;
	}

	/* Round robin over PTs when there are more PTs to page than room in a beacon */
	for (int n = 0; n < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; n++) {
		int i = (ft_assoc_data.round_start_index + n) % DECT_PHY_MAC_FT_ASSOC_MAX_PTS;
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		/* The PT is not heard for its ULPeriod and the retransmission allowance:
		 * release it, which also frees the resources when it does not answer.
		 */
		if (new_round && pt->in_use && !pt->releasing &&
		    dect_phy_mac_ft_assoc_pt_inactive_locked(pt, now_ms)) {
			inactive_long_rd_ids[inactive_count++] = pt->long_rd_id;
			dect_phy_mac_ft_assoc_release_begin_locked(
				pt, 0, dect_common_settings_ref_get()->tx.power_dbm,
				DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY);
		}
		/* Do not time out a modem-accepted TX: its concrete radio token must drain. */
		if (new_round && pt->in_use && pt->releasing && !pt->release_submitting &&
		    ++pt->release_rounds > CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_COUNT) {
			removed_long_rd_ids[removed_count++] = pt->long_rd_id;
			dect_phy_mac_ft_assoc_pt_remove_locked(pt, pt->release_cause, false);
			continue;
		}
		if (!pt->in_use || !dect_phy_mac_ft_assoc_pt_tx_pending(pt)) {
			if (new_round) {
				pt->paging_count = 0;
			}
			continue;
		}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		/* The PT receives its data in the downlink places without answering, so a silent
		 * PT is not a paging failure, and the queue of the data is not discarded.
		 */
		if (ft_assoc_pt_dl_burst(pt)) {
			pt->paging_count = 0;
			continue;
		}
#endif
		if (!new_round) {
			if (count < max_count) {
				short_rd_ids[count++] = pt->short_rd_id;
			}
			continue;
		}
		if (pt->paging_count >= CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_COUNT) {
			dect_phy_mac_dlc_tx_queue_flush(&pt->tx_queue);
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
				dect_phy_mac_harq_tx_flush(pt->long_rd_id);
			}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			if (pt->sa_announce_pending) {
				pt->sa_announce_pending = false;
				pt->sa_announce_retry = true;
				sa_announce_retry = true;
			}
#endif
			pt->paging_count = 0;
			pt->paging_fail_count++;
			failed_long_rd_ids[failed_count++] = pt->long_rd_id;
			continue;
		}
		if (count < max_count) {
			short_rd_ids[count++] = pt->short_rd_id;
			pt->paging_count++;
		} else if (first_skipped < 0) {
			first_skipped = i;
		}
	}
	if (new_round) {
		ft_assoc_data.next_paging_index = (first_skipped < 0) ? 0 : first_skipped;
	}
	k_spin_unlock(&ft_assoc_data.lock, key);

	for (int i = 0; i < inactive_count; i++) {
		dect_mac_warn("Child %u not heard for its ULPeriod: releasing it",
			      inactive_long_rd_ids[i]);
	}
	for (int i = 0; i < removed_count; i++) {
		dect_mac_warn("Child %u removed locally: Release paging/resources exhausted; "
			  "peer receipt not confirmed", removed_long_rd_ids[i]);
	}
	for (int i = 0; i < failed_count; i++) {
		dect_mac_warn("No response to paging from PT long RD ID %u in %d beacons: "
			  "queued data discarded",
			  failed_long_rd_ids[i], CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_COUNT);
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (sa_announce_retry) {
		dect_phy_mac_cluster_beacon_sa_announce_request();
	}
#endif
	return count;
}

/**************************************************************************************************/

static int dect_phy_mac_ft_assoc_max_sdu_bytes_get(uint8_t max_slots, uint16_t mac_header_len,
						   uint8_t mcs)
{
	int pdu_bytes;

	if (max_slots == 0) {
		return -EINVAL;
	}
	/* PHY packet length field is coded as slot count - 1 */
	pdu_bytes = dect_common_utils_slots_in_bytes(max_slots - 1, mcs);
	if (pdu_bytes <= mac_header_len) {
		return -EINVAL;
	}
	return pdu_bytes - mac_header_len;
}

int dect_phy_mac_ft_assoc_max_sdu_len_get(uint8_t max_slots, uint16_t mac_header_len,
					  uint8_t mcs)
{
	int sdu_bytes = dect_phy_mac_ft_assoc_max_sdu_bytes_get(max_slots, mac_header_len, mcs);
	int data_len;

	if (sdu_bytes < 0) {
		return sdu_bytes;
	}
	data_len = sdu_bytes;
	while (data_len > 0 && dect_phy_mac_dlc_mac_sdu_len_get(data_len) > sdu_bytes) {
		data_len--;
	}
	return data_len;
}

int dect_phy_mac_ft_assoc_tx_occasion(uint32_t long_rd_id, uint8_t max_slots,
				      uint16_t mac_header_len,
				      struct dect_phy_mac_ft_assoc_tx_info *tx_info_out,
				      sys_dlist_t *mac_sdu_list)
{
	struct dect_phy_mac_ft_assoc_pt *pt;
	/* Taken before the lock: the link adaptation has its own lock */
	uint8_t link_mcs = dect_phy_mac_link_mcs_get(long_rd_id, UINT8_MAX);
	int8_t link_dbm = dect_phy_mac_link_tx_power_get(long_rd_id, INT8_MAX);
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	int max_bytes;
	uint8_t mcs;
	int ret;

	pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	if (pt == NULL) {
		ret = -ENOENT;
		goto exit;
	}
	if (pt->releasing) {
		ret = -ESHUTDOWN;
		goto exit;
	}

	if (pt->peer_mcs_update_pending || pt->tx_preparing) {
		ret = -EBUSY;
		goto exit;
	}

	mcs = MIN(MIN(pt->tx_mcs, link_mcs), pt->peer_max_mcs);
	max_bytes = dect_phy_mac_ft_assoc_max_sdu_bytes_get(max_slots, mac_header_len, mcs);
	if (max_bytes < 0) {
		ret = max_bytes;
		goto exit;
	}

	ret = dect_phy_mac_dlc_tx_occasion(&pt->tx_queue, pt->tx_flow_ie_type, max_bytes,
					   mac_sdu_list);
	if (ret > 0) {
		pt->tx_preparing = true;
		pt->tx_preparing_bytes = ret;
		tx_info_out->short_rd_id = pt->short_rd_id;
		tx_info_out->mcs = mcs;
		tx_info_out->tx_power_dbm = MIN(pt->tx_power_dbm, link_dbm);
		tx_info_out->queue_empty =
			(dect_phy_mac_dlc_tx_queue_sdu_count(&pt->tx_queue) == 0);
		pt->tx_occasion_count++;
	}
exit:
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
int dect_phy_mac_ft_assoc_tx_info_get(uint32_t long_rd_id,
				      struct dect_phy_mac_ft_assoc_tx_info *tx_info_out)
{
	uint8_t link_mcs = dect_phy_mac_link_mcs_get(long_rd_id, UINT8_MAX);
	int8_t link_dbm = dect_phy_mac_link_tx_power_get(long_rd_id, INT8_MAX);
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	struct dect_phy_mac_ft_assoc_pt *pt;
	int ret = 0;

	if (!tx_info_out) {
		ret = -EINVAL;
		goto exit;
	}
	pt = dect_phy_mac_ft_assoc_pt_get(long_rd_id);
	if (!pt) {
		ret = -ENOENT;
		goto exit;
	}
	if (pt->releasing) {
		ret = -ESHUTDOWN;
		goto exit;
	}
	tx_info_out->short_rd_id = pt->short_rd_id;
	tx_info_out->mcs = MIN(MIN(pt->tx_mcs, link_mcs), pt->peer_max_mcs);
	tx_info_out->tx_power_dbm = MIN(pt->tx_power_dbm, link_dbm);
	tx_info_out->queue_empty =
		(dect_phy_mac_dlc_tx_queue_sdu_count(&pt->tx_queue) == 0);
exit:
	k_spin_unlock(&ft_assoc_data.lock, key);
	return ret;
}
#endif

/**************************************************************************************************/

void dect_phy_mac_ft_assoc_status_print(dect_phy_mac_print_fn print, const void *context)
{
	struct dect_phy_mac_ft_assoc_pt pts[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	struct dect_phy_mac_dlc_tx_queue_stats queue_stats[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	k_spinlock_key_t key = k_spin_lock(&ft_assoc_data.lock);
	bool any = false;

	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		struct dect_phy_mac_ft_assoc_pt *pt = &ft_assoc_data.pts[i];

		pts[i] = *pt;
		if (pt->in_use) {
			dect_phy_mac_dlc_tx_queue_stats_get(&pt->tx_queue, &queue_stats[i]);
		}
	}
	k_spin_unlock(&ft_assoc_data.lock, key);

	print(context, "Child associations:");
	for (int i = 0; i < DECT_PHY_MAC_FT_ASSOC_MAX_PTS; i++) {
		if (!pts[i].in_use) {
			continue;
		}
		any = true;
		print(context, "    Child long RD ID %u (0x%08x), short RD ID %u (0x%04x):",
			   pts[i].long_rd_id, pts[i].long_rd_id,
			   pts[i].short_rd_id, pts[i].short_rd_id);
		print(context, "      TX queue:          %u/%u SDUs, %u/%u bytes",
			   queue_stats[i].sdu_count,
			   CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS,
			   queue_stats[i].byte_count,
			   CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES);
		print(context, "      TX queue peak:     %u SDUs, %u bytes",
			   queue_stats[i].high_water_sdu_count,
			   queue_stats[i].high_water_byte_count);
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
		uint8_t tx, rx;

		dect_phy_mac_harq_peer_limits_get(pts[i].long_rd_id, &tx, &rx);
		print(context, "      HARQ processes: TX %u, RX %u", tx, rx);
#endif
		print(context, "      Paged (current):   %u beacons", pts[i].paging_count);
		print(context, "      Paging failures:   %u", pts[i].paging_fail_count);
		print(context, "      TX occasions:      %u", pts[i].tx_occasion_count);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		const struct dect_phy_mac_sa_entry *sa =
			dect_phy_mac_sa_table_get(pts[i].long_rd_id);

		if (sa && sa->allocated) {
			print(context, "      Access method:     scheduled access (%s), %u places, "
			      "%u slots of the cycle, %s", sa->automatic ? "share" : "set",
			      sa->place_count, dect_phy_mac_sa_entry_cycle_slots(sa),
			      dect_phy_mac_sa_entry_announce_needed(sa) ? "not told to the PT yet" :
									  "told to the PT");
		} else {
			print(context, "      Access method:     random access");
		}
#else
		print(context, "      Access method:     random access");
#endif
		print(context, "      FT mode:           %s",
			   pts[i].operating_mode.ft_mode_bit ? "active" : "inactive");
		print(context, "      Mesh capability:   %s",
			   pts[i].peer_mesh ? "yes, routed downlink" : "no, unrouted downlink");
		if (pts[i].capability_valid) {
			dect_phy_mac_capability_print(print, context, "      ",
						      &pts[i].capability);
		}
		if (pts[i].nonce_waived) {
			print(context, "      Beacon Nonce:      none, Release 1 peer accepted");
		}
		if (pts[i].operating_mode.ft_mode_bit) {
			print(context, "      FT cluster:        channel %u, period %d ms",
				pts[i].operating_mode.next_cluster_channel,
				dect_phy_mac_pdu_cluster_beacon_period_in_ms(
					pts[i].operating_mode.cluster_beacon_period));
		}
		if (pts[i].releasing) {
			print(context, "      Release pending:   %s, %u failed attempts",
				   pts[i].release_submitting ? "TX completion" :
							      "response/submission opportunity",
				   pts[i].release_failures);
		}
	}
	if (!any) {
		print(context, "    none");
	}
}
