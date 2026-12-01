/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/sys/util.h>

#include "dect_phy_mac_liveness.h"

/* enum dect_dlc_sdu_lifetime values 1 to 31, in microseconds */
static const uint32_t sdu_lifetime_us[] = {
	500,	  1000,	    5000,     10000,	20000,	  30000,    40000,    50000,
	60000,	  70000,    80000,    90000,	100000,	  150000,   200000,   250000,
	300000,	  500000,   750000,   1000000,	1500000,  2000000,  2500000,  3000000,
	4000000,  5000000,  6000000,  8000000,	16000000, 32000000, 60000000,
};

/* ETSI TS 103 636-4 V2.2.1, Table 6.4.3.18-1: ULPeriod coded values */
static const uint32_t ul_period_s[] = {
	10,	20,	48,	90,	5 * 60,	 10 * 60,	30 * 60,
	3600,	6 * 3600, 12 * 3600, 24 * 3600, 48 * 3600,
};

uint32_t dect_phy_mac_sdu_lifetime_ms(uint8_t code)
{
	if (code == 0 || code > ARRAY_SIZE(sdu_lifetime_us)) {
		return 0;
	}
	return DIV_ROUND_UP(sdu_lifetime_us[code - 1], 1000U);
}

uint32_t dect_phy_mac_ul_period_ms(uint8_t code)
{
	if (code >= ARRAY_SIZE(ul_period_s)) {
		return 0;
	}
	return ul_period_s[code] * 1000U;
}

uint32_t dect_phy_mac_liveness_release_window_ms(uint8_t sdu_lifetime_code, uint8_t count)
{
	uint64_t window = (uint64_t)dect_phy_mac_sdu_lifetime_ms(sdu_lifetime_code) * count;

	return window > UINT32_MAX ? UINT32_MAX : (uint32_t)window;
}

void dect_phy_mac_liveness_start(struct dect_phy_mac_liveness *liveness, uint32_t now_ms)
{
	liveness->last_response_ms = now_ms;
	liveness->failure_start_ms = 0;
	liveness->failing = false;
}

void dect_phy_mac_liveness_response(struct dect_phy_mac_liveness *liveness, uint32_t now_ms)
{
	dect_phy_mac_liveness_start(liveness, now_ms);
}

bool dect_phy_mac_liveness_release_due(const struct dect_phy_mac_liveness *liveness,
				       uint32_t now_ms, uint32_t release_window_ms)
{
	return release_window_ms != 0 && liveness->failing &&
	       now_ms - liveness->failure_start_ms >= release_window_ms;
}

bool dect_phy_mac_liveness_failure(struct dect_phy_mac_liveness *liveness, uint32_t now_ms,
				   uint32_t release_window_ms)
{
	if (!liveness->failing) {
		liveness->failing = true;
		liveness->failure_start_ms = now_ms;
	}
	return dect_phy_mac_liveness_release_due(liveness, now_ms, release_window_ms);
}

uint32_t dect_phy_mac_ft_inactivity_timeout_ms(uint32_t setting_ms, uint32_t ul_period_ms,
					       uint32_t allowance_ms)
{
	uint64_t required = (uint64_t)ul_period_ms + allowance_ms;

	if (setting_ms == 0) {
		return 0;
	}
	return MAX((uint64_t)setting_ms, MIN(required, (uint64_t)UINT32_MAX));
}

uint32_t dect_phy_mac_liveness_keep_alive_wait_ms(const struct dect_phy_mac_liveness *liveness,
						  uint32_t now_ms, uint32_t ul_period_ms)
{
	uint32_t elapsed = now_ms - liveness->last_response_ms;

	if (ul_period_ms == 0) {
		return UINT32_MAX;
	}
	return elapsed >= ul_period_ms ? 0 : ul_period_ms - elapsed;
}
