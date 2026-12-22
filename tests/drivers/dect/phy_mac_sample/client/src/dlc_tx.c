/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>

#include "dect_phy_mac_dlc.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_sa.h"

static void discard(sys_dlist_t *list)
{
	sys_dnode_t *node;

	while ((node = sys_dlist_get(list))) {
		dect_phy_mac_mem_free(CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode));
	}
}

static void roundtrip(uint8_t type, uint16_t budget)
{
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	uint8_t input[DECT_PHY_MAC_DLC_MAX_SDU_LEN];
	uint8_t output[sizeof(input)];
	uint16_t offset = 0;
	uint16_t sequence = 0;
	unsigned int segments = 0;

	for (int i = 0; i < sizeof(input); i++) {
		input[i] = i;
	}
	dect_phy_mac_dlc_tx_queue_init(&queue);
	if (type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION) {
		zassert_ok(dect_phy_mac_dlc_tx_queue_add_extension(&queue, input, sizeof(input)));
	} else if (type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING) {
		zassert_ok(dect_phy_mac_dlc_tx_queue_add_routed(&queue, input, sizeof(input)));
	} else {
		zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)));
	}
	while (dect_phy_mac_dlc_tx_queue_sdu_count(&queue)) {
		sys_dlist_t list = SYS_DLIST_STATIC_INIT(&list);
		sys_dlist_t decoded = SYS_DLIST_STATIC_INIT(&decoded);
		uint8_t wire[DECT_DATA_MAX_LEN + 8];
		int length = dect_phy_mac_dlc_tx_fragment(&queue,
			DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1, budget, &list);

		zassert_between_inclusive(length, 1, budget);
		zassert_equal(dect_phy_mac_pdu_sdus_encode(wire, &list) - wire, length);
		zassert_true(dect_phy_mac_pdu_sdus_decode(wire, length, &decoded));
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_peek_head(&decoded), dect_phy_mac_sdu_t, dnode);
		dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;

		zassert_equal(data->dlc_ie_type, type);
		zassert_equal(data->seq_nbr, sequence);
		zassert_equal(data->seg_offset, offset);
		zassert_equal(data->seg_info, offset == 0 ? DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT :
			offset + data->data_length == sizeof(input) ?
			DECT_PHY_MAC_DLC_SI_LAST_SEGMENT : DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT);
		zassert_true(offset + data->data_length <= sizeof(output));
		memcpy(output + offset, data->data, data->data_length);
		offset += data->data_length;
		zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), sizeof(input) - offset);
		discard(&decoded);
		segments++;
		zassert_true(segments < sizeof(input));
	}
	zassert_equal(offset, sizeof(input));
	zassert_mem_equal(input, output, sizeof(input));
	zassert_true(segments > 1);
}

ZTEST(dlc_tx, test_plain_roundtrip)
{
	roundtrip(DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING, 64);
}

ZTEST(dlc_tx, test_routed_roundtrip)
{
	roundtrip(DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING, 64);
}

ZTEST(dlc_tx, test_long_mux_roundtrip)
{
	roundtrip(DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING, 512);
}

ZTEST(dlc_tx, test_extension_roundtrip)
{
	roundtrip(DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION, 64);
	roundtrip(DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION, 512);
}

ZTEST(dlc_tx, test_small_occasion_does_not_discard_head)
{
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	static const uint8_t input[] = "queued";
	sys_dlist_t list = SYS_DLIST_STATIC_INIT(&list);

	dect_phy_mac_dlc_tx_queue_init(&queue);
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)));
	zassert_equal(dect_phy_mac_dlc_tx_occasion(&queue, 1, 4, &list), 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), 1);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), sizeof(input));
	zassert_true(sys_dlist_is_empty(&list));
	zassert_true(dect_phy_mac_dlc_tx_occasion(&queue, 1, 32, &list) > 0);
	dect_phy_mac_sdu_t *sdu =
		CONTAINER_OF(sys_dlist_peek_head(&list), dect_phy_mac_sdu_t, dnode);

	zassert_equal(sdu->message.data_sdu.dlc_ie_type,
		      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
	zassert_equal(sdu->message.data_sdu.seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
	zassert_mem_equal(sdu->message.data_sdu.data, input, sizeof(input));
	discard(&list);
}

ZTEST(dlc_tx, test_limits_and_flush)
{
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	static const uint8_t input[DECT_PHY_MAC_DLC_MAX_SDU_LEN + 1];
	int count = 0;

	dect_phy_mac_dlc_tx_queue_init(&queue);
	zassert_equal(dect_phy_mac_dlc_tx_queue_add(&queue, NULL, 1), -EINVAL);
	zassert_equal(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)), -EINVAL);
	while (dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input) - 1) == 0) {
		count++;
		zassert_true(count <= CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS);
	}
	zassert_equal(count, CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES /
			    DECT_PHY_MAC_DLC_MAX_SDU_LEN);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), count);
	struct dect_phy_mac_dlc_tx_queue_stats stats;

	dect_phy_mac_dlc_tx_queue_stats_get(&queue, &stats);
	zassert_equal(stats.high_water_sdu_count, count);
	zassert_equal(stats.high_water_byte_count, count * DECT_PHY_MAC_DLC_MAX_SDU_LEN);
	dect_phy_mac_dlc_tx_queue_flush(&queue);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), 0);
	dect_phy_mac_dlc_tx_queue_stats_get(&queue, &stats);
	zassert_equal(stats.high_water_sdu_count, count);
	zassert_equal(stats.high_water_byte_count, count * DECT_PHY_MAC_DLC_MAX_SDU_LEN);
}

