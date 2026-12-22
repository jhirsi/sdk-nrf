/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <stdio.h>
#include <string.h>

#define dect_phy_mac_sample_log test_output_log
#define dect_phy_mac_direct_pdc_handle test_output_direct_pdc_handle
#include "dect_phy_mac.c"
#undef dect_phy_mac_direct_pdc_handle
#undef dect_phy_mac_sample_log

static char security_output[128];

void test_output_log(enum dect_phy_mac_sample_log_level level, const char *fmt, ...)
{
	va_list args;

	ARG_UNUSED(level);
	if (strcmp(fmt, "    Security: %s")) {
		return;
	}
	va_start(args, fmt);
	vsnprintf(security_output, sizeof(security_output), fmt, args);
	va_end(args);
}

ZTEST(mac_output, test_security_print_uses_security_not_version)
{
	static const char *const expected[] = {
		"    Security: MAC security is not used",
		"    Security: MAC security, no IE",
		"    Security: MAC security with IE",
	};
	dect_phy_mac_type_header_t header = {.version = 0};

	for (int i = 0; i < ARRAY_SIZE(expected); i++) {
		header.security = i;
		security_output[0] = '\0';
		dect_phy_mac_type_header_print(&header);
		zassert_equal(strcmp(security_output, expected[i]), 0, "%s", security_output);
	}
}

ZTEST(mac_output, test_keep_alive_and_padding_are_routine)
{
	sys_dlist_t list;
	dect_phy_mac_sdu_t keep_alive = {
		.message_type = DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE,
	};
	dect_phy_mac_sdu_t padding = {
		.message_type = DECT_PHY_MAC_MESSAGE_PADDING,
	};

	sys_dlist_init(&list);
	sys_dlist_append(&list, &keep_alive.dnode);
	zassert_true(dect_phy_mac_sdu_list_is_routine(&list, true));
	zassert_false(dect_phy_mac_sdu_list_is_routine(&list, false));
	sys_dlist_append(&list, &padding.dnode);
	zassert_true(dect_phy_mac_sdu_list_is_routine(&list, true));
	zassert_false(dect_phy_mac_sdu_list_is_routine(&list, false));
	sys_dlist_remove(&padding.dnode);
	sys_dlist_remove(&keep_alive.dnode);
	sys_dlist_append(&list, &padding.dnode);
	zassert_true(dect_phy_mac_sdu_list_is_routine(&list, false));
}

ZTEST(mac_output, test_meaningful_messages_remain_visible)
{
	static const dect_phy_mac_message_type_t messages[] = {
		DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU,
		DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ,
		DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP,
		DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL,
	};
	sys_dlist_t list;
	dect_phy_mac_sdu_t keep_alive = {
		.message_type = DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE,
	};
	dect_phy_mac_sdu_t other = {0};

	sys_dlist_init(&list);
	zassert_false(dect_phy_mac_sdu_list_is_routine(&list, true));
	sys_dlist_append(&list, &keep_alive.dnode);
	sys_dlist_append(&list, &other.dnode);
	for (int i = 0; i < ARRAY_SIZE(messages); i++) {
		other.message_type = messages[i];
		zassert_false(dect_phy_mac_sdu_list_is_routine(&list, true));
	}
}

ZTEST(mac_output, test_rd_capability_decode_fields_and_releases)
{
	uint8_t bytes[] = {1, 0x3b, 0x30, 0x7b, 0x84, 0x8c, 0x6c};
	dect_phy_mac_rd_capability_ie_t capability;
	uint8_t encoded[sizeof(bytes)];

	for (uint8_t release = 1; release <= 4; release++) {
		bytes[0] = release;
		zassert_true(dect_phy_mac_pdu_rd_capability_ie_decode(
			bytes, sizeof(bytes), &capability));
		zassert_equal(capability.release, release);
		zassert_true(capability.group_assignment);
		zassert_true(capability.paging);
		zassert_equal(capability.operating_mode,
			      DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_AND_FT);
		zassert_true(capability.mesh);
		zassert_true(capability.scheduled_access);
		zassert_equal(capability.mac_security, 1);
		zassert_equal(capability.dlc_service_type, 4);
		zassert_equal(capability.power_class, 7);
		zassert_equal(capability.max_nss_for_rx, 2);
		zassert_equal(capability.rx_for_tx_diversity, 3);
		zassert_equal(capability.rx_gain, 8);
		zassert_equal(capability.max_mcs, 4);
		zassert_equal(capability.soft_buffer_size, 8);
		zassert_equal(capability.harq_process_count, 3);
		zassert_equal(capability.harq_feedback_delay, 6);
		zassert_true(capability.dect_delay);
		zassert_true(capability.half_duplex);
		zassert_equal(dect_phy_mac_pdu_rd_capability_ie_encode(&capability, encoded),
			      encoded + sizeof(encoded));
		zassert_mem_equal(encoded, bytes, sizeof(bytes));
	}
}

