/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>

#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_dlc_rx.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_route.h"

DECLARE_FAKE_VALUE_FUNC(int, dect_phy_mac_client_parent_ids_get, uint32_t *);
DECLARE_FAKE_VALUE_FUNC(bool, dect_phy_mac_client_parent_matches, uint32_t, uint16_t);
DECLARE_FAKE_VALUE_FUNC(uint16_t, dect_common_settings_mac_max_neighbors_get);

#define RX_NETWORK 0x12345678
#define RX_LOCAL 77
#define RX_CHILD 101
#define RX_OTHER_CHILD 102
#define RX_PARENT 201
#define RX_SHORT 11
#define RX_FLOW DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1

static int64_t test_time;
static bool fake_time;
static dect_phy_mac_type_header_t type;
static dect_phy_mac_common_header_t common;
static struct dect_phy_mac_dlc_rx_result result;
static dect_phy_mac_data_sdu_t segment;

int64_t dect_phy_mac_dlc_rx_time_get(void)
{
	return fake_time ? test_time : k_uptime_get();
}

static int parents_get(uint32_t *ids)
{
	ids[0] = RX_PARENT;
	return 1;
}

static bool parent_matches(uint32_t id, uint16_t short_id)
{
	return id == RX_PARENT && short_id == RX_SHORT;
}

static bool parent_reset_during_resolution(uint32_t id, uint16_t short_id)
{
	dect_phy_mac_route_peer_reset(id);
	return parent_matches(id, short_id);
}

static void rx_before(void *fixture)
{
	ARG_UNUSED(fixture);
	RESET_FAKE(dect_phy_mac_client_parent_ids_get);
	RESET_FAKE(dect_phy_mac_client_parent_matches);
	RESET_FAKE(dect_common_settings_mac_max_neighbors_get);
	dect_common_settings_mac_max_neighbors_get_fake.return_val = DECT_PHY_MAC_FT_ASSOC_MAX_PTS;
	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_dlc_rx_peer_reset(RX_CHILD);
	dect_phy_mac_dlc_rx_peer_reset(RX_OTHER_CHILD);
	dect_phy_mac_dlc_rx_peer_reset(RX_PARENT);
	memset(dect_common_settings_ref_get(), 0, sizeof(struct dect_phy_settings));
	dect_common_settings_ref_get()->common.network_id = RX_NETWORK;
	dect_common_settings_ref_get()->common.transmitter_id = RX_LOCAL;
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(RX_CHILD, RX_SHORT, RX_FLOW));
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(RX_OTHER_CHILD, RX_SHORT + 1, RX_FLOW));
	type = (dect_phy_mac_type_header_t){.type = DECT_PHY_MAC_HEADER_TYPE_UNICAST};
	common = (dect_phy_mac_common_header_t){
		.transmitter_id = RX_CHILD,
		.receiver_id = RX_LOCAL,
	};
	test_time = 100;
	fake_time = true;
	memset(&segment, 0, sizeof(segment));
	memset(&result, 0, sizeof(result));
}

static void rx_after(void *fixture)
{
	ARG_UNUSED(fixture);
	dect_phy_mac_ft_assoc_clear_all();
	dect_phy_mac_dlc_rx_peer_reset(RX_PARENT);
	fake_time = false;
	RESET_FAKE(dect_phy_mac_client_parent_ids_get);
	RESET_FAKE(dect_phy_mac_client_parent_matches);
}

static void make_segment(uint8_t indication, uint16_t offset, uint16_t length,
			 uint16_t sequence, bool routed)
{
	memset(&segment, 0, sizeof(segment));
	segment.dlc_ie_type = routed ? DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING :
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING;
	segment.seg_info = indication;
	segment.seg_offset = offset;
	segment.seq_nbr = sequence;
	segment.data_length = length;
	zassert_true(length <= sizeof(segment.data));
	for (int i = 0; i < length; i++) {
		segment.data[i] = (uint8_t)(offset + i);
	}
}

