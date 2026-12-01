/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_COMMON_SETTINGS_H
#define DECT_COMMON_SETTINGS_H

#include <zephyr/kernel.h>

/* Default RACH fill percent (same value as in include/net/dect/dect_net_l2.h). */
#ifndef DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE
#define DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE 50
#endif

#define DECT_PHY_SETT_TREE_KEY		"dect_phy_mac_sample"
#define DECT_PHY_SETT_COMMON_CONFIG_KEY "common_settings"
#define DECT_PHY_SETT_MAC_DEVICE_TYPE_KEY "mac_device_type"
#define DECT_PHY_SETT_MAC_BEACON_RX_FAILURES_KEY "mac_beacon_rx_failures"
#define DECT_PHY_SETT_MAC_BACKEND_KEY "mac_backend"
#define DECT_PHY_SETT_MAC_CLUSTER_BEACON_PERIOD_KEY "mac_cluster_beacon_period"
#define DECT_PHY_SETT_MAC_NW_JOIN_TARGET_KEY "mac_nw_join_target"
#define DECT_PHY_SETT_MAC_MESH_FEASIBLE_KEY "mac_mesh_feasible"

struct dect_phy_mac_mesh_feasible {
	uint32_t network;
	uint32_t local;
	uint32_t sink;
	uint8_t cost;
};

int dect_common_settings_mesh_feasible_get(struct dect_phy_mac_mesh_feasible *value);
int dect_common_settings_mesh_feasible_set(const struct dect_phy_mac_mesh_feasible *value);

enum dect_phy_mac_backend_mode {
	DECT_PHY_MAC_BACKEND_OFF,
	DECT_PHY_MAC_BACKEND_ON,
	DECT_PHY_MAC_BACKEND_AUTO,
};

enum dect_phy_mac_backend_mode dect_common_settings_mac_backend_mode_get(void);
bool dect_common_settings_mac_backend_get(void);
int dect_common_settings_mac_backend_set(enum dect_phy_mac_backend_mode mode);

uint8_t dect_common_settings_mac_beacon_rx_failures_get(void);
int dect_common_settings_mac_beacon_rx_failures_set(unsigned int value);
uint32_t dect_common_settings_mac_cluster_beacon_period_get(void);
int dect_common_settings_mac_cluster_beacon_period_set(uint32_t value);
uint32_t dect_common_settings_mac_nw_join_target_get(void);
int dect_common_settings_mac_nw_join_target_set(uint32_t value);
/* Own cluster beacon TX power and Clusters Max TX Power, at most the TX power maximum */
int8_t dect_common_settings_mac_cluster_beacon_tx_power_get(void);
int8_t dect_common_settings_mac_cluster_max_tx_power_get(void);
uint16_t dect_common_settings_mac_max_neighbors_get(void);
int8_t dect_common_settings_mac_min_sensitivity_get(void);

/* DLC settings: the PT releases its parent after unanswered uplink transmissions that last for
 * the SDU lifetime (enum dect_dlc_sdu_lifetime) times the count. Count 0 never releases.
 */
void dect_common_settings_dlc_apply(uint8_t sdu_lifetime, uint8_t release_count);
uint32_t dect_common_settings_dlc_release_window_ms_get(void);

/* FT neighbor inactivity release timer in milliseconds, 0 disables it */
void dect_common_settings_mac_neighbor_inactivity_apply(uint32_t timer_ms);
uint32_t dect_common_settings_mac_neighbor_inactivity_get(void);

/* ULPeriod code (Association Control IE) that the PT proposes in its next association request.
 * A low power profile uses at least 5 minutes, which means fewer Keep Alive transmissions,
 * otherwise CONFIG_DECT_PHY_MAC_SAMPLE_PT_UL_PERIOD applies.
 */
void dect_common_settings_mac_pt_ul_period_apply(bool low_power);
uint8_t dect_common_settings_mac_pt_ul_period_get(void);

/* Capability bits match DECT_DEVICE_TYPE_FT/PT in the networking interface. */
enum dect_phy_mac_device_type {
	DECT_PHY_MAC_DEVICE_TYPE_FT = 1,
	DECT_PHY_MAC_DEVICE_TYPE_PT = 2,
	DECT_PHY_MAC_DEVICE_TYPE_PT_FT = 3,
};

enum dect_phy_mac_device_type dect_common_settings_mac_device_type_get(void);
int dect_common_settings_mac_device_type_set(enum dect_phy_mac_device_type type);
const char *dect_common_settings_mac_device_type_str(enum dect_phy_mac_device_type type);

/************************************************************************************************/

#define DECT_PHY_DEFAULT_NETWORK_ID			0x12345678
#define DECT_PHY_DEFAULT_TRANSMITTER_LONG_RD_ID		38
#define DECT_PHY_API_SCHEDULER_OFFSET_US		(5000)

#define DECT_PHY_SETT_DEFAULT_BEACON_TX_INTERVAL_SECS	2

#define DECT_PHY_SETT_DEFAULT_TX_POWER_DBM		-12
#define DECT_PHY_SETT_DEFAULT_TX_MCS			0

#define DECT_PHY_SETT_DEFAULT_RX_EXPECTED_RSSI_LEVEL	0 /* fast AGC (Automatic Gain Control) */

/************************************************************************************************/

/* ch 5.1.2 and Table 7.2-1 (MAC spec) */

/* "busy" if max(RSSI-1) > DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MAX */
#define DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MAX -71

