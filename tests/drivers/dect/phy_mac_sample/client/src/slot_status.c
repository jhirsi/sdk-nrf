/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>
#include <zephyr/ztest.h>

#include "dect_phy_mac_slot_status.h"

#define BAND 1
#define FREE_DBM -85
#define BUSY_DBM -52
#define SCAN_VALID_MS (300U * 1000U)
#define PRO_TIME_MS 800U
#define NM DECT_PHY_MAC_SLOT_STATUS_NOT_MEASURED

static void status_before(void *fixture)
{
	ARG_UNUSED(fixture);
	dect_phy_mac_slot_status_start(BAND, FREE_DBM, BUSY_DBM);
}

static void status_after(void *fixture)
{
	ARG_UNUSED(fixture);
	dect_phy_mac_slot_status_stop();
}

/* Measures all the slots of a frame with the same value, in dBm */
static void record_all(int8_t high, uint64_t now_ms)
{
	int8_t subslots[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];

	memset(subslots, high, sizeof(subslots));
	zassert_equal(dect_phy_mac_slot_status_record(0, DECT_PHY_MAC_SLOT_STATUS_SLOTS, subslots,
						      now_ms),
		      DECT_PHY_MAC_SLOT_STATUS_SLOTS);
}

ZTEST_SUITE(slot_status, NULL, NULL, status_before, status_after, NULL);

ZTEST(slot_status, test_scan_valid_time_is_from_the_band)
{
	/* Table 7.3-1: 300 s on the bands 1, 2, 9, 22 and 23 and 600 s on the others */
	zassert_equal(dect_phy_mac_slot_status_scan_valid_ms(1), 300000U);
	zassert_equal(dect_phy_mac_slot_status_scan_valid_ms(2), 300000U);
	zassert_equal(dect_phy_mac_slot_status_scan_valid_ms(9), 300000U);
	zassert_equal(dect_phy_mac_slot_status_scan_valid_ms(22), 300000U);
	zassert_equal(dect_phy_mac_slot_status_scan_valid_ms(23), 300000U);
	zassert_equal(dect_phy_mac_slot_status_scan_valid_ms(4), 600000U);
	zassert_equal(dect_phy_mac_slot_status_pro_time_ms(), PRO_TIME_MS);
}

ZTEST(slot_status, test_classes_follow_the_thresholds)
{
	int8_t subslots[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];

	/* Slot 0 free at the free threshold, slot 1 possible, slot 2 possible at the busy
	 * threshold, slot 3 busy above it, slot 4 saturated, slot 5 with the higher subslot
	 */
	memset(subslots, -100, sizeof(subslots));
	subslots[0] = FREE_DBM;
	subslots[2] = FREE_DBM + 1;
	subslots[4] = BUSY_DBM;
	subslots[6] = BUSY_DBM + 1;
	subslots[8] = 3;
	subslots[10] = -100;
	subslots[11] = -60;
	zassert_equal(dect_phy_mac_slot_status_class(0), DECT_PHY_MAC_SLOT_UNKNOWN);
	zassert_equal(dect_phy_mac_slot_status_record(0, 6, subslots, 1000), 6);
	zassert_equal(dect_phy_mac_slot_status_class(0), DECT_PHY_MAC_SLOT_FREE);
	zassert_equal(dect_phy_mac_slot_status_class(1), DECT_PHY_MAC_SLOT_POSSIBLE);
	zassert_equal(dect_phy_mac_slot_status_class(2), DECT_PHY_MAC_SLOT_POSSIBLE);
	zassert_equal(dect_phy_mac_slot_status_class(3), DECT_PHY_MAC_SLOT_BUSY);
	zassert_equal(dect_phy_mac_slot_status_class(4), DECT_PHY_MAC_SLOT_BUSY);
	zassert_equal(dect_phy_mac_slot_status_class(5), DECT_PHY_MAC_SLOT_POSSIBLE);
	zassert_equal(dect_phy_mac_slot_status_class(6), DECT_PHY_MAC_SLOT_UNKNOWN);
	zassert_equal(dect_phy_mac_slot_status_class(DECT_PHY_MAC_SLOT_STATUS_SLOTS),
		      DECT_PHY_MAC_SLOT_UNKNOWN);
}

