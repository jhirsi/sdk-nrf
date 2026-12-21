/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/random/random.h>
#include <zephyr/settings/settings.h>
#include <nrf_modem_dect_phy.h>
#include <stddef.h>

#include "dect_phy_mac_sample.h"
#include "common/dect_common.h"
#include "common/dect_common_settings.h"
#include "common/dect_common_utils.h"
#include "mac/dect_phy_mac_cluster_beacon.h"
#include "mac/dect_phy_mac_ft_assoc.h"
#include "mac/dect_phy_mac_liveness.h"
#include "mac/dect_phy_mac_mesh.h"
#include "mac/dect_phy_mac_nwb.h"
#include "mac/dect_phy_mac_security.h"
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#include "mac/dect_phy_mac_sa.h"
#endif

#define STORAGE_TREE "dect_phy_mac_sample_l2"
#define STORAGE_KEY_V1 STORAGE_TREE "/config_v1"
#define STORAGE_KEY_V2 STORAGE_TREE "/config_v2"
#define STORAGE_KEY_V3 STORAGE_TREE "/config_v3"

static struct dect_settings persisted;
static bool loaded_v1;
static bool loaded_v2;
static bool loaded_v3;

static void profile_apply(struct dect_settings *s);

static int settings_set(const char *name, size_t len, settings_read_cb read_cb, void *arg)
{
	bool legacy = !strcmp(name, "config_v1") &&
		len == offsetof(struct dect_settings, mesh);
	bool legacy_v1_full = !strcmp(name, "config_v1") &&
		len == offsetof(struct dect_settings, performance_profile);
	bool legacy_v2 = !strcmp(name, "config_v2") &&
		len == offsetof(struct dect_settings, performance_profile);

	if (strcmp(name, "config_v1") && strcmp(name, "config_v2") &&
	    strcmp(name, "config_v3")) {
		return -ENOENT;
	}
	if ((!strcmp(name, "config_v1") && (loaded_v2 || loaded_v3)) ||
	    (!strcmp(name, "config_v2") && loaded_v3)) {
		return 0;
	}
	if ((!legacy && !legacy_v1_full && !legacy_v2 && len != sizeof(persisted)) ||
	    (!strcmp(name, "config_v3") && len != sizeof(persisted))) {
		return -EINVAL;
	}
	int ret = read_cb(arg, &persisted, len);

	if (ret != len) {
		return ret < 0 ? ret : -EINVAL;
	}
	if (legacy) {
		persisted.mesh.enabled = true;
		loaded_v1 = true;
	} else if (legacy_v1_full) {
		loaded_v1 = true;
	} else if (legacy_v2) {
		loaded_v2 = true;
	} else if (!strcmp(name, "config_v3")) {
		loaded_v3 = true;
	} else {
		loaded_v2 = true;
	}
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(dect_phy_mac_sample_l2, STORAGE_TREE, NULL, settings_set, NULL,
			       NULL);

/* TS 103 636-4 V2.2.1, Table 6.4.2.2-1: the Network Beacon periods in the order of the enum */
static const uint16_t nw_beacon_periods_ms[] = {50, 100, 500, 1000, 1500, 2000, 4000};

static uint16_t nw_period_ms(enum dect_nw_beacon_period period)
{
	return period < ARRAY_SIZE(nw_beacon_periods_ms) ? nw_beacon_periods_ms[period] : 0;
}

/* The shortest period that is not shorter than the Kconfig default */
static enum dect_nw_beacon_period nw_period_default(void)
{
	for (int i = 0; i < ARRAY_SIZE(nw_beacon_periods_ms); i++) {
		if (nw_beacon_periods_ms[i] >=
		    CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_PERIOD_MS) {
			return i;
		}
	}
	return DECT_NW_BEACON_PERIOD_4000MS;
}

static enum dect_settings_performance_profile default_profile(void)
{
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_DEFAULT_PROFILE_POWER)) {
		return DECT_SETTINGS_PROFILE_POWER;
	}
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_DEFAULT_PROFILE_THROUGHPUT)) {
		return DECT_SETTINGS_PROFILE_THROUGHPUT;
	}
	return DECT_SETTINGS_PROFILE_BALANCED;
}

