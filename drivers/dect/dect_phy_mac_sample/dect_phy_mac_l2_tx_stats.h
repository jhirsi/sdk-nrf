/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_L2_TX_STATS_H
#define DECT_PHY_MAC_L2_TX_STATS_H

#include <stdint.h>

/* Sends of the network stack that waited for room in the MAC queues, and the TX data buffer pool
 * of the stack. The pool high-water mark shows overload on the network stack side.
 */
struct dect_phy_mac_sample_l2_tx_stats {
	uint32_t waits;
	uint32_t giveups;
	uint32_t max_wait_ms;
	uint16_t tx_bufs_total;
	uint16_t tx_bufs_free;
	uint16_t tx_bufs_max_used;
};

void dect_phy_mac_sample_l2_tx_stats_get(struct dect_phy_mac_sample_l2_tx_stats *out);

#endif
