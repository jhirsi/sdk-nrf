/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_PRINT_CAPTURE_H
#define DECT_PHY_MAC_PRINT_CAPTURE_H

/**
 * @file
 * @brief Collect the lines of a status print so that they are written after a lock is released.
 *
 * A shell print can wait for the UART. A status print that holds a lock while it prints keeps
 * the radio threads that need the same lock waiting. The print functions take a
 * dect_phy_mac_print_fn, so this capture is passed to them in its place and the lines are
 * printed to the real destination afterwards.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <zephyr/sys/printk.h>

#include "dect_phy_mac_sample_log.h"

struct dect_phy_mac_print_capture {
	/* Lines, each ended by a NUL character. */
	char *buffer;
	size_t size;
	size_t used;
	/* A line did not fit and was dropped. */
	bool full;
};

/** Print function that stores the line. Pass the capture as the context. */
static inline void dect_phy_mac_print_capture_line(const void *context, const char *fmt, ...)
{
	struct dect_phy_mac_print_capture *capture = (struct dect_phy_mac_print_capture *)context;
	size_t room = capture->size - capture->used;
	va_list args;
	int length;

	if (capture->full) {
		return;
	}
	va_start(args, fmt);
	length = vsnprintk(capture->buffer + capture->used, room, fmt, args);
	va_end(args);
	if (length < 0 || (size_t)length >= room) {
		capture->full = true;
		return;
	}
	capture->used += length + 1;
}

/** Print the stored lines to the real destination. */
static inline void
dect_phy_mac_print_capture_replay(const struct dect_phy_mac_print_capture *capture,
				  dect_phy_mac_print_fn print, const void *context)
{
	for (size_t i = 0; i < capture->used; i += strlen(capture->buffer + i) + 1) {
		print(context, "%s", capture->buffer + i);
	}
}

#endif /* DECT_PHY_MAC_PRINT_CAPTURE_H */
