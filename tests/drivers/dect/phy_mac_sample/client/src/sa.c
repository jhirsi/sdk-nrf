/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/ztest.h>

#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sa.h"

/* The cycle of a 1000 ms cluster beacon period */
#define CYCLE_FRAMES 100

static struct dect_phy_mac_sa_map map;

static void sa_before(void *fixture)
{
	ARG_UNUSED(fixture);
	zassert_ok(dect_phy_mac_sa_map_init(&map, CYCLE_FRAMES));
	dect_phy_mac_sa_profile_set(true);
	dect_phy_mac_sa_table_clear();
}

/* The beacon is in the slot 0 of the first frame of the cycle */
static void reserve_beacon(void)
{
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 0, 0, 0, 1));
}

/* Random access resource from the subslot 2 (the slot 1) with 22 slots, every given frames */
static void reserve_ra(uint16_t period_frames)
{
	zassert_ok(dect_phy_mac_sa_map_reserve_subslots(&map, 0, period_frames, 2, 44));
}

ZTEST_SUITE(sa_alloc, NULL, NULL, sa_before, NULL, NULL);

ZTEST(sa_alloc, test_map_init_and_reserve_arguments)
{
	zassert_equal(dect_phy_mac_sa_map_init(&map, 0), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_init(&map, DECT_PHY_MAC_SA_MAP_FRAMES_MAX + 1), -EINVAL);

	/* Empty, outside the frame, outside the cycle and a period that does not divide it */
	zassert_equal(dect_phy_mac_sa_map_reserve(&map, 0, 0, 0, 0), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_reserve(&map, 0, 0, 23, 2), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_reserve(&map, CYCLE_FRAMES, 0, 0, 1), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_reserve(&map, 0, 3, 0, 1), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_reserve_subslots(&map, 0, 1, 40, 10), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_reserve_subslots(&map, 0, 1, 0, 0), -EINVAL);

	/* A conflict changes nothing */
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 0, 2, 4, 3));
	zassert_equal(dect_phy_mac_sa_map_reserve(&map, 0, 1, 6, 4), -EBUSY);
	zassert_equal(map.busy[1], 0);
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 1, 2, 6, 4));
}

ZTEST(sa_alloc, test_subslot_resource_takes_whole_slots)
{
	/* The subslots 3 and 4 are in the slots 1 (subslots 2, 3) and 2 (subslots 4, 5) */
	zassert_ok(dect_phy_mac_sa_map_reserve_subslots(&map, 0, 0, 3, 2));
	zassert_equal(map.busy[0], BIT(1) | BIT(2));
	/* The RA resource of 22 slots from the subslot 2 */
	zassert_ok(dect_phy_mac_sa_map_reserve_subslots(&map, 1, 0, 2, 44));
	zassert_equal(map.busy[1], 0x7fffffU & ~BIT(0));
}

ZTEST(sa_alloc, test_service_arguments)
{
	struct dect_phy_mac_sa_alloc alloc;
	struct dect_phy_mac_sa_service empty = {.period_frames = 1};
	struct dect_phy_mac_sa_service no_period = {.dl_slots = 1};
	struct dect_phy_mac_sa_service too_long = {
		.dl_slots = 20, .ul_slots = 5, .period_frames = 1,
	};
	struct dect_phy_mac_sa_service bad_period = {.dl_slots = 1, .period_frames = 3};

	zassert_equal(dect_phy_mac_sa_find(&map, &empty, &alloc), -EINVAL);
	zassert_equal(dect_phy_mac_sa_find(&map, &no_period, &alloc), -EINVAL);
	zassert_equal(dect_phy_mac_sa_find(&map, &too_long, &alloc), -EINVAL);
	zassert_equal(dect_phy_mac_sa_find(&map, &bad_period, &alloc), -EINVAL);
	zassert_equal(dect_phy_mac_sa_table_set(1, &empty), -EINVAL);
}

ZTEST(sa_alloc, test_first_fit_around_the_beacon)
{
	struct dect_phy_mac_sa_alloc alloc;
	/* Downlink 2 slots and uplink 3 slots in every frame */
	struct dect_phy_mac_sa_service service = {.dl_slots = 2, .ul_slots = 3, .period_frames = 1};

	reserve_beacon();
	zassert_ok(dect_phy_mac_sa_find(&map, &service, &alloc));
	/* The slot 0 of the first frame is the beacon: the slots 1 to 5 */
	zassert_equal(alloc.first_frame, 0);
	zassert_equal(alloc.ul_start_slot, 1);
	zassert_equal(alloc.dl_start_slot, 4);

	/* The beacon is in the frame 0, which is in every second frame of the period 2 */
	service.period_frames = 2;
	zassert_ok(dect_phy_mac_sa_find(&map, &service, &alloc));
	zassert_equal(alloc.first_frame, 0);
	zassert_equal(alloc.ul_start_slot, 1);
	/* The find does not reserve */
	zassert_equal(map.busy[0], BIT(0));
}

ZTEST(sa_alloc, test_ra_every_frame_leaves_no_room_for_two_resources)
{
	struct dect_phy_mac_sa_alloc alloc;
	struct dect_phy_mac_sa_service both = {.dl_slots = 1, .ul_slots = 1, .period_frames = 1};
	struct dect_phy_mac_sa_service dl_only = {.dl_slots = 1, .period_frames = 1};

	reserve_beacon();
	reserve_ra(1);
	/* The slots 0 and 23 are free but not next to each other */
	zassert_equal(dect_phy_mac_sa_find(&map, &both, &alloc), -ENOSPC);
	/* The slot 23 is free in every frame */
	zassert_ok(dect_phy_mac_sa_find(&map, &dl_only, &alloc));
	zassert_equal(alloc.dl_start_slot, 23);
}

ZTEST(sa_alloc, test_ra_in_every_second_frame_leaves_the_other_frames)
{
	struct dect_phy_mac_sa_alloc alloc;
	struct dect_phy_mac_sa_service service = {.dl_slots = 4, .ul_slots = 4, .period_frames = 2};

	reserve_beacon();
	reserve_ra(2);
	zassert_ok(dect_phy_mac_sa_find(&map, &service, &alloc));
	/* The frames 0, 2, 4, ... have the RA: the allocation is in the odd frames from the
	 * slot 0
	 */
	zassert_equal(alloc.first_frame, 1);
	zassert_equal(alloc.ul_start_slot, 0);
	zassert_equal(alloc.dl_start_slot, 4);

	/* All the frames of the period 1 have the RA of the frame 0 */
	service.period_frames = 1;
	zassert_equal(dect_phy_mac_sa_find(&map, &service, &alloc), -ENOSPC);
}

