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
static struct dect_phy_mac_sa_share share_cache;
static struct dect_phy_mac_sa_cap sa_cap;
/* Frames of the last cycle that the allocator worked on, for the slot counts of the status */
static uint16_t last_cycle_frames;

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

static int64_t floor_div(int64_t value, int64_t divisor)
{
	int64_t quotient = value / divisor;

	return (value % divisor && (value < 0)) ? quotient - 1 : quotient;
}

static uint16_t gcd_u16(uint16_t a, uint16_t b)
{
	while (b) {
		uint16_t rest = a % b;

		a = b;
		b = rest;
	}

	return a;
}

int dect_phy_mac_sa_map_busy_foreign(struct dect_phy_mac_sa_map *map, int64_t offset_ticks,
				     uint64_t slot_ticks, uint16_t foreign_cycle_frames,
				     const struct dect_phy_mac_sa_foreign_place *place,
				     uint8_t guard_slots)
{
	const int64_t slot = (int64_t)slot_ticks;
	const int64_t total = (int64_t)map->frames * DECT_PHY_MAC_SA_FRAME_SLOTS;
	int64_t cycle_ticks;
	uint16_t repeats;

	if (!map->frames || !slot_ticks || slot_ticks > INT32_MAX || !foreign_cycle_frames ||
	    !place->period_frames || !slots_valid(place->start_slot, place->slot_count)) {
		return -EINVAL;
	}
	cycle_ticks = (int64_t)foreign_cycle_frames * DECT_PHY_MAC_SA_FRAME_SLOTS * slot;
	repeats = map->frames / gcd_u16(map->frames, foreign_cycle_frames);
	for (uint16_t c = 0; c < repeats; c++) {
		for (uint32_t frame = place->first_frame;
		     frame <= place->validity_frames && frame < foreign_cycle_frames;
		     frame += place->period_frames) {
			int64_t start = offset_ticks + (int64_t)c * cycle_ticks +
					((int64_t)frame * DECT_PHY_MAC_SA_FRAME_SLOTS +
					 place->start_slot) * slot;
			int64_t end = start + (int64_t)place->slot_count * slot;
			/* A part of a slot under an eighth is clock drift of the devices, not a
			 * different slot: the guard slots cover the switch between operations.
			 */
			int64_t first = floor_div(start + slot / 8, slot) - guard_slots;
			int64_t last = floor_div(end - slot / 8 + slot - 1, slot) + guard_slots;

			for (int64_t index = first; index < last; index++) {
				int64_t wrapped = ((index % total) + total) % total;

				map->busy[wrapped / DECT_PHY_MAC_SA_FRAME_SLOTS] |=
					BIT(wrapped % DECT_PHY_MAC_SA_FRAME_SLOTS);
			}
		}
	}

	return 0;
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
				alloc_out->ul_start_slot = start;
				alloc_out->dl_start_slot = start + service->ul_slots;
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
	memset(&sa_cap, 0, sizeof(sa_cap));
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
	last_cycle_frames = map->frames;
	if (entry->allocated) {
		*alloc_out = entry->places[0].alloc;
		return 0;
	}
	err = dect_phy_mac_sa_find(map, &entry->service, &alloc);
	if (!err) {
		err = dect_phy_mac_sa_reserve(map, &entry->service, &alloc);
	}
	if (err) {
		return err;
	}
	entry->places[0].service = entry->service;
	entry->places[0].alloc = alloc;
	entry->place_count = 1;
	entry->allocated = true;
	*alloc_out = alloc;

	return 0;
}

void dect_phy_mac_sa_table_release(uint32_t long_rd_id)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (!entry) {
		return;
	}
	if (entry->automatic) {
		/* The share is for the associated PTs only */
		memset(entry, 0, sizeof(*entry));
	} else {
		entry->allocated = false;
		entry->place_count = 0;
		entry->announced = false;
	}
}

void dect_phy_mac_sa_table_release_all(void)
{
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		if (sa_table[i].automatic) {
			memset(&sa_table[i], 0, sizeof(sa_table[i]));
		} else {
			sa_table[i].allocated = false;
			sa_table[i].place_count = 0;
			sa_table[i].announced = false;
		}
	}
	share_cache.valid = false;
}

int dect_phy_mac_sa_table_reserve_allocated(struct dect_phy_mac_sa_map *map,
					    uint32_t skip_long_rd_id)
{
	int count = 0;

	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		struct dect_phy_mac_sa_entry *entry = &sa_table[i];

		if (!entry->used || !entry->allocated || entry->automatic ||
		    entry->long_rd_id == skip_long_rd_id) {
			continue;
		}
		if (dect_phy_mac_sa_reserve(map, &entry->places[0].service,
					    &entry->places[0].alloc) == 0) {
			count++;
		} else {
			/* The cycle has changed since: the place is allocated again later */
			entry->allocated = false;
			entry->place_count = 0;
		}
	}

	return count;
}

