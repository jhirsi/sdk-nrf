/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SLOT_SCAN_H
#define DECT_PHY_MAC_SLOT_SCAN_H

#include <stdbool.h>
#include <stdint.h>
#include <nrf_modem_dect_phy.h>

#include "dect_phy_mac_slot_status.h"

/* RSSI-1 measurements of the slots of a running cluster for the scheduled access status (ETSI TS
 * 103 636-4 V2.2.1 clause 5.1.2), see dect_phy_mac_slot_status.h.
 *
 * The scan measures the slots that the status needs (never measured, or about to reach
 * scanStatusValid) in runs of consecutive slots of a frame. Each run is a short RSSI operation
 * that the radio resource controller admits like any other operation, so it is placed in the
 * first frame of the beacon cycle where the run does not meet the beacon, the random access
 * resource, a parent link or anything else. A slot that no frame of the cycle can give is
 * counted as used by the FT itself, which the specification does not require to be measured, and
 * it is tried again after a while.
 *
 * The frames are counted from the last beacon of the cluster. The status is a class for each slot
 * of a frame and does not depend on the frame.
 */

/* Starts the scan on the channel of the running cluster. Returns -EPERM when scheduled access is
 * not allowed in the profile, -EINVAL when no cluster is running and -EALREADY when the scan
 * runs. The scan stops by itself when the cluster stops or changes its channel.
 */
int dect_phy_mac_slot_scan_start(void);

/* Stops the scan after the measurement in progress drains and forgets the status */
void dect_phy_mac_slot_scan_stop(void);

bool dect_phy_mac_slot_scan_active(void);

/* Result of the RSSI operation, called by the modem event handler. Returns true when the event
 * is the one of the scan.
 */
bool dect_phy_mac_slot_scan_rssi(const struct nrf_modem_dect_phy_rssi_event *event);

struct dect_phy_mac_slot_scan_info {
	bool active;
	uint16_t channel;
	bool scan_valid;
	/* Time until the refresh must start, in ms. UINT32_MAX when nothing is to refresh. */
	uint32_t refresh_in_ms;
	/* The slots that the FT uses itself (no frame gave a place to measure them) */
	uint32_t excluded_mask;
	/* Measurements that were recorded, and those that failed */
	uint32_t measurements;
	uint32_t failures;
	/* One character for each slot: F free, P possible, B busy, U not measured. A slot that is
	 * excluded is shown in lower case.
	 */
	char classes[DECT_PHY_MAC_SLOT_STATUS_SLOTS + 1];
};

void dect_phy_mac_slot_scan_info_get(struct dect_phy_mac_slot_scan_info *info);

#endif /* DECT_PHY_MAC_SLOT_SCAN_H */