static int receive(uint16_t short_id, uint8_t short_network, uint8_t flow)
{
	return dect_phy_mac_dlc_rx_receive(&type, &common, short_id, short_network,
					   flow, &segment, &result);
}

static int receive_child(void)
{
	return receive(RX_SHORT, RX_NETWORK & 0xff, RX_FLOW);
}

static void verify_pattern(uint16_t length)
{
	zassert_equal(result.length, length);
	for (int i = 0; i < length; i++) {
		zassert_equal(result.data[i], (uint8_t)i, "byte %d", i);
	}
}

ZTEST(dlc_rx, test_extension_maximum_sdu_and_independent_plain_sequence)
{
	for (int offset = 0; offset < DECT_PHY_MAC_DLC_MAX_SDU_LEN; offset += 128) {
		uint8_t si = offset == 0 ? DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT :
			offset + 128 == DECT_PHY_MAC_DLC_MAX_SDU_LEN ?
			DECT_PHY_MAC_DLC_SI_LAST_SEGMENT : DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT;
		int completed = si == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT;

		make_segment(si, offset, 128, 7, false);
		zassert_equal(receive_child(), completed);
		if (completed) {
			zassert_false(result.extension);
			zassert_false(result.routed);
			verify_pattern(DECT_PHY_MAC_DLC_MAX_SDU_LEN);
		}
		segment.dlc_ie_type = DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION;
		zassert_equal(receive_child(), completed);
		if (completed) {
			zassert_true(result.extension);
			zassert_false(result.routed);
			verify_pattern(DECT_PHY_MAC_DLC_MAX_SDU_LEN);
		}
		zassert_equal(receive_child(), 0, "Extension retransmission delivered twice");
	}
}

static void free_sdus(sys_dlist_t *list)
{
	sys_dnode_t *node;

	while ((node = sys_dlist_get(list))) {
		dect_phy_mac_mem_free(CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode));
	}
}

struct roundtrip_stream {
	struct dect_phy_mac_dlc_tx_queue queue;
	uint32_t peer;
	uint16_t short_id;
	uint16_t length;
	uint16_t offset;
	uint16_t sequence;
	uint16_t budget;
	uint16_t fragments;
	uint16_t completed;
	uint8_t flow;
	uint8_t seed;
	bool routed;
	bool drop_middle;
	bool dropped;
};

static void stream_init(struct roundtrip_stream *stream, uint16_t length, bool routed,
			uint32_t peer, uint16_t short_id, uint8_t flow, uint8_t seed)
{
	uint8_t *data = k_malloc(length);

	zassert_not_null(data);
	*stream = (struct roundtrip_stream){
		.peer = peer, .short_id = short_id, .length = length, .routed = routed,
		.flow = flow, .seed = seed, .sequence = DECT_PHY_MAC_DLC_SEQUENCE_MASK,
		.budget = 144,
	};
	for (int i = 0; i < length; i++) {
		data[i] = (uint8_t)(i + seed);
	}
	dect_phy_mac_dlc_tx_queue_init(&stream->queue);
	stream->queue.next_sequence = stream->sequence;
	zassert_ok(routed ? dect_phy_mac_dlc_tx_queue_add_routed(&stream->queue, data, length) :
			    dect_phy_mac_dlc_tx_queue_add(&stream->queue, data, length));
	k_free(data);
}