ZTEST(sa_alloc, test_reserved_place_is_not_given_again)
{
	struct dect_phy_mac_sa_alloc first;
	struct dect_phy_mac_sa_alloc second;
	struct dect_phy_mac_sa_service service = {
		.dl_slots = 12, .ul_slots = 6, .period_frames = 1,
	};

	zassert_ok(dect_phy_mac_sa_find(&map, &service, &first));
	zassert_ok(dect_phy_mac_sa_reserve(&map, &service, &first));
	zassert_equal(first.ul_start_slot, 0);
	zassert_equal(first.dl_start_slot, 6);
	/* Only 6 slots are left in every frame */
	zassert_equal(dect_phy_mac_sa_find(&map, &service, &second), -ENOSPC);
	service.dl_slots = 3;
	service.ul_slots = 3;
	zassert_ok(dect_phy_mac_sa_find(&map, &service, &second));
	zassert_equal(second.ul_start_slot, 18);
	zassert_equal(second.dl_start_slot, 21);
	/* Reserving the same place again is a conflict and does not leave slots reserved */
	zassert_equal(dect_phy_mac_sa_reserve(&map, &service, &first), -EBUSY);
	zassert_equal(map.busy[0], 0x3ffffU);
}

ZTEST(sa_alloc, test_downlink_reserved_slots_are_released_when_the_uplink_conflicts)
{
	struct dect_phy_mac_sa_service service = {.dl_slots = 2, .ul_slots = 2, .period_frames = 1};
	struct dect_phy_mac_sa_alloc alloc = {
		.first_frame = 0, .dl_start_slot = 0, .ul_start_slot = 2,
	};

	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 0, 0, 3, 1));
	zassert_equal(dect_phy_mac_sa_reserve(&map, &service, &alloc), -EBUSY);
	zassert_equal(map.busy[0], BIT(3));
}

ZTEST(sa_alloc, test_ie_of_the_place)
{
	struct dect_phy_mac_sa_service service = {
		.dl_slots = 2, .ul_slots = 3, .period_frames = 10,
	};
	struct dect_phy_mac_sa_alloc alloc = {
		.first_frame = 4, .dl_start_slot = 1, .ul_start_slot = 3,
	};
	dect_phy_mac_resource_alloc_ie_t ie;
	dect_phy_mac_resource_alloc_ie_t decoded;
	uint8_t bytes[16];
	uint8_t *end;

	dect_phy_mac_sa_ie_build(&service, &alloc, 0x44, true, 0x1234, &ie);
	zassert_equal(ie.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL);
	zassert_equal(ie.dl.start_subslot, 2);
	zassert_equal(ie.dl.length, 2);
	zassert_true(ie.dl.length_in_slots);
	zassert_equal(ie.ul.start_subslot, 6);
	zassert_equal(ie.ul.length, 3);
	zassert_equal(ie.repeat, DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES);
	zassert_equal(ie.repetition, 10);
	zassert_equal(ie.validity, DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT);
	end = dect_phy_mac_pdu_resource_alloc_ie_encode(&ie, false, bytes);
	zassert_not_null(end);
	zassert_true(dect_phy_mac_pdu_resource_alloc_ie_decode(bytes, end - bytes, false,
							       &decoded));
	zassert_equal(decoded.short_rd_id, 0x1234);
	zassert_equal(decoded.sfn_value, 0x44);
	zassert_equal(decoded.dl.start_subslot, 2);
	zassert_equal(decoded.ul.start_subslot, 6);

	/* One direction only, and the unicast form without the Short RD ID */
	service.dl_slots = 0;
	dect_phy_mac_sa_ie_build(&service, &alloc, 0, false, 0, &ie);
	zassert_equal(ie.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL);
	zassert_false(ie.short_rd_id_present);
	service.dl_slots = 2;
	service.ul_slots = 0;
	dect_phy_mac_sa_ie_build(&service, &alloc, 0, false, 0, &ie);
	zassert_equal(ie.alloc_type, DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL);
}

ZTEST(sa_alloc, test_table_set_delete_and_limit)
{
	struct dect_phy_mac_sa_service service = {
		.dl_slots = 1, .ul_slots = 1, .period_frames = 10,
	};
	const struct dect_phy_mac_sa_entry *entry;

	for (uint32_t id = 1; id <= DECT_PHY_MAC_SA_MAX_DEVICES; id++) {
		zassert_ok(dect_phy_mac_sa_table_set(id, &service));
	}
	zassert_equal(dect_phy_mac_sa_table_count(), DECT_PHY_MAC_SA_MAX_DEVICES);
	zassert_equal(dect_phy_mac_sa_table_set(100, &service), -ENOMEM);

	/* An existing PT gets the new service, also when the table is full */
	service.dl_slots = 3;
	zassert_ok(dect_phy_mac_sa_table_set(5, &service));
	entry = dect_phy_mac_sa_table_get(5);
	zassert_not_null(entry);
	zassert_equal(entry->service.dl_slots, 3);
	zassert_false(entry->allocated);

	zassert_ok(dect_phy_mac_sa_table_del(5));
	zassert_equal(dect_phy_mac_sa_table_del(5), -ENOENT);
	zassert_is_null(dect_phy_mac_sa_table_get(5));
	zassert_ok(dect_phy_mac_sa_table_set(100, &service));
	/* The entries in the order of the table */
	for (uint8_t i = 0; i < DECT_PHY_MAC_SA_MAX_DEVICES; i++) {
		zassert_not_null(dect_phy_mac_sa_table_at(i));
	}
	zassert_is_null(dect_phy_mac_sa_table_at(DECT_PHY_MAC_SA_MAX_DEVICES));
	dect_phy_mac_sa_table_clear();
	zassert_equal(dect_phy_mac_sa_table_count(), 0);
}

ZTEST(sa_alloc, test_allocated_any_is_true_only_with_a_place)
{
	struct dect_phy_mac_sa_service service = {.dl_slots = 1, .ul_slots = 1, .period_frames = 2};
	struct dect_phy_mac_sa_alloc alloc;

	zassert_false(dect_phy_mac_sa_table_allocated_any());
	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	/* A configured PT without a place does not use the air time */
	zassert_false(dect_phy_mac_sa_table_allocated_any());
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 1, &alloc));
	zassert_true(dect_phy_mac_sa_table_allocated_any());
	dect_phy_mac_sa_table_release(1);
	zassert_false(dect_phy_mac_sa_table_allocated_any());
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 1, &alloc));
	zassert_true(dect_phy_mac_sa_table_allocated_any());
	dect_phy_mac_sa_table_release_all();
	zassert_false(dect_phy_mac_sa_table_allocated_any());
}

