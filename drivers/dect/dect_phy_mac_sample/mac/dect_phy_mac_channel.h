/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_CHANNEL_H
#define DECT_PHY_MAC_CHANNEL_H

#include <stdbool.h>
#include <stdint.h>
#include <nrf_modem_dect_phy.h>

/* Most channels that a start survey leaves out: the parents, the clusters of the network and
 * the Network Beacon channel, each with up to four guard channels (+/- 1 half-overlapping and
 * +/- 2 adjacent carrier numbers). The user includes dect_phy_mac_nbr.h and dect_phy_mac_nwb.h.
 */
#define DECT_PHY_MAC_CHANNEL_EXCLUDED_MAX \
	(5 * (DECT_PHY_MAC_MAX_NEIGBORS + DECT_PHY_MAC_NWB_CHANNELS_MAX + 1))

/* Completion runs on the DECT control queue. A zero channel indicates failure.
 * The dwell per channel is the configured RSSI scan time, raised to min_dwell_ms when that is
 * longer. A cluster survey passes its beacon period plus one frame, so that the periodic
 * beacon of a nearby cluster with the same period is always inside the window.
 */
int dect_phy_mac_channel_start(uint16_t band, const uint16_t *parents, int parent_count,
			      uint32_t min_dwell_ms,
			      void (*completed)(int status, uint16_t channel));

/* Maximum number of candidate channels sampled by a reselection survey, not counting the
 * current channel, which is sampled as well.
 */
#define DECT_PHY_MAC_CHANNEL_RESELECT_MAX 32

/* Start a background reselection survey for a running cluster on the current channel.
 * Candidates are the supported channels that follow the current channel in band order,
 * without the excluded channels. Each sample is a single frame placed in a free radio gap.
 * The survey samples candidates in turn until dect_phy_mac_channel_stop() is called.
 * Return -ENODATA when no candidate exists and -EBUSY when a survey is active.
 */
int dect_phy_mac_channel_reselect_start(uint16_t band, uint16_t current,
					const uint16_t *excluded, int excluded_count);
/* Best sampled candidate that was usable in every sample, or zero when none. */
uint16_t dect_phy_mac_channel_reselect_best(void);
/* Least busy sampled candidate, ranked like the best one but without the usable condition,
 * when it is less busy than the current channel. Zero when no candidate is, or when the
 * current channel has no valid sample.
 */
uint16_t dect_phy_mac_channel_reselect_least_busy(void);
/* Stop after the outstanding bounded measurement drains; do not cancel parent work. */
void dect_phy_mac_channel_stop(void);
bool dect_phy_mac_channel_active(void);
bool dect_phy_mac_channel_rssi(const struct nrf_modem_dect_phy_rssi_event *event);

#endif /* DECT_PHY_MAC_CHANNEL_H */