ZTEST(slot_status, test_record_arguments_and_unmeasured_subslots)
{
	int8_t subslots[4] = {-100, NM, -100, -100};

	zassert_equal(dect_phy_mac_slot_status_record(0, 1, NULL, 0), -EINVAL);
	zassert_equal(dect_phy_mac_slot_status_record(0, 0, subslots, 0), -EINVAL);
	zassert_equal(dect_phy_mac_slot_status_record(23, 2, subslots, 0), -EINVAL);

	/* A slot with a subslot that was not measured keeps its status */
	zassert_equal(dect_phy_mac_slot_status_record(4, 2, subslots, 10), 1);
	zassert_equal(dect_phy_mac_slot_status_class(4), DECT_PHY_MAC_SLOT_UNKNOWN);
	zassert_equal(dect_phy_mac_slot_status_class(5), DECT_PHY_MAC_SLOT_FREE);

	dect_phy_mac_slot_status_stop();
	zassert_false(dect_phy_mac_slot_status_active());
	zassert_equal(dect_phy_mac_slot_status_record(0, 1, subslots + 2, 0), -EPERM);
	zassert_false(dect_phy_mac_slot_status_scan_valid(0, 0));
}

ZTEST(slot_status, test_pro_time_is_the_validity_of_a_slot)
{
	record_all(-100, 5000);
	zassert_true(dect_phy_mac_slot_status_fresh(3, 5000));
	zassert_true(dect_phy_mac_slot_status_fresh(3, 5000 + PRO_TIME_MS - 1));
	zassert_false(dect_phy_mac_slot_status_fresh(3, 5000 + PRO_TIME_MS));
	zassert_false(dect_phy_mac_slot_status_needs_measure(3, 5000 + PRO_TIME_MS - 1));
	zassert_true(dect_phy_mac_slot_status_needs_measure(3, 5000 + PRO_TIME_MS));

	/* A slot that was never measured needs a measurement, a busy one does not */
	dect_phy_mac_slot_status_start(BAND, FREE_DBM, BUSY_DBM);
	zassert_true(dect_phy_mac_slot_status_needs_measure(0, 0));
	record_all(-30, 100);
	zassert_false(dect_phy_mac_slot_status_needs_measure(0, 100 + 10 * PRO_TIME_MS));
	zassert_false(dect_phy_mac_slot_status_needs_measure(DECT_PHY_MAC_SLOT_STATUS_SLOTS, 0));
}

ZTEST(slot_status, test_scan_valid_runs_from_the_measurement_of_all_slots)
{
	uint32_t stale;

	zassert_false(dect_phy_mac_slot_status_scan_valid(0, 0));

	/* One slot is not measured, so the scan is not valid */
	int8_t subslots[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];

	memset(subslots, -100, sizeof(subslots));
	zassert_equal(dect_phy_mac_slot_status_record(0, 23, subslots, 1000), 23);
	zassert_false(dect_phy_mac_slot_status_scan_valid(1000, 0));
	/* Unless the FT uses that slot itself */
	zassert_true(dect_phy_mac_slot_status_scan_valid(1000, BIT(23)));
	zassert_equal(dect_phy_mac_slot_status_stale_mask(1000, 0, PRO_TIME_MS), BIT(23));

	record_all(-100, 2000);
	zassert_true(dect_phy_mac_slot_status_scan_valid(2000, 0));
	zassert_true(dect_phy_mac_slot_status_scan_valid(2000 + SCAN_VALID_MS - 1, 0));
	zassert_false(dect_phy_mac_slot_status_scan_valid(2000 + SCAN_VALID_MS, 0));

	/* Measuring all the slots again restarts the timer */
	record_all(-100, 100000);
	zassert_true(dect_phy_mac_slot_status_scan_valid(100000 + SCAN_VALID_MS - 1, 0));
	stale = dect_phy_mac_slot_status_stale_mask(100000 + PRO_TIME_MS, 0, PRO_TIME_MS);
	zassert_equal(stale, 0xFFFFFFU);
	zassert_equal(dect_phy_mac_slot_status_stale_mask(100000 + PRO_TIME_MS - 1, 0, PRO_TIME_MS),
		      0U);
}

ZTEST(slot_status, test_busy_slots_do_not_hold_the_scan_valid_time)
{
	int8_t subslots[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];
	int8_t again[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];
	uint32_t busy = BIT(10) | BIT(11);
	uint64_t later = 1000 + SCAN_VALID_MS + 1;

	/* The slots 10 and 11 are busy and are measured once */
	memset(subslots, -100, sizeof(subslots));
	subslots[20] = -30;
	subslots[22] = -30;
	zassert_equal(dect_phy_mac_slot_status_record(0, 24, subslots, 1000), 24);
	zassert_equal(dect_phy_mac_slot_status_class(10), DECT_PHY_MAC_SLOT_BUSY);
	zassert_equal(dect_phy_mac_slot_status_class(11), DECT_PHY_MAC_SLOT_BUSY);

	/* The other slots are measured again in time */
	memset(again, -100, sizeof(again));
	zassert_equal(dect_phy_mac_slot_status_record(0, 10, again, 200000), 10);
	zassert_equal(dect_phy_mac_slot_status_record(12, 12, again, 200000), 12);
	zassert_true(dect_phy_mac_slot_status_scan_valid(later, 0));

	/* The busy slots are not in the list to measure */
	zassert_equal(dect_phy_mac_slot_status_stale_mask(later, 0, PRO_TIME_MS),
		      0xFFFFFFU & ~busy);
}

