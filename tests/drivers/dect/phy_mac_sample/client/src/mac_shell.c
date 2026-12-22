/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/shell/shell.h>
#include <zephyr/ztest.h>
#include <zephyr/fff.h>
#include "dect_common.h"
#include "dect_phy_mac_common.h"

void test_shell_vfprintf(const struct shell *shell, enum shell_vt100_color color,
			 const char *fmt, va_list args);
static void test_shell_fprintf(const struct shell *shell, enum shell_vt100_color color,
			       const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	test_shell_vfprintf(shell, color, fmt, args);
	va_end(args);
}

#undef shell_fprintf
#define shell_fprintf test_shell_fprintf
#define shell_vfprintf test_shell_vfprintf

FAKE_VALUE_FUNC(int, test_shell_beacon_start, struct dect_phy_mac_beacon_start_params *);
#define dect_phy_mac_ctrl_cluster_beacon_start test_shell_beacon_start

#undef SHELL_SUBCMD_ADD
#define SHELL_SUBCMD_ADD(syntax, name, subcmd, help, handler, ...) \
	static __unused __typeof__(&handler) const test_subcmd_##name = &handler
#include "dect_phy_mac_sample_shell.c"
#undef dect_phy_mac_ctrl_cluster_beacon_start

int dect_test_mac_rach_tx_cmd(size_t argc, char **argv)
{
	return dect_phy_mac_rach_tx_cmd(NULL, argc, argv);
}

int dect_test_mac_mesh_cmd(size_t argc, char **argv)
{
	return dect_phy_mac_mesh_cmd(NULL, argc, argv);
}

void dect_test_mac_status_cmd(void)
{
	dect_phy_mac_status_cmd(NULL, 0, NULL);
}

static struct dect_phy_mac_beacon_start_params shell_beacon_params;

static int shell_beacon_capture(struct dect_phy_mac_beacon_start_params *params)
{
	shell_beacon_params = *params;
	return 0;
}

static void beacon_command(const char *period)
{
	char command[] = "beacon_start";
	char option[] = "--cluster_beacon_period";
	char value[64];
	char *argv[3];

	argv[0] = command;
	argv[1] = option;
	argv[2] = value;
	RESET_FAKE(test_shell_beacon_start);
	test_shell_beacon_start_fake.custom_fake = shell_beacon_capture;
	if (period) {
		zassert_true(strlen(period) < sizeof(value));
		strcpy(value, period);
	}
	dect_phy_mac_beacon_start_cmd(NULL, period ? ARRAY_SIZE(argv) : 1, argv);
}

ZTEST(mac_beacon_shell, test_default_and_supported_periods)
{
	static const char *const values[] = {"500", "1000", "1500", "2000", "4000"};
	static const uint32_t periods[] = {500, 1000, 1500, 2000, 4000};

	beacon_command(NULL);
	zassert_equal(test_shell_beacon_start_fake.call_count, 1);
	zassert_equal(shell_beacon_params.beacon_interval_ms, 0);
	for (int i = 0; i < ARRAY_SIZE(values); i++) {
		beacon_command(values[i]);
		zassert_equal(test_shell_beacon_start_fake.call_count, 1, "%s", values[i]);
		zassert_equal(shell_beacon_params.beacon_interval_ms, periods[i]);
	}
}

ZTEST(mac_beacon_shell, test_malformed_and_unsupported_periods_do_not_start)
{
	static const char *const values[] = {
		"", "0", "-500", "+500", "500x", "500 ", " 500", "1.5", "100", "8000",
		"16000", "32000", "4294967296", "18446744073709551616000",
	};

	for (int i = 0; i < ARRAY_SIZE(values); i++) {
		beacon_command(values[i]);
		zassert_equal(test_shell_beacon_start_fake.call_count, 0, "%s", values[i]);
	}
}

ZTEST(mac_beacon_shell, test_old_period_option_is_rejected)
{
	char command[] = "beacon_start";
	char option[] = "--period_ms";
	char value[] = "1000";
	char *argv[3];

	argv[0] = command;
	argv[1] = option;
	argv[2] = value;
	RESET_FAKE(test_shell_beacon_start);
	dect_phy_mac_beacon_start_cmd(NULL, ARRAY_SIZE(argv), argv);
	zassert_equal(test_shell_beacon_start_fake.call_count, 0);
}

ZTEST_SUITE(mac_beacon_shell, NULL, NULL, NULL, NULL, NULL);
