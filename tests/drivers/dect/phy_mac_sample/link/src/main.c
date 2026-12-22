/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <stdio.h>
#include <string.h>
#include <zephyr/ztest.h>

static uint32_t now_ms;

static uint32_t test_uptime_get_32(void)
{
	return now_ms;
}

/* Include the module to control the time and reset its peer table */
#define k_uptime_get_32 test_uptime_get_32
#include "dect_phy_mac_link.c"
#undef k_uptime_get_32

#define MAX_DBM 19
#define MAX_MCS 4

static struct dect_phy_settings settings;
static char status_lines[8][96];
static int status_line_count;

struct dect_phy_settings *dect_common_settings_ref_get(void)
{
	return &settings;
}

static int8_t modem_max_dbm = 23;

int8_t dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get(void)
{
	return modem_max_dbm;
}

void dect_phy_mac_sample_log(enum dect_phy_mac_sample_log_level level, const char *fmt, ...)
{
}

static void status_print(const void *context, const char *fmt, ...)
{
	va_list args;

	if (status_line_count >= ARRAY_SIZE(status_lines)) {
		return;
	}
	va_start(args, fmt);
	vsnprintf(status_lines[status_line_count++], sizeof(status_lines[0]), fmt, args);
	va_end(args);
}

/* A packet from a peer at the given path loss (0.5 dB) with a peer TX power of 10 dBm */
static void rx_path_loss_2(uint32_t id, int16_t path_loss_2, int8_t snr_db)
{
	dect_phy_mac_link_rx(id, 10, 2 * 10 - path_loss_2, snr_db * 4);
}

static void rx_stale(uint32_t id, int16_t path_loss_2, int8_t snr_db)
{
	now_ms += CONFIG_DECT_PHY_MAC_SAMPLE_LINK_MAX_AGE_MS + 1;
	rx_path_loss_2(id, path_loss_2, snr_db);
}

static void rx_next_update(uint32_t id, int16_t path_loss_2, int8_t snr_db)
{
	now_ms += CONFIG_DECT_PHY_MAC_SAMPLE_LINK_UPDATE_INTERVAL_MS;
	rx_path_loss_2(id, path_loss_2, snr_db);
}

static int8_t power(uint32_t id)
{
	return dect_phy_mac_link_tx_power_get(id, MAX_DBM);
}

static uint8_t mcs(uint32_t id)
{
	return dect_phy_mac_link_mcs_get(id, MAX_MCS);
}

static void harq(uint32_t id, bool ack, int count)
{
	for (int i = 0; i < count; i++) {
		dect_phy_mac_link_harq_result(id, ack);
	}
}

static void before(void *fixture)
{
	ARG_UNUSED(fixture);
	memset(link_peers, 0, sizeof(link_peers));
	memset(&settings, 0, sizeof(settings));
	settings.tx.power_dbm = MAX_DBM;
	settings.tx.mcs = MAX_MCS;
	modem_max_dbm = 23;
	now_ms = 100000;
	status_line_count = 0;
}

ZTEST_SUITE(dect_mac_link, NULL, NULL, before, NULL, NULL);

ZTEST(dect_mac_link, test_unknown_peer_uses_maximum)
{
	zassert_equal(dect_phy_mac_link_tx_power_get(7, 13), 13);
	zassert_equal(dect_phy_mac_link_mcs_get(7, 2), 2);

	/* HARQ results alone create no peer */
	harq(7, false, 4);
	zassert_equal(dect_phy_mac_link_mcs_get(7, 2), 2);
}

ZTEST(dect_mac_link, test_info_reports_last_valid_rx_not_adaptation_average)
{
	struct dect_phy_mac_link_peer_info info;

	zassert_false(dect_phy_mac_link_peer_info_get(1, &info));
	dect_phy_mac_link_rx(1, 10, -180, NRF_MODEM_DECT_PHY_SNR_NOT_MEASURED);
	zassert_true(dect_phy_mac_link_peer_info_get(1, &info));
	zassert_true(info.rssi_valid);
	zassert_false(info.snr_valid);
	dect_phy_mac_link_rx(1, 10, -160, 80);
	now_ms += 100;
	dect_phy_mac_link_rx(1, 13, -150, 40);
	now_ms += 5;
	zassert_true(dect_phy_mac_link_peer_info_get(1, &info));
	zassert_equal(info.rx_age_ms, 5);
	zassert_true(info.rssi_valid);
	zassert_equal(info.rssi_2, -150);
	zassert_true(info.snr_valid);
	zassert_equal(info.snr_x4, 40);
	zassert_equal(info.peer_tx_dbm, 13);
}

