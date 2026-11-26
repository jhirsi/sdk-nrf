/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/util.h>
#include <nrf_modem_dect_phy.h>

#include "dect_common_settings.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_rd_id.h"

#define RD_ID_RETIRED_COUNT  4
#define RD_ID_REPORTED_COUNT 4
#define RD_ID_KNOWN_COUNT    DECT_PHY_MAC_MAX_NEIGBORS

struct rd_id_pair {
	uint32_t long_rd_id;
	uint16_t short_rd_id;
};

/* All state is used from both thread and interrupt context. */
static struct k_spinlock rd_id_lock;
/* Short RD IDs that peers replaced in a new association */
static struct rd_id_pair rd_id_retired[RD_ID_RETIRED_COUNT];
static uint8_t rd_id_retired_next;
/* Long RD ID conflicts that are already logged */
static struct rd_id_pair rd_id_reported[RD_ID_REPORTED_COUNT];
static uint8_t rd_id_reported_next;
/* Identities heard in the local network, used for the association request check */
static struct rd_id_pair rd_id_known[RD_ID_KNOWN_COUNT];
static uint8_t rd_id_known_next;
static struct dect_phy_mac_rd_id_stats rd_id_stats;
static uint16_t rd_id_short_conflict_logged;

static bool rd_id_known_other_locked(uint32_t long_rd_id, uint16_t short_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(rd_id_known); i++) {
		if (rd_id_known[i].long_rd_id && rd_id_known[i].short_rd_id == short_rd_id &&
		    rd_id_known[i].long_rd_id != long_rd_id) {
			return true;
		}
	}
	return false;
}

static void rd_id_known_update_locked(uint32_t long_rd_id, uint16_t short_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(rd_id_known); i++) {
		if (rd_id_known[i].long_rd_id == long_rd_id) {
			rd_id_known[i].short_rd_id = short_rd_id;
			return;
		}
	}
	rd_id_known[rd_id_known_next].long_rd_id = long_rd_id;
	rd_id_known[rd_id_known_next].short_rd_id = short_rd_id;
	rd_id_known_next = (rd_id_known_next + 1) % ARRAY_SIZE(rd_id_known);
}

static int rd_id_retired_find_locked(uint32_t long_rd_id, uint16_t short_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(rd_id_retired); i++) {
		if (!rd_id_retired[i].short_rd_id || rd_id_retired[i].short_rd_id != short_rd_id) {
			continue;
		}
		if (long_rd_id && long_rd_id != rd_id_retired[i].long_rd_id) {
			/* Another RD uses the Short RD ID now. */
			rd_id_retired[i] = (struct rd_id_pair){0};
			continue;
		}
		/* A MAC PDU without a Long RD ID matches only if no other RD is known to use
		 * the Short RD ID.
		 */
		if (!long_rd_id &&
		    rd_id_known_other_locked(rd_id_retired[i].long_rd_id, short_rd_id)) {
			continue;
		}
		return i;
	}
	return -1;
}

static bool rd_id_reported_add_locked(uint32_t long_rd_id, uint16_t short_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(rd_id_reported); i++) {
		if (rd_id_reported[i].long_rd_id == long_rd_id &&
		    rd_id_reported[i].short_rd_id == short_rd_id) {
			return false;
		}
	}
	rd_id_reported[rd_id_reported_next].long_rd_id = long_rd_id;
	rd_id_reported[rd_id_reported_next].short_rd_id = short_rd_id;
	rd_id_reported_next = (rd_id_reported_next + 1) % ARRAY_SIZE(rd_id_reported);
	return true;
}

