/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_RD_ID_H
#define DECT_PHY_MAC_RD_ID_H

#include <stdbool.h>
#include <stdint.h>

#include "dect_phy_common.h"
#include "dect_phy_mac_sample_log.h"

/* Radio Device identity conflicts.
 *
 * Long RD ID conflicts are reported only: another RD transmits with the local Long RD ID, or
 * a peer keeps transmitting with the Short RD ID it used before it associated again with a
 * new one. The device keeps operating.
 *
 * Short RD ID conflicts follow TS 103 636-4 V2.2.1, clauses 4.2.3.3, 5.1.2, 5.8.3 and 5.8.5:
 * a local Short RD ID used by another RD is invalid and is generated again when no
 * association or cluster uses it.
 */

enum dect_phy_mac_rd_id_conflict {
	DECT_PHY_MAC_RD_ID_CONFLICT_NONE,
	/* A received MAC PDU carried the local Long RD ID. */
	DECT_PHY_MAC_RD_ID_CONFLICT_LOCAL,
	/* A peer transmitted with a Short RD ID that it replaced in a new association. */
	DECT_PHY_MAC_RD_ID_CONFLICT_RETIRED,
};

struct dect_phy_mac_rd_id_stats {
	/* Long RD ID conflicts */
	uint32_t long_conflicts;
	enum dect_phy_mac_rd_id_conflict last_conflict;
	uint32_t last_long_rd_id;
	uint16_t last_short_rd_id;
	uint16_t last_channel;

	/* Short RD ID conflicts */
	uint32_t short_conflicts;
	uint32_t short_regenerations;
	uint32_t short_rejects;
	bool short_invalid;
};

/* Checks the identities of a received PDC. Returns true when the PDC carries the local Long
 * RD ID and must be dropped.
 */
bool dect_phy_mac_rd_id_rx_check(struct dect_phy_commmon_op_pdc_rcv_params *params);

/* A peer replaced short_rd_id with another Short RD ID in a new association. */
void dect_phy_mac_rd_id_retire(uint32_t long_rd_id, uint16_t short_rd_id);

/* An association uses short_rd_id, so it is no longer retired. */
void dect_phy_mac_rd_id_in_use(uint16_t short_rd_id);

/* Checks the identities of an association request: returns 0, -EEXIST for the local Long RD
 * ID or -EADDRINUSE for a Short RD ID in use by an RD with a different Long RD ID. Safe to
 * call from ISR context.
 */
int dect_phy_mac_rd_id_association_check(uint32_t long_rd_id, uint16_t short_rd_id);

/* Marks the local Short RD ID invalid and generates a new one when it is not in use. */
void dect_phy_mac_rd_id_short_invalidate(void);

/* Generates a new local Short RD ID if it is invalid and not in use. */
void dect_phy_mac_rd_id_short_refresh(void);

void dect_phy_mac_rd_id_stats_get(struct dect_phy_mac_rd_id_stats *out);
void dect_phy_mac_rd_id_status_print(dect_phy_mac_print_fn print, const void *context);

#endif /* DECT_PHY_MAC_RD_ID_H */
