/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SA_H
#define DECT_PHY_MAC_SA_H

#include <stdbool.h>
#include <stdint.h>

#include "dect_phy_mac_pdu.h"

/* Scheduled access of an FT: the table of the PTs that have scheduled access and the allocator
 * of their resources (ETSI TS 103 636-4 V2.2.1 clause 5.4).
 *
 * The allocator works on a map of the slots of one cycle, which is the cluster beacon period in
 * frames. Everything that is already on the air is reserved in the map first (the beacon, the
 * random access resource, the parent link of a relay) and the allocator then places the
 * downlink and uplink resources of a PT in the slots that are left, so that the scheduled PTs
 * are out of the random access time. The map is in slots and the frames are numbered from the
 * start of the cycle. The sample supports mu = 1 only, which has 24 slots and 48 subslots in a
 * frame.
 */

#define DECT_PHY_MAC_SA_FRAME_SLOTS 24
#define DECT_PHY_MAC_SA_FRAME_SUBSLOTS 48
/* Frames of the longest cycle (4 seconds, the longest cluster beacon period) */
#define DECT_PHY_MAC_SA_MAP_FRAMES_MAX 400
/* Maximum number of the scheduled access PTs of an FT */
#define DECT_PHY_MAC_SA_MAX_DEVICES 8

/* Slots of the cycle that are in use, one bit per slot of a frame */
struct dect_phy_mac_sa_map {
	/* Frames of the cycle, which is the cluster beacon period */
	uint16_t frames;
	uint32_t busy[DECT_PHY_MAC_SA_MAP_FRAMES_MAX];
};

/* Level of service of a PT: the slots per period in each direction and the period in frames.
 * A direction with 0 slots is not allocated. A period is at most 255 frames, as the SFN of the IE.
 */
struct dect_phy_mac_sa_service {
	uint8_t dl_slots;
	uint8_t ul_slots;
	uint16_t period_frames;
};

/* The place of the resources of a PT. They repeat every period_frames frames, starting from the
 * frame first_frame of the cycle. The downlink resource is before the uplink resource in the
 * frame.
 */
struct dect_phy_mac_sa_alloc {
	uint16_t first_frame;
	uint8_t dl_start_slot;
	uint8_t ul_start_slot;
};

/* Clears the map for a cycle of the given frames. Returns -EINVAL for 0 or too many frames. */
int dect_phy_mac_sa_map_init(struct dect_phy_mac_sa_map *map, uint16_t frames);

/* Reserves slots of the map: slot_count slots from start_slot, in every period_frames frames
 * starting from first_frame (0 for a single frame). A period must divide the frames of the
 * cycle. Returns -EINVAL for a bad argument and -EBUSY, without any change, when a slot is
 * already reserved.
 */
int dect_phy_mac_sa_map_reserve(struct dect_phy_mac_sa_map *map, uint16_t first_frame,
				uint16_t period_frames, uint8_t start_slot, uint8_t slot_count);

/* Reserves the slots of a random access or other IE resource, given in subslots as in the
 * Resource Allocation IE and the Random Access Resource IE. A resource that starts or ends in
 * the middle of a slot takes the whole slot.
 */
int dect_phy_mac_sa_map_reserve_subslots(struct dect_phy_mac_sa_map *map, uint16_t first_frame,
					 uint16_t period_frames, uint16_t start_subslot,
					 uint16_t subslot_count);

/* Finds the first free place for the service: the first frame of the cycle that has free
 * slots, and then the first free slots in the frame, for all the repeats. Does not reserve.
 * Returns -EINVAL for a bad service, which is an empty one, a period that does not divide the
 * cycle or slots that do not fit a frame, and -ENOSPC when there is no room.
 */
int dect_phy_mac_sa_find(const struct dect_phy_mac_sa_map *map,
			 const struct dect_phy_mac_sa_service *service,
			 struct dect_phy_mac_sa_alloc *alloc_out);

/* Reserves the place that dect_phy_mac_sa_find() found */
int dect_phy_mac_sa_reserve(struct dect_phy_mac_sa_map *map,
			    const struct dect_phy_mac_sa_service *service,
			    const struct dect_phy_mac_sa_alloc *alloc);

/* Resource Allocation IE of the place: the types downlink, uplink or both by the service, the
 * resources in slots, repeated in frames with the validity permanent. first_sfn is the SFN
 * of the frame first_frame, which the IE has in the SFN field.
 */
void dect_phy_mac_sa_ie_build(const struct dect_phy_mac_sa_service *service,
			      const struct dect_phy_mac_sa_alloc *alloc, uint8_t first_sfn,
			      bool short_rd_id_present, uint16_t short_rd_id,
			      dect_phy_mac_resource_alloc_ie_t *ie_out);

/* Table of the scheduled access PTs, by the long RD ID. The service is set first. The place is
 * allocated when the PT is associated and is released when it is removed or released.
 */
struct dect_phy_mac_sa_entry {
	bool used;
	bool allocated;
	uint32_t long_rd_id;
	struct dect_phy_mac_sa_service service;
	struct dect_phy_mac_sa_alloc alloc;
};

/* Scheduled access is supported only in the throughput profile. The settings call this when
 * they are applied, with true for the throughput profile. Without it, and in the other
 * profiles, the table refuses a PT and the allocator refuses a place with -ENOTSUP, so those
 * profiles keep their timing and power behavior. Setting false releases all the places.
 */
void dect_phy_mac_sa_profile_set(bool allowed);
bool dect_phy_mac_sa_profile_allowed(void);

/* Adds a PT, or replaces the service of an existing one and drops its place. Returns -ENOTSUP
 * outside the throughput profile, -EINVAL for a bad service and -ENOMEM when the table is full.
 */
int dect_phy_mac_sa_table_set(uint32_t long_rd_id, const struct dect_phy_mac_sa_service *service);
/* Removes a PT. Returns -ENOENT for an unknown one. */
int dect_phy_mac_sa_table_del(uint32_t long_rd_id);
const struct dect_phy_mac_sa_entry *dect_phy_mac_sa_table_get(uint32_t long_rd_id);
/* True when at least one PT of the table has a place. The scans that the radio resource
 * controller does not admit are refused while this is true.
 */
bool dect_phy_mac_sa_table_allocated_any(void);
uint8_t dect_phy_mac_sa_table_count(void);
const struct dect_phy_mac_sa_entry *dect_phy_mac_sa_table_at(uint8_t index);
void dect_phy_mac_sa_table_clear(void);

/* Allocates the place of the PT of the table in the map (reserving it) or returns the place
 * that it has. Returns -ENOTSUP outside the throughput profile, -ENOENT for a PT that is not in
 * the table and -ENOSPC when the map has no room.
 */
int dect_phy_mac_sa_table_allocate(struct dect_phy_mac_sa_map *map, uint32_t long_rd_id,
				   struct dect_phy_mac_sa_alloc *alloc_out);
/* Drops the place of the PT in the table. The caller builds the map again. */
void dect_phy_mac_sa_table_release(uint32_t long_rd_id);
/* Drops the places of all the PTs, when the cluster stops */
void dect_phy_mac_sa_table_release_all(void);
/* Reserves the places of the PTs that have one in the map, except the PT skip_long_rd_id.
 * Returns the number of the places that were reserved.
 */
int dect_phy_mac_sa_table_reserve_allocated(struct dect_phy_mac_sa_map *map,
					    uint32_t skip_long_rd_id);

#endif /* DECT_PHY_MAC_SA_H */