bool dect_phy_mac_rd_id_rx_check(struct dect_phy_commmon_op_pdc_rcv_params *params)
{
	const struct dect_phy_settings_common *own = &dect_common_settings_ref_get()->common;
	uint16_t short_rd_id = params->last_received_pcc_transmitter_short_rd_id;
	enum dect_phy_mac_rd_id_conflict conflict = DECT_PHY_MAC_RD_ID_CONFLICT_NONE;
	dect_phy_mac_common_header_t common = {0};
	dect_phy_mac_type_header_t type;
	uint32_t conflict_long_rd_id = 0;
	bool same_network = false;
	bool short_conflict;
	bool short_report = false;
	bool report = false;
	bool decoded;

	decoded = params->data_length > 1 &&
		  dect_phy_mac_pdu_type_header_decode(params->data, params->data_length,
						      &type) &&
		  dect_phy_mac_pdu_common_header_decode(params->data + 1,
							params->data_length - 1, &type, &common);
	if (decoded) {
		/* Short RD IDs are local to a DECT-2020 NR network. */
		same_network =
			params->last_received_pcc_short_nw_id == (own->network_id & 0xff) &&
			(type.type != DECT_PHY_MAC_HEADER_TYPE_BEACON ||
			 common.nw_id == own->network_id >> 8);
	}
	short_conflict = same_network && own->short_rd_id &&
			 short_rd_id == own->short_rd_id;

	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	if (short_conflict) {
		/* TS 103 636-4 V2.2.1, clauses 5.1.2 and 5.8.3: the local Short RD ID used by
		 * another RD is invalid.
		 */
		rd_id_stats.short_conflicts++;
		rd_id_stats.short_invalid = true;
		if (rd_id_short_conflict_logged != own->short_rd_id) {
			rd_id_short_conflict_logged = own->short_rd_id;
			short_report = true;
		}
	}
	if (decoded) {
		/* The Long RD ID is unique in one network (TS 103 636-4 V2.2.1, clause 4.2.3.2).
		 * A beacon carries the 24 MSB of the Network ID, the PCC carries the 8 LSB.
		 */
		uint32_t long_rd_id = common.transmitter_id;

		if (same_network && long_rd_id && long_rd_id == own->transmitter_id) {
			conflict = DECT_PHY_MAC_RD_ID_CONFLICT_LOCAL;
			conflict_long_rd_id = long_rd_id;
		} else if (same_network) {
			int index;

			if (long_rd_id) {
				rd_id_known_update_locked(long_rd_id, short_rd_id);
			}
			index = rd_id_retired_find_locked(long_rd_id, short_rd_id);
			if (index >= 0) {
				conflict = DECT_PHY_MAC_RD_ID_CONFLICT_RETIRED;
				conflict_long_rd_id = rd_id_retired[index].long_rd_id;
			}
		}
	}
	if (conflict != DECT_PHY_MAC_RD_ID_CONFLICT_NONE) {
		rd_id_stats.long_conflicts++;
		rd_id_stats.last_conflict = conflict;
		rd_id_stats.last_long_rd_id = conflict_long_rd_id;
		rd_id_stats.last_short_rd_id = short_rd_id;
		rd_id_stats.last_channel = params->rx_channel;
		report = rd_id_reported_add_locked(conflict_long_rd_id, short_rd_id);
	}
	k_spin_unlock(&rd_id_lock, key);

	if (report && conflict == DECT_PHY_MAC_RD_ID_CONFLICT_LOCAL) {
		dect_mac_error("Duplicate long RD ID: another RD uses the local long RD ID %u "
			       "(short RD ID %u, channel %u)",
			       conflict_long_rd_id, short_rd_id, params->rx_channel);
	} else if (report) {
		dect_mac_error("Duplicate long RD ID %u: earlier short RD ID %u still transmits "
			       "(channel %u)",
			       conflict_long_rd_id, short_rd_id, params->rx_channel);
	}
	if (short_report) {
		dect_mac_warn("Short RD ID %u is used by another RD (channel %u)", short_rd_id,
			      params->rx_channel);
	}
	if (short_conflict) {
		dect_phy_mac_rd_id_short_refresh();
	}
	return conflict == DECT_PHY_MAC_RD_ID_CONFLICT_LOCAL;
}

void dect_phy_mac_rd_id_retire(uint32_t long_rd_id, uint16_t short_rd_id)
{
	if (!short_rd_id) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	for (int i = 0; i < ARRAY_SIZE(rd_id_retired); i++) {
		if (rd_id_retired[i].long_rd_id == long_rd_id &&
		    rd_id_retired[i].short_rd_id == short_rd_id) {
			k_spin_unlock(&rd_id_lock, key);
			return;
		}
	}
	rd_id_retired[rd_id_retired_next].long_rd_id = long_rd_id;
	rd_id_retired[rd_id_retired_next].short_rd_id = short_rd_id;
	rd_id_retired_next = (rd_id_retired_next + 1) % ARRAY_SIZE(rd_id_retired);
	k_spin_unlock(&rd_id_lock, key);
}

void dect_phy_mac_rd_id_in_use(uint16_t short_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	for (int i = 0; i < ARRAY_SIZE(rd_id_retired); i++) {
		if (rd_id_retired[i].short_rd_id == short_rd_id) {
			rd_id_retired[i] = (struct rd_id_pair){0};
		}
	}
	k_spin_unlock(&rd_id_lock, key);
}