/* "possible" if DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MIN < max(RSSI-1) ≤
 * DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MAX
 */

/* free" if max(RSSI-1) ≤ DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MIN*/
#define DECT_PHY_SETT_DEFAULT_RSSI_SCAN_THRESHOLD_MIN -85

/* SCAN_SUITABLE as per MAC spec */
#define DECT_PHY_SETT_DEFAULT_SCAN_SUITABLE_PERCENT 75

/* SCAN_MEAS_DURATION as per MAC spec */
#define DECT_PHY_DETT_DEFAULT_SCAN_MEAS_DURATION_SLOTS 24

/************************************************************************************************/
struct dect_phy_settings_common_tx {
	int32_t power_dbm;
	uint8_t mcs;
};

struct dect_phy_settings_common_rx {
	int32_t expected_rssi_level;
};

/* Modem HARQ RX process count. Each process gets an equal share of the modem soft buffer, and
 * the RD Capability IE advertises the same count to the peer.
 */
#define DECT_PHY_SETT_MDM_HARQ_RX_PROCESS_COUNT 2

struct dect_phy_settings_harq {
	/* HARQ parameters for modem init */
	uint32_t mdm_init_harq_expiry_time_us;
	/* Kept for the stored settings layout. The modem is configured with
	 * DECT_PHY_SETT_MDM_HARQ_RX_PROCESS_COUNT.
	 */
	uint8_t mdm_init_harq_process_count;

	/* Following with HARQ (data TX side - waiting on HARQ feedback)
	 * only when scheduler harq_feedback_requested is set:
	 */

	/* A Gap between our TX and starting RX for receiving HARQ feedback */
	uint8_t harq_feedback_rx_delay_subslot_count;

	/* RX duration for receiving HARQ feedback for our TX */
	uint8_t harq_feedback_rx_subslot_count;

	/* Following with HARQ (data rx side - sending HARQ feedback): */

	/* Gap between RX and starting TX for sending HARQ feedback when requested */
	uint8_t harq_feedback_tx_delay_subslot_count;
};

struct dect_phy_settings_scheduler {
	/* Scheduling delay in microseconds */
	uint64_t scheduling_delay_us;
};

enum dect_phy_settings_rssi_scan_result_verdict_type {
	/* Result verdicted based on highest/lowest measured RSSI value from all measurements */
	DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_ALL = 1,

	/* Result verdicted SCAN_SUITABLE percent subslot count as per MAC spec ch. 5.1.2 */
	DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT = 2,
};

struct dect_phy_settings_rssi_scan_verdict_type_subslot_params {
	uint8_t scan_suitable_percent;
	bool detail_print;
};

struct dect_phy_settings_rssi_scan {
	enum dect_phy_settings_rssi_scan_result_verdict_type result_verdict_type;
	struct dect_phy_settings_rssi_scan_verdict_type_subslot_params type_subslots_params;

	uint32_t time_per_channel_ms;

	int32_t free_threshold; /* if equal or less considered as free */
	/* rssi_scanning_busy_threshold <= possible < rssi_scanning_free_threshold*/
	int32_t busy_threshold; /* if higher considered as busy */

};
struct dect_phy_settings_certification {
	bool tx_cw_ctrl_on;          /* Enable Continuous Wave (CW) TX */
	uint16_t tx_cw_ctrl_channel; /* Channel/carrier for the CW TX */
	int8_t tx_cw_ctrl_pwr_dbm;   /* TX power for CW TX */

	bool tx_stf_cover_seq_on; /* Enable STF cover sequence on TX */
	bool rx_stf_cover_seq_on; /* Enable STF cover sequence on RX */

	bool network_id_validation_on; /* Network ID validation */
};

struct dect_phy_settings_common {
	uint32_t network_id;
	uint32_t transmitter_id;
	uint16_t band_nbr;
	bool activate_at_startup;
	enum nrf_modem_dect_phy_radio_mode startup_radio_mode;
	uint16_t short_rd_id; /* Generated random value, cannot be set */
};

struct dect_phy_settings {
	struct dect_phy_settings_common common;
	struct dect_phy_settings_rssi_scan rssi_scan;

	struct dect_phy_settings_common_tx tx;
	struct dect_phy_settings_common_rx rx;

	/* Certification settings */
	struct dect_phy_settings_certification cert;

	/* Common HARQ settings */
	struct dect_phy_settings_harq harq;

	/* Common scheduler settings */
	struct dect_phy_settings_scheduler scheduler;

	struct {
		uint8_t start_subslot;
		uint8_t length_slots;
		uint8_t max_transmission_length_slots;
		uint8_t response_window_length;
		uint8_t cw_min_sig;
		uint8_t cw_max_sig;
		uint8_t repetition;
		uint8_t fill_percentage;
	} rach;
};

int dect_common_settings_defaults_set(void);
int dect_common_settings_init(void);
int dect_common_settings_read(struct dect_phy_settings *dect_common_sett);
struct dect_phy_settings *dect_common_settings_ref_get(void);

int dect_common_settings_write(struct dect_phy_settings *dect_common_sett);

void dect_common_settings_l2_apply(const struct dect_phy_settings *settings,
				 enum dect_phy_mac_device_type role, uint8_t failures,
				 uint32_t period_ms, uint32_t target, int8_t beacon_tx_power_dbm,
				 int8_t cluster_max_tx_power_dbm, uint16_t max_neighbors,
				 int8_t min_sensitivity_dbm);

#endif /* DECT_COMMON_SETTINGS_H */