static void defaults(struct dect_settings *s)
{
	*s = (struct dect_settings){
		.auto_start.activate = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_AUTO_ACTIVATE),
		.mesh.enabled = true,
		.region = DECT_SETTINGS_REGION_EU,
		.device_type = DECT_DEVICE_TYPE_PT,
		.identities.network_id = CONFIG_DECT_DEFAULT_NW_ID,
		/* Values match the dect_mdm driver defaults (dect_mdm_settings.c). */
		.tx = {.max_power_dbm = 19, .max_mcs = 4},
		.band_nbr = CONFIG_DECT_DEFAULT_BAND,
		.rssi_scan = {
			.scan_suitable_percent = 75,
			.time_per_channel_ms = 200,
			.free_threshold_dbm = -85,
			.busy_threshold_dbm = -71,
		},
		.cluster = {
			.max_beacon_tx_power_dbm = 10,
			.max_cluster_power_dbm = 13,
			.beacon_period = DECT_CLUSTER_BEACON_PERIOD_2000MS,
			.max_num_neighbors = DECT_PHY_MAC_FT_ASSOC_MAX_PTS,
			.rach_conf_resp_win_length = DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_WIN,
			.neighbor_inactivity_disconnect_timer_ms =
				CONFIG_DECT_PHY_MAC_SAMPLE_FT_NEIGHBOR_INACTIVITY_TIMER_MS,
		},
		.rach = {
			.start_subslot = DECT_SETTINGS_RACH_DEFAULT_START_SUBSLOT,
			.length_slots = DECT_SETTINGS_RACH_DEFAULT_LENGTH_SLOTS,
			.max_transmission_length_slots = DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS,
			.cw_min_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MIN_SIG,
			.cw_max_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MAX_SIG,
			.repetition = DECT_SETTINGS_RACH_DEFAULT_REPETITION,
			.fill_percentage = DECT_SETTINGS_RACH_DEFAULT_FILL_PERCENTAGE,
		},
		.performance_profile = default_profile(),
		.nw_beacon = {
			.channel = DECT_NW_BEACON_CHANNEL_NOT_USED,
			.beacon_period = nw_period_default(),
		},
		.association = {
			.max_beacon_rx_failures =
				CONFIG_DECT_PHY_MAC_SAMPLE_PT_MAX_BEACON_RX_FAILURES,
			.min_sensitivity_dbm = -100,
		},
		.sec_conf = {
			.mode = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_DEFAULT_SECURITY_MODE_1)
					? DECT_SECURITY_MODE_1
					: DECT_SECURITY_MODE_NONE,
			.integrity_key = {
				0x4a, 0x75, 0x73, 0x74, 0x41, 0x64, 0x65, 0x66,
				0x61, 0x75, 0x6c, 0x74, 0x21, 0x21, 0x21, 0x21,
			},
			.cipher_key = {
				0x4a, 0x75, 0x73, 0x74, 0x41, 0x64, 0x65, 0x66,
				0x61, 0x75, 0x6c, 0x74, 0x21, 0x21, 0x21, 0x21,
			},
		},
		.dlc = {
			.sdu_lifetime = CONFIG_DECT_PHY_MAC_SAMPLE_DLC_SDU_LIFETIME,
			.discard_timer_release_assoc_count =
				CONFIG_DECT_PHY_MAC_SAMPLE_DLC_DISCARD_RELEASE_ASSOC_COUNT,
		},
	};
	if (IS_ENABLED(CONFIG_DECT_DEFAULT_DEV_TYPE_FT)) {
		s->device_type = DECT_DEVICE_TYPE_FT;
	}
	s->identities.transmitter_long_rd_id =
		IS_ENABLED(CONFIG_DECT_DEFAULT_LONG_RD_ID_TYPE_HARD_CODED)
			? CONFIG_DECT_DEFAULT_LONG_RD_ID
			: 1 + sys_rand32_get() % 0xfffffffcU;
	profile_apply(s);
}