int dect_phy_mac_rd_id_association_check(uint32_t long_rd_id, uint16_t short_rd_id)
{
	const struct dect_phy_settings_common *own = &dect_common_settings_ref_get()->common;
	uint32_t child_long_rd_id;
	bool in_use;

	if (long_rd_id == own->transmitter_id) {
		return -EEXIST;
	}
	/* TS 103 636-4 V2.2.1, clause 5.8.5: reject the request if the Short RD ID is known
	 * to be in use by another RD with a different Long RD ID.
	 */
	in_use = (own->short_rd_id && short_rd_id == own->short_rd_id) ||
		 (!dect_phy_mac_ft_assoc_long_rd_id_get(short_rd_id, &child_long_rd_id) &&
		  child_long_rd_id != long_rd_id);

	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	if (!in_use) {
		in_use = rd_id_known_other_locked(long_rd_id, short_rd_id);
	}
	if (in_use) {
		rd_id_stats.short_rejects++;
	}
	k_spin_unlock(&rd_id_lock, key);
	return in_use ? -EADDRINUSE : 0;
}

void dect_phy_mac_rd_id_short_invalidate(void)
{
	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	rd_id_stats.short_invalid = true;
	k_spin_unlock(&rd_id_lock, key);
	dect_phy_mac_rd_id_short_refresh();
}

void dect_phy_mac_rd_id_short_refresh(void)
{
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint16_t old_short_rd_id = settings->common.short_rd_id;
	uint16_t new_short_rd_id;
	uint32_t child_long_rd_id;
	bool invalid;

	if (k_is_in_isr()) {
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	invalid = rd_id_stats.short_invalid;
	k_spin_unlock(&rd_id_lock, key);
	/* The Short RD ID is changed only when no cluster or association uses it. */
	if (!invalid || dect_phy_mac_cluster_beacon_is_running() ||
	    dect_phy_mac_client_is_active() ||
	    dect_phy_mac_ft_assoc_long_rd_ids_get(&child_long_rd_id, 1) > 0) {
		return;
	}
	/* TS 103 636-4 V2.2.1, clause 4.2.3.3: an RD without a valid Short RD ID generates a
	 * random one, all values in the range 0x0001-0xFFFE with an equal probability.
	 */
	do {
		new_short_rd_id = sys_rand16_get();
	} while (new_short_rd_id == 0 || new_short_rd_id == 0xFFFF ||
		 new_short_rd_id == old_short_rd_id);
	settings->common.short_rd_id = new_short_rd_id;

	key = k_spin_lock(&rd_id_lock);
	rd_id_stats.short_invalid = false;
	rd_id_stats.short_regenerations++;
	k_spin_unlock(&rd_id_lock, key);
	dect_mac_warn("Short RD ID %u is invalid; new short RD ID %u", old_short_rd_id,
		      new_short_rd_id);
}

void dect_phy_mac_rd_id_stats_get(struct dect_phy_mac_rd_id_stats *out)
{
	k_spinlock_key_t key = k_spin_lock(&rd_id_lock);

	*out = rd_id_stats;
	k_spin_unlock(&rd_id_lock, key);
}

void dect_phy_mac_rd_id_status_print(dect_phy_mac_print_fn print, const void *context)
{
	struct dect_phy_mac_rd_id_stats snapshot;

	dect_phy_mac_rd_id_stats_get(&snapshot);
	print(context, "RD ID conflicts:");
	print(context, "  Long RD ID conflict detections: %u", snapshot.long_conflicts);
	if (snapshot.long_conflicts) {
		print(context, "    Last: %s, long RD ID %u (0x%08x), short RD ID %u, channel %u",
		      snapshot.last_conflict == DECT_PHY_MAC_RD_ID_CONFLICT_LOCAL ?
		      "local long RD ID used by another RD" :
		      "earlier short RD ID still transmits",
		      snapshot.last_long_rd_id, snapshot.last_long_rd_id,
		      snapshot.last_short_rd_id, snapshot.last_channel);
	}
	print(context, "  Short RD ID conflict detections: %u", snapshot.short_conflicts);
	print(context, "  Short RD ID regenerations: %u (local short RD ID %s)",
	      snapshot.short_regenerations, snapshot.short_invalid ? "invalid" : "valid");
	print(context, "  Association rejects for a conflicting short RD ID: %u",
	      snapshot.short_rejects);
}
