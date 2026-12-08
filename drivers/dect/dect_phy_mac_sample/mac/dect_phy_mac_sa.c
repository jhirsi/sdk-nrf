/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>
#include <zephyr/sys/util.h>

#include "dect_phy_mac_sa.h"

#define SA_FRAME_MASK (BIT(DECT_PHY_MAC_SA_FRAME_SLOTS) - 1U)

static struct dect_phy_mac_sa_entry sa_table[DECT_PHY_MAC_SA_MAX_DEVICES];
static bool profile_allowed;

static uint32_t slots_mask(uint8_t start_slot, uint8_t slot_count)
{
	return ((BIT(slot_count) - 1U) << start_slot) & SA_FRAME_MASK;
}

static bool slots_valid(uint8_t start_slot, uint8_t slot_count)
{
	return slot_count > 0 && start_slot + slot_count <= DECT_PHY_MAC_SA_FRAME_SLOTS;
}

static bool period_valid(const struct dect_phy_mac_sa_map *map, uint16_t period_frames)
{
	return period_frames > 0 && period_frames <= map->frames &&
	       (map->frames % period_frames) == 0;
}

int dect_phy_mac_sa_map_init(struct dect_phy_mac_sa_map *map, uint16_t frames)
{
	if (frames == 0 || frames > DECT_PHY_MAC_SA_MAP_FRAMES_MAX) {
		return -EINVAL;
	}
	memset(map, 0, sizeof(*map));
	map->frames = frames;

	return 0;
}

/* The mask of the slots, when they are free in all the frames of the repeat */
static bool map_free(const struct dect_phy_mac_sa_map *map, uint16_t first_frame,
		     uint16_t period_frames, uint32_t mask)
{
	for (uint16_t frame = first_frame; frame < map->frames; frame += period_frames) {
		if (map->busy[frame] & mask) {
			return false;
		}
	}

	return true;
}

int dect_phy_mac_sa_map_reserve(struct dect_phy_mac_sa_map *map, uint16_t first_frame,
				uint16_t period_frames, uint8_t start_slot, uint8_t slot_count)
{
	uint32_t mask;
	uint16_t period = period_frames ? period_frames : map->frames;

	if (!slots_valid(start_slot, slot_count) || first_frame >= map->frames ||
	    (period_frames && !period_valid(map, period_frames))) {
		return -EINVAL;
	}
	mask = slots_mask(start_slot, slot_count);
	/* A single frame is a repeat that does not come again within the cycle */
	if (!map_free(map, first_frame, period, mask)) {
		return -EBUSY;
	}
	for (uint16_t frame = first_frame; frame < map->frames; frame += period) {
		map->busy[frame] |= mask;
	}

	return 0;
}

int dect_phy_mac_sa_map_reserve_subslots(struct dect_phy_mac_sa_map *map, uint16_t first_frame,
					 uint16_t period_frames, uint16_t start_subslot,
					 uint16_t subslot_count)
{
	uint16_t end_subslot = start_subslot + subslot_count;
	uint16_t first_slot = start_subslot / 2;
	uint16_t slot_count = (end_subslot + 1) / 2 - first_slot;

	if (subslot_count == 0 || end_subslot > DECT_PHY_MAC_SA_FRAME_SUBSLOTS) {
		return -EINVAL;
	}

	return dect_phy_mac_sa_map_reserve(map, first_frame, period_frames, first_slot,
					   slot_count);
}

static bool service_valid(const struct dect_phy_mac_sa_service *service)
{
	return service->period_frames > 0 && service->period_frames <= UINT8_MAX &&
	       (service->dl_slots || service->ul_slots) &&
	       service->dl_slots + service->ul_slots <= DECT_PHY_MAC_SA_FRAME_SLOTS;
}

int dect_phy_mac_sa_find(const struct dect_phy_mac_sa_map *map,
			 const struct dect_phy_mac_sa_service *service,
			 struct dect_phy_mac_sa_alloc *alloc_out)
{
	uint8_t need;

	if (!service_valid(service) || !period_valid(map, service->period_frames)) {
		return -EINVAL;
	}
	need = service->dl_slots + service->ul_slots;
	for (uint16_t first = 0; first < service->period_frames; first++) {
		for (uint8_t start = 0; start + need <= DECT_PHY_MAC_SA_FRAME_SLOTS; start++) {
			if (map_free(map, first, service->period_frames, slots_mask(start, need))) {
				alloc_out->first_frame = first;
				alloc_out->dl_start_slot = start;
				alloc_out->ul_start_slot = start + service->dl_slots;
				return 0;
			}
		}
	}

	return -ENOSPC;
}

int dect_phy_mac_sa_reserve(struct dect_phy_mac_sa_map *map,
			    const struct dect_phy_mac_sa_service *service,
			    const struct dect_phy_mac_sa_alloc *alloc)
{
	int err;

	if (!service_valid(service)) {
		return -EINVAL;
	}
	if (service->dl_slots) {
		err = dect_phy_mac_sa_map_reserve(map, alloc->first_frame, service->period_frames,
						  alloc->dl_start_slot, service->dl_slots);
		if (err) {
			return err;
		}
	}
	if (service->ul_slots) {
		err = dect_phy_mac_sa_map_reserve(map, alloc->first_frame, service->period_frames,
						  alloc->ul_start_slot, service->ul_slots);
		if (err && service->dl_slots) {
			/* Release the downlink slots that were just reserved */
			uint32_t mask = slots_mask(alloc->dl_start_slot, service->dl_slots);

			for (uint16_t frame = alloc->first_frame; frame < map->frames;
			     frame += service->period_frames) {
				map->busy[frame] &= ~mask;
			}
		}
		return err;
	}

	return 0;
}

