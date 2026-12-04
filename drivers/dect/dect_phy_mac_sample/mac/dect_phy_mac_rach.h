/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_RACH_H
#define DECT_PHY_MAC_RACH_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/sys/util.h>

/* Random access contention state of a PT toward one parent.
 *
 * ETSI TS 103 636-4 V2.2.1, clause 5.3.4: a random access transmission without a response
 * is a collision, CW_CURRENT doubles up to CW_MAX and the timer dectRachResourceFailure
 * starts if it is not running. A response, which is an ACK, a NACK or a MAC PDU, sets
 * CW_CURRENT to CW_MIN and stops the timer. Clause 5.3.3: receiving a Random Access
 * Resource IE stops the timer, and when it expires the RACH resources are invalid, the
 * association is released and a new RD is selected.
 */

/* ETSI TS 103 636-4 V2.2.1, Table 7.3-1: dectRachResourceFailure is 10 s in all bands */
#define DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS 10000U

/* Number of Association Request transmissions in one association attempt */
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_REQUEST_ATTEMPTS)
#define DECT_PHY_MAC_RACH_REQUEST_ATTEMPTS CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_REQUEST_ATTEMPTS
#else
#define DECT_PHY_MAC_RACH_REQUEST_ATTEMPTS 4
#endif

struct dect_phy_mac_rach_state {
	/* CW_CURRENT, zero before the first use */
	uint16_t cw;
	/* Timer dectRachResourceFailure */
	bool failure_running;
	uint32_t failure_start_ms;
};

static inline void dect_phy_mac_rach_state_reset(struct dect_phy_mac_rach_state *state)
{
	state->cw = 0;
	state->failure_running = false;
	state->failure_start_ms = 0;
}

/* CW_CURRENT within CW_MIN and CW_MAX, which the Random Access Resource IE signals */
static inline uint16_t dect_phy_mac_rach_cw_get(const struct dect_phy_mac_rach_state *state,
						uint16_t cw_min, uint16_t cw_max)
{
	return CLAMP(state->cw, cw_min, cw_max);
}

/* The smallest non-zero CW_CURRENT, the contention window of the signalled multiplier 1
 * (clause 6.4.3.4: the multiplier is in units of 8 STF + GI periods)
 */
#define DECT_PHY_MAC_RACH_CW_STEP 8U

/* No response in the response window. Returns true if the timer was started now.
 *
 * Project-specific: the doubling starts from at least DECT_PHY_MAC_RACH_CW_STEP, so a PT backs
 * off after a collision also when the FT signals CW_MIN 0. Doubling zero would keep the PT at
 * no back-off for ever. Without a collision CW_CURRENT stays at CW_MIN.
 */
static inline bool dect_phy_mac_rach_collision(struct dect_phy_mac_rach_state *state,
					       uint16_t cw_min, uint16_t cw_max, uint32_t now_ms)
{
	uint32_t current = MAX(MAX(state->cw, cw_min), DECT_PHY_MAC_RACH_CW_STEP);

	if (current < cw_max) {
		state->cw = MIN(current * 2U, cw_max);
	} else {
		state->cw = cw_max;
	}
	if (state->failure_running) {
		return false;
	}
	state->failure_running = true;
	state->failure_start_ms = now_ms;
	return true;
}

/* ACK, NACK or MAC PDU received in the response window */
static inline void dect_phy_mac_rach_response(struct dect_phy_mac_rach_state *state,
					      uint16_t cw_min)
{
	state->cw = cw_min;
	state->failure_running = false;
}

/* A Random Access Resource IE was received from the parent */
static inline void dect_phy_mac_rach_resource_received(struct dect_phy_mac_rach_state *state)
{
	state->failure_running = false;
}

/* Milliseconds until the timer expires, 0 if it has expired or does not run */
static inline uint32_t dect_phy_mac_rach_failure_remaining_ms(
	const struct dect_phy_mac_rach_state *state, uint32_t now_ms)
{
	uint32_t elapsed = now_ms - state->failure_start_ms;

	if (!state->failure_running || elapsed >= DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS) {
		return 0;
	}
	return DECT_PHY_MAC_RACH_RESOURCE_FAILURE_MS - elapsed;
}

static inline bool dect_phy_mac_rach_failure_expired(const struct dect_phy_mac_rach_state *state,
						     uint32_t now_ms)
{
	return state->failure_running &&
	       dect_phy_mac_rach_failure_remaining_ms(state, now_ms) == 0;
}

#endif /* DECT_PHY_MAC_RACH_H */