ZTEST(dect_mac_link, test_first_packet_sets_power)
{
	/* Path loss 70 dB: 10 dBm gives the expected -60 dBm */
	rx_path_loss_2(1, 140, 30);
	zassert_equal(power(1), 10);

	/* Path loss 72.5 dB: rounded up to the next PHY power step */
	rx_path_loss_2(2, 145, 30);
	zassert_equal(power(2), 13);

	/* The caller maximum caps the link power */
	zassert_equal(dect_phy_mac_link_tx_power_get(2, 7), 7);
}

ZTEST(dect_mac_link, test_power_limits)
{
	rx_path_loss_2(1, 40, 30);
	zassert_equal(power(1), CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_MIN_TX_DBM);

	rx_path_loss_2(2, 200, 30);
	zassert_equal(power(2), MAX_DBM);

	/* A lowered L2 maximum is taken at the next update */
	settings.tx.power_dbm = 4;
	rx_next_update(2, 200, 30);
	zassert_equal(dect_phy_mac_link_tx_power_get(2, INT8_MAX), 4);
}

ZTEST(dect_mac_link, test_modem_power_class_limits_power)
{
	/* The power class of the modem band is below the setting */
	modem_max_dbm = 10;
	rx_path_loss_2(1, 200, 30);
	zassert_equal(power(1), 10);

	/* A lower modem limit is taken at the next update, like a lowered L2 maximum */
	modem_max_dbm = 4;
	rx_next_update(1, 200, 30);
	zassert_equal(power(1), 4);
}

ZTEST(dect_mac_link, test_retx_power_boost)
{
	/* Path loss 70 dB: 10 dBm for the first transmission */
	rx_path_loss_2(1, 140, 30);
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(1, MAX_DBM, 0), 10);

	/* +3 dB per retransmission, rounded up to a PHY power step */
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(1, MAX_DBM, 1), 13);
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(1, MAX_DBM, 2), 16);
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(1, MAX_DBM, 3), 19);

	/* The maximum caps the boost */
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(1, MAX_DBM, 4), MAX_DBM);
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(1, 13, 3), 13);

	/* The adapted power is not changed by the boost */
	zassert_equal(power(1), 10);
}

ZTEST(dect_mac_link, test_retx_power_unknown_peer_uses_maximum)
{
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(9, 13, 0), 13);
	zassert_equal(dect_phy_mac_link_retx_tx_power_get(9, 13, 2), 13);
}

ZTEST(dect_mac_link, test_power_up_with_hysteresis)
{
	rx_path_loss_2(1, 140, 30);
	zassert_equal(power(1), 10);

	/* 1 dB more is within the hysteresis */
	rx_stale(1, 142, 30);
	zassert_equal(power(1), 10);

	/* 4 dB more: up at once to the step that holds the expected RSSI */
	rx_stale(1, 148, 30);
	zassert_equal(power(1), 16);
}

ZTEST(dect_mac_link, test_power_down_one_step_per_update)
{
	/* -8 dBm is within the hysteresis above the -10 dBm target, so the steps stop at -4 */
	static const int8_t steps[] = {13, 10, 7, 4, 0, -4, -4};

	rx_path_loss_2(1, 148, 30);
	zassert_equal(power(1), 16);

	/* Path loss 50 dB: the target is -10 dBm */
	rx_stale(1, 100, 30);
	zassert_equal(power(1), steps[0]);

	/* No update before the update interval */
	now_ms += CONFIG_DECT_PHY_MAC_SAMPLE_LINK_UPDATE_INTERVAL_MS / 2;
	rx_path_loss_2(1, 100, 30);
	zassert_equal(power(1), steps[0]);
	now_ms -= CONFIG_DECT_PHY_MAC_SAMPLE_LINK_UPDATE_INTERVAL_MS / 2;

	for (int i = 1; i < ARRAY_SIZE(steps); i++) {
		rx_next_update(1, 100, 30);
		zassert_equal(power(1), steps[i], "step %d: %d dBm", i, power(1));
	}
}

