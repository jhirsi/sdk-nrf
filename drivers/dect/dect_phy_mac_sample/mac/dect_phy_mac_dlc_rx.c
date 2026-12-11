/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <stddef.h>
#include <string.h>

#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_dlc_rx.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_nbr.h"

struct dlc_rx_context {
	bool used;
	bool first;
	bool last;
	bool delivered;
	uint8_t type;
	uint8_t flow;
	uint16_t sequence;
	uint16_t first_length;
	uint16_t last_offset;
	uint16_t length;
	uint16_t high_water;
	uint16_t received;
	uint32_t network;
	uint32_t local;
	uint32_t peer;
	int64_t created;
	uint8_t data[DECT_PHY_MAC_DLC_MAX_SDU_LEN];
	uint8_t present[DIV_ROUND_UP(DECT_PHY_MAC_DLC_MAX_SDU_LEN, 8)];
};

static struct {
	struct k_spinlock lock;
	uint32_t generation;
	uint32_t completed_reclaims;
	uint32_t incomplete_reclaims;
	uint32_t stale_restarts;
	uint16_t reject_enobufs;
	uint16_t timeouts;
	struct dlc_rx_context contexts[DECT_PHY_MAC_DLC_RX_CONTEXTS];
} rx;

BUILD_ASSERT(sizeof(rx) <= 32768, "DLC RX state must fit within 32 KiB");

__weak int64_t dect_phy_mac_dlc_rx_time_get(void)
{
	return k_uptime_get();
}