ZTEST(sa_alloc, test_table_allocation_and_release)
{
	struct dect_phy_mac_sa_service service = {.dl_slots = 5, .ul_slots = 5, .period_frames = 1};
	struct dect_phy_mac_sa_alloc a1;
	struct dect_phy_mac_sa_alloc a2;
	struct dect_phy_mac_sa_alloc a3;
	struct dect_phy_mac_sa_alloc again;

	reserve_beacon();
	reserve_ra(2);
	zassert_equal(dect_phy_mac_sa_table_allocate(&map, 1, &a1), -ENOENT);
	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	zassert_ok(dect_phy_mac_sa_table_set(2, &service));
	zassert_ok(dect_phy_mac_sa_table_set(3, &service));

	/* The RA of every second frame leaves the odd frames: 24 slots, so two PTs of 10 slots
	 * fit when the period is 2
	 */
	zassert_equal(dect_phy_mac_sa_table_allocate(&map, 1, &a1), -ENOSPC,
		      "A period of one frame has the RA frames");
	service.period_frames = 2;
	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	zassert_ok(dect_phy_mac_sa_table_set(2, &service));
	zassert_ok(dect_phy_mac_sa_table_set(3, &service));
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 1, &a1));
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 2, &a2));
	zassert_equal(a1.first_frame, 1);
	zassert_equal(a1.ul_start_slot, 0);
	zassert_equal(a2.first_frame, 1);
	zassert_equal(a2.ul_start_slot, 10);
	/* The third has only 4 slots left in the odd frames */
	zassert_equal(dect_phy_mac_sa_table_allocate(&map, 3, &a3), -ENOSPC);
	/* An allocated PT gets its place again without a new reservation */
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 1, &again));
	zassert_equal(again.dl_start_slot, a1.dl_start_slot);

	/* The release only marks the table: the map is built again by the caller */
	dect_phy_mac_sa_table_release(1);
	zassert_false(dect_phy_mac_sa_table_get(1)->allocated);
}

ZTEST(sa_alloc, test_ie_in_a_mac_pdu)
{
	struct dect_phy_mac_sa_service service = {
		.dl_slots = 2, .ul_slots = 3, .period_frames = 10,
	};
	struct dect_phy_mac_sa_alloc alloc = {
		.first_frame = 4, .dl_start_slot = 1, .ul_start_slot = 3,
	};
	dect_phy_mac_resource_alloc_ie_t ie;
	dect_phy_mac_sdu_t *sdu;
	sys_dlist_t sdus;
	uint8_t bytes[32];
	uint8_t *end;

	dect_phy_mac_sa_ie_build(&service, &alloc, 0x44, true, 0x1234, &ie);
	sdu = dect_phy_mac_pdu_resource_alloc_sdu_alloc(&ie);
	zassert_not_null(sdu);
	/* Two bitmap octets, the downlink and uplink resources (2 + 2), the Short RD ID, the
	 * repetition and validity, and the SFN
	 */
	zassert_equal(sdu->mux_header.payload_length, 11);
	sys_dlist_init(&sdus);
	sys_dlist_append(&sdus, &sdu->dnode);
	/* The encoder frees the SDU */
	end = dect_phy_mac_pdu_sdus_encode(bytes, &sdus);
	zassert_equal(end - bytes, 2 + 11);
	zassert_equal(bytes[0] & 0x3f, DECT_PHY_MAC_IE_TYPE_RESOURCE_ALLOCATION_IE);
	zassert_equal(bytes[1], 11);
	zassert_true(dect_phy_mac_pdu_sdus_decode(bytes, end - bytes, &sdus));
	sdu = CONTAINER_OF(sys_dlist_get(&sdus), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE);
	zassert_equal(sdu->message.resource_alloc.short_rd_id, 0x1234);
	zassert_equal(sdu->message.resource_alloc.ul.start_subslot, 6);
	zassert_equal(sdu->message.resource_alloc.repetition, 10);
	dect_phy_mac_mem_free(sdu);

	/* An IE that the encoder rejects is not allocated */
	ie.dl.length = 0;
	zassert_is_null(dect_phy_mac_pdu_resource_alloc_sdu_alloc(&ie));
}

ZTEST(sa_alloc, test_scheduled_access_is_refused_outside_the_throughput_profile)
{
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 1, .ul_slots = 1, .period_frames = 10,
	};
	struct dect_phy_mac_sa_alloc alloc;

	zassert_true(dect_phy_mac_sa_profile_allowed());
	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 1, &alloc));
	zassert_true(dect_phy_mac_sa_table_allocated_any());

	/* Another profile releases the places, and refuses the table and the allocator */
	dect_phy_mac_sa_profile_set(false);
	zassert_false(dect_phy_mac_sa_profile_allowed());
	zassert_false(dect_phy_mac_sa_table_allocated_any());
	zassert_equal(dect_phy_mac_sa_table_set(2, &service), -ENOTSUP);
	zassert_equal(dect_phy_mac_sa_table_allocate(&map, 1, &alloc), -ENOTSUP);
	zassert_equal(dect_phy_mac_sa_table_count(), 1);

	dect_phy_mac_sa_profile_set(true);
	zassert_ok(dect_phy_mac_sa_table_allocate(&map, 1, &alloc));
}

/* The beacon frame, and the random access resource of the throughput profile every 2 frames from
 * the frame 1 with the response window of the last request in the slots 0 to 4 of the next frame
 */
static void reserve_cluster(void)
{
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 0, 0, 0, DECT_PHY_MAC_SA_FRAME_SLOTS));
	zassert_ok(dect_phy_mac_sa_map_reserve_subslots(&map, 1, 2, 2, 44));
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 2, 2, 0, 5));
}

ZTEST(sa_alloc, test_share_is_in_the_frames_that_nothing_else_uses)
{
	struct dect_phy_mac_sa_share share;

	reserve_cluster();
	zassert_ok(dect_phy_mac_sa_share_find(&map, &share));
	/* The beacon frame is in every period of 1 and 2 frames, and the random access resource
	 * in the odd frames
	 */
	zassert_true(share.valid);
	zassert_equal(share.cycle_frames, CYCLE_FRAMES);
	zassert_equal(share.pattern[0].period_frames, 4);
	zassert_equal(share.pattern[0].first_frame, 2);
	zassert_equal(share.pattern[0].start_slot, 5);
	zassert_equal(share.pattern[0].slots, 19);
	zassert_equal(dect_phy_mac_sa_pattern_cycle_slots(&share, &share.pattern[0]), 19 * 25);
}