/* The longest run of contiguous slots that are free in all the frames of the phase */
static uint8_t share_run(const struct dect_phy_mac_sa_map *map, uint16_t period_frames,
			 uint16_t phase, uint8_t *start_out)
{
	uint32_t busy = 0;
	uint8_t best = 0;
	uint8_t run = 0;

	for (uint16_t frame = phase; frame < map->frames; frame += period_frames) {
		busy |= map->busy[frame];
	}
	*start_out = 0;
	for (uint8_t slot = 0; slot < DECT_PHY_MAC_SA_FRAME_SLOTS; slot++) {
		if (busy & BIT(slot)) {
			run = 0;
			continue;
		}
		run++;
		if (run > best) {
			best = run;
			*start_out = slot + 1 - run;
		}
	}

	return best;
}

/* Minimum contiguous slot width for a multi-PDU burst pattern (15 UL + 3 DL = 18 slots). */
#define SA_BURST_WIDE_RUN_MIN 18U

/* The pattern with the most slots in a cycle, of at least min_slots. Returns false if none.
 * In burst mode, prefer wide multi-PDU patterns (>= 18 slots) ahead of narrower patterns so a
 * frequent narrow pattern (for example 10 slots every 4 frames) does not slice through free
 * full-width frames and cut uplink PDU capacity in half.
 */
static bool share_best(const struct dect_phy_mac_sa_map *map, uint32_t min_slots,
		       struct dect_phy_mac_sa_pattern *best_out)
{
	bool burst = dect_phy_mac_sa_burst_enabled();
	bool best_wide = false;
	uint32_t best_slots = 0;

	for (uint16_t period = 1; period <= MIN(map->frames, UINT8_MAX); period++) {
		if (map->frames % period) {
			continue;
		}
		for (uint16_t phase = 0; phase < period; phase++) {
			uint8_t start;
			uint8_t run = share_run(map, period, phase, &start);
			uint32_t slots = (uint32_t)run * (map->frames / period);
			bool wide = burst && run >= SA_BURST_WIDE_RUN_MIN;

			if (run >= 2 && slots >= min_slots &&
			    ((wide && !best_wide) || (wide == best_wide && slots > best_slots))) {
				best_wide = wide;
				best_slots = slots;
				*best_out = (struct dect_phy_mac_sa_pattern){
					.period_frames = period, .first_frame = phase,
					.start_slot = start, .slots = run,
				};
			}
		}
	}

	return best_slots > 0;
}

uint32_t dect_phy_mac_sa_pattern_cycle_slots(const struct dect_phy_mac_sa_share *share,
					     const struct dect_phy_mac_sa_pattern *pattern)
{
	return (uint32_t)pattern->slots * (share->cycle_frames / pattern->period_frames);
}

int dect_phy_mac_sa_share_find(struct dect_phy_mac_sa_map *map,
			       struct dect_phy_mac_sa_share *share_out)
{
	/* A pattern after the first one needs 2 % of the slots of the cycle */
	const uint32_t min_slots = (uint32_t)map->frames * DECT_PHY_MAC_SA_FRAME_SLOTS / 50;

	memset(share_out, 0, sizeof(*share_out));
	share_out->cycle_frames = map->frames;
	last_cycle_frames = map->frames;
	while (share_out->count < DECT_PHY_MAC_SA_MAX_PLACES) {
		struct dect_phy_mac_sa_pattern *pattern = &share_out->pattern[share_out->count];

		if (!share_best(map, share_out->count ? min_slots : 1, pattern)) {
			break;
		}
		(void)dect_phy_mac_sa_map_reserve(map, pattern->first_frame,
						  pattern->period_frames, pattern->start_slot,
						  pattern->slots);
		share_out->count++;
	}
	share_out->valid = share_out->count > 0;

	return share_out->valid ? 0 : -ENOSPC;
}

void dect_phy_mac_sa_share_set(const struct dect_phy_mac_sa_share *share)
{
	if (share) {
		share_cache = *share;
		last_cycle_frames = share->cycle_frames;
	} else {
		share_cache.valid = false;
	}
}

void dect_phy_mac_sa_cap_set(const struct dect_phy_mac_sa_cap *cap)
{
	if (cap) {
		sa_cap = *cap;
	} else {
		memset(&sa_cap, 0, sizeof(sa_cap));
	}
}

