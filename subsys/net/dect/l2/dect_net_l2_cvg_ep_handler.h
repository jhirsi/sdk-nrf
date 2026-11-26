/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_NET_L2_CVG_EP_HANDLER_H_
#define DECT_NET_L2_CVG_EP_HANDLER_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct net_if;

#if defined(CONFIG_NET_L2_DECT_CVG_EP_HANDLERS)

/**
 * @brief If a handler is registered for @p ep, invoke it (exclusive) and return true.
 */
bool dect_net_l2_cvg_ep_handler_deliver(struct net_if *iface, uint32_t peer_long_rd_id,
					uint16_t ep, const uint8_t *payload, size_t payload_len);

#else

static inline bool dect_net_l2_cvg_ep_handler_deliver(struct net_if *iface,
						      uint32_t peer_long_rd_id, uint16_t ep,
						      const uint8_t *payload, size_t payload_len)
{
	(void)iface;
	(void)peer_long_rd_id;
	(void)ep;
	(void)payload;
	(void)payload_len;

	return false;
}

#endif

#endif /* DECT_NET_L2_CVG_EP_HANDLER_H_ */