void dect_phy_mac_sa_ie_build(const struct dect_phy_mac_sa_service *service,
			      const struct dect_phy_mac_sa_alloc *alloc, uint8_t first_sfn,
			      bool short_rd_id_present, uint16_t short_rd_id,
			      dect_phy_mac_resource_alloc_ie_t *ie_out)
{
	memset(ie_out, 0, sizeof(*ie_out));
	if (service->dl_slots && service->ul_slots) {
		ie_out->alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL;
	} else if (service->dl_slots) {
		ie_out->alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL;
	} else {
		ie_out->alloc_type = DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL;
	}
	ie_out->short_rd_id_present = short_rd_id_present;
	ie_out->short_rd_id = short_rd_id;
	ie_out->repeat = DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES;
	ie_out->repetition = service->period_frames;
	ie_out->validity = DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT;
	ie_out->sfn_present = true;
	ie_out->sfn_value = first_sfn;
	if (service->dl_slots) {
		ie_out->dl.start_subslot = alloc->dl_start_slot * 2;
		ie_out->dl.length_in_slots = true;
		ie_out->dl.length = service->dl_slots;
	}
	if (service->ul_slots) {
		ie_out->ul.start_subslot = alloc->ul_start_slot * 2;
		ie_out->ul.length_in_slots = true;
		ie_out->ul.length = service->ul_slots;
	}
}

static struct dect_phy_mac_sa_entry *table_find(uint32_t long_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		if (sa_table[i].used && sa_table[i].long_rd_id == long_rd_id) {
			return &sa_table[i];
		}
	}

	return NULL;
}

int dect_phy_mac_sa_table_set(uint32_t long_rd_id, const struct dect_phy_mac_sa_service *service)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (!profile_allowed) {
		return -ENOTSUP;
	}
	if (!service_valid(service)) {
		return -EINVAL;
	}
	if (!entry) {
		for (int i = 0; i < ARRAY_SIZE(sa_table) && !entry; i++) {
			if (!sa_table[i].used) {
				entry = &sa_table[i];
			}
		}
		if (!entry) {
			return -ENOMEM;
		}
	}
	memset(entry, 0, sizeof(*entry));
	entry->used = true;
	entry->long_rd_id = long_rd_id;
	entry->service = *service;

	return 0;
}

int dect_phy_mac_sa_table_del(uint32_t long_rd_id)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (!entry) {
		return -ENOENT;
	}
	memset(entry, 0, sizeof(*entry));

	return 0;
}

const struct dect_phy_mac_sa_entry *dect_phy_mac_sa_table_get(uint32_t long_rd_id)
{
	return table_find(long_rd_id);
}

bool dect_phy_mac_sa_table_allocated_any(void)
{
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		if (sa_table[i].used && sa_table[i].allocated) {
			return true;
		}
	}

	return false;
}

uint8_t dect_phy_mac_sa_table_count(void)
{
	uint8_t count = 0;

	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		count += sa_table[i].used ? 1 : 0;
	}

	return count;
}

const struct dect_phy_mac_sa_entry *dect_phy_mac_sa_table_at(uint8_t index)
{
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		if (sa_table[i].used && index-- == 0) {
			return &sa_table[i];
		}
	}

	return NULL;
}

void dect_phy_mac_sa_table_clear(void)
{
	memset(sa_table, 0, sizeof(sa_table));
}

int dect_phy_mac_sa_table_allocate(struct dect_phy_mac_sa_map *map, uint32_t long_rd_id,
				   struct dect_phy_mac_sa_alloc *alloc_out)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);
	struct dect_phy_mac_sa_alloc alloc;
	int err;

	if (!profile_allowed) {
		return -ENOTSUP;
	}
	if (!entry) {
		return -ENOENT;
	}
	if (entry->allocated) {
		*alloc_out = entry->alloc;
		return 0;
	}
	err = dect_phy_mac_sa_find(map, &entry->service, &alloc);
	if (!err) {
		err = dect_phy_mac_sa_reserve(map, &entry->service, &alloc);
	}
	if (err) {
		return err;
	}
	entry->alloc = alloc;
	entry->allocated = true;
	*alloc_out = alloc;

	return 0;
}

void dect_phy_mac_sa_table_release(uint32_t long_rd_id)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (entry) {
		entry->allocated = false;
	}
}

void dect_phy_mac_sa_table_release_all(void)
{
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		sa_table[i].allocated = false;
	}
}

int dect_phy_mac_sa_table_reserve_allocated(struct dect_phy_mac_sa_map *map,
					    uint32_t skip_long_rd_id)
{
	int count = 0;

	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		struct dect_phy_mac_sa_entry *entry = &sa_table[i];

		if (!entry->used || !entry->allocated || entry->long_rd_id == skip_long_rd_id) {
			continue;
		}
		if (dect_phy_mac_sa_reserve(map, &entry->service, &entry->alloc) == 0) {
			count++;
		} else {
			/* The cycle has changed since: the place is allocated again later */
			entry->allocated = false;
		}
	}

	return count;
}

void dect_phy_mac_sa_profile_set(bool allowed)
{
	profile_allowed = allowed;
	if (!allowed) {
		dect_phy_mac_sa_table_release_all();
	}
}

bool dect_phy_mac_sa_profile_allowed(void)
{
	return profile_allowed;
}
