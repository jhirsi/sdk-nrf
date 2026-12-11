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
#include "dect_phy_mac_sample_log.h"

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
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PTS
#define DECT_PHY_MAC_SA_MAX_DEVICES CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PTS
#else
#define DECT_PHY_MAC_SA_MAX_DEVICES 8
#endif
/* Maximum number of the places (Resource Allocation IEs) of a PT */
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PLACES
#define DECT_PHY_MAC_SA_MAX_PLACES CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PLACES
#else
#define DECT_PHY_MAC_SA_MAX_PLACES 6
#endif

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
 * frame first_frame of the cycle. The uplink resource is before the downlink resource in the
 * frame: the PT sends in the uplink resource and the response of the FT follows in the downlink
 * resource.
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

/* A place in the time of another cluster: the slots from start_slot of the frames first_frame,
 * first_frame + period_frames, ... up to the frame validity_frames of the cycle of that cluster.
 */
struct dect_phy_mac_sa_foreign_place {
	uint16_t first_frame;
	uint16_t period_frames;
	uint16_t validity_frames;
	uint8_t start_slot;
	uint8_t slot_count;
};

/* Marks the slots of the map that a place of another cluster takes, with guard_slots more slots
 * before and after it. The relay is the case: it is a PT of its parent and keeps the slots that
 * its parent gave it out of the places of its own PTs.
 * offset_ticks is the start of the first frame of the cycle of the other cluster minus the start
 * of the first frame of the cycle of the map, in any number of frames and not only a whole number
 * of them, and slot_ticks is the duration of a slot. The cycle of the other cluster is
 * foreign_cycle_frames long, and the place repeats in each of its cycles, which meet the cycle
 * of the map at all the phases that the two cycle lengths have.
 * A slot that is taken stays taken. Returns -EINVAL for a bad argument.
 */
int dect_phy_mac_sa_map_busy_foreign(struct dect_phy_mac_sa_map *map, int64_t offset_ticks,
				     uint64_t slot_ticks, uint16_t foreign_cycle_frames,
				     const struct dect_phy_mac_sa_foreign_place *place,
				     uint8_t guard_slots);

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

/* One place of a PT: the level of service and where it is. A PT has one Resource Allocation IE
 * for each of its places.
 */
struct dect_phy_mac_sa_place {
	struct dect_phy_mac_sa_service service;
	struct dect_phy_mac_sa_alloc alloc;
};

/* Table of the scheduled access PTs, by the long RD ID. The service is set first. The place is
 * allocated when the PT is associated and is released when it is removed or released.
 * An automatic PT is added when it associates and gets a part of the resources, and is removed
 * when it is released. A PT that is set with dect_phy_mac_sa_table_set() is not automatic, keeps
 * its service and has one place. The places of an automatic PT are parts of the patterns of the
 * share.
 */
struct dect_phy_mac_sa_entry {
	bool used;
	/* The PT is a relay, so it also operates in the FT mode and shares what it gets with its
	 * own PTs
	 */
	bool relay;
	/* The PT has at least one place */
	bool allocated;
	bool automatic;
	uint32_t long_rd_id;
	/* The service that was set for a PT that is not automatic */
	struct dect_phy_mac_sa_service service;
	uint8_t place_count;
	struct dect_phy_mac_sa_place places[DECT_PHY_MAC_SA_MAX_PLACES];
	/* The places that the PT was told last, for the PT to know the places and not the FT
	 * only: a hash of them.
	 */
	bool announced;
	uint32_t announced_hash;
};

/* The frames at the end of the cycle of a cluster that are not for places: the LMS of the
 * cluster two frames before its beacon and the margin of the clock follow.
 */
#define DECT_PHY_MAC_SA_CYCLE_TAIL_FRAMES 7

/* The last frame of the cycle of a cluster that its places occur in. The places are permanent
 * allocations, so they are not limited by the random access resource: a cluster with a short
 * random access validity (a relay, which keeps its own block of time short) has them up to the
 * tail of the cycle, and the FT with a long validity as before.
 */
