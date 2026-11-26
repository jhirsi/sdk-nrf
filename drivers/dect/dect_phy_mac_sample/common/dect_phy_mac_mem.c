/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/math_extras.h>

#include "dect_phy_mac_mem.h"

K_HEAP_DEFINE(dect_phy_mac_heap, CONFIG_DECT_PHY_MAC_SAMPLE_HEAP_SIZE);

static atomic_t alloc_failures;

void *dect_phy_mac_mem_alloc(size_t size)
{
	void *ptr = k_heap_aligned_alloc(&dect_phy_mac_heap, __alignof__(z_max_align_t), size,
					 K_NO_WAIT);

	if (ptr == NULL && size > 0) {
		atomic_inc(&alloc_failures);
	}
	return ptr;
}

void *dect_phy_mac_mem_calloc(size_t count, size_t size)
{
	size_t bytes;
	void *ptr;

	if (size_mul_overflow(count, size, &bytes)) {
		atomic_inc(&alloc_failures);
		return NULL;
	}
	ptr = dect_phy_mac_mem_alloc(bytes);
	if (ptr != NULL) {
		memset(ptr, 0, bytes);
	}
	return ptr;
}

void dect_phy_mac_mem_free(void *ptr)
{
	k_heap_free(&dect_phy_mac_heap, ptr);
}

void *dect_phy_mac_mem_shrink(void *ptr, size_t size)
{
	void *shrunk;

	if (ptr == NULL || size == 0) {
		return ptr;
	}
	/* A smaller size is always handled in place */
	shrunk = k_heap_realloc(&dect_phy_mac_heap, ptr, size, K_NO_WAIT);

	return (shrunk != NULL) ? shrunk : ptr;
}

void dect_phy_mac_mem_stats_get(struct dect_phy_mac_mem_stats *stats)
{
	*stats = (struct dect_phy_mac_mem_stats){
		.size = CONFIG_DECT_PHY_MAC_SAMPLE_HEAP_SIZE,
		.alloc_failures = atomic_get(&alloc_failures),
	};
#if defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
	struct sys_memory_stats heap_stats;

	if (!sys_heap_runtime_stats_get(&dect_phy_mac_heap.heap, &heap_stats)) {
		stats->allocated = heap_stats.allocated_bytes;
		stats->max_allocated = heap_stats.max_allocated_bytes;
		stats->usage_valid = true;
	}
#endif
}