static uint32_t period_ms(enum dect_cluster_beacon_period period)
{
	static const uint16_t periods[] = {500, 1000, 1500, 2000, 4000};

	if (period < DECT_CLUSTER_BEACON_PERIOD_500MS ||
	    period > DECT_CLUSTER_BEACON_PERIOD_4000MS) {
		return 0;
	}
	return periods[period - DECT_CLUSTER_BEACON_PERIOD_500MS];
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#define DECT_SA_RELAY_RA_START_SUBSLOT   CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_START_SUBSLOT
#define DECT_SA_RELAY_RA_LENGTH_SLOTS    CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_LENGTH_SLOTS
#define DECT_SA_RELAY_RA_RESP_WIN_LENGTH CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_RESP_WIN_LENGTH
/* Minimum control TX fit on the relay SA RA window: 2-subslot scheduling guard, 2-slot MCS 0
 * Mode 1 Keep Alive / Association Release, and 6-subslot response room (4 delay + 2 min window).
 */
#define DECT_SA_RELAY_RA_TX_GUARD_SUBSLOTS 2U
#define DECT_SA_RELAY_RA_MIN_TX_SLOTS      2U
#define DECT_SA_RELAY_RA_RESP_ROOM_SUBSLOTS 6U

BUILD_ASSERT(DECT_SA_RELAY_RA_LENGTH_SLOTS * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT >=
	     DECT_SA_RELAY_RA_TX_GUARD_SUBSLOTS +
		     DECT_SA_RELAY_RA_MIN_TX_SLOTS * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT +
		     DECT_SA_RELAY_RA_RESP_ROOM_SUBSLOTS,
	     "Relay SA RA window must fit at least a 2-slot MCS 0 control TX");
BUILD_ASSERT(DECT_SA_RELAY_RA_START_SUBSLOT +
		     DECT_SA_RELAY_RA_LENGTH_SLOTS * DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT <=
	     DECT_RADIO_FRAME_SUBSLOT_COUNT,
	     "Relay SA RA window must fit within the beacon frame");

/* A random access resource in every frame leaves no slot for scheduled access, so an FT or a relay
 * of a build with scheduled access advertises the resource of the Kconfig options.
 */
static void profile_sa_rach_apply(struct dect_settings *s)
{
	s->rach.length_slots =
		MIN(s->rach.length_slots, CONFIG_DECT_PHY_MAC_SAMPLE_SA_RA_LENGTH_SLOTS);
	s->rach.max_transmission_length_slots =
		MIN(s->rach.max_transmission_length_slots, s->rach.length_slots);
	s->rach.repetition = CONFIG_DECT_PHY_MAC_SAMPLE_SA_RA_REPETITION_FRAMES;
	/* Scheduled access places carry the data; keep random back-off on the sparse RA window
	 * so multiple children sharing it for control PDUs do not collide on every occurrence.
	 */
	s->rach.cw_min_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MIN_SIG;
}

/* The places of a relay for its own PTs are placed in the cycle of its cluster, between the places
 * of its parent. The cycle is the beacon period of 1000 ms of the FT, so that the periods of the
 * places of the parent (divisors of its cycle) divide it, and the places of the parent are in the
 * same frames of each cycle of the relay. The random access resource of the relay stays long and
 * frequent, as the PTs of the relay that have no place use it.
 */
static void profile_sa_relay_rach_apply(struct dect_settings *s)
{
	s->cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_1000MS;
	s->rach.repetition = CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_REPETITION_FRAMES;
	/* The resource is in the beacon frame, after the beacon (see
	 * dect_phy_mac_cluster_beacon_ra_sfn()). The PT of a child tracks the beacon with a window
	 * of 15 slots that ends about 9 slots after the start of the frame, and the windows of the
	 * radio need a transition margin on both sides, so the resource starts at
	 * DECT_SA_RELAY_RA_START_SUBSLOT (default slot 12 / subslot 24). Its length
	 * (DECT_SA_RELAY_RA_LENGTH_SLOTS, default 6 slots = 12 subslots) fits a 2-slot MCS 0 Mode 1
	 * Keep Alive or Association Release (plus the 2-subslot guard and 6-subslot response room)
	 * while giving 1-slot MCS 1-4 control TXs contention room and minimizing Frame 1 overlap
	 * for scheduled access places. Random back-off prevents multiple children from colliding on
	 * the same subslot.
	 */
	s->rach.start_subslot = DECT_SA_RELAY_RA_START_SUBSLOT;
	s->rach.length_slots = MIN(s->rach.length_slots, DECT_SA_RELAY_RA_LENGTH_SLOTS);
	s->rach.max_transmission_length_slots =
		MIN(s->rach.max_transmission_length_slots, s->rach.length_slots);
	s->cluster.rach_conf_resp_win_length = DECT_SA_RELAY_RA_RESP_WIN_LENGTH;
	s->rach.cw_min_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MIN_SIG;
}
#endif

static void profile_default_rach_apply(struct dect_settings *s)
{
	s->rach.start_subslot = DECT_SETTINGS_RACH_DEFAULT_START_SUBSLOT;
	s->rach.length_slots = DECT_SETTINGS_RACH_DEFAULT_LENGTH_SLOTS;
	s->rach.max_transmission_length_slots = DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS;
	s->rach.cw_min_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MIN_SIG;
	s->rach.cw_max_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MAX_SIG;
}

static void profile_apply(struct dect_settings *s)
{
	switch (s->performance_profile) {
	case DECT_SETTINGS_PROFILE_POWER:
		profile_default_rach_apply(s);
		s->cluster.rach_conf_resp_win_length =
			DECT_SETTINGS_RACH_DEFAULT_RESPONSE_WINDOW_LENGTH;
		s->tx.max_mcs = 2;
		s->cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_4000MS;
		s->rach.fill_percentage = 25;
		s->rach.repetition = 8;
		s->dlc.harq_disabled = false;
		break;
	case DECT_SETTINGS_PROFILE_BALANCED:
		profile_default_rach_apply(s);
		s->cluster.rach_conf_resp_win_length =
			DECT_SETTINGS_RACH_DEFAULT_RESPONSE_WINDOW_LENGTH;
		s->tx.max_mcs = 4;
		s->cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_2000MS;
		s->rach.fill_percentage = 50;
		s->rach.repetition = 4;
		s->dlc.harq_disabled = false;
		break;
	case DECT_SETTINGS_PROFILE_THROUGHPUT:
		s->cluster.rach_conf_resp_win_length =
			DECT_SETTINGS_RACH_DEFAULT_RESPONSE_WINDOW_LENGTH;
		s->tx.max_mcs = 4;
		s->cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_500MS;
		s->rach.fill_percentage = 100;
		s->rach.repetition = 1;
		s->dlc.harq_disabled = IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_SA_BURST_DEFAULT);
		/* The values of a PT. The FT and the relay below set their own. */
		s->rach.start_subslot = DECT_SETTINGS_RACH_DEFAULT_START_SUBSLOT;
		s->rach.cw_min_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MIN_SIG;
		s->rach.cw_max_sig = DECT_SETTINGS_RACH_DEFAULT_CW_MAX_SIG;
		s->rach.length_slots = dect_phy_mac_rach_max_length_slots(s->rach.start_subslot);
		s->rach.max_transmission_length_slots = MIN(
			DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS, s->rach.length_slots);
		if (s->device_type == DECT_DEVICE_TYPE_FT) {
			/* An FT is the sink of the uplink data and sends the downlink data in the
			 * response window. Measured with one PT, 1220-byte datagrams: the RA window
			 * from the first subslots with 22 slots (two exchanges of a PT fit into the
			 * window of a frame) and no random back-off of the PT give 975 kbit/s of
			 * uplink with the response window 2, but only 49 kbit/s of downlink.
			 * With the response window 8 the uplink is about 500 kbit/s and the
			 * downlink 325 kbit/s, and the windows 8 and 15 give the same. With the
			 * back-off of the default cw_min 1 the uplink is 577 kbit/s. The beacon
			 * period of 1000 ms gives 6% more than 500 ms, because the RA window is
			 * free of the beacon more often.
			 */
			s->cluster.rach_conf_resp_win_length = 8;
			s->cluster.beacon_period = DECT_CLUSTER_BEACON_PERIOD_1000MS;
			s->rach.start_subslot = 2;
			s->rach.length_slots = 22;
			s->rach.max_transmission_length_slots = MIN(
				DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS, s->rach.length_slots);
			s->rach.cw_min_sig = 0;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			profile_sa_rach_apply(s);
#endif
		} else if (s->device_type == (DECT_DEVICE_TYPE_FT | DECT_DEVICE_TYPE_PT)) {
			/* A relay serves its children and its parent in turns. Measured on a
			 * chain of FT, two relays and PT with the short feedback RX of the PT
			 * (band 2, 1220-byte datagrams): with the relay response window 8 the
			 * uplink is 203 kbit/s and the downlink 50 kbit/s without loss, with the
			 * window 4 the uplink is 187 and the downlink fails at 50 kbit/s, and
			 * with the window 2 the downlink also fails at 50 kbit/s. With 22 slots
			 * two exchanges of a PT fit into one RA window of a frame.
			 */
			s->cluster.rach_conf_resp_win_length = 8;
			s->rach.start_subslot = 2;
			s->rach.length_slots = 22;
			s->rach.max_transmission_length_slots = MIN(
				DECT_PHY_MAC_MAX_SLOT_PACKET_LENGTH_SLOTS, s->rach.length_slots);
			s->rach.cw_min_sig = 0;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			profile_sa_relay_rach_apply(s);
#endif
		}
		break;
	case DECT_SETTINGS_PROFILE_CUSTOM:
		break;
	default:
		break;
	}
}

