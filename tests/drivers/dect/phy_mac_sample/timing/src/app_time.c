/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>

static int64_t app_ticks;
static int64_t app_ticks_step;

static int64_t test_clock_tick_get(void)
{
	int64_t now = app_ticks;

	app_ticks += app_ticks_step;
	return now;
}

#define sys_clock_tick_get test_clock_tick_get
#define dect_app_modem_time_now test_modem_time_now
#define dect_app_modem_time_save test_modem_time_save
#include "dect_app_time.c"
#undef dect_app_modem_time_save
#undef dect_app_modem_time_now
#undef sys_clock_tick_get

ZTEST(app_time, test_newer_event_corrects_ahead_app_estimate)
{
	uint64_t event = 1000000000;

	app_ticks = 0;
	m_last_modem_time_bb = 0;
	m_last_app_time_bb = 0;
	test_modem_time_save(&event);
	app_ticks = k_ms_to_ticks_ceil64(620);
	uint64_t before = test_modem_time_now();

	event += 1000;
	test_modem_time_save(&event);
	zassert_true(before > event);
	zassert_equal(test_modem_time_now(), event,
		      "A newer modem timestamp must correct an ahead app estimate");
	app_ticks += k_us_to_ticks_ceil64(500);
	zassert_true(test_modem_time_now() > event);
}

ZTEST(app_time, test_repeated_newer_events_do_not_accumulate_app_clock_error)
{
	uint64_t event = 1000000000;

	app_ticks = 0;
	m_last_modem_time_bb = 0;
	m_last_app_time_bb = 0;
	test_modem_time_save(&event);
	for (int i = 0; i < 10; i++) {
		app_ticks += k_ms_to_ticks_ceil64(2001);
		event += 2000000ULL * NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ / 1000;
		test_modem_time_save(&event);
		zassert_equal(test_modem_time_now(), event);
	}
}

ZTEST(app_time, test_fresh_event_advances_clock_and_old_event_cannot_rewind_it)
{
	uint64_t event = 1000000000;

	app_ticks = 0;
	app_ticks_step = 0;
	m_last_modem_time_bb = 0;
	m_last_app_time_bb = 0;
	test_modem_time_save(&event);
	event += 1000000;
	test_modem_time_save(&event);
	zassert_equal(test_modem_time_now(), event);
	event -= 500000;
	test_modem_time_save(&event);
	zassert_equal(test_modem_time_now(), event + 500000);
}

ZTEST(app_time, test_tick_rollover_across_second_boundary_does_not_jump_clock)
{
	uint64_t event = 1000000000;
	uint64_t one_tick_mdm =
		(k_ticks_to_ns_ceil64(1) / 1000) * NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ / 1000;

	/* Advance by one tick on every sys_clock_tick_get() call across a 1-second boundary. */
	app_ticks = CONFIG_SYS_CLOCK_TICKS_PER_SEC - 1;
	app_ticks_step = 1;
	m_last_modem_time_bb = 0;
	m_last_app_time_bb = 0;
	test_modem_time_save(&event);

	uint64_t now = test_modem_time_now();

	app_ticks_step = 0;
	zassert_true(now >= event, "Clock must not move backward");
	zassert_true(now - event <= 2 * one_tick_mdm,
		     "Clock must not jump by a second across tick rollover (delta %llu)",
		     (unsigned long long)(now - event));
}

ZTEST_SUITE(app_time, NULL, NULL, NULL, NULL, NULL);