ZTEST(dect_mac_link, test_power_down_with_hysteresis)
{
	rx_path_loss_2(1, 146, 30);
	zassert_equal(power(1), 13);

	/* Targets 11.5 and 9 dBm: the lower step 10 dBm is not a hysteresis below them */
	rx_stale(1, 143, 30);
	zassert_equal(power(1), 13);
	rx_stale(1, 138, 30);
	zassert_equal(power(1), 13);

	/* Target 7 dBm */
	rx_stale(1, 134, 30);
	zassert_equal(power(1), 10);
}

ZTEST(dect_mac_link, test_path_loss_average)
{
	rx_path_loss_2(1, 140, 30);
	zassert_equal(power(1), 10);

	/* One time constant later the average moves halfway: path loss 75 dB */
	now_ms += LINK_PATH_LOSS_TAU_MS;
	rx_path_loss_2(1, 160, 30);
	zassert_equal(link_peers[0].path_loss_q, 150 << LINK_Q);
	zassert_equal(power(1), 16);
}

ZTEST(dect_mac_link, test_rssi_not_measured)
{
	dect_phy_mac_link_rx(1, 10, NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED, 30 * 4);
	zassert_equal(power(1), MAX_DBM);
	zassert_equal(mcs(1), MAX_MCS);

	dect_phy_mac_link_rx(2, 10, NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED,
			     NRF_MODEM_DECT_PHY_SNR_NOT_MEASURED);
	zassert_is_null(link_peer_get_locked(2, false, now_ms));
}

ZTEST(dect_mac_link, test_mcs_snr_ceiling)
{
	rx_path_loss_2(1, 140, 15);
	zassert_equal(mcs(1), 3);
	zassert_equal(dect_phy_mac_link_mcs_get(1, 2), 2);

	/* The SNR average moves a quarter of the way: 21 dB keeps MCS 4 */
	rx_path_loss_2(2, 140, 25);
	zassert_equal(mcs(2), 4);
	rx_path_loss_2(2, 140, 10);
	zassert_equal(mcs(2), 4);

	/* A fresh SNR of 8 dB limits the MCS to 1 */
	rx_stale(2, 140, 8);
	zassert_equal(mcs(2), 1);

	/* The L2 maximum MCS limits the start */
	settings.tx.mcs = 1;
	rx_path_loss_2(3, 140, 25);
	zassert_equal(dect_phy_mac_link_mcs_get(3, UINT8_MAX), 1);
}

ZTEST(dect_mac_link, test_mcs_harq_steps)
{
	rx_path_loss_2(1, 140, 25);
	zassert_equal(mcs(1), 4);

	/* Two NACKs in a row step down */
	harq(1, false, 1);
	zassert_equal(mcs(1), 4);
	harq(1, false, 1);
	zassert_equal(mcs(1), 3);

	/* After a drop, the step up needs extra ACKs */
	harq(1, true, LINK_ACK_UP_THRESHOLD + LINK_ACK_UP_EXTRA - 1);
	zassert_equal(mcs(1), 3);
	harq(1, true, 1);
	zassert_equal(mcs(1), 4);

	/* Not above the SNR ceiling */
	harq(1, true, 2 * LINK_ACK_UP_THRESHOLD);
	zassert_equal(mcs(1), 4);

	/* An ACK resets the NACK streak */
	harq(1, false, 1);
	harq(1, true, 1);
	harq(1, false, 1);
	zassert_equal(mcs(1), 4);

	/* Down to the lowest MCS and no further */
	harq(1, false, 2 * (MAX_MCS + 2));
	zassert_equal(mcs(1), 0);

	/* After the step up from a drop, the base threshold applies again */
	harq(1, true, LINK_ACK_UP_THRESHOLD + LINK_ACK_UP_EXTRA);
	zassert_equal(mcs(1), 1);
	harq(1, true, LINK_ACK_UP_THRESHOLD);
	zassert_equal(mcs(1), 2);
}