/* A PHY header Transmit Power step (TS 103 636-4 V2.2.1, Table 6.2.1-3a) up to 19 dBm */
static bool power_valid(int8_t dbm)
{
	return dbm >= -40 && dbm <= 19 &&
	       dect_common_utils_phy_tx_power_to_dbm(
		       dect_common_utils_dbm_to_phy_tx_power(dbm)) == dbm;
}

static uint16_t validate(const struct dect_settings *s)
{
	uint16_t bad = 0;
	uint16_t rach_end_subslot = s->rach.start_subslot +
				    s->rach.length_slots *
					    DECT_RADIO_FRAME_SUBSLOT_COUNT_IN_SLOT;

	if (s->region != DECT_SETTINGS_REGION_EU && s->region != DECT_SETTINGS_REGION_US &&
	    s->region != DECT_SETTINGS_REGION_GLOBAL) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_REGION;
	}
	if (!s->device_type || s->device_type > (DECT_DEVICE_TYPE_FT | DECT_DEVICE_TYPE_PT)) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE;
	}
	if (!s->identities.transmitter_long_rd_id ||
	    s->identities.transmitter_long_rd_id > 0xfffffffcU) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_IDENTITIES;
	}
	if (!power_valid(s->tx.max_power_dbm) || s->tx.max_mcs > 4) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_TX;
	}
	if (s->power_save) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_POWER_SAVE;
	}
	if (s->band_nbr != 1 && s->band_nbr != 2 && s->band_nbr != 4 &&
	    s->band_nbr != 9 && s->band_nbr != 22) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_BAND_NBR;
	}
	if (s->rssi_scan.scan_suitable_percent > 100 || s->rssi_scan.time_per_channel_ms < 10 ||
	    s->rssi_scan.time_per_channel_ms > 60000 || s->rssi_scan.time_per_channel_ms % 10 ||
	    s->rssi_scan.free_threshold_dbm < -120 ||
	    s->rssi_scan.free_threshold_dbm >= s->rssi_scan.busy_threshold_dbm ||
	    s->rssi_scan.busy_threshold_dbm > 0) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_RSSI_SCAN;
	}
	if (!period_ms(s->cluster.beacon_period) ||
	    !power_valid(s->cluster.max_beacon_tx_power_dbm) ||
	    !power_valid(s->cluster.max_cluster_power_dbm) ||
	    !s->cluster.max_num_neighbors ||
	    s->cluster.max_num_neighbors > DECT_PHY_MAC_FT_ASSOC_MAX_PTS ||
	    s->cluster.channel_loaded_percent || s->cluster.rach_conf_resp_win_length > 15) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_CLUSTER;
	}
	if (s->rach.start_subslot >= DECT_RADIO_FRAME_SUBSLOT_COUNT ||
	    s->rach.start_subslot % 2 || !s->rach.length_slots ||
	    rach_end_subslot > DECT_RADIO_FRAME_SUBSLOT_COUNT ||
	    !s->rach.max_transmission_length_slots ||
	    s->rach.max_transmission_length_slots > s->rach.length_slots ||
	    s->rach.cw_min_sig > s->rach.cw_max_sig || s->rach.cw_max_sig > 7 ||
	    !s->rach.repetition || s->rach.fill_percentage < 1 ||
	    s->rach.fill_percentage > 100) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_RACH_CONFIGURATION;
	}
	if (s->performance_profile > DECT_SETTINGS_PROFILE_THROUGHPUT) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
	}
	if (!dect_phy_mac_nwb_channel_setting_valid(s->band_nbr, s->nw_beacon.channel) ||
	    !nw_period_ms(s->nw_beacon.beacon_period)) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_NW_BEACON;
	}
	if (s->association.min_sensitivity_dbm > 0) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_ASSOCIATION;
	}
	if (s->network_join.target_ft_long_rd_id > 0xfffffffcU ||
	    (s->network_join.target_ft_long_rd_id &&
	     s->network_join.target_ft_long_rd_id == s->identities.transmitter_long_rd_id)) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_NETWORK_JOIN;
	}
	/* Mode 1 requires crypto and HARQ (used for control signaling and random access). */
	if (s->sec_conf.mode != DECT_SECURITY_MODE_NONE &&
	    !(IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO) &&
	      IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) &&
	      s->sec_conf.mode == DECT_SECURITY_MODE_1)) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_SECURITY_CONFIGURATION;
	}
	/* HARQ off is the burst mode of scheduled access. Mode 1 is allowed when scheduled access
	 * and crypto are enabled (control signaling still uses HARQ).
	 */
	if (s->dlc.harq_disabled &&
	    !IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS)) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_DLC;
	}
	if (s->dlc.sdu_lifetime != DECT_DLC_SDU_LIFETIME_INFINITY &&
	    !dect_phy_mac_sdu_lifetime_ms(s->dlc.sdu_lifetime)) {
		bad |= DECT_SETTINGS_WRITE_SCOPE_DLC;
	}
	return bad;
}