static void stream_fragment(struct roundtrip_stream *stream)
{
	uint8_t encoded[160];
	sys_dlist_t sdus;
	dect_phy_mac_sdu_t *sdu;
	struct dect_phy_mac_dlc_rx_result *output = k_malloc(sizeof(*output));
	int decoded = 0;

	zassert_not_null(output);
	zassert_true(++stream->fragments < 32);
	sys_dlist_init(&sdus);
	int bytes = dect_phy_mac_dlc_tx_fragment(&stream->queue, stream->flow,
						stream->budget, &sdus);

	zassert_true(bytes > 0 && bytes <= stream->budget);
	uint8_t *end = dect_phy_mac_pdu_sdus_encode(encoded, &sdus);

	zassert_equal(end - encoded, bytes);
	zassert_true(sys_dlist_is_empty(&sdus), "encoder owns and frees TX SDUs");
	zassert_true(dect_phy_mac_pdu_sdus_decode(encoded, bytes, &sdus));
	SYS_DLIST_FOR_EACH_CONTAINER(&sdus, sdu, dnode) {
		dect_phy_mac_data_sdu_t *data = &sdu->message.data_sdu;
		bool last = !dect_phy_mac_dlc_tx_queue_sdu_count(&stream->queue);

		zassert_equal(++decoded, 1, "tx_fragment must emit exactly one SDU");
		zassert_equal(sdu->message_type, DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU);
		zassert_equal(sdu->mux_header.ie_type, stream->flow);
		zassert_equal(data->dlc_ie_type,
			      stream->routed ? DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING :
					       DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING);
		zassert_equal(data->seq_nbr, stream->sequence);
		zassert_equal(data->seg_offset, stream->offset);
		zassert_equal(data->seg_info, stream->offset == 0 ?
					     DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT :
					     last ? DECT_PHY_MAC_DLC_SI_LAST_SEGMENT :
						    DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT);
		zassert_true(data->data_length > 0);
		zassert_true(stream->offset + data->data_length <= stream->length);
		zassert_equal(last, stream->offset + data->data_length == stream->length);
		for (int i = 0; i < data->data_length; i++) {
			zassert_equal(data->data[i], (uint8_t)(stream->offset + i + stream->seed));
		}
		if (stream->drop_middle && !stream->dropped &&
		    data->seg_info == DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT) {
			stream->dropped = true;
		} else {
			common.transmitter_id = stream->peer;
			int ret = dect_phy_mac_dlc_rx_receive(
				&type, &common, stream->short_id, RX_NETWORK & 0xff,
				sdu->mux_header.ie_type, data, output);

			zassert_equal(ret, last && !stream->dropped ? 1 : 0,
				      "completion before last segment or across a missing middle");
			if (ret == 1) {
				stream->completed++;
				zassert_equal(output->length, stream->length);
				zassert_equal(output->routed, stream->routed);
				for (int i = 0; i < output->length; i++) {
					zassert_equal(output->data[i], (uint8_t)(i + stream->seed));
				}
			}
		}
		stream->offset += data->data_length;
	}
	zassert_equal(decoded, 1);
	free_sdus(&sdus);
	k_free(output);
}

static void roundtrip(uint16_t length, bool routed, bool drop_middle)
{
	struct roundtrip_stream stream;

	stream_init(&stream, length, routed, RX_CHILD, RX_SHORT, RX_FLOW, 0);
	stream.drop_middle = drop_middle;
	while (dect_phy_mac_dlc_tx_queue_sdu_count(&stream.queue)) {
		stream_fragment(&stream);
	}
	zassert_equal(stream.offset, length);
	zassert_equal(stream.completed, drop_middle ? 0 : 1);
	zassert_equal(stream.dropped, drop_middle);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&stream.queue), 0);
	zassert_equal(stream.queue.next_sequence & DECT_PHY_MAC_DLC_SEQUENCE_MASK, 0,
		      "10-bit wire sequence must wrap");
	dect_phy_mac_dlc_tx_queue_flush(&stream.queue);
}

ZTEST(dlc_rx, test_roundtrip_1500_plain)
{
	roundtrip(1500, false, false);
}

ZTEST(dlc_rx, test_roundtrip_1500_routed)
{
	roundtrip(1500, true, false);
}

ZTEST(dlc_rx, test_roundtrip_1536_plain)
{
	roundtrip(1536, false, false);
}