ZTEST(mac_output, test_rd_capability_rejects_truncation_and_reserved_values)
{
	static const uint8_t valid[] = {1, 0x14, 0x10, 0x10, 0x34, 0x14, 0x20};
	static const struct {
		uint8_t offset;
		uint8_t value;
	} invalid[] = {
		{0, 0}, {0, 5}, {0, 31}, {1, 0x1c}, {2, 0x40}, {2, 0x14},
		{4, 0x94}, {4, 0x3c}, {5, 0x94}, {6, 0x70},
	};
	dect_phy_mac_rd_capability_ie_t capability;
	uint8_t bytes[sizeof(valid)];

	zassert_false(dect_phy_mac_pdu_rd_capability_ie_decode(NULL, 7, &capability));
	zassert_false(dect_phy_mac_pdu_rd_capability_ie_decode(valid, 7, NULL));
	for (size_t length = 0; length < sizeof(valid); length++) {
		zassert_false(dect_phy_mac_pdu_rd_capability_ie_decode(valid, length, &capability));
	}
	for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
		memcpy(bytes, valid, sizeof(bytes));
		bytes[invalid[i].offset] = invalid[i].value;
		zassert_false(dect_phy_mac_pdu_rd_capability_ie_decode(
			bytes, sizeof(bytes), &capability), "Invalid vector %zu", i);
	}
	memcpy(bytes, valid, sizeof(bytes));
	bytes[1] |= 0xc0;
	bytes[2] |= 3;
	bytes[3] |= 0x80;
	bytes[5] |= 3;
	bytes[6] |= 3;
	zassert_true(dect_phy_mac_pdu_rd_capability_ie_decode(bytes, sizeof(bytes), &capability),
		     "Reserved bits are ignored, unlike reserved coded values");
}

ZTEST(mac_output, test_rd_capability_validates_all_additional_phy_blocks)
{
	uint8_t bytes[7 + 7 * 5 + 1] = {1, 0x14, 0x10, 0x10, 0x34, 0x14, 0x20};
	static const uint8_t extra[] = {0x35, 0x7f, 0x8b, 0x8c, 0x60};
	static const struct {
		uint8_t offset;
		uint8_t value;
	} invalid[] = {
		{0, 0x40}, {0, 0x36}, {2, 0x3c}, {2, 0x94}, {3, 0x90}, {4, 0x70},
	};
	dect_phy_mac_rd_capability_ie_t capability;

	for (size_t count = 1; count <= 7; count++) {
		size_t offset = 7 + (count - 1) * 5;
		size_t length = 7 + count * 5;

		memcpy(bytes + offset, extra, sizeof(extra));
		bytes[0] = (count << 5) | 1;
		zassert_true(dect_phy_mac_pdu_rd_capability_ie_decode(bytes, length, &capability));
		zassert_equal(capability.max_mcs, 4, "Use the existing connection's numerology");
		zassert_false(dect_phy_mac_pdu_rd_capability_ie_decode(
			bytes, length - 1, &capability));
		for (size_t i = 0; i < ARRAY_SIZE(invalid); i++) {
			bytes[offset + invalid[i].offset] = invalid[i].value;
			zassert_false(dect_phy_mac_pdu_rd_capability_ie_decode(
				bytes, length, &capability));
			bytes[offset + invalid[i].offset] = extra[invalid[i].offset];
		}
	}
	zassert_true(dect_phy_mac_pdu_rd_capability_ie_decode(bytes, sizeof(bytes), &capability),
		     "Permit trailing extension octets");
}

ZTEST_SUITE(mac_output, NULL, NULL, NULL, NULL, NULL);