static void apply(const struct dect_settings *s)
{
	struct dect_phy_settings runtime = *dect_common_settings_ref_get();

	runtime.common.network_id = s->identities.network_id;
	runtime.common.transmitter_id = s->identities.transmitter_long_rd_id;
	runtime.common.band_nbr = s->band_nbr;
	/* Only a PT that does not serve children uses standby. In standby, startup latency makes
	 * an FT miss a normal-timing random access response, and the modem asserts when an FT or
	 * a relay sends HARQ feedback in standby (observed on nRF9151 DK).
	 */
	runtime.common.startup_radio_mode =
		(s->performance_profile == DECT_SETTINGS_PROFILE_POWER &&
		 s->device_type == DECT_DEVICE_TYPE_PT)
			? NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY_WITH_STANDBY
			: NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY;
	runtime.rach.start_subslot = s->rach.start_subslot;
	runtime.rach.length_slots = s->rach.length_slots;
	runtime.rach.max_transmission_length_slots = s->rach.max_transmission_length_slots;
	runtime.rach.response_window_length = s->cluster.rach_conf_resp_win_length;
	runtime.rach.cw_min_sig = s->rach.cw_min_sig;
	runtime.rach.cw_max_sig = s->rach.cw_max_sig;
	runtime.rach.repetition = s->rach.repetition;
	runtime.rach.fill_percentage = s->rach.fill_percentage;
	dect_common_utils_band1_odd_channels_only_set(s->region == DECT_SETTINGS_REGION_EU);
	/* Networking owns activation, including boot-time activation. */
	runtime.common.activate_at_startup = false;
	runtime.tx.power_dbm = s->tx.max_power_dbm;
	runtime.tx.mcs = s->tx.max_mcs;
	runtime.rssi_scan.result_verdict_type =
		DECT_PHY_RSSI_SCAN_RESULT_VERDICT_TYPE_SUBSLOT_COUNT;
	runtime.rssi_scan.type_subslots_params.scan_suitable_percent =
		s->rssi_scan.scan_suitable_percent;
	runtime.rssi_scan.time_per_channel_ms = s->rssi_scan.time_per_channel_ms;
	runtime.rssi_scan.free_threshold = s->rssi_scan.free_threshold_dbm;
	runtime.rssi_scan.busy_threshold = s->rssi_scan.busy_threshold_dbm;
	dect_common_settings_l2_apply(
		&runtime, s->device_type, s->association.max_beacon_rx_failures,
		period_ms(s->cluster.beacon_period), s->network_join.target_ft_long_rd_id,
		s->cluster.max_beacon_tx_power_dbm, s->cluster.max_cluster_power_dbm,
		s->cluster.max_num_neighbors, s->association.min_sensitivity_dbm);
	dect_phy_mac_cluster_beacon_nw_period_set(nw_period_ms(s->nw_beacon.beacon_period));
	dect_phy_mac_nwb_channel_set(s->nw_beacon.channel);
	dect_common_settings_mac_pt_ul_period_apply(s->performance_profile ==
						    DECT_SETTINGS_PROFILE_POWER);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_sa_profile_set(s->performance_profile == DECT_SETTINGS_PROFILE_THROUGHPUT);
	dect_phy_mac_sa_burst_set(s->dlc.harq_disabled);
#endif
	dect_common_settings_mac_neighbor_inactivity_apply(
		s->cluster.neighbor_inactivity_disconnect_timer_ms);
	dect_common_settings_dlc_apply(s->dlc.sdu_lifetime,
				       s->dlc.discard_timer_release_assoc_count);
	dect_phy_mac_security_configure(
		s->identities.transmitter_long_rd_id, s->sec_conf.mode == DECT_SECURITY_MODE_1,
		s->sec_conf.integrity_key, s->sec_conf.cipher_key);
}