ZTEST(dlc_rx, test_roundtrip_1536_routed)
{
	roundtrip(1536, true, false);
}

ZTEST(dlc_rx, test_roundtrip_missing_middle)
{
	roundtrip(1536, true, true);
	test_time += DECT_PHY_MAC_DLC_RX_TIMEOUT_MS;
	dect_phy_mac_dlc_rx_expire();
	roundtrip(1500, false, true);
}

ZTEST(dlc_rx, test_roundtrip_paged_every_four_seconds)
{
	struct roundtrip_stream stream;
	int64_t start = test_time;

	stream_init(&stream, 1536, false, RX_CHILD, RX_SHORT, RX_FLOW, 13);
	stream.budget = 104;
	while (dect_phy_mac_dlc_tx_queue_sdu_count(&stream.queue)) {
		test_time += 4000;
		stream_fragment(&stream);
	}
	zassert_equal(stream.fragments, 16);
	zassert_equal(test_time - start, 64000);
	zassert_true(test_time - start < DECT_PHY_MAC_DLC_RX_TIMEOUT_MS);
	zassert_equal(stream.completed, 1);
	zassert_equal(stream.offset, 1536);
	zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&stream.queue), 0);
	dect_phy_mac_dlc_tx_queue_flush(&stream.queue);
}

ZTEST(dlc_rx, test_roundtrip_interleaved_peers_and_flows)
{
	struct roundtrip_stream streams[4];

	for (int i = 0; i < ARRAY_SIZE(streams); i++) {
		stream_init(&streams[i], (i & 1) ? 1536 : 1500, (i & 1) != 0,
			    (i & 2) ? RX_OTHER_CHILD : RX_CHILD,
			    (i & 2) ? RX_SHORT + 1 : RX_SHORT, RX_FLOW + (i & 1), i * 31);
	}
	for (int turn = 0; turn < 32; turn++) {
		bool active = false;

		for (int i = 0; i < ARRAY_SIZE(streams); i++) {
			if (dect_phy_mac_dlc_tx_queue_sdu_count(&streams[i].queue)) {
				active = true;
				stream_fragment(&streams[i]);
			}
		}
		if (!active) {
			break;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(streams); i++) {
		zassert_equal(streams[i].completed, 1);
		zassert_equal(streams[i].offset, streams[i].length);
		zassert_equal(dect_phy_mac_dlc_tx_queue_sdu_count(&streams[i].queue), 0);
		zassert_equal(dect_phy_mac_dlc_tx_queue_byte_count(&streams[i].queue), 0);
		dect_phy_mac_dlc_tx_queue_flush(&streams[i].queue);
	}
}

ZTEST(dlc_rx, test_out_of_order_duplicates)
{
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 1024, 512, 7, true);
	zassert_equal(receive_child(), 0);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT, 512, 512, 7, true);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 512, 7, true);
	zassert_equal(receive_child(), 1);
	verify_pattern(1536);
	zassert_true(result.routed);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 1024, 512, 7, true);
	zassert_equal(receive_child(), 0);
}

ZTEST(dlc_rx, test_identical_overlap)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 16, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT, 8, 16, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 20, 12, 3, false);
	zassert_equal(receive_child(), 1);
	verify_pattern(32);
}

ZTEST(dlc_rx, test_conflicting_overlap)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 16, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 16, 3, false);
	segment.data[0] ^= 1;
	zassert_equal(receive_child(), 0, "the stale context must be replaced");
	make_segment(DECT_PHY_MAC_DLC_SI_COMPLETE, 0, 16, 3, false);
	zassert_equal(receive_child(), 1, "the replaced context must not keep old fragments");
	verify_pattern(16);
}

