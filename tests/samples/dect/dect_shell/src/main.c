/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/net/net_event.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/ztest.h>

#include "desh_print.h"

struct printed_message {
	enum desh_print_level level;
	char text[160];
};

K_MSGQ_DEFINE(printed_messages, sizeof(struct printed_message), 4, 4);

void desh_fprintf(enum desh_print_level level, const char *fmt, ...)
{
	struct printed_message message = {.level = level};
	va_list args;
	int len;

	va_start(args, fmt);
	len = vsnprintf(message.text, sizeof(message.text), fmt, args);
	va_end(args);
	zassert_true(len >= 0 && len < sizeof(message.text), "Truncated shell message");
	zassert_ok(k_msgq_put(&printed_messages, &message, K_NO_WAIT), "Extra shell message");
}

static void before(void *fixture)
{
	k_msgq_purge(&printed_messages);
}

ZTEST(net_events, test_l4_connectivity_reported_without_auto_connect)
{
	static const struct {
		uint64_t event;
		const char *prefix;
	} cases[] = {
		{NET_EVENT_L4_CONNECTED, "NET_EVENT_L4_CONNECTED:"},
		{NET_EVENT_L4_IPV6_CONNECTED, "NET_EVENT_L4_IPV6_CONNECTED:"},
		{NET_EVENT_L4_IPV6_DISCONNECTED, "NET_EVENT_L4_IPV6_DISCONNECTED:"},
		{NET_EVENT_L4_DISCONNECTED, "NET_EVENT_L4_DISCONNECTED:"},
	};
	struct printed_message message;

	for (size_t i = 0; i < ARRAY_SIZE(cases); i++) {
		net_mgmt_event_notify(cases[i].event, NULL);
		zassert_ok(k_msgq_get(&printed_messages, &message, K_SECONDS(1)),
			   "Missing %s notification", cases[i].prefix);
		zassert_equal(message.level, DESH_PRINT_LEVEL_PRINT);
		zassert_equal(strncmp(message.text, cases[i].prefix, strlen(cases[i].prefix)), 0,
			      "Unexpected notification: %s", message.text);
	}
	zassert_equal(k_msgq_get(&printed_messages, &message, K_MSEC(100)), -EAGAIN,
		      "Duplicate notification");
}

ZTEST(net_events, test_unhandled_l4_event_not_printed)
{
	struct printed_message message;

	net_mgmt_event_notify(NET_EVENT_L4_IPV4_CONNECTED, NULL);
	zassert_equal(k_msgq_get(&printed_messages, &message, K_MSEC(100)), -EAGAIN);
}

ZTEST_SUITE(net_events, NULL, NULL, before, NULL, NULL);