int dect_phy_mac_sample_settings_init(struct dect_settings *s)
{
	int ret = settings_subsys_init();

	if (ret) {
		return ret;
	}
	defaults(s);
	defaults(&persisted);
	loaded_v1 = false;
	loaded_v2 = false;
	loaded_v3 = false;
	ret = settings_load_subtree(STORAGE_TREE);
	if (ret) {
		return ret;
	}
	if (loaded_v1 || loaded_v2 || loaded_v3) {
		/* Project-specific: HARQ off stored by an image with scheduled access is not valid
		 * for an image without it. Clear it instead of failing the initialization, which
		 * would leave the network interface without a link address.
		 */
		if (persisted.dlc.harq_disabled &&
		    validate(&persisted) == DECT_SETTINGS_WRITE_SCOPE_DLC) {
			persisted.dlc.harq_disabled = false;
		}
		if (validate(&persisted)) {
			return -EINVAL;
		}
		*s = persisted;
		if (!loaded_v3) {
			s->performance_profile = DECT_SETTINGS_PROFILE_CUSTOM;
			ret = settings_save_one(STORAGE_KEY_V3, s, sizeof(*s));
			if (ret) {
				return ret;
			}
		}
	} else {
		ret = settings_save_one(STORAGE_KEY_V3, s, sizeof(*s));
		if (ret) {
			return ret;
		}
	}
	apply(s);
	ret = dect_phy_mac_mesh_settings_set(s->mesh.enabled);
	if (ret) {
		return ret;
	}
	return 0;
}

