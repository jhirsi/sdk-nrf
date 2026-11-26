/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include "dect_phy_mac_radio.h"

int dect_phy_mac_radio_reserve(const struct dect_phy_mac_radio_window *window,
			     dect_phy_mac_radio_token_t *token)
{
	return dect_radio_resource_ctrl_reserve(window, token);
}

int dect_phy_mac_radio_reserve_next(struct dect_phy_mac_radio_window *window,
				   uint64_t latest_start, uint64_t step,
				   dect_phy_mac_radio_token_t *token)
{
	return dect_radio_resource_ctrl_reserve_next(window, latest_start, step, token);
}

bool dect_phy_mac_radio_available(const struct dect_phy_mac_radio_window *window)
{
	return dect_radio_resource_ctrl_available(window);
}

int dect_phy_mac_radio_replan(dect_phy_mac_radio_token_t token,
			    const struct dect_phy_mac_radio_window *window)
{
	return dect_radio_resource_ctrl_replan(token, window);
}

int dect_phy_mac_radio_acquire(dect_phy_mac_radio_token_t reservation,
			     const struct dect_phy_mac_radio_window *window,
			     dect_phy_mac_radio_token_t *token)
{
	return dect_radio_resource_ctrl_acquire(reservation, window, token);
}

int dect_phy_mac_radio_submitted(dect_phy_mac_radio_token_t token)
{
	return dect_radio_resource_ctrl_submitted(token);
}

int dect_phy_mac_radio_cancel(dect_phy_mac_radio_token_t token)
{
	return dect_radio_resource_ctrl_cancel(token);
}

void dect_phy_mac_radio_release(uint64_t reservation)
{
	dect_radio_resource_ctrl_release(reservation);
}

void dect_phy_mac_radio_parent_retire(uint32_t link_id)
{
	dect_radio_resource_ctrl_parent_retire(link_id);
}

int dect_phy_mac_radio_complete(dect_phy_mac_radio_token_t token)
{
	return dect_radio_resource_ctrl_complete(token);
}

int dect_phy_mac_radio_prepare(uint64_t reservation, uint32_t handle, uint64_t start,
			       uint64_t duration, uint16_t channel, uint64_t *cookie)
{
	return dect_radio_resource_ctrl_prepare(reservation, handle, start, duration, channel,
					       cookie);
}

void dect_phy_mac_radio_rx_shorten(uint64_t reservation, uint32_t handle, uint64_t end)
{
	dect_radio_resource_ctrl_rx_shorten(reservation, handle, end);
}

void dect_phy_mac_radio_retire(uint64_t cookie)
{
	dect_radio_resource_ctrl_retire(cookie);
}

void dect_phy_mac_radio_status_get(struct dect_phy_mac_radio_status *status)
{
	dect_radio_resource_ctrl_status_get(status);
}

bool dect_phy_mac_radio_role_active(enum dect_phy_mac_radio_role role)
{
	return dect_radio_resource_ctrl_role_active(role);
}