ZTEST(sa_alloc, test_share_takes_the_frames_with_the_most_slots_in_a_cycle)
{
	struct dect_phy_mac_sa_share share;

	/* The random access resource and its response window leave 8 slots in the even frames
	 * (DECT delay 1), and the frames 95 to 99 after the random access validity are free
	 */
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 0, 0, 0, DECT_PHY_MAC_SA_FRAME_SLOTS));
	for (uint16_t frame = 1; frame < 95; frame++) {
		zassert_ok(dect_phy_mac_sa_map_reserve(&map, frame, 0, 0,
						       (frame % 2) ? 24 : 16));
	}
	zassert_ok(dect_phy_mac_sa_share_find(&map, &share));
	/* 8 slots in 25 frames are more than 24 slots in one frame */
	zassert_equal(share.pattern[0].period_frames, 4);
	zassert_equal(share.pattern[0].first_frame, 2);
	zassert_equal(share.pattern[0].start_slot, 16);
	zassert_equal(share.pattern[0].slots, 8);
}

/* The beacon frame, and a random access resource of 22 slots every 10 frames from the frame 1,
 * where its response window takes the frame and the start of the next frame
 */
static void reserve_cluster_ra_every_10(void)
{
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 0, 0, 0, DECT_PHY_MAC_SA_FRAME_SLOTS));
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 1, 10, 0, DECT_PHY_MAC_SA_FRAME_SLOTS));
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 2, 10, 0, 17));
}

ZTEST(sa_alloc, test_share_has_several_patterns_when_random_access_is_in_some_frames)
{
	struct dect_phy_mac_sa_share share;
	uint32_t slots = 0;

	reserve_cluster_ra_every_10();
	zassert_ok(dect_phy_mac_sa_share_find(&map, &share));
	zassert_true(share.count >= MIN(5, DECT_PHY_MAC_SA_MAX_PLACES));
	zassert_true(share.count <= DECT_PHY_MAC_SA_MAX_PLACES);
	/* The biggest pattern first: the frames 3, 8, 13, ... then the frames 4, 9, 14, ... */
	zassert_equal(share.pattern[0].period_frames, 5);
	zassert_equal(share.pattern[0].first_frame, 3);
	zassert_equal(share.pattern[0].start_slot, 0);
	zassert_equal(share.pattern[0].slots, 24);
	if (DECT_PHY_MAC_SA_MAX_PLACES > 1) {
		zassert_equal(share.pattern[1].period_frames, 5);
		zassert_equal(share.pattern[1].first_frame, 4);
		zassert_equal(share.pattern[1].slots, 24);
	}
	if (DECT_PHY_MAC_SA_MAX_PLACES > 2) {
		/* Then the frames 5 of every 10 */
		zassert_equal(share.pattern[2].period_frames, 10);
		zassert_equal(share.pattern[2].first_frame, 5);
	}
	for (uint8_t i = 0; i < share.count; i++) {
		slots += dect_phy_mac_sa_pattern_cycle_slots(&share, &share.pattern[i]);
	}
	/* Most of the cycle is for scheduled access, not 8 % as with the random access in
	 * every frame
	 */
	if (DECT_PHY_MAC_SA_MAX_PLACES >= 5) {
		zassert_true(slots * 100 / (CYCLE_FRAMES * DECT_PHY_MAC_SA_FRAME_SLOTS) >= 60,
			     "%u slots", slots);
	}
	/* The patterns are reserved in the map, so another search finds none of the same */
	zassert_equal(dect_phy_mac_sa_map_reserve(&map, 3, 5, 0, 24), -EBUSY);
}

ZTEST(sa_alloc, test_share_has_no_place_without_two_free_slots)
{
	struct dect_phy_mac_sa_share share;

	reserve_cluster();
	/* Nothing is left but a single slot */
	zassert_ok(dect_phy_mac_sa_map_reserve(&map, 2, 2, 5, 19));
	zassert_equal(dect_phy_mac_sa_share_find(&map, &share), -ENOSPC);
	zassert_false(share.valid);
}

ZTEST(sa_alloc, test_burst_share_prefers_wide_frames_over_narrow_frequent_slice)
{
	struct dect_phy_mac_sa_share share;

	/* Block everything except frame mod 4 == 1: slots 0..12 are busy on frames 1 and 5
	 * (leaving a 10-slot every-4-frames run at slots 13..22), while frames 9, 13, 17
	 * (every 20 frames) have all 24 slots free.
	 */
	for (uint16_t f = 0; f < map.frames; f++) {
		if ((f % 4U) != 1U) {
			zassert_ok(dect_phy_mac_sa_map_reserve(&map, f, 0, 0,
							       DECT_PHY_MAC_SA_FRAME_SLOTS));
		} else if ((f % 20U) == 1U || (f % 20U) == 5U) {
			zassert_ok(dect_phy_mac_sa_map_reserve(&map, f, 0, 0, 13));
			zassert_ok(dect_phy_mac_sa_map_reserve(&map, f, 0, 23, 1));
		}
	}

	dect_phy_mac_sa_burst_set(true);
	zassert_ok(dect_phy_mac_sa_share_find(&map, &share));
	zassert_true(share.count >= 3);
	/* Burst mode claims the three full 24-slot frames (9, 13, 17) first instead of slicing
	 * them with the narrow 10-slot every-4-frames pattern.
	 */
	for (uint8_t i = 0; i < 3; i++) {
		zassert_equal(share.pattern[i].period_frames, 20);
		zassert_equal(share.pattern[i].slots, 24);
	}
	dect_phy_mac_sa_burst_set(false);
}

/* A share of whole frames of the cycle: the frames 3 and 8 of every 10, 4 and 9 of every 10,
 * and the frame 5 of every 10, 24 slots each
 */
static void share_of_three_patterns_set(void)
{
	const struct dect_phy_mac_sa_share share = {
		.valid = true, .count = 3, .cycle_frames = CYCLE_FRAMES,
		.pattern = {
			{.period_frames = 5, .first_frame = 3, .start_slot = 0, .slots = 24},
			{.period_frames = 5, .first_frame = 4, .start_slot = 0, .slots = 24},
			{.period_frames = 10, .first_frame = 5, .start_slot = 0, .slots = 24},
		},
	};

	dect_phy_mac_sa_share_set(&share);
}