static uint32_t places_hash(const struct dect_phy_mac_sa_entry *entry)
{
	/* FNV-1a over the places that are in use */
	const uint8_t *data = (const uint8_t *)entry->places;
	uint32_t hash = 2166136261U;

	for (size_t i = 0; i < entry->place_count * sizeof(entry->places[0]); i++) {
		hash = (hash ^ data[i]) * 16777619U;
	}

	return hash ^ entry->place_count;
}

void dect_phy_mac_sa_table_announced_set(uint32_t long_rd_id)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (entry && entry->allocated) {
		entry->announced = true;
		entry->announced_hash = places_hash(entry);
	}
}

void dect_phy_mac_sa_table_announced_clear(uint32_t long_rd_id)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (entry && entry->allocated) {
		entry->announced = false;
	}
}

bool dect_phy_mac_sa_entry_announce_needed(const struct dect_phy_mac_sa_entry *entry)
{
	return entry->allocated &&
	       (!entry->announced || entry->announced_hash != places_hash(entry));
}

int dect_phy_mac_sa_table_enrol(uint32_t long_rd_id)
{
	if (!profile_allowed) {
		return -ENOTSUP;
	}
	if (table_find(long_rd_id)) {
		return 0;
	}
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		if (!sa_table[i].used) {
			memset(&sa_table[i], 0, sizeof(sa_table[i]));
			sa_table[i].used = true;
			sa_table[i].automatic = true;
			sa_table[i].long_rd_id = long_rd_id;
			return 0;
		}
	}

	return -ENOMEM;
}

bool dect_phy_mac_sa_table_relay_set(uint32_t long_rd_id, bool relay)
{
	struct dect_phy_mac_sa_entry *entry = table_find(long_rd_id);

	if (!entry || entry->relay == relay) {
		return false;
	}
	entry->relay = relay;

	return true;
}

/* The DL resource of a place is at most this many slots. The uplink data of a PT is the bulk of
 * the traffic, and the UL resource holds two exchanges of a PT (a PDU and its fast HARQ response
 * each) when it is long enough, so the DL resource keeps what the response of the last exchange
 * and the downlink data in it need.
 */
#define PLACE_DL_SLOTS_MAX 6

/* A pattern of the share that no PT has */
#define DECT_PHY_MAC_SA_NO_OWNER 0xFFU

/* In the burst mode the downlink part has this many slots, and the uplink part is the other
 * slots of a whole frame.
 */
#define PLACE_DL_SLOTS_MAX_BURST CONFIG_DECT_PHY_MAC_SAMPLE_SA_BURST_DL_SLOTS

static bool sa_burst;
static atomic_t sa_burst_stats[DECT_PHY_MAC_SA_STAT_COUNT];

bool dect_phy_mac_sa_burst_enabled(void)
{
	return sa_burst;
}

void dect_phy_mac_sa_burst_set(bool enabled)
{
	if (enabled != sa_burst) {
		memset(sa_burst_stats, 0, sizeof(sa_burst_stats));
	}
	sa_burst = enabled;
}

void dect_phy_mac_sa_burst_stat_add(enum dect_phy_mac_sa_burst_stat stat, uint32_t value)
{
	if (stat < DECT_PHY_MAC_SA_STAT_COUNT) {
		(void)atomic_add(&sa_burst_stats[stat], value);
	}
}

static uint32_t sa_burst_stat_get(enum dect_phy_mac_sa_burst_stat stat)
{
	return (uint32_t)atomic_get(&sa_burst_stats[stat]);
}

/* A part of a pattern: one UL and one DL resource together, UL first. The PT sends in the UL
 * resource and the response of the FT, with its downlink data, follows in the DL resource.
 */
static void place_make(struct dect_phy_mac_sa_place *place,
		       const struct dect_phy_mac_sa_pattern *pattern, uint8_t start_slot,
		       uint8_t slots)
{
	place->service.dl_slots = MIN(slots / 2,
				      sa_burst ? PLACE_DL_SLOTS_MAX_BURST : PLACE_DL_SLOTS_MAX);
	place->service.ul_slots = slots - place->service.dl_slots;
	place->service.period_frames = pattern->period_frames;
	place->alloc.first_frame = pattern->first_frame;
	place->alloc.ul_start_slot = start_slot;
	place->alloc.dl_start_slot = start_slot + place->service.ul_slots;
}

