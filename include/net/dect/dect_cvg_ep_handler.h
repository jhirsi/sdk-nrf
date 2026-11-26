/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file dect_cvg_ep_handler.h
 * @brief Register exclusive RX handlers for CVG End Points on the DECT L2.
 *
 * Handlers run in the DECT RX thread after stack processing of IPv6/CDD EPs
 * (0x8002–0x8005). A registered EP is delivered only to the handler, not to
 * AF_PACKET packet sockets (exclusive default).
 *
 * Register only non-stack EPs (not 0x8002–0x8005). Company-specific and other
 * application EPs follow the rules in dect_cvg_ep_is_opaque_application() unless
 * @kconfig{CONFIG_NET_L2_DECT_CVG_EP_HANDLER_ALLOW_PUBLIC} allows public-spec
 * allocations (0x8000–0x8FFF).
 *
 * See doc/nrf/protocols/dect/l2_cvg_cdd.rst (CVG EP handlers).
 */

#ifndef DECT_CVG_EP_HANDLER_H_
#define DECT_CVG_EP_HANDLER_H_

#include <stddef.h>
#include <stdint.h>

struct net_if;

#ifdef __cplusplus
extern "C" {
#endif

/** Handler return: payload consumed or should be dropped by L2. */
enum dect_cvg_ep_rx_result {
	DECT_CVG_EP_RX_HANDLED,
	DECT_CVG_EP_RX_DROP,
};

/**
 * @brief CVG payload callback for a registered End Point.
 *
 * @a payload points at SDU bytes inside the CVG frame (not the wire header).
 * Keep the callback non-blocking; it runs from the DECT RX path.
 */
typedef enum dect_cvg_ep_rx_result (*dect_cvg_ep_handler_cb_t)(struct net_if *iface,
							     uint32_t peer_long_rd_id,
							     uint16_t ep,
							     const uint8_t *payload,
							     size_t payload_len,
							     void *user_data);

/** Registration entry (one active handler per EP). */
struct dect_cvg_ep_handler {
	uint16_t ep;
	dect_cvg_ep_handler_cb_t rx;
	void *user_data;
};

/**
 * @brief Register an exclusive handler for @p handler->ep.
 *
 * @return 0 on success, -EINVAL (disallowed EP), -EEXIST, -ENOMEM (slot table full).
 */
int dect_cvg_ep_handler_register(const struct dect_cvg_ep_handler *handler);

/** @return 0 on success, -ENOENT if not registered. */
int dect_cvg_ep_handler_unregister(uint16_t ep);

/**
 * @brief Send a CVG-framed SDU on DLC (encode Data EP IE + @p payload).
 *
 * Uses the same EP rules as registration. Requires an associated destination.
 *
 * @return SDU length on success, negative errno otherwise.
 */
int dect_cvg_ep_send(struct net_if *iface, uint32_t dst_long_rd_id, uint16_t ep,
		     const uint8_t *payload, size_t payload_len);

#ifdef __cplusplus
}
#endif

#endif /* DECT_CVG_EP_HANDLER_H_ */
