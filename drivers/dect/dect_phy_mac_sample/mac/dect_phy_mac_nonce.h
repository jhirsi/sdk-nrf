/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_NONCE_H
#define DECT_PHY_MAC_NONCE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/sys/util.h>

/* TS 103 636-4 V2.2.1, clause 5.8.5, NOTE 1: an FT may accept an Association Request with a
 * limited number of earlier Beacon Nonce values, and the limit is left for implementation.
 * This sample limits the age of a nonce, because the number of beacons per second depends on
 * the beacon period, and a beacon is re-encoded more than once for every transmission.
 */
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_NONCE_AGE_MS)
#define DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_NONCE_AGE_MS
#else
#define DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS 10000
#endif

/* The age is divided in this many steps, and the marks cover twice the age */
#define DECT_PHY_MAC_NONCE_STEPS 32
#define DECT_PHY_MAC_NONCE_MARKS (2 * DECT_PHY_MAC_NONCE_STEPS)

/* The nonces are consecutive. A mark records the first nonce that was issued in a time step, and
 * the time of the last one, so the age of a nonce is known without a time stamp for every one of
 * them. A nonce is accepted for the age plus at most one step.
 */
struct dect_phy_mac_nonce_window {
	struct {
		uint32_t first;
		int64_t start_ms;
		int64_t end_ms;
	} marks[DECT_PHY_MAC_NONCE_MARKS];
	uint8_t head;
	uint8_t count;
	uint32_t last;
};

/* The age that a nonce is accepted for. The latest beacon of the FT is encoded when the one before
 * it was sent, and a PT answers a beacon within a beacon period, so a nonce on air is up to two
 * periods old when the request arrives. The extra second covers radio and processing time.
 */
static inline uint32_t dect_phy_mac_nonce_age_ms(uint32_t beacon_period_ms)
{
	return MAX((uint32_t)DECT_PHY_MAC_NONCE_AGE_DEFAULT_MS, 2 * beacon_period_ms + 1000);
}

static inline void dect_phy_mac_nonce_window_reset(struct dect_phy_mac_nonce_window *window)
{
	memset(window, 0, sizeof(*window));
}

static inline void dect_phy_mac_nonce_window_issue(struct dect_phy_mac_nonce_window *window,
						   uint32_t nonce, int64_t now_ms, uint32_t age_ms)
{
	uint32_t step_ms = MAX(1U, age_ms / DECT_PHY_MAC_NONCE_STEPS);
	uint8_t newest = (window->head + window->count + DECT_PHY_MAC_NONCE_MARKS - 1) %
			 DECT_PHY_MAC_NONCE_MARKS;

	if (!window->count || now_ms - window->marks[newest].start_ms >= step_ms) {
		uint8_t slot = (window->head + window->count) % DECT_PHY_MAC_NONCE_MARKS;

		if (window->count == DECT_PHY_MAC_NONCE_MARKS) {
			window->head = (window->head + 1) % DECT_PHY_MAC_NONCE_MARKS;
		} else {
			window->count++;
		}
		window->marks[slot].first = nonce;
		window->marks[slot].start_ms = now_ms;
		newest = slot;
	}
	window->marks[newest].end_ms = now_ms;
	window->last = nonce;
}

/* True when the nonce was issued, and not longer ago than the age */
static inline bool dect_phy_mac_nonce_window_accepts(const struct dect_phy_mac_nonce_window *window,
						     uint32_t nonce, int64_t now_ms,
						     uint32_t age_ms)
{
	if (!window->count || (int32_t)(window->last - nonce) < 0) {
		return false;
	}
	for (uint8_t i = 0; i < window->count; i++) {
		uint8_t slot = (window->head + i) % DECT_PHY_MAC_NONCE_MARKS;

		if (window->marks[slot].end_ms + age_ms >= now_ms) {
			return (int32_t)(nonce - window->marks[slot].first) >= 0;
		}
	}
	return false;
}

#endif /* DECT_PHY_MAC_NONCE_H */