static bool place_cap_fit(struct dect_phy_mac_sa_place *place, uint16_t cycle_frames,
			  uint32_t *rem_total, uint32_t *rem_ul, uint32_t *rem_dl)
{
	uint32_t occ;
	uint8_t total_avail;
	uint8_t ul_avail;
	uint8_t ul;
	uint8_t dl;
	uint8_t min_ul;
	uint8_t max_tot;
	uint32_t used_ul;
	uint32_t used_dl;

	if (!place->service.period_frames || !cycle_frames) {
		return false;
	}
	occ = cycle_frames / place->service.period_frames;
	if (!occ) {
		return false;
	}
	/* In burst mode, the start guard (4 subslots, plus 3 subslots at slot 0) and 3-subslot
	 * tail before the downlink part need at least 5 slots (6 at slot 0) to carry even a
	 * 1-slot uplink PDU; skip smaller leftovers so they do not waste places or DL budget.
	 */
	min_ul = sa_burst ? (place->alloc.ul_start_slot == 0U ? 6U : 5U) : 1U;
	total_avail = place->service.ul_slots + place->service.dl_slots;
	dl = MIN(place->service.dl_slots, (uint8_t)MIN(*rem_dl / occ, (uint32_t)UINT8_MAX));
	/* Reclaim DL-capped slots back into UL inside the same pattern width. */
	ul_avail = dl < place->service.dl_slots ? total_avail - dl : place->service.ul_slots;
	ul = MIN(ul_avail, (uint8_t)MIN(*rem_ul / occ, (uint32_t)UINT8_MAX));
	max_tot = (uint8_t)MIN(*rem_total / occ, (uint32_t)UINT8_MAX);
	if (ul < min_ul || !dl || max_tot < min_ul + 1U) {
		return false;
	}
	if ((uint16_t)ul + dl > max_tot) {
		if (max_tot >= min_ul + dl) {
			ul = max_tot - dl;
		} else {
			ul = min_ul;
			dl = max_tot - min_ul;
		}
	}
	place->service.ul_slots = ul;
	place->service.dl_slots = dl;
	place->alloc.dl_start_slot = place->alloc.ul_start_slot + ul;

	used_ul = (uint32_t)ul * occ;
	used_dl = (uint32_t)dl * occ;
	*rem_ul -= used_ul;
	*rem_dl -= used_dl;
	*rem_total -= used_ul + used_dl;

	return true;
}

/* Maximum expanded sub-patterns across automatic burst PTs (matches CLUSTER_SA_RX_MAX). */
#define SA_BURST_SPLIT_MAX 18U
/* Target period ceiling when time-splitting frequent patterns among multiple burst PTs. */
#define SA_BURST_SPLIT_PERIOD_MAX 20U

/* Splits frequent patterns in time and partitions any upstream cap equally per PT so multiple
 * non-relay burst PTs (for example sibling leaves behind a relay) receive balanced UL and DL
 * capacity instead of letting one frequent pattern monopolize the DL cap or UL share.
 */