static void dlc_rx_timeout(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(rx_timeout, dlc_rx_timeout);

void dect_phy_mac_dlc_rx_expire(void)
{
	int expired = 0;
	int64_t remaining = DECT_PHY_MAC_DLC_RX_TIMEOUT_MS;
	bool active = false;
	int64_t now = dect_phy_mac_dlc_rx_time_get();
	k_spinlock_key_t key = k_spin_lock(&rx.lock);

	for (int i = 0; i < ARRAY_SIZE(rx.contexts); i++) {
		struct dlc_rx_context *context = &rx.contexts[i];

		if (context->used && now - context->created >= DECT_PHY_MAC_DLC_RX_TIMEOUT_MS) {
			expired += !context->delivered;
			context->used = false;
		}
		active |= context->used;
		if (context->used) {
			remaining = MIN(remaining, DECT_PHY_MAC_DLC_RX_TIMEOUT_MS -
						  (now - context->created));
		}
	}
	if (expired) {
		rx.timeouts += (uint16_t)MIN(expired, UINT16_MAX - rx.timeouts);
	}
	k_spin_unlock(&rx.lock, key);
	if (expired) {
		dect_mac_warn("DLC RX timeout: discarded %d incomplete SDU(s)", expired);
	}
	if (active) {
		k_work_schedule(&rx_timeout, K_MSEC(remaining));
	}
}

static void dlc_rx_timeout(struct k_work *work)
{
	ARG_UNUSED(work);
	dect_phy_mac_dlc_rx_expire();
}

void dect_phy_mac_dlc_rx_release(uint32_t peer, uint8_t flow, uint16_t sequence, uint8_t type)
{
	k_spinlock_key_t key = k_spin_lock(&rx.lock);

	for (int i = 0; i < ARRAY_SIZE(rx.contexts); i++) {
		struct dlc_rx_context *context = &rx.contexts[i];

		if (context->used && context->delivered && context->peer == peer &&
		    context->flow == flow && context->sequence == sequence &&
		    context->type == type) {
			context->used = false;
			break;
		}
	}
	k_spin_unlock(&rx.lock, key);
}

void dect_phy_mac_dlc_rx_peer_reset(uint32_t peer)
{
	k_spinlock_key_t key = k_spin_lock(&rx.lock);

	/* Invalidate resolutions in progress without taking association locks here. */
	rx.generation++;
	for (int i = 0; i < ARRAY_SIZE(rx.contexts); i++) {
		if (rx.contexts[i].peer == peer) {
			rx.contexts[i].used = false;
		}
	}
	k_spin_unlock(&rx.lock, key);
}

static int dlc_rx_peer_get(const dect_phy_mac_type_header_t *type,
			   const dect_phy_mac_common_header_t *common,
			   uint16_t short_id, uint32_t local, uint32_t *peer)
{
	if (type->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
		if (common->receiver_id != local ||
		    (!dect_phy_mac_client_parent_matches(common->transmitter_id, short_id) &&
		     !dect_phy_mac_ft_assoc_peer_matches(common->transmitter_id, short_id))) {
			return -EACCES;
		}
		*peer = common->transmitter_id;
		return *peer ? 0 : -EACCES;
	}
	if (type->type != DECT_PHY_MAC_HEADER_TYPE_PDU) {
		return -EACCES;
	}
	uint32_t parents[DECT_PHY_MAC_MAX_NEIGBORS];
	uint32_t children[DECT_PHY_MAC_FT_ASSOC_MAX_PTS];
	int count = dect_phy_mac_client_parent_ids_get(parents);

	*peer = 0;
	for (int i = 0; i < count; i++) {
		if (dect_phy_mac_client_parent_matches(parents[i], short_id)) {
			if (*peer && *peer != parents[i]) {
				return -EADDRINUSE;
			}
			*peer = parents[i];
		}
	}
	count = dect_phy_mac_ft_assoc_long_rd_ids_get(children, ARRAY_SIZE(children));
	for (int i = 0; i < count; i++) {
		if (dect_phy_mac_ft_assoc_peer_matches(children[i], short_id)) {
			if (*peer && *peer != children[i]) {
				return -EADDRINUSE;
			}
			*peer = children[i];
		}
	}
	return *peer ? 0 : -EACCES;
}

static bool dlc_rx_present(const struct dlc_rx_context *context, uint16_t offset)
{
	return (context->present[offset / 8] & BIT(offset % 8)) != 0;
}

static void dlc_rx_context_init(struct dlc_rx_context *context, uint32_t network,
				uint32_t local, uint32_t peer, uint8_t flow,
				const dect_phy_mac_data_sdu_t *segment, int64_t now)
{
	memset(context, 0, sizeof(*context));
	context->used = true;
	context->network = network;
	context->local = local;
	context->peer = peer;
	context->flow = flow;
	context->sequence = segment->seq_nbr;
	context->type = segment->dlc_ie_type;
	context->created = now;
}

static int dlc_rx_store(struct dlc_rx_context *context,
			const dect_phy_mac_data_sdu_t *segment,
			struct dect_phy_mac_dlc_rx_result *result,
			struct dect_phy_mac_dlc_rx_result **result_out)
{
	bool first = segment->seg_info == DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT ||
		     segment->seg_info == DECT_PHY_MAC_DLC_SI_COMPLETE;
	bool last = segment->seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT ||
		    segment->seg_info == DECT_PHY_MAC_DLC_SI_COMPLETE;
	uint16_t offset = first ? 0 : segment->seg_offset;
	uint16_t end = offset + segment->data_length;

	if ((context->last && (end > context->length ||
			      (last && (end != context->length ||
					offset != context->last_offset)))) ||
	    (last && context->high_water > end) ||
	    (first && context->first && context->first_length != segment->data_length)) {
		return -EBADMSG;
	}
	for (uint16_t i = 0; i < segment->data_length; i++) {
		if (dlc_rx_present(context, offset + i) &&
		    context->data[offset + i] != segment->data[i]) {
			return -EBADMSG;
		}
	}
	for (uint16_t i = 0; i < segment->data_length; i++) {
		if (!dlc_rx_present(context, offset + i)) {
			context->received++;
			context->present[(offset + i) / 8] |= BIT((offset + i) % 8);
			context->data[offset + i] = segment->data[i];
		}
	}
	if (first) {
		context->first = true;
		context->first_length = segment->data_length;
	}
	if (last) {
		context->last = true;
		context->length = end;
		context->last_offset = offset;
	}
	context->high_water = MAX(context->high_water, end);
	if (context->first && context->last && context->received == context->length &&
	    !context->delivered) {
		struct dect_phy_mac_dlc_rx_result *dst = result;

		if (!dst) {
			dst = dect_phy_mac_mem_alloc(
				offsetof(struct dect_phy_mac_dlc_rx_result, data) +
				context->length);
			if (!dst) {
				return -ENOMEM;
			}
			*result_out = dst;
		}
		context->delivered = true;
		dst->peer = context->peer;
		dst->routed = context->type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING;
		dst->extension = context->type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION;
		dst->length = context->length;
		memcpy(dst->data, context->data, context->length);
		return 1;
	}
	return 0;
}

static int dlc_rx_receive_impl(const dect_phy_mac_type_header_t *type,
			       const dect_phy_mac_common_header_t *common,
			       uint16_t short_id, uint8_t short_network, uint8_t flow,
			       const dect_phy_mac_data_sdu_t *segment,
			       struct dect_phy_mac_dlc_rx_result *result,
			       struct dect_phy_mac_dlc_rx_result **result_out)
{
	int ret = -EINVAL;
	uint32_t peer;
	uint32_t generation;
	uint32_t network = dect_common_settings_ref_get()->common.network_id;
	uint32_t local = dect_common_settings_ref_get()->common.transmitter_id;

	if (result_out) {
		*result_out = NULL;
	}
	if (!type || !common || !segment || (!result && !result_out)) {
		goto rejected;
	}
	if (short_network != (network & 0xff) ||
	    flow < DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1 ||
	    flow > DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4) {
		ret = -EACCES;
		goto rejected;
	}
	if (segment->dlc_ie_type != DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING &&
	    segment->dlc_ie_type != DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING &&
	    segment->dlc_ie_type != DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION) {
		ret = -ENOTSUP;
		goto rejected;
	}
	if (segment->seq_nbr > DECT_PHY_MAC_DLC_SEQUENCE_MASK ||
	    segment->seg_info > DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT ||
	    !segment->data_length || segment->data_length > sizeof(segment->data)) {
		goto rejected;
	}
	bool first = segment->seg_info == DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT ||
		     segment->seg_info == DECT_PHY_MAC_DLC_SI_COMPLETE;
	uint32_t offset = first ? 0 : segment->seg_offset;

	if ((first && segment->seg_offset) || (!first && !offset) ||
	    offset + segment->data_length > DECT_PHY_MAC_DLC_MAX_SDU_LEN) {
		ret = -EMSGSIZE;
		goto rejected;
	}
	k_spinlock_key_t key = k_spin_lock(&rx.lock);

	generation = rx.generation;
	k_spin_unlock(&rx.lock, key);
	ret = dlc_rx_peer_get(type, common, short_id, local, &peer);
	if (ret) {
		goto rejected;
	}
	dect_phy_mac_dlc_rx_expire();
	int64_t now = dect_phy_mac_dlc_rx_time_get();
	struct dlc_rx_context *context = NULL;
	struct dlc_rx_context *unused = NULL;
	struct dlc_rx_context *completed = NULL;
	struct dlc_rx_context *incomplete = NULL;

	key = k_spin_lock(&rx.lock);
	if (generation != rx.generation) {
		k_spin_unlock(&rx.lock, key);
		ret = -EAGAIN;
		goto rejected;
	}
	for (int i = 0; i < ARRAY_SIZE(rx.contexts); i++) {
		struct dlc_rx_context *candidate = &rx.contexts[i];

		if (!candidate->used) {
			unused = candidate;
		} else if (candidate->network == network && candidate->local == local &&
			   candidate->peer == peer && candidate->flow == flow &&
			   candidate->sequence == segment->seq_nbr &&
			   candidate->type == segment->dlc_ie_type) {
			context = candidate;
			break;
		}
		if (candidate->used && candidate->delivered &&
		    (!completed || candidate->created < completed->created)) {
			completed = candidate;
		}
		if (candidate->used && !candidate->delivered &&
		    (!incomplete || candidate->created < incomplete->created)) {
			incomplete = candidate;
		}
	}
	bool existing = context != NULL;

	if (!context) {
		if (!unused && completed) {
			unused = completed;
			rx.completed_reclaims++;
		}
		/* Project-specific: an SDU whose sender gave up (for example after a HARQ discard
		 * or a collision) never completes and would hold its context until the timeout.
		 * Every context taken by such SDUs rejects all new data, so the oldest incomplete
		 * SDU, which is the most likely to be dead, is dropped instead.
		 */
		if (!unused && incomplete) {
			unused = incomplete;
			rx.incomplete_reclaims++;
		}
		if (!unused) {
			k_spin_unlock(&rx.lock, key);
			ret = -ENOBUFS;
			goto rejected;
		}
		context = unused;
	}
	if (!existing) {
		dlc_rx_context_init(context, network, local, peer, flow, segment, now);
	}
	ret = dlc_rx_store(context, segment, result, result_out);
	if (ret == -EBADMSG && existing && !context->delivered) {
		/* Project-specific: the sequence number wrapped around while the context of an SDU
		 * with a lost fragment was waiting. The segment belongs to a new SDU, so the stale
		 * context is dropped and a new one is started.
		 */
		dlc_rx_context_init(context, network, local, peer, flow, segment, now);
		rx.stale_restarts++;
		ret = dlc_rx_store(context, segment, result, result_out);
	}
	if (ret < 0) {
		context->used = false;
	}
	k_spin_unlock(&rx.lock, key);
	if (ret < 0) {
		goto rejected;
	}
	k_work_schedule(&rx_timeout, K_MSEC(DECT_PHY_MAC_DLC_RX_TIMEOUT_MS));
	return ret;

rejected:
	if (ret == -ENOBUFS) {
		key = k_spin_lock(&rx.lock);
		if (rx.reject_enobufs < UINT16_MAX) {
			rx.reject_enobufs++;
		}
		k_spin_unlock(&rx.lock, key);
	}
	dect_mac_warn("DLC service 1 RX rejected (short RD ID %u, flow %u): %d",
		  short_id, flow, ret);
	return ret;
}

int dect_phy_mac_dlc_rx_receive(const dect_phy_mac_type_header_t *type,
			      const dect_phy_mac_common_header_t *common,
			      uint16_t short_id, uint8_t short_network, uint8_t flow,
			      const dect_phy_mac_data_sdu_t *segment,
			      struct dect_phy_mac_dlc_rx_result *result)
{
	return dlc_rx_receive_impl(type, common, short_id, short_network, flow, segment, result,
				   NULL);
}

int dect_phy_mac_dlc_rx_receive_alloc(const dect_phy_mac_type_header_t *type,
				      const dect_phy_mac_common_header_t *common,
				      uint16_t short_id, uint8_t short_network, uint8_t flow,
				      const dect_phy_mac_data_sdu_t *segment,
				      struct dect_phy_mac_dlc_rx_result **result_out)
{
	return dlc_rx_receive_impl(type, common, short_id, short_network, flow, segment, NULL,
				   result_out);
}

void dect_phy_mac_dlc_rx_status_print(dect_phy_mac_print_fn print, const void *context)
{
	uint8_t slots_in_use;
	uint8_t slots_awaiting_release;
	uint16_t reject_enobufs;
	uint16_t timeouts;
	uint32_t completed_reclaims;
	uint32_t incomplete_reclaims;
	uint32_t stale_restarts;
	int64_t now = dect_phy_mac_dlc_rx_time_get();
	k_spinlock_key_t key = k_spin_lock(&rx.lock);

	slots_in_use = 0;
	slots_awaiting_release = 0;
	reject_enobufs = rx.reject_enobufs;
	timeouts = rx.timeouts;
	completed_reclaims = rx.completed_reclaims;
	incomplete_reclaims = rx.incomplete_reclaims;
	stale_restarts = rx.stale_restarts;
	for (int i = 0; i < ARRAY_SIZE(rx.contexts); i++) {
		if (!rx.contexts[i].used) {
			continue;
		}
		slots_in_use++;
		if (rx.contexts[i].delivered) {
			slots_awaiting_release++;
		}
	}
	print(context, "DLC service 1 RX:");
	print(context, "  Contexts: %u/%u in use (%u awaiting L2 release)",
	      slots_in_use, DECT_PHY_MAC_DLC_RX_CONTEXTS, slots_awaiting_release);
	print(context, "  No-buffer rejects: %u, timeouts: %u, completed slot reclaims: %u, "
		       "incomplete SDUs dropped for new data: %u",
	      reject_enobufs, timeouts, completed_reclaims, incomplete_reclaims);
	print(context, "  Stale incomplete SDUs replaced by a new SDU of the same sequence: %u",
	      stale_restarts);
	print(context, "  (Other reject reasons: log DLC service 1 RX rejected)");

	for (int i = 0; i < ARRAY_SIZE(rx.contexts); i++) {
		struct dlc_rx_context *slot = &rx.contexts[i];

		if (!slot->used || slot->delivered) {
			continue;
		}
		print(context,
		      "  Reassembly peer %u (0x%08x) flow %u seq %u: %u/%u bytes, age %lld ms",
		      slot->peer, slot->peer, slot->flow, slot->sequence, slot->received,
		      slot->last ? slot->length : slot->high_water,
		      (long long)(now - slot->created));
	}
	k_spin_unlock(&rx.lock, key);
}
