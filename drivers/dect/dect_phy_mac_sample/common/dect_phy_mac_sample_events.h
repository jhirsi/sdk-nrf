/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SAMPLE_EVENTS_H
#define DECT_PHY_MAC_SAMPLE_EVENTS_H

#include <stdbool.h>
#include <stdint.h>

/* A received cluster or network beacon, for network scan results */
struct dect_phy_mac_sample_beacon {
	bool network_beacon;
	uint16_t channel;
	uint16_t short_rd_id;
	uint32_t long_rd_id;
	uint32_t network_id;
	uint8_t mcs;
	uint8_t transmit_power; /* PHY header code */
	int16_t rssi_2;		/* 0.5 dBm steps */
	int16_t snr;		/* 0.25 dB steps */
	bool has_route_info;
	uint8_t route_cost;
	uint8_t route_sequence;
	uint32_t route_sink;
	uint16_t current_channel; /* Network beacon only, 0 if not included */
	uint16_t next_channel;	  /* Network beacon only */
	uint8_t channel_count;	  /* Network beacon only */
	uint16_t channels[3];	  /* Network beacon only */
};

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
void dect_phy_mac_sample_association_changed(uint32_t peer, bool parent, bool associated,
					   uint8_t cause, bool neighbor_initiated);
void dect_phy_mac_sample_association_rejected(uint32_t peer, uint8_t cause, uint8_t retry);
void dect_phy_mac_sample_association_failed(uint32_t peer, int error);
void dect_phy_mac_sample_beacon_received(const struct dect_phy_mac_sample_beacon *beacon);
#else
static inline void dect_phy_mac_sample_association_changed(uint32_t peer, bool parent,
							  bool associated, uint8_t cause,
							  bool neighbor_initiated)
{
	(void)peer;
	(void)parent;
	(void)associated;
	(void)cause;
	(void)neighbor_initiated;
}

static inline void dect_phy_mac_sample_association_rejected(uint32_t peer, uint8_t cause,
							   uint8_t retry)
{
	(void)peer;
	(void)cause;
	(void)retry;
}

static inline void dect_phy_mac_sample_association_failed(uint32_t peer, int error)
{
	(void)peer;
	(void)error;
}

static inline void dect_phy_mac_sample_beacon_received(
	const struct dect_phy_mac_sample_beacon *beacon)
{
	(void)beacon;
}
#endif

#endif