static bool share_apply_burst_equal(const struct dect_phy_mac_sa_share *share,
				    const struct dect_phy_mac_sa_cap *cap, uint8_t pts,
				    uint32_t rem_total, uint32_t rem_ul, uint32_t rem_dl,
				    struct dect_phy_mac_sa_place
					    pt_places[DECT_PHY_MAC_SA_MAX_DEVICES]
						     [DECT_PHY_MAC_SA_MAX_PLACES],
				    uint8_t pt_count[DECT_PHY_MAC_SA_MAX_DEVICES])
{
	struct dect_phy_mac_sa_pattern subs[SA_BURST_SPLIT_MAX];
	bool sub_used[SA_BURST_SPLIT_MAX] = {0};
	uint32_t pt_rem_tot[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t pt_rem_ul[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t pt_rem_dl[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t load_ul[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t load_dl[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t load_tot[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t glob_rem_tot = rem_total;
	uint32_t glob_rem_ul = rem_ul;
	uint32_t glob_rem_dl = rem_dl;
	uint8_t limit = MIN((uint8_t)(pts * DECT_PHY_MAC_SA_MAX_PLACES), SA_BURST_SPLIT_MAX);
	uint8_t sub_count = 0;

	if (!share->cycle_frames || pts < 2U) {
		return false;
	}
	for (uint8_t i = 0; i < share->count && sub_count < limit; i++) {
		uint8_t min_ul = share->pattern[i].start_slot == 0U ? 6U : 5U;

		if (share->pattern[i].slots >= min_ul + 1U) {
			subs[sub_count++] = share->pattern[i];
		}
	}

	while (true) {
		int best = -1;
		uint32_t best_slots = 0;
		uint16_t best_factor = 0;

		for (uint8_t i = 0; i < sub_count; i++) {
			uint16_t occ = subs[i].period_frames ?
				share->cycle_frames / subs[i].period_frames : 0;
			uint16_t factor = 0;

			for (uint16_t d = 2U; d <= occ; d++) {
				if (occ % d == 0U &&
				    (uint32_t)subs[i].period_frames * d <=
					    SA_BURST_SPLIT_PERIOD_MAX) {
					factor = d;
					break;
				}
			}
			if (!factor || sub_count - 1U + factor > limit) {
				continue;
			}
			uint32_t sz = (uint32_t)subs[i].slots * occ;

			if (sz > best_slots) {
				best_slots = sz;
				best = i;
				best_factor = factor;
			}
		}
		if (best < 0) {
			break;
		}
		struct dect_phy_mac_sa_pattern orig = subs[best];

		for (uint8_t i = (uint8_t)best; i + 1U < sub_count; i++) {
			subs[i] = subs[i + 1U];
		}
		sub_count--;
		for (uint16_t m = 0; m < best_factor; m++) {
			subs[sub_count++] = (struct dect_phy_mac_sa_pattern){
				.period_frames = orig.period_frames * best_factor,
				.first_frame = orig.first_frame + m * orig.period_frames,
				.start_slot = orig.start_slot,
				.slots = orig.slots,
			};
		}
	}

	if (sub_count < pts) {
		return false;
	}

	/* Sort sub-patterns descending by cycle slots, then slot width, then first frame */
	for (uint8_t i = 1; i < sub_count; i++) {
		struct dect_phy_mac_sa_pattern key = subs[i];
		uint32_t key_sz = (uint32_t)key.slots * (share->cycle_frames / key.period_frames);
		int j = (int)i - 1;

		while (j >= 0) {
			uint32_t cur_sz = (uint32_t)subs[j].slots *
					  (share->cycle_frames / subs[j].period_frames);
			bool swap = cur_sz < key_sz ||
				    (cur_sz == key_sz && subs[j].slots < key.slots) ||
				    (cur_sz == key_sz && subs[j].slots == key.slots &&
				     subs[j].first_frame > key.first_frame);

			if (!swap) {
				break;
			}
			subs[j + 1] = subs[j];
			j--;
		}
		subs[j + 1] = key;
	}

	for (uint8_t t = 0; t < pts; t++) {
		pt_count[t] = 0;
		if (cap->active) {
			pt_rem_tot[t] = rem_total / pts + (t < rem_total % pts ? 1U : 0U);
			pt_rem_ul[t] = rem_ul / pts + (t < rem_ul % pts ? 1U : 0U);
			pt_rem_dl[t] = rem_dl / pts + (t < rem_dl % pts ? 1U : 0U);
		}
	}

	for (uint8_t i = 0; i < sub_count; i++) {
		uint32_t occ = share->cycle_frames / subs[i].period_frames;
		uint8_t min_ul = subs[i].start_slot == 0U ? 6U : 5U;
		uint32_t rem_occ_all = 0;
		uint32_t rem_occ_pt;
		bool tried[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};

		for (uint8_t k = i + 1U; k < sub_count; k++) {
			rem_occ_all += share->cycle_frames / subs[k].period_frames;
		}
		rem_occ_pt = (rem_occ_all + pts - 1U) / pts;

		for (uint8_t attempt = 0; attempt < pts; attempt++) {
			uint8_t pick = DECT_PHY_MAC_SA_NO_OWNER;

			for (uint8_t t = 0; t < pts; t++) {
				if (tried[t] || pt_count[t] >= DECT_PHY_MAC_SA_MAX_PLACES) {
					continue;
				}
				if (pick == DECT_PHY_MAC_SA_NO_OWNER ||
				    load_ul[t] < load_ul[pick] ||
				    (load_ul[t] == load_ul[pick] && load_tot[t] < load_tot[pick]) ||
				    (load_ul[t] == load_ul[pick] &&
				     load_tot[t] == load_tot[pick] &&
				     pt_count[t] < pt_count[pick])) {
					pick = t;
				}
			}
			if (pick == DECT_PHY_MAC_SA_NO_OWNER) {
				break;
			}
			tried[pick] = true;

			struct dect_phy_mac_sa_place cand;

			place_make(&cand, &subs[i], subs[i].start_slot, subs[i].slots);
			if (cap->active) {
				uint32_t sub_tot = (uint32_t)subs[i].slots * occ;
				uint32_t rem_after = pt_rem_tot[pick] > sub_tot ?
						     pt_rem_tot[pick] - sub_tot : 0U;
				uint32_t fit_rem_occ = MIN(rem_occ_pt, rem_after / (min_ul + 1U));
				uint32_t dl_budget = pt_rem_dl[pick] > fit_rem_occ ?
						     pt_rem_dl[pick] - fit_rem_occ :
						     pt_rem_dl[pick];
				uint32_t try_tot = pt_rem_tot[pick];
				uint32_t try_ul = pt_rem_ul[pick];
				uint32_t try_dl = dl_budget >= occ ? dl_budget : pt_rem_dl[pick];
				uint32_t prev_dl = try_dl;

				if (!place_cap_fit(&cand, share->cycle_frames, &try_tot, &try_ul,
						   &try_dl)) {
					continue;
				}
				pt_rem_tot[pick] = try_tot;
				pt_rem_ul[pick] = try_ul;
				pt_rem_dl[pick] -= prev_dl - try_dl;
				glob_rem_tot -= (uint32_t)(cand.service.ul_slots +
							   cand.service.dl_slots) * occ;
				glob_rem_ul -= (uint32_t)cand.service.ul_slots * occ;
				glob_rem_dl -= (uint32_t)cand.service.dl_slots * occ;
			} else if (cand.service.ul_slots < min_ul) {
				continue;
			}

			sub_used[i] = true;
			pt_places[pick][pt_count[pick]++] = cand;
			load_ul[pick] += (uint32_t)cand.service.ul_slots * occ;
			load_dl[pick] += (uint32_t)cand.service.dl_slots * occ;
			load_tot[pick] += (uint32_t)(cand.service.ul_slots +
						     cand.service.dl_slots) * occ;
			break;
		}
	}

	/* Pass 2: assign any remaining sub-patterns against unused global cap, prioritizing the
	 * PT with the lowest DL load so rounding at per-PT UL boundaries does not starve a leaf
	 * of an equal DL place count.
	 */
	if (cap->active) {
		for (uint8_t i = 0; i < sub_count; i++) {
			if (sub_used[i]) {
				continue;
			}
			uint32_t occ = share->cycle_frames / subs[i].period_frames;
			bool tried[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};

			for (uint8_t attempt = 0; attempt < pts; attempt++) {
				uint8_t pick = DECT_PHY_MAC_SA_NO_OWNER;

				for (uint8_t t = 0; t < pts; t++) {
					if (tried[t] ||
					    pt_count[t] >= DECT_PHY_MAC_SA_MAX_PLACES) {
						continue;
					}
					if (pick == DECT_PHY_MAC_SA_NO_OWNER ||
					    load_dl[t] < load_dl[pick] ||
					    (load_dl[t] == load_dl[pick] &&
					     load_ul[t] < load_ul[pick]) ||
					    (load_dl[t] == load_dl[pick] &&
					     load_ul[t] == load_ul[pick] &&
					     load_tot[t] < load_tot[pick])) {
						pick = t;
					}
				}
				if (pick == DECT_PHY_MAC_SA_NO_OWNER) {
					break;
				}
				tried[pick] = true;

				struct dect_phy_mac_sa_place cand;
				uint32_t try_tot = glob_rem_tot;
				uint32_t try_ul = glob_rem_ul;
				uint32_t try_dl = glob_rem_dl;

				place_make(&cand, &subs[i], subs[i].start_slot, subs[i].slots);
				if (!place_cap_fit(&cand, share->cycle_frames, &try_tot, &try_ul,
						   &try_dl)) {
					continue;
				}
				glob_rem_tot = try_tot;
				glob_rem_ul = try_ul;
				glob_rem_dl = try_dl;
				sub_used[i] = true;
				pt_places[pick][pt_count[pick]++] = cand;
				load_ul[pick] += (uint32_t)cand.service.ul_slots * occ;
				load_dl[pick] += (uint32_t)cand.service.dl_slots * occ;
				load_tot[pick] += (uint32_t)(cand.service.ul_slots +
							     cand.service.dl_slots) * occ;
				break;
			}
		}
	}

	return true;
}

int dect_phy_mac_sa_table_share_apply(void)
{
	const struct dect_phy_mac_sa_share share = share_cache;
	const struct dect_phy_mac_sa_cap cap = sa_cap;
	/* Whole patterns: the PT of each pattern, when there are not more PTs than patterns */
	uint8_t owner[DECT_PHY_MAC_SA_MAX_PLACES] = {0};
	struct dect_phy_mac_sa_place assigned[DECT_PHY_MAC_SA_MAX_PLACES] = {0};
	struct dect_phy_mac_sa_place
		burst_places[DECT_PHY_MAC_SA_MAX_DEVICES][DECT_PHY_MAC_SA_MAX_PLACES];
	uint8_t burst_count[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	bool burst_equal = false;
	bool any_relay = false;
	uint16_t load[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint8_t owned[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
	uint32_t rem_total = cap.total_slots;
	uint32_t rem_ul = cap.ul_slots;
	uint32_t rem_dl = cap.dl_slots;
	uint8_t pts = 0;
	uint8_t index = 0;
	int changed = 0;
	bool usable = share.valid && profile_allowed;

	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		if (sa_table[i].used && sa_table[i].automatic) {
			if (sa_table[i].relay) {
				any_relay = true;
			}
			pts++;
		} else if (cap.active && sa_table[i].used && sa_table[i].allocated &&
			   share.cycle_frames) {
			for (uint8_t p = 0; p < sa_table[i].place_count; p++) {
				const struct dect_phy_mac_sa_service *svc =
					&sa_table[i].places[p].service;
				uint32_t occ = svc->period_frames ?
					share.cycle_frames / svc->period_frames : 0;
				uint32_t u = (uint32_t)svc->ul_slots * occ;
				uint32_t d = (uint32_t)svc->dl_slots * occ;

				rem_ul = rem_ul > u ? rem_ul - u : 0;
				rem_dl = rem_dl > d ? rem_dl - d : 0;
				rem_total = rem_total > u + d ? rem_total - (u + d) : 0;
			}
		}
	}
	if (usable && sa_burst && pts > 1U && !any_relay) {
		burst_equal = share_apply_burst_equal(&share, &cap, pts, rem_total, rem_ul,
						      rem_dl, burst_places, burst_count);
	}
	if (usable && !burst_equal && pts <= share.count) {
		bool relay[DECT_PHY_MAC_SA_MAX_DEVICES] = {0};
		uint32_t cycle_slots = (uint32_t)share.cycle_frames * DECT_PHY_MAC_SA_FRAME_SLOTS;
		uint8_t n = 0;

		for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
			if (sa_table[i].used && sa_table[i].automatic) {
				relay[n++] = sa_table[i].relay;
			}
		}
		memset(owner, DECT_PHY_MAC_SA_NO_OWNER, sizeof(owner));
		/* The patterns are the biggest first, each goes to the PT that has the least. A
		 * relay stops at its part of the full radio cycle and at its number of places, and
		 * a pattern that no PT can take is not given.
		 */
		for (uint8_t j = 0; j < share.count; j++) {
			struct dect_phy_mac_sa_place cand;
			uint32_t try_total = rem_total;
			uint32_t try_ul = rem_ul;
			uint32_t try_dl = rem_dl;
			uint32_t slots;
			uint8_t least = DECT_PHY_MAC_SA_NO_OWNER;

			place_make(&cand, &share.pattern[j], share.pattern[j].start_slot,
				   share.pattern[j].slots);
			if (cap.active &&
			    !place_cap_fit(&cand, share.cycle_frames, &try_total, &try_ul,
					   &try_dl)) {
				continue;
			}
			slots = (uint32_t)(cand.service.ul_slots + cand.service.dl_slots) *
				(share.cycle_frames / cand.service.period_frames);

			for (uint8_t t = 0; t < pts; t++) {
				if (relay[t] && owned[t] >= DECT_PHY_MAC_SA_RELAY_MAX_PLACES) {
					continue;
				}
				if (relay[t] && load[t] &&
				    (load[t] + slots) * 100U >
					    cycle_slots * DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT) {
					continue;
				}
				if (least == DECT_PHY_MAC_SA_NO_OWNER || load[t] < load[least]) {
					least = t;
				}
			}
			owner[j] = least;
			if (least != DECT_PHY_MAC_SA_NO_OWNER) {
				assigned[j] = cand;
				load[least] += slots;
				owned[least]++;
				if (cap.active) {
					rem_total = try_total;
					rem_ul = try_ul;
					rem_dl = try_dl;
				}
			}
		}
	}
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		struct dect_phy_mac_sa_entry *entry = &sa_table[i];
		struct dect_phy_mac_sa_place places[DECT_PHY_MAC_SA_MAX_PLACES];
		uint8_t count = 0;

		if (!entry->used || !entry->automatic) {
			continue;
		}
		if (burst_equal) {
			count = burst_count[index];
			memcpy(places, burst_places[index], count * sizeof(places[0]));
		}
		for (uint8_t j = 0; usable && !burst_equal && j < share.count; j++) {
			const struct dect_phy_mac_sa_pattern *pattern = &share.pattern[j];

			if (pts <= share.count) {
				if (owner[j] == index) {
					places[count++] = assigned[j];
				}
			} else if (index % share.count == j) {
				/* The PTs j, j + count, ... split the pattern j equally */
				uint8_t parts = (pts - j + share.count - 1) / share.count;
				uint8_t served = MIN(parts, pattern->slots / 2);
				uint8_t part = index / share.count;
				uint8_t each = pattern->slots / served;

				if (part < served) {
					struct dect_phy_mac_sa_place cand;

					place_make(&cand, pattern,
						   pattern->start_slot + part * each, each);
					if (!cap.active ||
					    place_cap_fit(&cand, share.cycle_frames, &rem_total,
							  &rem_ul, &rem_dl)) {
						places[count++] = cand;
					}
				}
			}
		}
		if (count != entry->place_count ||
		    memcmp(places, entry->places, count * sizeof(places[0]))) {
			changed++;
			memcpy(entry->places, places, count * sizeof(places[0]));
			entry->place_count = count;
		}
		entry->allocated = count > 0;
		index++;
	}

	return changed;
}

uint32_t dect_phy_mac_sa_entry_cycle_slots(const struct dect_phy_mac_sa_entry *entry)
{
	uint32_t slots = 0;

	for (uint8_t i = 0; i < entry->place_count; i++) {
		const struct dect_phy_mac_sa_service *service = &entry->places[i].service;

		slots += (uint32_t)(service->dl_slots + service->ul_slots) *
			 (last_cycle_frames / service->period_frames);
	}

	return slots;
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

void dect_phy_mac_sa_status_print(dect_phy_mac_print_fn print, const void *context)
{
	const struct dect_phy_mac_sa_share share = share_cache;
	uint32_t cycle_slots = (uint32_t)last_cycle_frames * DECT_PHY_MAC_SA_FRAME_SLOTS;
	uint32_t share_slots = 0;
	uint8_t pts = 0;
	uint8_t places = 0;

	print(context, "Scheduled access:");
	print(context, "  Profile:           %s", profile_allowed ? "throughput, allowed" :
	      "not allowed (needs the throughput profile and a running cluster)");
	print(context, "  Burst mode:        %s", sa_burst ? "on (no HARQ)" : "off");
	if (sa_cap.active) {
		print(context, "  Upstream cap:      %u slots/cycle (UL %u, DL %u)",
		      sa_cap.total_slots, sa_cap.ul_slots, sa_cap.dl_slots);
	}
	for (uint8_t j = 0; share.valid && j < share.count; j++) {
		share_slots += dect_phy_mac_sa_pattern_cycle_slots(&share, &share.pattern[j]);
	}
	if (share.valid) {
		print(context, "  Share:             %u patterns, %u of %u slots of the cycle of "
		      "%u frames (%u %%)", share.count, share_slots, cycle_slots,
		      share.cycle_frames, cycle_slots ? share_slots * 100 / cycle_slots : 0);
		for (uint8_t j = 0; j < share.count; j++) {
			const struct dect_phy_mac_sa_pattern *pattern = &share.pattern[j];

			print(context, "    Pattern %u: %u slots from slot %u, every %u frames "
			      "from the frame %u", j, pattern->slots, pattern->start_slot,
			      pattern->period_frames, pattern->first_frame);
		}
	} else {
		print(context, "  Share:             none");
	}
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		pts += sa_table[i].used ? 1 : 0;
		places += (sa_table[i].used && sa_table[i].allocated) ? 1 : 0;
	}
	print(context, "  PTs:               %u of %u in the table, %u with a place", pts,
	      DECT_PHY_MAC_SA_MAX_DEVICES, places);
	if (sa_burst) {
		print(context, "  Burst downlink, FT: %u place occurrences, %u PDUs (%u slots, "
		      "%u bytes), %u without data, %u busy, %u errors, TX completed %u, failed %u",
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_OCCURRENCES),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_PDUS),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_SLOTS),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_BYTES),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_EMPTY),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_BUSY),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_ERROR),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_TX_DONE),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_FT_DL_TX_FAILED));
		print(context, "  Burst downlink, PT: %u RX windows scheduled, completed %u, "
		      "failed %u, %u PDUs received (%u bytes)",
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_PT_DL_RX_SCHEDULED),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_PT_DL_RX_DONE),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_PT_DL_RX_FAILED),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_PT_DL_RX_PDUS),
		      sa_burst_stat_get(DECT_PHY_MAC_SA_STAT_PT_DL_RX_BYTES));
	}
	for (int i = 0; i < ARRAY_SIZE(sa_table); i++) {
		const struct dect_phy_mac_sa_entry *entry = &sa_table[i];
		uint32_t slots;

		if (!entry->used) {
			continue;
		}
		if (!entry->allocated) {
			print(context, "    Long RD ID %u (0x%08x): %s, no place, random access",
			      entry->long_rd_id, entry->long_rd_id,
			      entry->automatic ? "share" : "set");
			continue;
		}
		slots = dect_phy_mac_sa_entry_cycle_slots(entry);
		print(context, "    Long RD ID %u (0x%08x): %s, %u places, %u slots of the cycle "
		      "(%u %%), %s", entry->long_rd_id, entry->long_rd_id,
		      entry->automatic ? "share" : "set", entry->place_count, slots,
		      cycle_slots ? slots * 100 / cycle_slots : 0,
		      dect_phy_mac_sa_entry_announce_needed(entry) ? "not told to the PT yet" :
									"told to the PT");
	}
}
