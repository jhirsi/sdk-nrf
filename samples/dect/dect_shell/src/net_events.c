/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/init.h>
#include <zephyr/net/net_event.h>
#include <zephyr/net/net_mgmt.h>

#include "desh_print.h"

#define L4_EVENT_MASK                                                                              \
	(NET_EVENT_L4_CONNECTED | NET_EVENT_L4_DISCONNECTED | NET_EVENT_L4_IPV6_CONNECTED |        \
	 NET_EVENT_L4_IPV6_DISCONNECTED)

static struct net_mgmt_event_callback l4_cb;

static void l4_event_handler(struct net_mgmt_event_callback *cb, uint64_t event,
			     struct net_if *iface)
{
	switch (event) {
	case NET_EVENT_L4_CONNECTED:
		desh_print("NET_EVENT_L4_CONNECTED: Network connectivity established "
			   "and global IPv6 address assigned, iface %p", iface);
		break;
	case NET_EVENT_L4_DISCONNECTED:
		desh_print("NET_EVENT_L4_DISCONNECTED: IP down, iface %p", iface);
		break;
	case NET_EVENT_L4_IPV6_CONNECTED:
		desh_print("NET_EVENT_L4_IPV6_CONNECTED: IPv6 connectivity established, iface %p",
			   iface);
		break;
	case NET_EVENT_L4_IPV6_DISCONNECTED:
		desh_print("NET_EVENT_L4_IPV6_DISCONNECTED: IPv6 connectivity lost, iface %p",
			   iface);
		break;
	default:
		break;
	}
}

static int net_events_init(void)
{
	net_mgmt_init_event_callback(&l4_cb, l4_event_handler, L4_EVENT_MASK);
	net_mgmt_add_event_callback(&l4_cb);
	return 0;
}

SYS_INIT(net_events_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
