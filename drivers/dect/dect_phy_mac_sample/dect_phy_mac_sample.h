/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SAMPLE_H
#define DECT_PHY_MAC_SAMPLE_H

#include <net/dect/dect_net_l2.h>

#include "dect_phy_mac_l2_tx_stats.h"

int dect_phy_mac_sample_settings_init(struct dect_settings *settings);
int dect_phy_mac_sample_settings_prepare(const struct dect_settings *current,
					 struct dect_settings *requested,
					 struct dect_settings *next);
int dect_phy_mac_sample_settings_commit(struct dect_settings *current,
					const struct dect_settings *next);
/* Pass an SDU to L2. destination is the routing-header destination of routed data, or 0 for
 * data that a neighbour sent without a routing header.
 */
void dect_phy_mac_sample_recv(uint32_t source, uint32_t destination, const uint8_t *data,
			      uint16_t length);

/* PT CDD/CVG uplink: parent will answer after the HARQ exchange; schedule polls/keep-alives. */
void dect_phy_mac_sample_cdd_request_queued(uint32_t parent_long_rd_id);

#endif
