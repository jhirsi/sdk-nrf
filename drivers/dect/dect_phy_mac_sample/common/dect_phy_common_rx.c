/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <nrf_modem_dect_phy.h>

#include "dect_phy_common_rx.h"
#include "dect_phy_mac_stats.h"

/* Phy handle to channel mapping table */
static struct {
	uint32_t handle;
	uint16_t channel;
	bool valid;
} phy_handle_to_channel_map[DECT_PHY_COMMON_RX_OP_HANDLES_MAX];
static uint16_t current_phy_handle_insert_index;
static struct k_spinlock channel_map_lock;

static void dect_phy_common_rx_op_handle_to_channel_set(uint32_t handle, uint16_t channel)
{
	int insert_index;
	bool already_in_table = false;
	k_spinlock_key_t key = k_spin_lock(&channel_map_lock);

	if (current_phy_handle_insert_index == DECT_PHY_COMMON_RX_OP_HANDLES_MAX) {
		current_phy_handle_insert_index = 0;
	}
	insert_index = current_phy_handle_insert_index;

	for (int i = 0; i < DECT_PHY_COMMON_RX_OP_HANDLES_MAX; i++) {
		if (phy_handle_to_channel_map[i].valid &&
		    phy_handle_to_channel_map[i].handle == handle) {
			insert_index = i;
			already_in_table = true;
			break;
		}
	}

	phy_handle_to_channel_map[insert_index].handle = handle;
	phy_handle_to_channel_map[insert_index].channel = channel;
	phy_handle_to_channel_map[insert_index].valid = true;

	if (!already_in_table) {
		current_phy_handle_insert_index++;
	}
	k_spin_unlock(&channel_map_lock, key);
}

int dect_phy_common_rx_op_handle_to_channel_get(uint32_t handle, uint16_t *channel_out)
{
	k_spinlock_key_t key = k_spin_lock(&channel_map_lock);

	for (int i = 0; i < DECT_PHY_COMMON_RX_OP_HANDLES_MAX; i++) {
		if (phy_handle_to_channel_map[i].valid &&
		    phy_handle_to_channel_map[i].handle == handle) {
			*channel_out = phy_handle_to_channel_map[i].channel;
			k_spin_unlock(&channel_map_lock, key);
			return 0;
		}
	}
	k_spin_unlock(&channel_map_lock, key);
	return -1;
}

int dect_phy_common_rx_op(const struct nrf_modem_dect_phy_rx_params *rx)
{
	int err;

	dect_phy_common_rx_op_handle_to_channel_set(rx->handle, rx->carrier);
	err = nrf_modem_dect_phy_rx(rx);
	if (!err) {
		dect_phy_mac_stats_mdm_op_submitted(rx->handle, 0);
	}

	return err;
}
