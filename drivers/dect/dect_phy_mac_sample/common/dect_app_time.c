/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <nrf_modem_dect_phy.h>

#include "dect_app_time.h"

static uint64_t m_last_modem_time_bb;
static uint64_t m_last_app_time_bb;
static struct k_spinlock time_lock;

/* Current app processor time in modem bb ticks. */
static uint64_t dect_app_ztime_now_in_mdm_ticks(void)
{
	/* Sample once: k_ticks_to_ns_floor64() is a macro that evaluates its argument twice. */
	int64_t ticks = sys_clock_tick_get();
	uint64_t time_now_ns = k_ticks_to_ns_floor64(ticks);

	return time_now_ns / 1000 * NRF_MODEM_DECT_MODEM_TIME_TICK_RATE_KHZ / 1000;
}

/* Current time in modem ticks */
uint64_t dect_app_modem_time_now(void)
{
	k_spinlock_key_t key = k_spin_lock(&time_lock);
	uint64_t app_now = dect_app_ztime_now_in_mdm_ticks();
	uint64_t delta = app_now >= m_last_app_time_bb ? app_now - m_last_app_time_bb : 0;
	uint64_t time_now = m_last_modem_time_bb + delta;

	k_spin_unlock(&time_lock, key);
	return time_now;
}

void dect_app_modem_time_save(uint64_t const *time)
{
	k_spinlock_key_t key = k_spin_lock(&time_lock);

	if (*time > m_last_modem_time_bb) {
		m_last_modem_time_bb = *time;
		m_last_app_time_bb = dect_app_ztime_now_in_mdm_ticks();
	}
	k_spin_unlock(&time_lock, key);
}
