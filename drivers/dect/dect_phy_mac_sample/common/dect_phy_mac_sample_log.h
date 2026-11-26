/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SAMPLE_LOG_H
#define DECT_PHY_MAC_SAMPLE_LOG_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TRACE)
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#define dect_mac_connect_trace(fmt, ...) \
	printk("[mac-trace %lld] " fmt "\n", (long long)k_uptime_get(), ##__VA_ARGS__)
#else
#define dect_mac_connect_trace(...) do { } while (0)
#endif

enum dect_phy_mac_sample_log_level {
	DECT_MAC_LOG_PRINT,
	DECT_MAC_LOG_WARN,
	DECT_MAC_LOG_ERROR,
};

typedef void (*dect_phy_mac_print_fn)(const void *context, const char *fmt, ...);

void dect_phy_mac_sample_log_text(const char *usage);

void dect_phy_mac_sample_log(enum dect_phy_mac_sample_log_level print_level, const char *fmt, ...);
void dect_phy_mac_sample_log_valist(enum dect_phy_mac_sample_log_level print_level, const char *fmt,
				    va_list args);

/** Log normal information. */
#define dect_mac_print(fmt, ...) dect_phy_mac_sample_log(DECT_MAC_LOG_PRINT, fmt, ##__VA_ARGS__)
/** Log a warning. */
#define dect_mac_warn(fmt, ...)	 dect_phy_mac_sample_log(DECT_MAC_LOG_WARN, fmt, ##__VA_ARGS__)
/** Log an error. */
#define dect_mac_error(fmt, ...) dect_phy_mac_sample_log(DECT_MAC_LOG_ERROR, fmt, ##__VA_ARGS__)

#endif