ZTEST(sa_alloc, test_first_automatic_pt_gets_all_patterns)
{
	const struct dect_phy_mac_sa_entry *entry;

	if (DECT_PHY_MAC_SA_MAX_PLACES < 3) {
		ztest_test_skip();
	}
	share_of_three_patterns_set();
	zassert_ok(dect_phy_mac_sa_table_enrol(11));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	entry = dect_phy_mac_sa_table_get(11);
	zassert_true(entry->allocated);
	zassert_true(entry->automatic);
	zassert_equal(entry->place_count, 3);
	zassert_equal(entry->places[0].service.period_frames, 5);
	zassert_equal(entry->places[0].alloc.first_frame, 3);
	/* The downlink part of a place is at most 6 slots */
	zassert_equal(entry->places[0].service.dl_slots, 6);
	zassert_equal(entry->places[0].service.ul_slots, 18);
	zassert_equal(entry->places[0].alloc.ul_start_slot, 0);
	zassert_equal(entry->places[0].alloc.dl_start_slot, 18);
	zassert_equal(entry->places[2].service.period_frames, 10);
	zassert_equal(dect_phy_mac_sa_entry_cycle_slots(entry), 24 * 20 + 24 * 20 + 24 * 10);
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 0);
}

ZTEST(sa_alloc, test_second_automatic_pt_takes_patterns_from_the_first)
{
	const struct dect_phy_mac_sa_entry *first;
	const struct dect_phy_mac_sa_entry *second;

	if (DECT_PHY_MAC_SA_MAX_PLACES < 3) {
		ztest_test_skip();
	}
	share_of_three_patterns_set();
	zassert_ok(dect_phy_mac_sa_table_enrol(11));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	zassert_ok(dect_phy_mac_sa_table_enrol(12));
	zassert_ok(dect_phy_mac_sa_table_enrol(12));
	zassert_equal(dect_phy_mac_sa_table_count(), 2);
	/* The biggest pattern to the first PT, the next one to the second PT, and the smallest
	 * to the PT that has less
	 */
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 2);
	first = dect_phy_mac_sa_table_get(11);
	second = dect_phy_mac_sa_table_get(12);
	zassert_equal(first->place_count, 2);
	zassert_equal(first->places[0].alloc.first_frame, 3);
	zassert_equal(first->places[1].service.period_frames, 10);
	zassert_equal(second->place_count, 1);
	zassert_equal(second->places[0].alloc.first_frame, 4);
	zassert_equal(dect_phy_mac_sa_entry_cycle_slots(first), 24 * 20 + 24 * 10);
	zassert_equal(dect_phy_mac_sa_entry_cycle_slots(second), 24 * 20);

	/* A released PT leaves, and the other one gets all the patterns again */
	dect_phy_mac_sa_table_release(11);
	zassert_is_null(dect_phy_mac_sa_table_get(11));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	second = dect_phy_mac_sa_table_get(12);
	zassert_equal(second->place_count, 3);
}

ZTEST(sa_alloc, test_more_pts_than_patterns_split_the_patterns)
{
	const struct dect_phy_mac_sa_entry *entry;

	if (DECT_PHY_MAC_SA_MAX_PLACES < 3 || DECT_PHY_MAC_SA_MAX_DEVICES < 4) {
		ztest_test_skip();
	}
	share_of_three_patterns_set();
	for (uint32_t id = 11; id <= 14; id++) {
		zassert_ok(dect_phy_mac_sa_table_enrol(id));
	}
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 4);
	/* The PTs 11, 12 and 13 have a pattern each, and the PT 14 halves the pattern of the
	 * PT 11
	 */
	entry = dect_phy_mac_sa_table_get(11);
	zassert_equal(entry->place_count, 1);
	zassert_equal(entry->places[0].alloc.first_frame, 3);
	zassert_equal(entry->places[0].alloc.ul_start_slot, 0);
	zassert_equal(entry->places[0].service.dl_slots +  entry->places[0].service.ul_slots, 12);
	entry = dect_phy_mac_sa_table_get(14);
	zassert_equal(entry->place_count, 1);
	zassert_equal(entry->places[0].alloc.first_frame, 3);
	zassert_equal(entry->places[0].alloc.ul_start_slot, 12);
	zassert_equal(entry->places[0].service.dl_slots +  entry->places[0].service.ul_slots, 12);
	entry = dect_phy_mac_sa_table_get(13);
	zassert_equal(entry->places[0].service.period_frames, 10);
	zassert_equal(entry->places[0].service.dl_slots + entry->places[0].service.ul_slots, 24);
}

ZTEST(sa_alloc, test_automatic_pts_that_do_not_fit_stay_in_random_access)
{
	struct dect_phy_mac_sa_share share = {
		.valid = true, .count = 1, .cycle_frames = CYCLE_FRAMES,
		.pattern = {{.period_frames = 4, .first_frame = 2, .start_slot = 5, .slots = 5}},
	};

	dect_phy_mac_sa_share_set(&share);
	for (uint32_t id = 1; id <= 3; id++) {
		zassert_ok(dect_phy_mac_sa_table_enrol(id));
	}
	/* 5 slots hold two PTs of 2 slots each: 3 slots of one PT would leave 2 for the other */
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 2);
	zassert_true(dect_phy_mac_sa_table_get(1)->allocated);
	zassert_true(dect_phy_mac_sa_table_get(2)->allocated);
	zassert_false(dect_phy_mac_sa_table_get(3)->allocated);
	zassert_equal(dect_phy_mac_sa_table_get(3)->place_count, 0);

	/* No share: no place, and a PT that was set keeps its table entry */
	dect_phy_mac_sa_share_set(NULL);
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 2);
	zassert_false(dect_phy_mac_sa_table_get(1)->allocated);
}

ZTEST(sa_alloc, test_share_is_refused_outside_the_throughput_profile)
{
	dect_phy_mac_sa_profile_set(false);
	zassert_equal(dect_phy_mac_sa_table_enrol(1), -ENOTSUP);
}

