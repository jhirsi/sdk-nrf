/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>

#include <net/dect/dect_cvg_ep.h>
#include <net/dect/dect_cvg_ep_handler.h>
#include <net/dect/dect_net_l2.h>

#include "dect_net_l2_cvg.h"
#include "dect_net_l2_cvg_path.h"

#if !defined(CONFIG_NET_L2_DECT_CVG_EP_HANDLERS)
#error "dect_net_l2_cvg_ep_handler.c requires CONFIG_NET_L2_DECT_CVG_EP_HANDLERS"
#endif

LOG_MODULE_DECLARE(net_l2_dect_cvg);

struct ep_handler_slot {
	bool used;
	struct dect_cvg_ep_handler handler;
};

static struct ep_handler_slot ep_handlers[CONFIG_NET_L2_DECT_CVG_EP_HANDLER_COUNT];
static K_MUTEX_DEFINE(ep_handlers_mutex);

static bool dect_cvg_ep_is_registrable(uint16_t ep)
{
	if (ep == 0U || dect_cvg_ep_is_stack_l2_managed(ep)) {
		return false;
	}

	if (IS_ENABLED(CONFIG_NET_L2_DECT_CVG_EP_HANDLER_ALLOW_PUBLIC)) {
		return true;
	}

	return dect_cvg_ep_is_opaque_application(ep);
}

static struct dect_cvg_ep_handler *ep_handler_find(uint16_t ep)
{
	for (size_t i = 0; i < ARRAY_SIZE(ep_handlers); i++) {
		if (ep_handlers[i].used && ep_handlers[i].handler.ep == ep) {
			return &ep_handlers[i].handler;
		}
	}

	return NULL;
}

int dect_cvg_ep_handler_register(const struct dect_cvg_ep_handler *handler)
{
	if (handler == NULL || handler->rx == NULL) {
		return -EINVAL;
	}

	if (!dect_cvg_ep_is_registrable(handler->ep)) {
		return -EINVAL;
	}

	k_mutex_lock(&ep_handlers_mutex, K_FOREVER);

	if (ep_handler_find(handler->ep) != NULL) {
		k_mutex_unlock(&ep_handlers_mutex);
		return -EEXIST;
	}

	for (size_t i = 0; i < ARRAY_SIZE(ep_handlers); i++) {
		if (!ep_handlers[i].used) {
			ep_handlers[i].used = true;
			ep_handlers[i].handler = *handler;
			k_mutex_unlock(&ep_handlers_mutex);
			LOG_DBG("CVG EP handler registered for 0x%04x", handler->ep);
			return 0;
		}
	}

	k_mutex_unlock(&ep_handlers_mutex);
	return -ENOMEM;
}

int dect_cvg_ep_handler_unregister(uint16_t ep)
{
	k_mutex_lock(&ep_handlers_mutex, K_FOREVER);

	for (size_t i = 0; i < ARRAY_SIZE(ep_handlers); i++) {
		if (ep_handlers[i].used && ep_handlers[i].handler.ep == ep) {
			ep_handlers[i].used = false;
			memset(&ep_handlers[i].handler, 0, sizeof(ep_handlers[i].handler));
			k_mutex_unlock(&ep_handlers_mutex);
			return 0;
		}
	}

	k_mutex_unlock(&ep_handlers_mutex);
	return -ENOENT;
}

bool dect_net_l2_cvg_ep_handler_deliver(struct net_if *iface, uint32_t peer_long_rd_id,
					  uint16_t ep, const uint8_t *payload, size_t payload_len)
{
	struct dect_cvg_ep_handler *reg;
	enum dect_cvg_ep_rx_result result;

	k_mutex_lock(&ep_handlers_mutex, K_FOREVER);
	reg = ep_handler_find(ep);
	k_mutex_unlock(&ep_handlers_mutex);

	if (reg == NULL) {
		return false;
	}

	result = reg->rx(iface, peer_long_rd_id, ep, payload, payload_len, reg->user_data);
	if (result == DECT_CVG_EP_RX_DROP) {
		LOG_WRN("CVG EP 0x%04x handler drop from peer 0x%08x", ep, peer_long_rd_id);
	}

	return true;
}

int dect_cvg_ep_send(struct net_if *iface, uint32_t dst_long_rd_id, uint16_t ep,
		     const uint8_t *payload, size_t payload_len)
{
	uint8_t sdu[DECT_L2_SDU_MAX];
	int sdu_len;
	int ret;

	if (iface == NULL || (payload_len > 0U && payload == NULL)) {
		return -EINVAL;
	}

	if (!dect_cvg_ep_is_registrable(ep)) {
		return -EINVAL;
	}

	if (payload_len > DECT_MTU) {
		return -ENOMEM;
	}

	sdu_len = dect_net_l2_cvg_encode_sdu(ep, payload, payload_len, sdu, sizeof(sdu));
	if (sdu_len < 0) {
		return sdu_len;
	}

	ret = dect_net_l2_cvg_dlc_send(iface, dst_long_rd_id, sdu, (size_t)sdu_len);
	if (ret < 0) {
		return ret;
	}

	return sdu_len;
}
