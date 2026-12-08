/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SLOT_STATUS_H
#define DECT_PHY_MAC_SLOT_STATUS_H

#include <stdbool.h>
#include <stdint.h>

/* RSSI-1 status of the slots of a frame on the operating channel, for the scheduled access
 * allocator of an FT (ETSI TS 103 636-4 V2.2.1 clause 5.1.2, clause 5.1.3 and clause 5.4.2).
 *
 * A slot is "free" when the highest RSSI-1 of the slot is at most the free threshold
 * (RSSI_THRESHOLD_MIN, -85 dBm), "busy" above the busy threshold (RSSI_THRESHOLD_MAX, Table 7.2-1)
 * and "possible" in between (clause 5.1.2). The module keeps the class of each slot of a frame
 * with the time of the measurement, and the two timers of Table 7.3-1:
 *
 * - scanStatusValid: the status of the channel is valid while every slot that is not busy, and
 *   that the FT does not use itself, was measured within scanStatusValid (300 s on the bands 1, 2,
 *   9, 22 and 23, 600 s on the other bands). The timer restarts when all of those slots are
 *   measured again (clause 5.1.2).
 * - dectProTime: the status of a slot is valid for CONFIG_DECT_PHY_MAC_SAMPLE_SA_PRO_TIME_MS after
 *   its measurement (800 ms for the resources of scheduled access). A slot with an older status
 *   needs a new measurement before it is announced or used (clause 5.1.3).
 *
 * The module has no radio access. The measurement driver gives it the results, and the time is
 * in milliseconds from any monotonic origin.
 */

#define DECT_PHY_MAC_SLOT_STATUS_SLOTS 24
#define DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS 48
/* Value of a subslot that was not measured, as an input of dect_phy_mac_slot_status_record() */
#define DECT_PHY_MAC_SLOT_STATUS_NOT_MEASURED INT8_MIN

enum dect_phy_mac_slot_class {
	/* Never measured since the status was started */
	DECT_PHY_MAC_SLOT_UNKNOWN,
	DECT_PHY_MAC_SLOT_FREE,
	DECT_PHY_MAC_SLOT_POSSIBLE,
	DECT_PHY_MAC_SLOT_BUSY,
};

/* scanStatusValid of the band, in ms */
uint32_t dect_phy_mac_slot_status_scan_valid_ms(uint16_t band);

/* dectProTime of the resources of scheduled access, in ms */
uint32_t dect_phy_mac_slot_status_pro_time_ms(void);

/* RSSI_THRESHOLD_MIN of Table 7.2-1 in dBm */
#define DECT_PHY_MAC_SLOT_STATUS_FREE_THRESHOLD_DBM -85

/* RSSI_THRESHOLD_MAX of Table 7.2-1 in dBm: -52 dBm less the maximum transmit power of the RD on
 * the bands 1, 2, 9, 22 and 23, and -40 dBm less it on the other bands.
 */
int dect_phy_mac_slot_status_busy_threshold(uint16_t band, int max_tx_power_dbm);

/* Finds the first run of consecutive slots in mask, at most max_len of them. Returns the number
 * of the slots of the run, with the first slot in first_slot, or 0 when mask has no slot.
 */
uint8_t dect_phy_mac_slot_status_first_run(uint32_t mask, uint8_t max_len, uint8_t *first_slot);

/* Starts the status of a channel with the thresholds in dBm and forgets all the measurements. */
void dect_phy_mac_slot_status_start(uint16_t band, int free_threshold, int busy_threshold);

/* Forgets all the measurements and the channel, so that nothing is valid. */
void dect_phy_mac_slot_status_stop(void);

/* True between start and stop */
bool dect_phy_mac_slot_status_active(void);

/* Records an RSSI-1 measurement of slot_count slots from first_slot of a frame. subslot_high has
 * two entries for each slot, the highest RSSI-1 of the subslot in dBm. A slot with a subslot that
 * is DECT_PHY_MAC_SLOT_STATUS_NOT_MEASURED keeps its previous status. A positive value is a
 * saturated receiver, which is busy. Returns the number of the slots that were updated, or
 * -EINVAL for a bad argument or -EPERM when the status is not started.
 */
int dect_phy_mac_slot_status_record(uint8_t first_slot, uint8_t slot_count,
				    const int8_t *subslot_high, uint64_t now_ms);

/* Class of the slot by its last measurement, whatever its age. UNKNOWN for a bad slot. */
enum dect_phy_mac_slot_class dect_phy_mac_slot_status_class(uint8_t slot);

/* True when the slot was measured within dectProTime */
bool dect_phy_mac_slot_status_fresh(uint8_t slot, uint64_t now_ms);

/* True when the slot needs a measurement before it is announced or used: the status is not
 * fresh and the slot is not known to be busy, so a busy slot is not measured only to be found
 * busy again.
 */
bool dect_phy_mac_slot_status_needs_measure(uint8_t slot, uint64_t now_ms);

/* True while scanStatusValid runs. The slots in excluded_mask (one bit for each slot) are the
 * slots that the FT uses itself, which are not measured. False when nothing was measured.
 */
bool dect_phy_mac_slot_status_scan_valid(uint64_t now_ms, uint32_t excluded_mask);

/* Time left until a refresh of the scan status must start, in ms: the time until the oldest
 * slot that must be measured reaches scanStatusValid, less the refresh margin (a tenth of
 * scanStatusValid). 0 when it is already due or the status is not valid, and UINT32_MAX when
 * no slot needs a refresh.
 */
uint32_t dect_phy_mac_slot_status_refresh_in_ms(uint64_t now_ms, uint32_t excluded_mask);

/* The slots to measure: the ones that are not excluded, are not known to be busy and were
 * measured age_ms ago or earlier, or never. The measurement of the scan refresh uses the time
 * that is left of scanStatusValid and the last minute measurement uses dectProTime.
 */
uint32_t dect_phy_mac_slot_status_stale_mask(uint64_t now_ms, uint32_t excluded_mask,
					     uint32_t age_ms);

/* The slots that the allocator may take: the mask of the free slots and the mask of the
 * possible ones, without the excluded slots. The allocator takes free slots first (clause 5.4.2)
 * and measures the slots that it chose again just before it announces them (clause 5.1.3).
 * Returns false, with the masks cleared, when scanStatusValid is not running.
 */
bool dect_phy_mac_slot_status_candidates(uint64_t now_ms, uint32_t excluded_mask,
					 uint32_t *free_mask, uint32_t *possible_mask);

#endif /* DECT_PHY_MAC_SLOT_STATUS_H */
