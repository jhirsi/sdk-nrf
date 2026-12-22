/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/fff.h>
#include <zephyr/ztest.h>
#include "dect_phy_ctrl.h"
#include "dect_phy_mac_sample_log.h"

FAKE_VALUE_FUNC(int, dect_phy_ctrl_msgq_non_data_op_add, uint16_t);
FAKE_VOID_FUNC(dect_phy_mac_sample_log_text, const char *);

DECLARE_FAKE_VALUE_FUNC(int, settings_save_one, const char *, const void *, size_t);
void dect_test_client_reset(void);

ZTEST(driver_settings, test_parent_target_uses_driver_storage_namespace)
{
	dect_test_client_reset();
	zassert_ok(dect_common_settings_mac_nw_join_target_set(123));
	zassert_equal(settings_save_one_fake.call_count, 1);
	zassert_equal(strcmp(settings_save_one_fake.arg0_val,
			     "dect_phy_mac_sample/mac_nw_join_target"), 0);
	zassert_equal(dect_common_settings_mac_nw_join_target_get(), 123);
}

ZTEST_SUITE(driver_settings, NULL, NULL, NULL, NULL, NULL);