static inline uint16_t dect_phy_mac_sa_last_frame(uint32_t cycle_frames, uint16_t ra_validity)
{
	uint16_t cycle_last = cycle_frames > DECT_PHY_MAC_SA_CYCLE_TAIL_FRAMES ?
			      cycle_frames - DECT_PHY_MAC_SA_CYCLE_TAIL_FRAMES : 0;

	return ra_validity > cycle_last ? ra_validity : cycle_last;
}

/* A relay gets at most this part of the full radio cycle, in percent of the slots of the cycle
 * (and one pattern when that is more), leaving the rest of its half-duplex radio free for its own
 * cluster and downstream children without halving capacity at every relay hop.
 */
#define DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT 40

/* A relay gets at most this many places. The association response carries the first four, and
 * remaining places follow in unicast Resource Allocation IEs.
 */
#define DECT_PHY_MAC_SA_RELAY_MAX_PLACES MIN(8, DECT_PHY_MAC_SA_MAX_PLACES)

/* Marks the PT of the table as a relay or not. The places change at the next
 * dect_phy_mac_sa_table_share_apply(). Returns true when the mark changed.
 */
bool dect_phy_mac_sa_table_relay_set(uint32_t long_rd_id, bool relay);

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
/* Reserves the places of the PTs that have one in the map, except the PT skip_long_rd_id and
 * the automatic PTs, whose places come from the share. Returns the number of the places that
 * were reserved.
 */
int dect_phy_mac_sa_table_reserve_allocated(struct dect_phy_mac_sa_map *map,
					    uint32_t skip_long_rd_id);

/* Records that the PT was told its present places, in the association response or with unicast
 * Resource Allocation IEs
 */
void dect_phy_mac_sa_table_announced_set(uint32_t long_rd_id);
/* Clears the announced flag so Resource Allocation IEs are queued again after a failed delivery */
void dect_phy_mac_sa_table_announced_clear(uint32_t long_rd_id);
/* True when the PT has places that it was not told yet, or was told other places before */
bool dect_phy_mac_sa_entry_announce_needed(const struct dect_phy_mac_sa_entry *entry);

/* A repeating pattern of the share: the slots start_slot to start_slot + slots - 1 of the frames
 * first_frame, first_frame + period_frames, ...
 */
struct dect_phy_mac_sa_pattern {
	uint16_t period_frames;
	uint16_t first_frame;
	uint8_t start_slot;
	uint8_t slots;
};

/* The patterns that the automatic PTs share, the biggest first */
struct dect_phy_mac_sa_share {
	bool valid;
	uint8_t count;
	/* Frames of the cycle that the patterns were found for */
	uint16_t cycle_frames;
	struct dect_phy_mac_sa_pattern pattern[DECT_PHY_MAC_SA_MAX_PLACES];
};

/* Slots of a cycle that the pattern has */
uint32_t dect_phy_mac_sa_pattern_cycle_slots(const struct dect_phy_mac_sa_share *share,
					     const struct dect_phy_mac_sa_pattern *pattern);

/* Finds the patterns for the share in the map, after everything else is reserved in it, and
 * reserves them in the map. The first pattern is the one with the most slots in a cycle and the
 * next ones are found in what is left, so a layout where the random access takes only some of the
 * frames gives several patterns. A candidate is a phase of a period (a divisor of the cycle, at
 * most 255) and the longest run of contiguous slots that are free in all the frames of the phase,
 * at least 2 slots. The smaller period wins a tie. The patterns after the first one must have at
 * least 2 % of the slots of the cycle, so that a leftover of a few slots does not cost an IE.
 * Returns -ENOSPC when there is none.
 */
int dect_phy_mac_sa_share_find(struct dect_phy_mac_sa_map *map,
			       struct dect_phy_mac_sa_share *share_out);
/* Sets the share that dect_phy_mac_sa_table_share_apply() uses, or NULL for no share. The
 * places of the automatic PTs follow it when dect_phy_mac_sa_table_share_apply() is called.
 */
void dect_phy_mac_sa_share_set(const struct dect_phy_mac_sa_share *share);

/* Aggregate downstream scheduled-access cap in slots per cycle for a relay (PT-FT).
 * When active is false (root FT / sink with no parent), downstream capacity is uncapped.
 */
