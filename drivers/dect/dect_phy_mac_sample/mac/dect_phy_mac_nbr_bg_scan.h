/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_NBR_BG_SCAN_H
#define DECT_PHY_MAC_NBR_BG_SCAN_H

#include <zephyr/kernel.h>
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_radio.h"

/******************************************************************************/

enum dect_phy_mac_nbr_bg_scan_op_completed_cause {
	DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_UNKNOWN,
	DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_USER_INITIATED,
	DECT_PHY_MAC_NBR_BG_SCAN_OP_COMPLETED_CAUSE_UNREACHABLE,
};

struct dect_phy_mac_nbr_bg_scan_op_completed_info {
	enum dect_phy_mac_nbr_bg_scan_op_completed_cause cause;
	uint32_t phy_op_handle;
	uint32_t target_long_rd_id;
	uint32_t generation;
	uint8_t missed_beacons;
};

typedef void (*dect_phy_mac_nbr_scan_completed_cb_t)(
	struct dect_phy_mac_nbr_bg_scan_op_completed_info *info);

struct dect_phy_mac_nbr_bg_scan_params {
	uint32_t phy_op_handle;
	uint8_t max_beacon_rx_failures;
	/* Channels searched after the loss threshold before release, 0 releases at once. */
	uint16_t max_search_channels;

	struct dect_phy_mac_nbr_info_list_item *target_nbr;
	uint32_t target_long_rd_id;

	dect_phy_mac_nbr_scan_completed_cb_t cb_op_completed;
};

int dect_phy_mac_nbr_bg_scan_start(struct dect_phy_mac_nbr_bg_scan_params *params);
int dect_phy_mac_nbr_bg_scan_stop(uint32_t op_handle);
bool dect_phy_mac_nbr_bg_scan_loss_is_current(uint32_t handle, uint32_t generation);
/* True when the tracking of the parent has missed at least two beacons in a row, so the parent
 * tracking scans for a full beacon period or searches other channels.
 */
bool dect_phy_mac_nbr_bg_scan_parent_missed(uint32_t long_rd_id);

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
struct dect_phy_mac_nbr_bg_scan_timing {
	uint32_t handle;
	uint32_t generation;
	uint64_t start;
	uint64_t end;
	uint64_t completion_time;
	int submission_status;
	int completion_status;
	bool completed;
};

/* Snapshot of the nearest recently submitted scan window; safe from thread or ISR context.
 * A submission status of success means the scheduler's modem API call returned success,
 * not that RF reception was observed.
 */
bool dect_phy_mac_nbr_bg_scan_timing_get(uint32_t handle, uint64_t time,
				      struct dect_phy_mac_nbr_bg_scan_timing *out);
#endif

void dect_phy_mac_nbr_bg_scan_rcv_time_shift_update(uint32_t nbr_long_rd_id, uint64_t time_rcvd,
						    int64_t time_shift_mdm_ticks);
/* Moves parent tracking to the channel of the next cluster beacon period of the parent. */
void dect_phy_mac_nbr_bg_scan_parent_channel_set(uint32_t long_rd_id, uint16_t channel);
/* Copies the first admitted parent tracking reservation; false when there is none. */
bool dect_phy_mac_nbr_bg_scan_tracking_window_get(struct dect_phy_mac_radio_window *window);
/* The random access resource of the tracked parent after its latest received beacon: the first
 * frame start and the length of the frames in which it receives. False when the parent is not
 * tracked or its resource is not announced in frames.
 */
bool dect_phy_mac_nbr_bg_scan_parent_ra_block_get(uint64_t *start, uint64_t *length);

void dect_phy_mac_nbr_bg_scan_status_print_for_target_long_rd_id(
	uint32_t long_rd_id, dect_phy_mac_print_fn print, const void *context);

/******************************************************************************/

#endif /* DECT_PHY_MAC_NBR_BG_SCAN_H */
