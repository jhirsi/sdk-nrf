/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_MEM_H
#define DECT_PHY_MAC_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* MAC heap of CONFIG_DECT_PHY_MAC_SAMPLE_HEAP_SIZE bytes. Allocation never waits, so it can be
 * used in modem event and interrupt context. Free memory from these functions only with
 * dect_phy_mac_mem_free(), never with k_free().
 */
void *dect_phy_mac_mem_alloc(size_t size);
void *dect_phy_mac_mem_calloc(size_t count, size_t size);
void dect_phy_mac_mem_free(void *ptr);

/* Shrinks an allocation in place to size bytes, which must not exceed its current size, and
 * returns it. The address does not change. Keeps the allocation unchanged when size is 0.
 */
void *dect_phy_mac_mem_shrink(void *ptr, size_t size);

struct dect_phy_mac_mem_stats {
	size_t size;
	size_t allocated;
	size_t max_allocated;
	uint32_t alloc_failures;
	/* Allocated and peak bytes need CONFIG_SYS_HEAP_RUNTIME_STATS. */
	bool usage_valid;
};

void dect_phy_mac_mem_stats_get(struct dect_phy_mac_mem_stats *stats);

#endif /* DECT_PHY_MAC_MEM_H */
