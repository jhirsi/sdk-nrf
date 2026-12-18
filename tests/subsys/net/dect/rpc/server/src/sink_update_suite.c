/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 *
 * Tests DECT_RPC_CMD_SINK_UPDATE decoder in server/dect_rpc_if.c.
 */

#include <mock_dect_rpc_transport.h>
#include <dect_rpc_ids.h>
#include <test_rpc_env.h>
#include "rpc_test_rsp_builder.h"

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/ztest.h>

static void nrf_rpc_err_handler(const struct nrf_rpc_err_report *report)
{
	zassert_ok(report->code);
}

static void tc_setup(void *f)
{
	ARG_UNUSED(f);

	mock_dect_rpc_tr_expect_add(RPC_INIT_REQ, RPC_INIT_RSP);
	zassert_ok(nrf_rpc_init(nrf_rpc_err_handler));
	mock_dect_rpc_tr_expect_reset();
}

ZTEST(dect_rpc_server_sink_update, test_sink_update_notsup_when_disabled)
{
	/* ENOTSUP (134) > 24: CBOR negative integer uses 1-byte argument (0x38, n - 1). */
	mock_dect_rpc_tr_expect_add(RPC_RSP(0x38, (uint8_t)(ENOTSUP - 1)), NO_RSP);
	mock_dect_rpc_tr_receive(RPC_CMD(
		DECT_RPC_CMD_SINK_UPDATE, CBOR_TRUE,
		CBOR_BSTR(16, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
		CBOR_UINT_SMALL(1),
		CBOR_BSTR(16, 0x20, 0x01, 0x48, 0x60, 0x48, 0x60, 0, 0, 0, 0, 0, 0, 0, 0, 0x88,
			  0x88)));
	mock_dect_rpc_tr_expect_done();
}

ZTEST(dect_rpc_server_sink_update, test_sink_update_short_prefix_einval)
{
	mock_dect_rpc_tr_expect_add(RPC_RSP(CBOR_NINT(EINVAL)), NO_RSP);
	mock_dect_rpc_tr_receive(RPC_CMD(DECT_RPC_CMD_SINK_UPDATE, CBOR_TRUE,
					 CBOR_BSTR(4, 0x20, 0x01, 0x0d, 0xb8),
					 CBOR_UINT_SMALL(0)));
	mock_dect_rpc_tr_expect_done();
}

ZTEST_SUITE(dect_rpc_server_sink_update, NULL, NULL, tc_setup, NULL, NULL);