ZTEST(sa_alloc, test_set_pt_is_not_in_the_share_and_keeps_its_table_entry)
{
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 1, .ul_slots = 1, .period_frames = 4,
	};
	struct dect_phy_mac_sa_share share = {
		.valid = true, .count = 1, .cycle_frames = CYCLE_FRAMES,
		.pattern = {{.period_frames = 4, .first_frame = 2, .start_slot = 5, .slots = 19}},
	};

	dect_phy_mac_sa_share_set(&share);
	zassert_ok(dect_phy_mac_sa_table_set(1, &service));
	zassert_ok(dect_phy_mac_sa_table_enrol(2));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	zassert_false(dect_phy_mac_sa_table_get(1)->allocated);
	zassert_equal(dect_phy_mac_sa_entry_cycle_slots(dect_phy_mac_sa_table_get(2)), 19 * 25);
	dect_phy_mac_sa_table_release(1);
	zassert_not_null(dect_phy_mac_sa_table_get(1));
	/* The cluster stop drops the automatic PTs and keeps the PTs that were set */
	dect_phy_mac_sa_table_release_all();
	zassert_is_null(dect_phy_mac_sa_table_get(2));
	zassert_not_null(dect_phy_mac_sa_table_get(1));
}

ZTEST(sa_alloc, test_announce_needed_follows_the_places)
{
	struct dect_phy_mac_sa_share share = {
		.valid = true, .count = 1, .cycle_frames = CYCLE_FRAMES,
		.pattern = {{.period_frames = 4, .first_frame = 2, .start_slot = 5, .slots = 8}},
	};

	dect_phy_mac_sa_share_set(&share);
	zassert_ok(dect_phy_mac_sa_table_enrol(1));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	zassert_true(dect_phy_mac_sa_entry_announce_needed(dect_phy_mac_sa_table_get(1)));
	dect_phy_mac_sa_table_announced_set(1);
	zassert_false(dect_phy_mac_sa_entry_announce_needed(dect_phy_mac_sa_table_get(1)));
	/* Another PT halves the pattern: the places of the first PT changed */
	zassert_ok(dect_phy_mac_sa_table_enrol(2));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 2);
	zassert_true(dect_phy_mac_sa_entry_announce_needed(dect_phy_mac_sa_table_get(1)));
}

static char status_text[2048];

static void capture_status(const void *context, const char *fmt, ...)
{
	size_t used = strlen(status_text);
	va_list args;

	ARG_UNUSED(context);
	va_start(args, fmt);
	(void)vsnprintf(status_text + used, sizeof(status_text) - used - 1, fmt, args);
	va_end(args);
	strcat(status_text, "\n");
}

ZTEST(sa_alloc, test_status_shows_the_share_and_the_places_of_each_pt)
{
	struct dect_phy_mac_sa_share share = {
		.valid = true, .count = 1, .cycle_frames = CYCLE_FRAMES,
		.pattern = {{.period_frames = 4, .first_frame = 2, .start_slot = 16, .slots = 8}},
	};

	status_text[0] = '\0';
	dect_phy_mac_sa_status_print(capture_status, NULL);
	zassert_not_null(strstr(status_text, "Share:             none"));

	dect_phy_mac_sa_share_set(&share);
	zassert_ok(dect_phy_mac_sa_table_enrol(2));
	zassert_ok(dect_phy_mac_sa_table_enrol(3));
	zassert_ok(dect_phy_mac_sa_table_enrol(4));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 3);
	dect_phy_mac_sa_table_announced_set(2);
	status_text[0] = '\0';
	dect_phy_mac_sa_status_print(capture_status, NULL);
	zassert_not_null(strstr(status_text, "Share:             1 patterns, 200 of 2400 slots of "
				"the cycle of 100 frames (8 %)"));
	zassert_not_null(strstr(status_text, "Pattern 0: 8 slots from slot 16, every 4 frames from "
				"the frame 2"));
	zassert_not_null(strstr(status_text, "3 of "));
	zassert_not_null(strstr(status_text, "3 with a place"));
	zassert_not_null(strstr(status_text, "Long RD ID 2 (0x00000002): share, 1 places, 50 slots "
				"of the cycle (2 %), told to the PT"));
	zassert_not_null(strstr(status_text, "Long RD ID 3 (0x00000003): share, 1 places"));
	zassert_not_null(strstr(status_text, "not told to the PT yet"));
}

/* A slot is 100 ticks and a frame 2400 ticks in these tests */
#define SLOT_TICKS 100

static uint32_t slots_bits(uint8_t first, uint8_t count)
{
	return ((BIT(count) - 1U) << first);
}

ZTEST(sa_alloc, test_foreign_place_of_another_cycle_length)
{
	/* Own cycle of 50 frames, the cycle of the other cluster 100 frames, frames aligned */
	const struct dect_phy_mac_sa_foreign_place place = {
		.first_frame = 2, .period_frames = 4, .validity_frames = 99,
		.start_slot = 3, .slot_count = 2,
	};

	zassert_ok(dect_phy_mac_sa_map_init(&map, 50));
	zassert_ok(dect_phy_mac_sa_map_busy_foreign(&map, 0, SLOT_TICKS, 100, &place, 0));
	/* Frames 2, 6, ... and 50, 54, ... of the cycle of 100 frames are all the even frames */
	zassert_equal(map.busy[2], slots_bits(3, 2));
	zassert_equal(map.busy[4], slots_bits(3, 2));
	zassert_equal(map.busy[0], slots_bits(3, 2));
	zassert_equal(map.busy[48], slots_bits(3, 2));
	zassert_equal(map.busy[1], 0U);
	zassert_equal(map.busy[3], 0U);
	zassert_equal(map.busy[49], 0U);
}

ZTEST(sa_alloc, test_foreign_place_offset_and_guard)
{
	const struct dect_phy_mac_sa_foreign_place place = {
		.first_frame = 1, .period_frames = 100, .validity_frames = 99,
		.start_slot = 20, .slot_count = 4,
	};

	/* The slots 20 to 23 of the frame 1, and half a slot later the slot 0 of the frame 2 too */
	zassert_ok(dect_phy_mac_sa_map_busy_foreign(&map, 50, SLOT_TICKS, 100, &place, 0));
	zassert_equal(map.busy[0], 0U);
	zassert_equal(map.busy[1], slots_bits(20, 4));
	zassert_equal(map.busy[2], slots_bits(0, 1));
	zassert_equal(map.busy[3], 0U);
	/* A guard of a slot takes the slot before it and the slot after it */
	zassert_ok(dect_phy_mac_sa_map_init(&map, 100));
	zassert_ok(dect_phy_mac_sa_map_busy_foreign(&map, 0, SLOT_TICKS, 100, &place, 1));
	zassert_equal(map.busy[0], 0U);
	zassert_equal(map.busy[1], slots_bits(19, 5));
	zassert_equal(map.busy[2], slots_bits(0, 1));
	zassert_equal(map.busy[3], 0U);
}

