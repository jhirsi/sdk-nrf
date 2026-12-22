/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>

#include "dect_phy_mac_liveness.h"

#define WINDOW_MS 20000

ZTEST_SUITE(dect_mac_liveness, NULL, NULL, NULL, NULL, NULL);

ZTEST(dect_mac_liveness, test_sdu_lifetime_ms)
{
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(1), 1, "0.5 ms is rounded up");
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(2), 1);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(3), 5);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(20), 1000);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(26), 5000);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(30), 32000);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(31), 60000);

	/* Infinity and undefined values */
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(255), 0);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(0), 0);
	zassert_equal(dect_phy_mac_sdu_lifetime_ms(32), 0);
}

ZTEST(dect_mac_liveness, test_ul_period_ms)
{
	zassert_equal(dect_phy_mac_ul_period_ms(0), 10000);
	zassert_equal(dect_phy_mac_ul_period_ms(1), 20000);
	zassert_equal(dect_phy_mac_ul_period_ms(2), 48000);
	zassert_equal(dect_phy_mac_ul_period_ms(3), 90000);
	zassert_equal(dect_phy_mac_ul_period_ms(4), 300000);
	zassert_equal(dect_phy_mac_ul_period_ms(7), 3600000);
	zassert_equal(dect_phy_mac_ul_period_ms(10), 24U * 3600000U);
	zassert_equal(dect_phy_mac_ul_period_ms(11), 48U * 3600000U);
	zassert_equal(dect_phy_mac_ul_period_ms(12), 0, "reserved");
}

ZTEST(dect_mac_liveness, test_release_window)
{
	/* 5 s lifetime times 4 expiries */
	zassert_equal(dect_phy_mac_liveness_release_window_ms(26, 4), WINDOW_MS);
	zassert_equal(dect_phy_mac_liveness_release_window_ms(31, 1), 60000);

	/* Never: count 0, infinity, undefined */
	zassert_equal(dect_phy_mac_liveness_release_window_ms(26, 0), 0);
	zassert_equal(dect_phy_mac_liveness_release_window_ms(255, 4), 0);
	zassert_equal(dect_phy_mac_liveness_release_window_ms(0, 4), 0);

	/* The product fits 32 bits for the largest settings */
	zassert_equal(dect_phy_mac_liveness_release_window_ms(31, 255), 60000U * 255U);
}

ZTEST(dect_mac_liveness, test_failure_window)
{
	struct dect_phy_mac_liveness l;

	dect_phy_mac_liveness_start(&l, 1000);
	zassert_false(dect_phy_mac_liveness_release_due(&l, 100000, WINDOW_MS),
		      "no failure, no release");

	/* The window runs from the first failure */
	zassert_false(dect_phy_mac_liveness_failure(&l, 5000, WINDOW_MS));
	zassert_false(dect_phy_mac_liveness_failure(&l, 15000, WINDOW_MS));
	zassert_false(dect_phy_mac_liveness_failure(&l, 24999, WINDOW_MS));
	zassert_true(dect_phy_mac_liveness_failure(&l, 25000, WINDOW_MS));
	zassert_true(dect_phy_mac_liveness_release_due(&l, 25000, WINDOW_MS));
}

ZTEST(dect_mac_liveness, test_response_clears_failures)
{
	struct dect_phy_mac_liveness l;

	dect_phy_mac_liveness_start(&l, 0);
	zassert_false(dect_phy_mac_liveness_failure(&l, 1000, WINDOW_MS));
	dect_phy_mac_liveness_response(&l, 15000);
	zassert_false(dect_phy_mac_liveness_release_due(&l, 100000, WINDOW_MS));

	/* A new window starts from the next failure */
	zassert_false(dect_phy_mac_liveness_failure(&l, 30000, WINDOW_MS));
	zassert_false(dect_phy_mac_liveness_failure(&l, 49999, WINDOW_MS));
	zassert_true(dect_phy_mac_liveness_failure(&l, 50000, WINDOW_MS));
}

ZTEST(dect_mac_liveness, test_release_disabled)
{
	struct dect_phy_mac_liveness l;

	dect_phy_mac_liveness_start(&l, 0);
	zassert_false(dect_phy_mac_liveness_failure(&l, 0, 0));
	zassert_false(dect_phy_mac_liveness_failure(&l, UINT32_MAX / 2, 0));
	zassert_false(dect_phy_mac_liveness_release_due(&l, UINT32_MAX / 2, 0));
}

ZTEST(dect_mac_liveness, test_release_due_without_new_failure)
{
	struct dect_phy_mac_liveness l;

	/* The release is evaluated from the timer when no new transmission fails */
	dect_phy_mac_liveness_start(&l, 0);
	zassert_false(dect_phy_mac_liveness_failure(&l, 100, WINDOW_MS));
	zassert_false(dect_phy_mac_liveness_release_due(&l, 20099, WINDOW_MS));
	zassert_true(dect_phy_mac_liveness_release_due(&l, 20100, WINDOW_MS));
}

ZTEST(dect_mac_liveness, test_time_wrap)
{
	struct dect_phy_mac_liveness l;

	dect_phy_mac_liveness_start(&l, UINT32_MAX - 5000);
	zassert_false(dect_phy_mac_liveness_failure(&l, UINT32_MAX - 1000, WINDOW_MS));
	zassert_false(dect_phy_mac_liveness_release_due(&l, 10000, WINDOW_MS));
	zassert_true(dect_phy_mac_liveness_release_due(&l, 19000, WINDOW_MS));
}

ZTEST(dect_mac_liveness, test_keep_alive_wait)
{
	struct dect_phy_mac_liveness l;

	dect_phy_mac_liveness_start(&l, 1000);
	zassert_equal(dect_phy_mac_liveness_keep_alive_wait_ms(&l, 1000, 10000), 10000);
	zassert_equal(dect_phy_mac_liveness_keep_alive_wait_ms(&l, 4000, 10000), 7000);
	zassert_equal(dect_phy_mac_liveness_keep_alive_wait_ms(&l, 11000, 10000), 0);
	zassert_equal(dect_phy_mac_liveness_keep_alive_wait_ms(&l, 50000, 10000), 0);

	/* A response restarts the period */
	dect_phy_mac_liveness_response(&l, 50000);
	zassert_equal(dect_phy_mac_liveness_keep_alive_wait_ms(&l, 52000, 10000), 8000);

	/* No period: no Keep Alive */
	zassert_equal(dect_phy_mac_liveness_keep_alive_wait_ms(&l, 52000, 0), UINT32_MAX);
}

ZTEST(dect_mac_liveness, test_ft_inactivity_timeout)
{
	/* Disabled by the setting */
	zassert_equal(dect_phy_mac_ft_inactivity_timeout_ms(0, 600000, 20000), 0);
	/* The setting applies when the PT has no longer period */
	zassert_equal(dect_phy_mac_ft_inactivity_timeout_ms(1800000, 0, 20000), 1800000);
	zassert_equal(dect_phy_mac_ft_inactivity_timeout_ms(1800000, 10000, 20000), 1800000);
	/* The ULPeriod and the allowance extend it */
	zassert_equal(dect_phy_mac_ft_inactivity_timeout_ms(1800000, 3600000, 20000), 3620000);
	zassert_equal(dect_phy_mac_ft_inactivity_timeout_ms(1000, 10000, 0), 10000);
	/* No overflow */
	zassert_equal(dect_phy_mac_ft_inactivity_timeout_ms(1000, UINT32_MAX, 20000), UINT32_MAX);
}