static void check_full_queue_with_exhausted_heap(uint16_t len, unsigned int count)
{
	static const uint8_t input[DECT_PHY_MAC_DLC_MAX_SDU_LEN];
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	sys_slist_t blocks = SYS_SLIST_STATIC_INIT(&blocks);
	struct dect_phy_mac_mem_stats before, after;
	sys_snode_t *block;

	dect_phy_mac_dlc_tx_queue_init(&queue);
	for (unsigned int i = 0; i < count; i++) {
		zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, len));
	}

	while ((block = dect_phy_mac_mem_alloc(len)) != NULL) {
		sys_slist_append(&blocks, block);
	}
	dect_phy_mac_mem_stats_get(&before);
	int ret = dect_phy_mac_dlc_tx_queue_add(&queue, input, len);

	dect_phy_mac_mem_stats_get(&after);
	while ((block = sys_slist_get(&blocks)) != NULL) {
		dect_phy_mac_mem_free(block);
	}

	zassert_equal(ret, -ENOBUFS);
	zassert_equal(after.alloc_failures, before.alloc_failures);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), count);
	dect_phy_mac_dlc_tx_queue_flush(&queue);
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, len));
	dect_phy_mac_dlc_tx_queue_flush(&queue);
}

ZTEST(dlc_tx, test_sdu_limit_rejects_before_allocating)
{
	check_full_queue_with_exhausted_heap(64, CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_SDUS);
}

ZTEST(dlc_tx, test_byte_limit_rejects_before_allocating)
{
	check_full_queue_with_exhausted_heap(DECT_PHY_MAC_DLC_MAX_SDU_LEN,
		CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES / DECT_PHY_MAC_DLC_MAX_SDU_LEN);
}

ZTEST(dlc_tx, test_five_mtu_packets_fit_with_each_routing_header)
{
	static const uint16_t lengths[] = {1500, 1506, 1513};
	static const uint8_t input[1513];
	struct dect_phy_mac_dlc_tx_queue queue = {0};

	dect_phy_mac_dlc_tx_queue_init(&queue);
	for (int i = 0; i < ARRAY_SIZE(lengths); i++) {
		for (int j = 0; j < 5; j++) {
			zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, lengths[i]));
		}
		zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), 5 * lengths[i]);
		zassert_equal(dect_phy_mac_dlc_tx_queue_add(&queue, input, lengths[i]), -ENOBUFS);
		dect_phy_mac_dlc_tx_queue_flush(&queue);
	}
}

ZTEST(dlc_tx, test_client_mux_overhead_is_accounted_at_exact_capacity)
{
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	static const uint8_t input[13];
	sys_dlist_t list = SYS_DLIST_STATIC_INIT(&list);
	uint8_t wire[18];

	dect_phy_mac_dlc_tx_queue_init(&queue);
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)));
	zassert_equal(dect_phy_mac_dlc_tx_fragment(&queue, 1, sizeof(wire), &list), sizeof(wire));
	dect_phy_mac_sdu_t *sdu =
		CONTAINER_OF(sys_dlist_peek_head(&list), dect_phy_mac_sdu_t, dnode);

	zassert_equal(sdu->message.data_sdu.dlc_ie_type,
		      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
	zassert_equal(sdu->message.data_sdu.seg_info, DECT_PHY_MAC_DLC_SI_COMPLETE);
	zassert_equal(sdu->message.data_sdu.seq_nbr, 0);
	zassert_equal(sdu->message.data_sdu.data_length, sizeof(input));
	zassert_equal(dect_phy_mac_pdu_sdus_encode(wire, &list) - wire, sizeof(wire));
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)));
	zassert_equal(dect_phy_mac_dlc_tx_fragment(&queue, 1, sizeof(wire) - 1, &list),
		      sizeof(wire) - 1);
	sdu = CONTAINER_OF(sys_dlist_peek_head(&list), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message.data_sdu.dlc_ie_type,
		      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
	zassert_equal(sdu->message.data_sdu.seg_info, DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT);
	zassert_equal(sdu->message.data_sdu.data_length, 12);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), 1);
	zassert_equal(dect_phy_mac_pdu_sdus_encode(wire, &list) - wire, sizeof(wire) - 1);
	zassert_equal(dect_phy_mac_dlc_tx_fragment(&queue, 1, sizeof(wire) - 1, &list), 8);
	sdu = CONTAINER_OF(sys_dlist_peek_head(&list), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message.data_sdu.seg_info, DECT_PHY_MAC_DLC_SI_LAST_SEGMENT);
	zassert_equal(sdu->message.data_sdu.seq_nbr, 1);
	zassert_equal(sdu->message.data_sdu.seg_offset, 12);
	zassert_equal(sdu->message.data_sdu.data_length, 1);
	zassert_equal(dect_phy_mac_pdu_sdus_encode(wire, &list) - wire, 8);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), 0);
}

