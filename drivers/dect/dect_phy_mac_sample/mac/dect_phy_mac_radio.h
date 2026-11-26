/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_RADIO_H
#define DECT_PHY_MAC_RADIO_H

#include <dect_radio_resource_ctrl.h>

/* Preserve the shell MAC API while all adapters share one admission domain. */
#define dect_phy_mac_radio_role dect_radio_resource_ctrl_role
#define dect_phy_mac_radio_owner dect_radio_resource_ctrl_owner
#define dect_phy_mac_radio_window dect_radio_resource_ctrl_window
#define dect_phy_mac_radio_status dect_radio_resource_ctrl_status
#define DECT_PHY_MAC_RADIO_PARENT DECT_RADIO_RESOURCE_CTRL_PARENT
#define DECT_PHY_MAC_RADIO_CLUSTER DECT_RADIO_RESOURCE_CTRL_CLUSTER
#define DECT_PHY_MAC_RADIO_DISCOVERY DECT_RADIO_RESOURCE_CTRL_DISCOVERY
typedef dect_radio_resource_ctrl_token_t dect_phy_mac_radio_token_t;

/* A reservation is an exclusive envelope, including its transition allowances. */
int dect_phy_mac_radio_reserve(const struct dect_phy_mac_radio_window *window,
			     dect_phy_mac_radio_token_t *token);
/* Atomic earliest-fit search on a caller-selected timing grid (at most 1024 candidates). */
int dect_phy_mac_radio_reserve_next(struct dect_phy_mac_radio_window *window,
				   uint64_t latest_start, uint64_t step,
				   dect_phy_mac_radio_token_t *token);
/* Advisory check only; callers still need atomic admission before submission. */
bool dect_phy_mac_radio_available(const struct dect_phy_mac_radio_window *window);
/* Replanning is atomic and never moves already acquired operations. */
int dect_phy_mac_radio_replan(dect_phy_mac_radio_token_t token,
			    const struct dect_phy_mac_radio_window *window);
/* Acquire a single operation inside one occurrence of an admitted reservation. */
int dect_phy_mac_radio_acquire(dect_phy_mac_radio_token_t reservation,
			     const struct dect_phy_mac_radio_window *window,
			     dect_phy_mac_radio_token_t *token);
/* Mark submitted before calling the modem; complete also handles API rejection. */
int dect_phy_mac_radio_submitted(dect_phy_mac_radio_token_t token);
/* Submitted operations remain exclusive until completion, including after cancel. */
int dect_phy_mac_radio_cancel(dect_phy_mac_radio_token_t token);
/* Scheduler cleanup for a one-shot queued reservation; submitted descendants stay pinned. */
void dect_phy_mac_radio_release(uint64_t reservation);
/* Invalidate future link work without freeing already submitted airtime. */
void dect_phy_mac_radio_parent_retire(uint32_t link_id);
int dect_phy_mac_radio_complete(dect_phy_mac_radio_token_t token);
/* Scheduler adapter: acquire and pin a concrete operation before modem submission. */
int dect_phy_mac_radio_prepare(uint64_t reservation, uint32_t handle, uint64_t start,
			       uint64_t duration, uint16_t channel, uint64_t *cookie);
/* Only for RX known to stop at a received unicast PDC or confirmed cancellation.
 * The submitted prefix stays pinned until its normal completion.
 */
void dect_phy_mac_radio_rx_shorten(uint64_t reservation, uint32_t handle, uint64_t end);
void dect_phy_mac_radio_retire(uint64_t cookie);
void dect_phy_mac_radio_status_get(struct dect_phy_mac_radio_status *status);
bool dect_phy_mac_radio_role_active(enum dect_phy_mac_radio_role role);

#endif /* DECT_PHY_MAC_RADIO_H */