ZTEST(dlc_rx, test_conflicting_boundary_lengths)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 16, 3, false);
	zassert_equal(receive_child(), 0);
	segment.data_length--;
	zassert_equal(receive_child(), 0, "a conflicting first segment replaces the context");
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 16, 16, 4, false);
	zassert_equal(receive_child(), 0);
	segment.data_length--;
	zassert_equal(receive_child(), 0, "a conflicting last segment replaces the context");
	make_segment(DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT, 24, 16, 5, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 16, 16, 5, false);
	zassert_equal(receive_child(), 0, "a last segment before the data seen replaces it");
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 16, 5, false);
	zassert_equal(receive_child(), 1);
	verify_pattern(32);
}

ZTEST(dlc_rx, test_missing_first_last_and_hole)
{
	make_segment(DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT, 8, 8, 1, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 16, 8, 1, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 2, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT, 8, 8, 2, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 16, 8, 3, false);
	zassert_equal(receive_child(), 0);
}

ZTEST(dlc_rx, test_timeout_not_extended_by_duplicate)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0);
	test_time += DECT_PHY_MAC_DLC_RX_TIMEOUT_MS - 1;
	zassert_equal(receive_child(), 0);
	test_time++;
	dect_phy_mac_dlc_rx_expire();
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 1);
	verify_pattern(16);
}

ZTEST(dlc_rx, test_peer_and_route_isolation)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 3, false);
	common.transmitter_id = RX_OTHER_CHILD;
	zassert_equal(receive(RX_SHORT + 1, RX_NETWORK & 0xff, RX_FLOW), 0);
	common.transmitter_id = RX_CHILD;
	segment.dlc_ie_type = DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING;
	zassert_equal(receive_child(), 0);
	segment.dlc_ie_type = DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING;
	zassert_equal(receive_child(), 1);
	zassert_false(result.routed);
}

ZTEST(dlc_rx, test_network_flow_sequence_isolation)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 3, false);
	zassert_equal(receive(RX_SHORT, RX_NETWORK & 0xff, RX_FLOW + 1), 0);
	segment.seq_nbr++;
	zassert_equal(receive_child(), 0);
	segment.seq_nbr--;
	dect_common_settings_ref_get()->common.network_id = RX_NETWORK + 0x100;
	zassert_equal(receive_child(), 0);
	dect_common_settings_ref_get()->common.network_id = RX_NETWORK;
	zassert_equal(receive_child(), 1);
	verify_pattern(16);
}

ZTEST(dlc_rx, test_reject_unauthorized_before_allocating)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	for (int i = 0; i < DECT_PHY_MAC_DLC_RX_CONTEXTS + 1; i++) {
		segment.seq_nbr = i;
		zassert_equal(receive(RX_SHORT, (RX_NETWORK & 0xff) ^ 1, RX_FLOW), -EACCES);
		zassert_equal(receive(RX_SHORT + 9, RX_NETWORK & 0xff, RX_FLOW), -EACCES);
		zassert_equal(receive(RX_SHORT, RX_NETWORK & 0xff, 0), -EACCES);
	}
	common.receiver_id++;
	zassert_equal(receive_child(), -EACCES);
	common.receiver_id--;
	common.transmitter_id++;
	zassert_equal(receive_child(), -EACCES);
	common.transmitter_id--;
	zassert_equal(receive_child(), 0);
}

ZTEST(dlc_rx, test_parent_and_addressless_peer_resolution)
{
	dect_phy_mac_client_parent_ids_get_fake.custom_fake = parents_get;
	dect_phy_mac_client_parent_matches_fake.custom_fake = parent_matches;
	common.transmitter_id = RX_PARENT;
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0);
	type.type = DECT_PHY_MAC_HEADER_TYPE_PDU;
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 3, false);
	zassert_equal(receive_child(), -EADDRINUSE, "parent and child share a short ID");
	dect_phy_mac_ft_assoc_pt_remove(RX_CHILD);
	zassert_equal(receive_child(), 1);
	verify_pattern(16);
}