ZTEST(dlc_tx, test_fragmented_head_keeps_fifo_and_sequence_wraps_at_ten_bits)
{
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	static const uint8_t input[32] = {0x42};
	uint16_t sequence = DECT_PHY_MAC_DLC_SEQUENCE_MASK;
	uint16_t offset = 0;
	unsigned int completed = 0;

	dect_phy_mac_dlc_tx_queue_init(&queue);
	queue.next_sequence = sequence;
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)));
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, input, sizeof(input)));
	while (dect_phy_mac_dlc_tx_queue_sdu_count(&queue)) {
		sys_dlist_t list = SYS_DLIST_STATIC_INIT(&list);

		zassert_true(dect_phy_mac_dlc_tx_fragment(&queue, 1, 16, &list) > 0);
		dect_phy_mac_sdu_t *sdu =
			CONTAINER_OF(sys_dlist_peek_head(&list), dect_phy_mac_sdu_t, dnode);
		dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;

		zassert_equal(data->seq_nbr, sequence);
		zassert_equal(data->seg_offset, offset);
		offset += data->data_length;
		zassert_true(offset <= sizeof(input));
		if (data->seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT) {
			zassert_equal(offset, sizeof(input));
			offset = 0;
			sequence = (sequence + 1) & DECT_PHY_MAC_DLC_SEQUENCE_MASK;
			completed++;
		}
		discard(&list);
	}
	zassert_equal(completed, 2);
	zassert_equal(sequence, 1);
}

ZTEST_SUITE(dlc_tx, NULL, NULL, NULL, NULL, NULL);

ZTEST(dlc_tx, test_resource_allocation_ie_is_a_mac_ie_in_the_order_of_the_queue)
{
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 4, .ul_slots = 3, .period_frames = 4,
	};
	const struct dect_phy_mac_sa_alloc alloc = {
		.first_frame = 2, .dl_start_slot = 5, .ul_start_slot = 9,
	};
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	dect_phy_mac_resource_alloc_ie_t ie;
	sys_dlist_t list;
	dect_phy_mac_sdu_t *sdu;
	const uint8_t data[] = {1, 2, 3};

	dect_phy_mac_sa_ie_build(&service, &alloc, 2, false, 0, &ie);
	dect_phy_mac_dlc_tx_queue_init(&queue);
	sys_dlist_init(&list);
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, data, sizeof(data)));
	zassert_ok(dect_phy_mac_dlc_tx_queue_add_resource_alloc(&queue, &ie));
	zassert_ok(dect_phy_mac_dlc_tx_queue_add(&queue, data, sizeof(data)));
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), 3);

	zassert_true(dect_phy_mac_dlc_tx_occasion(
			     &queue, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1, 100, &list) > 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), 0);

	sdu = CONTAINER_OF(sys_dlist_get(&list), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU);
	zassert_equal(sdu->message.data_sdu.seq_nbr, 0);
	dect_phy_mac_mem_free(sdu);
	sdu = CONTAINER_OF(sys_dlist_get(&list), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE);
	zassert_equal(sdu->message.resource_alloc.repetition, 4);
	zassert_equal(sdu->message.resource_alloc.dl.length, 4);
	zassert_equal(sdu->message.resource_alloc.ul.start_subslot, 18);
	dect_phy_mac_mem_free(sdu);
	/* The IE did not take a DLC sequence number */
	sdu = CONTAINER_OF(sys_dlist_get(&list), dect_phy_mac_sdu_t, dnode);
	zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU);
	zassert_equal(sdu->message.data_sdu.seq_nbr, 1);
	dect_phy_mac_mem_free(sdu);
	zassert_true(sys_dlist_is_empty(&list));
}

ZTEST(dlc_tx, test_resource_allocation_ie_waits_for_a_larger_occasion)
{
	const struct dect_phy_mac_sa_service service = {
		.dl_slots = 4, .ul_slots = 3, .period_frames = 4,
	};
	const struct dect_phy_mac_sa_alloc alloc = {
		.first_frame = 2, .dl_start_slot = 5, .ul_start_slot = 9,
	};
	struct dect_phy_mac_dlc_tx_queue queue = {0};
	dect_phy_mac_resource_alloc_ie_t ie;
	sys_dlist_t list;

	dect_phy_mac_sa_ie_build(&service, &alloc, 2, false, 0, &ie);
	dect_phy_mac_dlc_tx_queue_init(&queue);
	sys_dlist_init(&list);
	zassert_ok(dect_phy_mac_dlc_tx_queue_add_resource_alloc(&queue, &ie));
	zassert_equal(dect_phy_mac_dlc_tx_occasion(
			      &queue, DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1, 4, &list), 0);
	zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&queue), 1);
	zassert_true(sys_dlist_is_empty(&list));
	dect_phy_mac_dlc_tx_queue_flush(&queue);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&queue), 0);
}