ZTEST(dect_mac_link, test_mcs_rx_recovery_without_harq)
{
	/* High-SNR peer drops MCS after two HARQ NACKs, then receives only non-HARQ traffic
	 * (such as SA burst PDUs): MCS must stay held down during LINK_RX_UP_HOLDOFF_MS and
	 * then climb back to the SNR ceiling after sustained clean high-SNR RX.
	 */
	rx_path_loss_2(1, 140, 26);
	zassert_equal(mcs(1), 4);
	harq(1, false, 2);
	zassert_equal(mcs(1), 3);

	/* Still inside holdoff: RX does not raise MCS */
	for (int i = 0; i < LINK_ACK_UP_THRESHOLD + LINK_ACK_UP_EXTRA; i++) {
		now_ms += 100;
		rx_path_loss_2(1, 140, 26);
	}
	zassert_equal(mcs(1), 3);

	/* Past holdoff without new HARQ NACKs: sustained high-SNR RX recovers MCS 4 */
	now_ms += LINK_RX_UP_HOLDOFF_MS;
	for (int i = 0; i < LINK_ACK_UP_THRESHOLD + LINK_ACK_UP_EXTRA - 1; i++) {
		now_ms += 100;
		rx_path_loss_2(1, 140, 26);
	}
	zassert_equal(mcs(1), 3);
	now_ms += 100;
	rx_path_loss_2(1, 140, 26);
	zassert_equal(mcs(1), 4);
}

ZTEST(dect_mac_link, test_peer_reset)
{
	rx_path_loss_2(1, 100, 8);
	zassert_equal(power(1), -8);
	zassert_equal(mcs(1), 1);

	dect_phy_mac_link_peer_reset(1);
	zassert_equal(power(1), MAX_DBM);
	zassert_equal(mcs(1), MAX_MCS);
}

ZTEST(dect_mac_link, test_oldest_peer_evicted)
{
	for (uint32_t id = 1; id <= LINK_PEERS; id++) {
		now_ms++;
		rx_path_loss_2(id, 100, 30);
	}
	now_ms++;
	rx_path_loss_2(LINK_PEERS + 1, 100, 30);

	zassert_equal(power(1), MAX_DBM);
	zassert_equal(power(2), -8);
	zassert_equal(power(LINK_PEERS + 1), -8);
}

ZTEST(dect_mac_link, test_status_print)
{
	dect_phy_mac_link_status_print(status_print, NULL);
	zassert_equal(status_line_count, 2);
	zassert_str_equal(status_lines[1], "  none");

	status_line_count = 0;
	rx_path_loss_2(3, 140, 15);
	now_ms += 20;
	dect_phy_mac_link_status_print(status_print, NULL);
	zassert_equal(status_line_count, 6);
	zassert_str_equal(status_lines[0], "Link adaptation (expected RSSI -60 dBm):");
	zassert_str_equal(status_lines[1], "  Peer long RD ID 3 (0x00000003):");
	zassert_str_equal(status_lines[2], "    TX power:  10 dBm (path loss 70 dB)");
	zassert_str_equal(status_lines[3], "    MCS:       3 (SNR 15 dB, limit 3)");
	zassert_str_equal(status_lines[4], "    Last RX:       20 ms ago");
	zassert_str_equal(status_lines[5], "    Last RX RSSI:  -60 dBm");
}

ZTEST(dect_mac_link, test_an_rx_stamp_ahead_of_now_is_no_age)
{
	struct dect_phy_mac_link_peer_info info;

	now_ms = 1000;
	rx_path_loss_2(3, 140, 15);
	/* Another context stamped a few ms later than this reader samples the time */
	now_ms -= 3;
	zassert_true(dect_phy_mac_link_peer_info_get(3, &info));
	zassert_equal(info.rx_age_ms, 0);

	status_line_count = 0;
	dect_phy_mac_link_status_print(status_print, NULL);
	zassert_str_equal(status_lines[4], "    Last RX:       0 ms ago");
}
