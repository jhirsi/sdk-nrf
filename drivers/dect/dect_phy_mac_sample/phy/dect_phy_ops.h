/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_OPS_H
#define DECT_PHY_OPS_H

#include <zephyr/kernel.h>
#include <nrf_modem_dect_phy.h>

#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_phy_common.h"
#include "dect_app_time.h"

/************************************************************************************************/

struct dect_phy_rssi_scan_params {
	bool suspend_scheduler;
	bool only_allowed_channels; /* At band #1, scan only allowed channels per Harmonized std  */

	int8_t busy_rssi_limit;
	int8_t free_rssi_limit;

	uint32_t channel;
	uint32_t scan_time_ms;

	uint16_t interval_secs; /* Used for two purposes: actual scanning interval and
				 * and for reporting interval RX command.
				 */

	enum dect_phy_settings_rssi_scan_result_verdict_type result_verdict_type;
	struct dect_phy_settings_rssi_scan_verdict_type_subslot_params type_subslots_params;

	/* "hidden" params */
	bool stop_on_1st_free_channel; /* stop on 1st totally free channel */
	/* After a full scan window: stop full-band scan if any stored verdict is FREE. */
	bool stop_on_free_in_window;

	uint16_t dont_stop_on_this_channel; /* Considered as BUSY */
	bool dont_stop_on_nbr_channels;	    /* Neighbor channels considered as BUSY */
};
struct dect_phy_rx_cmd_params {
	uint32_t handle;
	uint32_t channel;
	uint32_t network_id;
	uint32_t duration_secs;
	int8_t expected_rssi_level;
	bool suspend_scheduler;

	bool ch_acc_use_all_channels;
	int8_t busy_rssi_limit;
	int8_t free_rssi_limit;
	uint16_t rssi_interval_secs;

	struct nrf_modem_dect_phy_rx_filter filter;
};

/**************************************************************************************************/

struct dect_phy_common_op_event_msgq_item {
	uint8_t id;
	void *data;
};

/************************************************************************************************/

#define DECT_PHY_COMMON_RX_CMD_HANDLE	 50
#define DECT_PHY_COMMON_RSSI_SCAN_HANDLE 60

#define DECT_PHY_RADIO_MODE_CONFIG_HANDLE 70

#define DECT_PHY_MAC_BEACON_NW_TX_HANDLE	 98
#define DECT_PHY_MAC_BEACON_LMS_RSSI_SCAN_HANDLE 99

#define DECT_PHY_MAC_BEACON_TX_HANDLE		 100
#define DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START 101
#define DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END	 999
#define DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_IN_RANGE(x)                                             \
	(x >= DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START &&                                          \
	 x <= DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END)

/* RA RX restarted for the rest of the RA window */
#define DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_END

#define DECT_PHY_MAC_BEACON_RA_RESP_TX_HANDLE 1000

#define DECT_PHY_MAC_CLIENT_RA_TX_HANDLE		1001
#define DECT_PHY_MAC_CLIENT_RA_TX_CONTINUOUS_HANDLE	1002
#define DECT_PHY_MAC_CLIENT_ASSOCIATION_TX_HANDLE	1003
#define DECT_PHY_MAC_CLIENT_ASSOCIATION_RX_HANDLE	1004
#define DECT_PHY_MAC_CLIENT_ASSOCIATION_REL_TX_HANDLE	1005
#define DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN		1006
/* Following handles up to DECT_PHY_MAC_CLIENT_ASSOCIATED_BG_SCAN + DECT_PHY_MAC_MAX_PARENTS - 1
 * are reserved for associated bg scannings.
 */

#define DECT_PHY_MAC_BEACON_TX_DATA_HANDLE		1030
#define DECT_PHY_MAC_CLIENT_KEEP_ALIVE_TX_HANDLE	1031
#define DECT_PHY_MAC_CLIENT_KEEP_ALIVE_RX_HANDLE	1032
#define DECT_PHY_MAC_CLIENT_HARQ_RX_HANDLE		1034
#define DECT_PHY_MAC_CLIENT_HARQ_RETX_TX_HANDLE	1035