ZTEST(dlc_rx, test_peer_reset_and_teardown)
{
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0);
	dect_phy_mac_route_peer_reset(RX_OTHER_CHILD);
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 3, false);
	zassert_equal(receive_child(), 1, "other peer reset must not flush this peer");
	dect_phy_mac_route_peer_reset(RX_CHILD);
	zassert_equal(receive_child(), 0);
	dect_phy_mac_ft_assoc_pt_remove(RX_CHILD);
	zassert_equal(receive_child(), -EACCES);
	zassert_ok(dect_phy_mac_ft_assoc_pt_add(RX_CHILD, RX_SHORT, RX_FLOW));
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 0, "teardown must flush orphaned last segment");
}

ZTEST(dlc_rx, test_bounded_contexts_and_size)
{
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 1530, 7, 0, false);
	zassert_equal(receive_child(), -EMSGSIZE);
	for (int i = 0; i < DECT_PHY_MAC_DLC_RX_CONTEXTS; i++) {
		make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, i, false);
		zassert_equal(receive_child(), 0);
		test_time++;
	}
	/* New data is not rejected while the contexts hold incomplete SDUs, see the next test */
	segment.seq_nbr++;
	zassert_equal(receive_child(), 0);
	test_time += DECT_PHY_MAC_DLC_RX_TIMEOUT_MS;
	zassert_equal(receive_child(), 0);
}

ZTEST(dlc_rx, test_full_contexts_drop_the_oldest_incomplete_sdu)
{
	/* Every context holds an incomplete SDU, the first one is the oldest */
	for (int i = 0; i < DECT_PHY_MAC_DLC_RX_CONTEXTS; i++) {
		make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, i, false);
		zassert_equal(receive_child(), 0);
		test_time++;
	}
	/* A new SDU takes the context of the oldest one, sequence 0 */
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 100, false);
	zassert_equal(receive_child(), 0);
	/* The youngest of the old ones is intact and completes */
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, DECT_PHY_MAC_DLC_RX_CONTEXTS - 1,
		     false);
	zassert_equal(receive_child(), 1);
	verify_pattern(16);
	/* The dropped SDU cannot complete: its first segment is gone */
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 0, false);
	zassert_equal(receive_child(), 0);
}

ZTEST(dlc_rx, test_complete_duplicate_and_service0_untouched)
{
	make_segment(DECT_PHY_MAC_DLC_SI_COMPLETE, 0, 32, 1023, false);
	zassert_equal(receive_child(), 1);
	verify_pattern(32);
	zassert_equal(receive_child(), 0);
	segment.dlc_ie_type = DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING;
	zassert_equal(receive_child(), -ENOTSUP);
	segment.dlc_ie_type = DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING;
	segment.seq_nbr = 1024;
	zassert_equal(receive_child(), -EINVAL);
}

ZTEST(dlc_rx, test_completed_records_can_be_reclaimed)
{
	for (int i = 0; i < DECT_PHY_MAC_DLC_RX_CONTEXTS + 2; i++) {
		make_segment(DECT_PHY_MAC_DLC_SI_COMPLETE, 0, 32, i, false);
		zassert_equal(receive_child(), 1);
		zassert_equal(receive_child(), 0);
		test_time++;
	}
}

ZTEST(dlc_rx, test_reset_during_peer_resolution)
{
	common.transmitter_id = RX_PARENT;
	dect_phy_mac_client_parent_matches_fake.custom_fake = parent_reset_during_resolution;
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), -EAGAIN);
	dect_phy_mac_client_parent_matches_fake.custom_fake = parent_matches;
	make_segment(DECT_PHY_MAC_DLC_SI_LAST_SEGMENT, 8, 8, 3, false);
	zassert_equal(receive_child(), 0, "resolution raced teardown must not retain data");
	make_segment(DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT, 0, 8, 3, false);
	zassert_equal(receive_child(), 1);
}

ZTEST_SUITE(dlc_rx, NULL, NULL, rx_before, rx_after, NULL);