ZTEST(sa_alloc, test_foreign_place_wraps_frames_and_cycle)
{
	const struct dect_phy_mac_sa_foreign_place place = {
		.first_frame = 0, .period_frames = 100, .validity_frames = 99,
		.start_slot = 22, .slot_count = 2,
	};

	/* A start one slot later takes the slot 23 of the frame 0 and the slot 0 of the next */
	zassert_ok(dect_phy_mac_sa_map_busy_foreign(&map, SLOT_TICKS, SLOT_TICKS, 100, &place, 0));
	zassert_equal(map.busy[0], slots_bits(23, 1));
	zassert_equal(map.busy[1], slots_bits(0, 1));
	/* A negative offset of a frame and a half puts the place before the start of the cycle,
	 * and it wraps to the end of the cycle: the slots 10 and 11 of the last frame
	 */
	zassert_ok(dect_phy_mac_sa_map_init(&map, 100));
	zassert_ok(dect_phy_mac_sa_map_busy_foreign(&map, -3600, SLOT_TICKS, 100, &place, 0));
	zassert_equal(map.busy[99], slots_bits(10, 2));
	zassert_equal(map.busy[0], 0U);
}

ZTEST(sa_alloc, test_foreign_place_arguments)
{
	const struct dect_phy_mac_sa_foreign_place place = {
		.first_frame = 0, .period_frames = 4, .validity_frames = 99,
		.start_slot = 0, .slot_count = 2,
	};
	struct dect_phy_mac_sa_foreign_place bad = place;

	zassert_equal(dect_phy_mac_sa_map_busy_foreign(&map, 0, 0, 100, &place, 0), -EINVAL);
	zassert_equal(dect_phy_mac_sa_map_busy_foreign(&map, 0, SLOT_TICKS, 0, &place, 0), -EINVAL);
	bad.period_frames = 0;
	zassert_equal(dect_phy_mac_sa_map_busy_foreign(&map, 0, SLOT_TICKS, 100, &bad, 0), -EINVAL);
	bad = place;
	bad.start_slot = 23;
	zassert_equal(dect_phy_mac_sa_map_busy_foreign(&map, 0, SLOT_TICKS, 100, &bad, 0), -EINVAL);
}

ZTEST(sa_alloc, test_relay_gets_a_part_of_the_share_only)
{
	struct dect_phy_mac_sa_share share;
	const struct dect_phy_mac_sa_entry *relay;

	reserve_cluster_ra_every_10();
	zassert_ok(dect_phy_mac_sa_share_find(&map, &share));
	zassert_true(share.count >= 2);
	dect_phy_mac_sa_share_set(&share);
	zassert_ok(dect_phy_mac_sa_table_enrol(2));
	/* A PT that is not a relay gets all the patterns */
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	relay = dect_phy_mac_sa_table_get(2);
	zassert_equal(relay->place_count, share.count);
	/* A relay gets a part of them, at least one pattern, and its places are the patterns that
	 * come first
	 */
	zassert_true(dect_phy_mac_sa_table_relay_set(2, true));
	zassert_false(dect_phy_mac_sa_table_relay_set(2, true));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);
	relay = dect_phy_mac_sa_table_get(2);
	zassert_true(relay->place_count >= 1);
	zassert_true(relay->place_count < share.count);
	zassert_true(relay->place_count <= DECT_PHY_MAC_SA_RELAY_MAX_PLACES);
	zassert_equal(relay->places[0].alloc.first_frame, share.pattern[0].first_frame);
	zassert_true(dect_phy_mac_sa_entry_cycle_slots(relay) * 100U <=
		     (uint32_t)CYCLE_FRAMES * DECT_PHY_MAC_SA_FRAME_SLOTS *
				     DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT +
			     100U * dect_phy_mac_sa_pattern_cycle_slots(&share, &share.pattern[0]));
	/* A PT that is not a relay takes the patterns that the relay does not */
	zassert_ok(dect_phy_mac_sa_table_enrol(3));
	zassert_equal(dect_phy_mac_sa_table_share_apply() >= 1, true);
	zassert_equal(dect_phy_mac_sa_table_get(3)->place_count,
		      share.count - dect_phy_mac_sa_table_get(2)->place_count);
	zassert_false(dect_phy_mac_sa_table_relay_set(99, true));
}

ZTEST(sa_alloc, test_relay_behind_relay_avoids_geometric_halving)
{
	/* Parent relay has 6 period-20 patterns (715 slots = 30% of 2400-slot cycle) and
	 * upstream cap of 925 slots (UL 775, DL 150). A child relay must receive all 6 patterns
	 * without halving to ~355 slots or truncating at 4 places.
	 */
	const struct dect_phy_mac_sa_share share = {
		.valid = true,
		.cycle_frames = CYCLE_FRAMES,
		.count = 6,
		.pattern = {
			{.first_frame = 8, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 9, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 12, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 13, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 16, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 17, .period_frames = 20, .start_slot = 0, .slots = 23},
		},
	};
	const struct dect_phy_mac_sa_cap cap = {
		.active = true,
		.total_slots = 925,
		.ul_slots = 775,
		.dl_slots = 150,
	};
	const struct dect_phy_mac_sa_entry *child_relay;

	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_sa_share_set(&share);
	dect_phy_mac_sa_cap_set(&cap);
	zassert_ok(dect_phy_mac_sa_table_enrol(20));
	zassert_true(dect_phy_mac_sa_table_relay_set(20, true));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 1);

	child_relay = dect_phy_mac_sa_table_get(20);
	zassert_not_null(child_relay);
	zassert_equal(child_relay->place_count, 6U);
	zassert_equal(dect_phy_mac_sa_entry_cycle_slots(child_relay), 715U);

	dect_phy_mac_sa_cap_set(NULL);
	dect_phy_mac_sa_burst_set(false);
}