/* Dynamic attempt identities, separate from the scheduler's incrementing handle ranges.
 * Keep every range of this block free of overlap: add a new range after the last one.
 */
#define DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_START 100000U
#define DECT_PHY_MAC_CLIENT_HARQ_OP_HANDLE_END   199999U
#define DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START 200000U
#define DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_END   299999U
#define DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(x) \
	((x) >= DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START && \
	 (x) <= DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_END)

/* PT-FT association handles */
#define DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START 300000U
#define DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_END   399999U
#define DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_IN_RANGE(x) \
	((x) >= DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_START && \
	 (x) <= DECT_PHY_MAC_CLIENT_ASSOCIATION_OP_HANDLE_END)

/* PT-FT direct FT response and RX handles */
#define DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_START 400000U
#define DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_END   499999U
#define DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_IN_RANGE(x) \
	((x) >= DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_START && \
	 (x) <= DECT_PHY_MAC_CLUSTER_DIRECT_HANDLE_END)

/* Child release handles */
#define DECT_PHY_MAC_CHILD_RELEASE_HANDLE_START 500000U
#define DECT_PHY_MAC_CHILD_RELEASE_HANDLE_END   599999U
#define DECT_PHY_MAC_CHILD_RELEASE_HANDLE_IN_RANGE(x) \
	((x) >= DECT_PHY_MAC_CHILD_RELEASE_HANDLE_START && \
	 (x) <= DECT_PHY_MAC_CHILD_RELEASE_HANDLE_END)

/* Survey of the cluster channel selection */
#define DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START 600000U
#define DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END   699999U

/* Scans of the PT mesh discovery */
#define DECT_PHY_MAC_MESH_SCAN_HANDLE_START 700000U
#define DECT_PHY_MAC_MESH_SCAN_HANDLE_END   799999U

/* Listen on the Network Beacon channel before the cluster channel is selected */
#define DECT_PHY_MAC_NWB_LISTEN_HANDLE_START 800000U
#define DECT_PHY_MAC_NWB_LISTEN_HANDLE_END   899999U

/* RSSI measurements of the slots for scheduled access */
#define DECT_PHY_MAC_SLOT_SCAN_HANDLE_START 900000U
#define DECT_PHY_MAC_SLOT_SCAN_HANDLE_END   999999U

/* DLC TX attempts of the PT */
#define DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_START 0x5E000001U
#define DECT_PHY_MAC_CLIENT_DLC_TX_HANDLE_END   0x5EFFFFFFU

/* Downlink PDUs of the FT in the scheduled access burst mode, and the RX of the PT for them */
#define DECT_PHY_MAC_SA_DL_TX_HANDLE_START 0x5F000001U
#define DECT_PHY_MAC_SA_DL_TX_HANDLE_END   0x5FFFFFFFU
#define DECT_PHY_MAC_SA_DL_RX_HANDLE_START 0x60000001U
#define DECT_PHY_MAC_SA_DL_RX_HANDLE_END   0x60FFFFFFU
#define DECT_PHY_MAC_SA_DL_TX_HANDLE_IN_RANGE(handle) \
	((handle) >= DECT_PHY_MAC_SA_DL_TX_HANDLE_START && \
	 (handle) <= DECT_PHY_MAC_SA_DL_TX_HANDLE_END)
#define DECT_PHY_MAC_SA_DL_RX_HANDLE_IN_RANGE(handle) \
	((handle) >= DECT_PHY_MAC_SA_DL_RX_HANDLE_START && \
	 (handle) <= DECT_PHY_MAC_SA_DL_RX_HANDLE_END)

/* Returns the next handle of the [first, last] range and advances *next, wrapping to first
 * after last as the scheduler does for its handle ranges. A handle is reused only after the
 * whole range, long after its operation and any late completion of it.
 */
static inline uint32_t dect_phy_ops_handle_next(uint32_t *next, uint32_t first, uint32_t last)
{
	uint32_t handle = (*next < first || *next > last) ? first : *next;

	*next = (handle == last) ? first : handle + 1;
	return handle;
}

/************************************************************************************************/

#endif /* DECT_PHY_OPS_H */