struct dect_phy_mac_sa_cap {
	bool active;
	uint32_t total_slots;
	uint32_t ul_slots;
	uint32_t dl_slots;
};

/* Sets the aggregate downstream cap applied by dect_phy_mac_sa_table_share_apply(), or NULL to
 * clear the cap.
 */
void dect_phy_mac_sa_cap_set(const struct dect_phy_mac_sa_cap *cap);
/* Adds an automatic PT. Returns 0 when the PT is in the table, -ENOTSUP outside the throughput
 * profile and -ENOMEM when the table is full.
 */
int dect_phy_mac_sa_table_enrol(uint32_t long_rd_id);
/* Gives the automatic PTs parts of the share, in the order of the table. With as many PTs as
 * patterns or fewer, each PT gets whole patterns, the next biggest one always to the PT with
 * the least slots so far. With more PTs than patterns, a pattern is split equally between the PTs
 * of it. A part is one DL and one UL resource of at least 2 slots together. The PTs that do not
 * fit have no place. Does not use the map, so it can run in the modem callback. Returns the
 * number of the PTs whose places changed.
 */
int dect_phy_mac_sa_table_share_apply(void);

/* The burst mode of the scheduled access, off by default. A PT in it sends the data of the DLC
 * in the uplink part of its places without HARQ, PDU after PDU, and an FT in it receives that
 * part with one continuous RX, which does not receive PDUs with HARQ. The mode has to be the
 * same in the FT and in its PTs. The places that an FT makes have a shorter downlink part in
 * the burst mode, so it is set before the PTs associate.
 */
bool dect_phy_mac_sa_burst_enabled(void);
void dect_phy_mac_sa_burst_set(bool enabled);

/* Counters of the downlink of the burst mode, shown in the status of the scheduled access */
enum dect_phy_mac_sa_burst_stat {
	/* FT: places occurrences in the schedule horizon that the FT tried to fill */
	DECT_PHY_MAC_SA_STAT_FT_DL_OCCURRENCES,
	/* FT: PDUs scheduled, and their slots and payload bytes */
	DECT_PHY_MAC_SA_STAT_FT_DL_PDUS,
	DECT_PHY_MAC_SA_STAT_FT_DL_SLOTS,
	DECT_PHY_MAC_SA_STAT_FT_DL_BYTES,
	/* FT: occurrences without data to send, busy, and other errors */
	DECT_PHY_MAC_SA_STAT_FT_DL_EMPTY,
	DECT_PHY_MAC_SA_STAT_FT_DL_BUSY,
	DECT_PHY_MAC_SA_STAT_FT_DL_ERROR,
	/* FT: TX operations that the modem completed, and that failed */
	DECT_PHY_MAC_SA_STAT_FT_DL_TX_DONE,
	DECT_PHY_MAC_SA_STAT_FT_DL_TX_FAILED,
	/* PT: RX windows scheduled, completed, and failed */
	DECT_PHY_MAC_SA_STAT_PT_DL_RX_SCHEDULED,
	DECT_PHY_MAC_SA_STAT_PT_DL_RX_DONE,
	DECT_PHY_MAC_SA_STAT_PT_DL_RX_FAILED,
	/* PT: PDUs received in the burst mode, and their bytes */
	DECT_PHY_MAC_SA_STAT_PT_DL_RX_PDUS,
	DECT_PHY_MAC_SA_STAT_PT_DL_RX_BYTES,
	DECT_PHY_MAC_SA_STAT_COUNT,
};

void dect_phy_mac_sa_burst_stat_add(enum dect_phy_mac_sa_burst_stat stat, uint32_t value);

/* Slots of a cycle that the places of the PT have */
uint32_t dect_phy_mac_sa_entry_cycle_slots(const struct dect_phy_mac_sa_entry *entry);

/* Prints the scheduled access of the FT for the status: the profile, the patterns of the share,
 * and the slots of the places of each PT of the table.
 */
void dect_phy_mac_sa_status_print(dect_phy_mac_print_fn print, const void *context);

#endif /* DECT_PHY_MAC_SA_H */