ZTEST(sa_alloc, test_burst_two_leaves_divide_capacity_equally)
{
	/* Relay share with a dominant period-4 pattern (250 slots, 75 DL at 3 DL/occ) plus
	 * wider period-20 patterns and a tight 120-slot DL cap: both leaves must receive balanced
	 * UL and DL capacity instead of one leaf monopolizing the period-4 pattern and starving
	 * remaining patterns.
	 */
	const struct dect_phy_mac_sa_share share = {
		.valid = true,
		.cycle_frames = CYCLE_FRAMES,
		.count = 6,
		.pattern = {
			{.first_frame = 1, .period_frames = 4, .start_slot = 10, .slots = 10},
			{.first_frame = 2, .period_frames = 20, .start_slot = 0, .slots = 22},
			{.first_frame = 10, .period_frames = 20, .start_slot = 0, .slots = 22},
			{.first_frame = 6, .period_frames = 20, .start_slot = 5, .slots = 17},
			{.first_frame = 14, .period_frames = 20, .start_slot = 0, .slots = 17},
			{.first_frame = 9, .period_frames = 10, .start_slot = 2, .slots = 8},
		},
	};
	const struct dect_phy_mac_sa_cap cap = {
		.active = true,
		.total_slots = 840,
		.ul_slots = 720,
		.dl_slots = 120,
	};
	const struct dect_phy_mac_sa_entry *leaf1;
	const struct dect_phy_mac_sa_entry *leaf2;
	uint32_t ul1 = 0;
	uint32_t ul2 = 0;
	uint32_t dl1 = 0;
	uint32_t dl2 = 0;
	uint8_t max_ul1 = 0;
	uint8_t max_ul2 = 0;

	if (DECT_PHY_MAC_SA_MAX_PLACES < 6) {
		ztest_test_skip();
	}
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_sa_share_set(&share);
	dect_phy_mac_sa_cap_set(&cap);
	zassert_ok(dect_phy_mac_sa_table_enrol(31));
	zassert_ok(dect_phy_mac_sa_table_enrol(32));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 2);

	leaf1 = dect_phy_mac_sa_table_get(31);
	leaf2 = dect_phy_mac_sa_table_get(32);
	zassert_not_null(leaf1);
	zassert_not_null(leaf2);

	for (uint8_t p = 0; p < leaf1->place_count; p++) {
		uint32_t occ = CYCLE_FRAMES / leaf1->places[p].service.period_frames;

		ul1 += (uint32_t)leaf1->places[p].service.ul_slots * occ;
		dl1 += (uint32_t)leaf1->places[p].service.dl_slots * occ;
		max_ul1 = MAX(max_ul1, leaf1->places[p].service.ul_slots);
	}
	for (uint8_t p = 0; p < leaf2->place_count; p++) {
		uint32_t occ = CYCLE_FRAMES / leaf2->places[p].service.period_frames;

		ul2 += (uint32_t)leaf2->places[p].service.ul_slots * occ;
		dl2 += (uint32_t)leaf2->places[p].service.dl_slots * occ;
		max_ul2 = MAX(max_ul2, leaf2->places[p].service.ul_slots);
	}

	/* Aggregate stays within cap and uses the full 720-slot share */
	zassert_equal(ul1 + dl1 + ul2 + dl2, 720U);
	zassert_true(ul1 + ul2 <= cap.ul_slots);
	zassert_true(dl1 + dl2 <= cap.dl_slots);
	/* Both leaves get near-equal UL (>=280 each) and DL (>=50 each) plus wide 19-slot UL */
	zassert_true(ul1 >= 280U && ul2 >= 280U, "ul1=%u ul2=%u", ul1, ul2);
	zassert_true(dl1 >= 50U && dl2 >= 50U, "dl1=%u dl2=%u", dl1, dl2);
	zassert_equal(max_ul1, 19U);
	zassert_equal(max_ul2, 19U);

	dect_phy_mac_sa_cap_set(NULL);
	dect_phy_mac_sa_burst_set(false);
}

ZTEST(sa_alloc, test_burst_two_leaves_reclaim_global_ul_remainder_for_equal_dl)
{
	/* Exact relay2 665/515/150 cap pattern set: leaf1 misses a 4th place by 3 UL slots
	 * under strict floor(515/2)=257 per-PT UL partitioning, while 30 UL and 45 DL slots
	 * remain unused globally. Pass 2 must balance DL equally (60 vs 60, 4 places each).
	 */
	const struct dect_phy_mac_sa_share share = {
		.valid = true,
		.cycle_frames = CYCLE_FRAMES,
		.count = 6,
		.pattern = {
			{.first_frame = 2, .period_frames = 10, .start_slot = 1, .slots = 21},
			{.first_frame = 10, .period_frames = 20, .start_slot = 0, .slots = 24},
			{.first_frame = 6, .period_frames = 20, .start_slot = 0, .slots = 22},
			{.first_frame = 9, .period_frames = 10, .start_slot = 0, .slots = 10},
			{.first_frame = 11, .period_frames = 20, .start_slot = 0, .slots = 10},
			{.first_frame = 13, .period_frames = 20, .start_slot = 0, .slots = 10},
		},
	};
	const struct dect_phy_mac_sa_cap cap = {
		.active = true,
		.total_slots = 665,
		.ul_slots = 515,
		.dl_slots = 150,
	};
	const struct dect_phy_mac_sa_entry *leaf1;
	const struct dect_phy_mac_sa_entry *leaf2;
	uint32_t ul1 = 0;
	uint32_t ul2 = 0;
	uint32_t dl1 = 0;
	uint32_t dl2 = 0;

	if (DECT_PHY_MAC_SA_MAX_PLACES < 6) {
		ztest_test_skip();
	}
	dect_phy_mac_sa_burst_set(true);
	dect_phy_mac_sa_share_set(&share);
	dect_phy_mac_sa_cap_set(&cap);
	zassert_ok(dect_phy_mac_sa_table_enrol(41));
	zassert_ok(dect_phy_mac_sa_table_enrol(42));
	zassert_equal(dect_phy_mac_sa_table_share_apply(), 2);

	leaf1 = dect_phy_mac_sa_table_get(41);
	leaf2 = dect_phy_mac_sa_table_get(42);
	zassert_not_null(leaf1);
	zassert_not_null(leaf2);

	for (uint8_t p = 0; p < leaf1->place_count; p++) {
		uint32_t occ = CYCLE_FRAMES / leaf1->places[p].service.period_frames;

		ul1 += (uint32_t)leaf1->places[p].service.ul_slots * occ;
		dl1 += (uint32_t)leaf1->places[p].service.dl_slots * occ;
	}
	for (uint8_t p = 0; p < leaf2->place_count; p++) {
		uint32_t occ = CYCLE_FRAMES / leaf2->places[p].service.period_frames;

		ul2 += (uint32_t)leaf2->places[p].service.ul_slots * occ;
		dl2 += (uint32_t)leaf2->places[p].service.dl_slots * occ;
	}

	zassert_equal(leaf1->place_count, 4U);
	zassert_equal(leaf2->place_count, 4U);
	zassert_equal(dl1, 60U);
	zassert_equal(dl2, 60U);
	zassert_equal(ul1 + ul2, 515U);
	zassert_true(ul1 >= 250U && ul2 >= 250U, "ul1=%u ul2=%u", ul1, ul2);

	dect_phy_mac_sa_cap_set(NULL);
	dect_phy_mac_sa_burst_set(false);
}