ZTEST(slot_status, test_refresh_starts_before_the_scan_valid_time_ends)
{
	uint32_t margin = SCAN_VALID_MS / 10;

	/* Not valid: due at once */
	zassert_equal(dect_phy_mac_slot_status_refresh_in_ms(0, 0), 0U);

	record_all(-100, 10000);
	zassert_equal(dect_phy_mac_slot_status_refresh_in_ms(10000, 0), SCAN_VALID_MS - margin);
	zassert_equal(dect_phy_mac_slot_status_refresh_in_ms(10000 + 1000, 0),
		      SCAN_VALID_MS - margin - 1000);
	zassert_equal(dect_phy_mac_slot_status_refresh_in_ms(10000 + SCAN_VALID_MS - margin, 0),
		      0U);

	/* All the slots are busy: no slot to refresh */
	record_all(-30, 20000);
	zassert_equal(dect_phy_mac_slot_status_refresh_in_ms(20000, 0), UINT32_MAX);
}

ZTEST(slot_status, test_candidates_are_free_and_possible_slots_that_are_not_excluded)
{
	int8_t subslots[DECT_PHY_MAC_SLOT_STATUS_SUBSLOTS];
	uint32_t free_mask;
	uint32_t possible_mask;

	memset(subslots, -100, sizeof(subslots));
	subslots[2] = -70;	/* slot 1 possible */
	subslots[4] = -30;	/* slot 2 busy */
	zassert_equal(dect_phy_mac_slot_status_record(0, 24, subslots, 1000), 24);

	zassert_true(dect_phy_mac_slot_status_candidates(1000, BIT(0) | BIT(23), &free_mask,
							 &possible_mask));
	zassert_equal(possible_mask, BIT(1));
	zassert_equal(free_mask, 0xFFFFFFU & ~(BIT(0) | BIT(1) | BIT(2) | BIT(23)));

	/* After scanStatusValid there are no candidates */
	free_mask = possible_mask = 0xFFU;
	zassert_false(dect_phy_mac_slot_status_candidates(1000 + SCAN_VALID_MS, 0, &free_mask,
							  &possible_mask));
	zassert_equal(free_mask, 0U);
	zassert_equal(possible_mask, 0U);
}

ZTEST(slot_status, test_busy_threshold_follows_the_band_and_the_transmit_power)
{
	zassert_equal(dect_phy_mac_slot_status_busy_threshold(1, 0), -52);
	zassert_equal(dect_phy_mac_slot_status_busy_threshold(2, 19), -71);
	zassert_equal(dect_phy_mac_slot_status_busy_threshold(9, 10), -62);
	zassert_equal(dect_phy_mac_slot_status_busy_threshold(22, 0), -52);
	zassert_equal(dect_phy_mac_slot_status_busy_threshold(23, 0), -52);
	zassert_equal(dect_phy_mac_slot_status_busy_threshold(4, 19), -59);
}

ZTEST(slot_status, test_first_run_takes_consecutive_slots)
{
	uint8_t first = 99;

	zassert_equal(dect_phy_mac_slot_status_first_run(0, 24, &first), 0);
	zassert_equal(first, 99);
	zassert_equal(dect_phy_mac_slot_status_first_run(BIT(0) | BIT(23), 24, &first), 1);
	zassert_equal(first, 0);
	zassert_equal(dect_phy_mac_slot_status_first_run(BIT(23), 24, &first), 1);
	zassert_equal(first, 23);
	zassert_equal(dect_phy_mac_slot_status_first_run(BIT(3) | BIT(4) | BIT(5) | BIT(8), 24,
							 &first), 3);
	zassert_equal(first, 3);
	/* A run is cut at the longest length */
	zassert_equal(dect_phy_mac_slot_status_first_run(0xFFFFFFU, 24, &first), 24);
	zassert_equal(first, 0);
	zassert_equal(dect_phy_mac_slot_status_first_run(0xFFFFFFU, 5, &first), 5);
	zassert_equal(first, 0);
}
