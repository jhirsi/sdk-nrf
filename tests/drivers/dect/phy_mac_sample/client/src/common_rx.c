/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/ztest.h>
#include <zephyr/fff.h>

#define dect_phy_common_rx_op test_common_rx_op
#include "dect_phy_common_rx.c"
#undef dect_phy_common_rx_op

FAKE_VALUE_FUNC(int, nrf_modem_dect_phy_rx, const struct nrf_modem_dect_phy_rx_params *);

static void before(void *fixture)
{
	memset(phy_handle_to_channel_map, 0, sizeof(phy_handle_to_channel_map));
	current_phy_handle_insert_index = 0;
	RESET_FAKE(nrf_modem_dect_phy_rx);
}

ZTEST(common_rx, test_full_width_handles_do_not_alias)
{
	struct nrf_modem_dect_phy_rx_params rx = {.handle = 700006, .carrier = 1665};
	uint16_t channel;

	zassert_ok(test_common_rx_op(&rx));
	zassert_ok(dect_phy_common_rx_op_handle_to_channel_get(rx.handle, &channel));
	zassert_equal(channel, 1665);
	rx.handle += 65536;
	rx.carrier = 1673;
	zassert_ok(test_common_rx_op(&rx));
	zassert_ok(dect_phy_common_rx_op_handle_to_channel_get(700006, &channel));
	zassert_equal(channel, 1665);
	zassert_ok(dect_phy_common_rx_op_handle_to_channel_get(rx.handle, &channel));
	zassert_equal(channel, 1673);
	zassert_equal(nrf_modem_dect_phy_rx_fake.arg0_val->handle, rx.handle);
}

ZTEST(common_rx, test_unknown_handle_leaves_output_untouched)
{
	uint16_t channel = 42;

	zassert_not_equal(dect_phy_common_rx_op_handle_to_channel_get(0, &channel), 0);
	zassert_equal(channel, 42);
}

ZTEST(common_rx, test_existing_handle_updates_and_table_wraps)
{
	struct nrf_modem_dect_phy_rx_params rx = {.handle = 700000, .carrier = 1665};
	uint16_t channel;

	zassert_ok(test_common_rx_op(&rx));
	rx.carrier = 1673;
	zassert_ok(test_common_rx_op(&rx));
	zassert_equal(current_phy_handle_insert_index, 1);
	for (int i = 1; i <= DECT_PHY_COMMON_RX_OP_HANDLES_MAX; i++) {
		rx.handle = 700000 + i;
		zassert_ok(test_common_rx_op(&rx));
	}
	zassert_not_equal(dect_phy_common_rx_op_handle_to_channel_get(700000, &channel), 0);
	zassert_ok(dect_phy_common_rx_op_handle_to_channel_get(rx.handle, &channel));
	zassert_equal(channel, 1673);
}

ZTEST_SUITE(common_rx, NULL, NULL, before, NULL, NULL);