int dect_phy_mac_sample_settings_prepare(const struct dect_settings *current,
					 struct dect_settings *requested,
					 struct dect_settings *next)
{
	uint16_t scope = requested->cmd_params.write_scope_bitmap;

	*next = *current;
	requested->cmd_params.failure_scope_bitmap_out = 0;
	if (requested->cmd_params.reset_to_driver_defaults) {
		defaults(next);
	} else {
#define MERGE(bit, member)                                                                         \
	if (scope & DECT_SETTINGS_WRITE_SCOPE_##bit) {                                             \
		next->member = requested->member;                                                  \
	}
		MERGE(AUTO_START, auto_start);
		MERGE(REGION, region);
		MERGE(DEVICE_TYPE, device_type);
		MERGE(IDENTITIES, identities);
		MERGE(TX, tx);
		MERGE(POWER_SAVE, power_save);
		MERGE(BAND_NBR, band_nbr);
		MERGE(RSSI_SCAN, rssi_scan);
		MERGE(CLUSTER, cluster);
		MERGE(NW_BEACON, nw_beacon);
		MERGE(ASSOCIATION, association);
		MERGE(NETWORK_JOIN, network_join);
		MERGE(SECURITY_CONFIGURATION, sec_conf);
		MERGE(DLC, dlc);
		MERGE(MESH, mesh);
#undef MERGE
		if (scope & DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE) {
			next->performance_profile = requested->performance_profile;
			if (next->performance_profile > DECT_SETTINGS_PROFILE_THROUGHPUT) {
				requested->cmd_params.failure_scope_bitmap_out =
					DECT_SETTINGS_WRITE_SCOPE_PERFORMANCE_PROFILE;
				return -EINVAL;
			}
			if (next->performance_profile != current->performance_profile ||
			    next->device_type != current->device_type) {
				profile_apply(next);
			}
		} else if ((scope & DECT_SETTINGS_WRITE_SCOPE_DEVICE_TYPE) &&
			   next->device_type != current->device_type) {
			/* The profile values depend on the device type */
			profile_apply(next);
		}
		if (scope & DECT_SETTINGS_WRITE_SCOPE_RACH_CONFIGURATION) {
			next->rach = requested->rach;
			if (requested->rach.fill_percentage != current->rach.fill_percentage &&
			    requested->rach.repetition == current->rach.repetition &&
			    requested->rach.fill_percentage >= 1 &&
			    requested->rach.fill_percentage <= 100) {
				next->rach.repetition =
					DIV_ROUND_UP(200U, requested->rach.fill_percentage);
			}
			if (next->performance_profile != current->performance_profile) {
				next->performance_profile = DECT_SETTINGS_PROFILE_CUSTOM;
			}
		}
	}
	if (scope != DECT_SETTINGS_WRITE_SCOPE_ALL) {
		if ((scope & (DECT_SETTINGS_WRITE_SCOPE_TX | DECT_SETTINGS_WRITE_SCOPE_CLUSTER |
			      DECT_SETTINGS_WRITE_SCOPE_RACH_CONFIGURATION)) &&
		    next->performance_profile == current->performance_profile &&
		    (next->tx.max_mcs != current->tx.max_mcs ||
		     next->cluster.beacon_period != current->cluster.beacon_period ||
		     next->cluster.rach_conf_resp_win_length !=
			     current->cluster.rach_conf_resp_win_length ||
		     memcmp(&next->rach, &current->rach, sizeof(next->rach)))) {
			next->performance_profile = DECT_SETTINGS_PROFILE_CUSTOM;
		}
	}
	requested->cmd_params.failure_scope_bitmap_out = validate(next);
	if (requested->cmd_params.failure_scope_bitmap_out) {
		return -ENOTSUP;
	}
	next->cmd_params = (struct dect_settings_cmd_params){0};
	return 0;
}

int dect_phy_mac_sample_settings_commit(struct dect_settings *current,
					const struct dect_settings *next)
{
	bool disable_mesh = current->mesh.enabled && !next->mesh.enabled;
	int ret;

	if (disable_mesh) {
		ret = dect_phy_mac_mesh_settings_set(false);
		if (ret) {
			return ret;
		}
	}
	ret = settings_save_one(STORAGE_KEY_V3, next, sizeof(*next));

	if (!ret) {
		apply(next);
		*current = *next;
		if (!disable_mesh && next->mesh.enabled) {
			ret = dect_phy_mac_mesh_settings_set(true);
		}
	} else if (disable_mesh) {
		(void)dect_phy_mac_mesh_settings_set(current->mesh.enabled);
	}
	return ret;
}
