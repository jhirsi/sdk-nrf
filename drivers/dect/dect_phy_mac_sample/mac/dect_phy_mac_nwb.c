/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <string.h>
#include <nrf_modem_dect_phy.h>

#include "dect_app_time.h"
#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_phy_mac_nwb.h"

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_CHANNEL)
#define NWB_KCONFIG_CHANNEL CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_CHANNEL
#else
#define NWB_KCONFIG_CHANNEL 0
#endif

/* The setting that takes the Kconfig value, DECT_NW_BEACON_CHANNEL_NOT_USED of the L2 API */
#define NWB_SETTING_DEFAULT UINT16_MAX

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_TABLE_SIZE)
#define NWB_TABLE_SIZE CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_TABLE_SIZE
#else
#define NWB_TABLE_SIZE 4
#endif
/* Three longest periods of Table 6.4.2.2-1 (4000 ms) */
#define NWB_LIFETIME_MS 12000
#define NWB_MAX_TRIES 2

static struct k_spinlock nwb_lock;
static uint16_t nwb_setting = NWB_SETTING_DEFAULT;
static uint32_t nwb_received;
static struct {
	bool used;
	struct dect_phy_mac_nwb_beacon beacon;
	int64_t seen_ms;
	uint8_t tries;
	bool scanned;
} nwb_table[NWB_TABLE_SIZE];

void dect_phy_mac_nwb_channel_set(uint16_t setting)
{
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	nwb_setting = setting;
	k_spin_unlock(&nwb_lock, key);
}

static uint16_t nwb_first_channel(uint16_t band)
{
	uint16_t maximum = dect_common_utils_channel_max_on_band(band);

	for (uint16_t channel = dect_common_utils_channel_min_on_band(band);
	     channel && channel <= maximum; channel++) {
		if (dect_common_utils_channel_is_supported(band, channel, true)) {
			return channel;
		}
	}
	return 0;
}

uint16_t dect_phy_mac_nwb_channel_get(void)
{
	uint16_t band = dect_common_settings_ref_get()->common.band_nbr;
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);
	int32_t value = nwb_setting == NWB_SETTING_DEFAULT ? NWB_KCONFIG_CHANNEL : nwb_setting;

	k_spin_unlock(&nwb_lock, key);
	if (value == 0) {
		return 0;
	}
	if (value > 0 && dect_common_utils_channel_is_supported(band, value, true)) {
		return value;
	}
	/* A channel that is not on the band takes the first channel of the band */
	return nwb_first_channel(band);
}

bool dect_phy_mac_nwb_channel_setting_valid(uint16_t band, uint16_t setting)
{
	return setting == NWB_SETTING_DEFAULT || setting == 0 ||
	       dect_common_utils_channel_is_supported(band, setting, true);
}

static bool nwb_fresh(int i, int64_t now_ms)
{
	return nwb_table[i].used && now_ms - nwb_table[i].seen_ms <= NWB_LIFETIME_MS;
}

void dect_phy_mac_nwb_observe(const struct dect_phy_mac_nwb_beacon *beacon, int64_t now_ms)
{
	int slot = -1;
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	nwb_received++;
	for (int i = 0; i < NWB_TABLE_SIZE; i++) {
		if (nwb_table[i].used &&
		    nwb_table[i].beacon.long_rd_id == beacon->long_rd_id) {
			slot = i;
			break;
		}
	}
	for (int i = 0; slot < 0 && i < NWB_TABLE_SIZE; i++) {
		if (!nwb_fresh(i, now_ms)) {
			slot = i;
		}
	}
	if (slot < 0) {
		/* The table is full of RDs that were heard lately: keep the strongest ones */
		slot = 0;
		for (int i = 1; i < NWB_TABLE_SIZE; i++) {
			if (nwb_table[i].beacon.rssi_dbm < nwb_table[slot].beacon.rssi_dbm) {
				slot = i;
			}
		}
		if (beacon->rssi_dbm <= nwb_table[slot].beacon.rssi_dbm) {
			k_spin_unlock(&nwb_lock, key);
			return;
		}
	}
	/* The count of tries belongs to the announced target */
	if (!nwb_table[slot].used || nwb_table[slot].beacon.long_rd_id != beacon->long_rd_id ||
	    nwb_table[slot].beacon.next_channel != beacon->next_channel) {
		nwb_table[slot].tries = 0;
	}
	/* A new Network Beacon is new information about the cluster */
	nwb_table[slot].scanned = false;
	nwb_table[slot].used = true;
	nwb_table[slot].beacon = *beacon;
	nwb_table[slot].seen_ms = now_ms;
	k_spin_unlock(&nwb_lock, key);
}

static void nwb_channel_add(uint16_t *channels, int max_count, int *count, uint16_t channel)
{
	if (!channel) {
		return;
	}
	for (int i = 0; i < *count; i++) {
		if (channels[i] == channel) {
			return;
		}
	}
	if (*count < max_count) {
		channels[(*count)++] = channel;
	}
}

int dect_phy_mac_nwb_cluster_channels_get(uint16_t *channels, int max_count, int64_t now_ms)
{
	int count = 0;
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	for (int i = 0; i < NWB_TABLE_SIZE; i++) {
		if (!nwb_fresh(i, now_ms)) {
			continue;
		}
		nwb_channel_add(channels, max_count, &count, nwb_table[i].beacon.next_channel);
		nwb_channel_add(channels, max_count, &count, nwb_table[i].beacon.current_channel);
	}
	k_spin_unlock(&nwb_lock, key);
	return count;
}

bool dect_phy_mac_nwb_target_get(uint64_t not_before, int64_t now_ms, uint32_t only_rd_id,
				 uint16_t *channel, uint64_t *beacon_time, uint32_t *long_rd_id)
{
	bool found = false;
	uint64_t best = 0;
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	for (int i = 0; i < NWB_TABLE_SIZE; i++) {
		const struct dect_phy_mac_nwb_beacon *beacon = &nwb_table[i].beacon;
		uint64_t period = MS_TO_MODEM_TICKS(beacon->cluster_period_ms);
		uint64_t time;

		if (!nwb_fresh(i, now_ms) || nwb_table[i].tries >= NWB_MAX_TRIES ||
		    nwb_table[i].scanned || !beacon->next_channel || !period ||
		    (only_rd_id && beacon->long_rd_id != only_rd_id)) {
			continue;
		}
		time = beacon->rx_time + US_TO_MODEM_TICKS((uint64_t)beacon->time_to_next_us);
		if (time < not_before) {
			/* The Cluster Beacons repeat with the period of the cluster */
			time += DIV_ROUND_UP(not_before - time, period) * period;
		}
		if (!found || time < best) {
			found = true;
			best = time;
			*channel = beacon->next_channel;
			*long_rd_id = beacon->long_rd_id;
		}
	}
	k_spin_unlock(&nwb_lock, key);
	if (found) {
		*beacon_time = best;
	}
	return found;
}

void dect_phy_mac_nwb_target_failed(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	for (int i = 0; i < NWB_TABLE_SIZE; i++) {
		if (nwb_table[i].used && nwb_table[i].beacon.long_rd_id == long_rd_id) {
			if (++nwb_table[i].tries >= NWB_MAX_TRIES) {
				nwb_table[i].used = false;
			}
		}
	}
	k_spin_unlock(&nwb_lock, key);
}

void dect_phy_mac_nwb_target_scanned(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	for (int i = 0; i < NWB_TABLE_SIZE; i++) {
		if (nwb_table[i].used && nwb_table[i].beacon.long_rd_id == long_rd_id) {
			nwb_table[i].scanned = true;
		}
	}
	k_spin_unlock(&nwb_lock, key);
}

void dect_phy_mac_nwb_status_print(dect_phy_mac_print_fn print, const void *context,
				   int64_t now_ms)
{
	uint16_t channel = dect_phy_mac_nwb_channel_get();
	bool any = false;
	k_spinlock_key_t key;

	print(context, "Network Beacons:");
	if (channel) {
		print(context, "  Channel: %u (fixed)", channel);
	} else {
		print(context, "  Channel: the cluster channel");
	}
	key = k_spin_lock(&nwb_lock);
	print(context, "  Received: %u", nwb_received);
	for (int i = 0; i < NWB_TABLE_SIZE; i++) {
		const struct dect_phy_mac_nwb_beacon *beacon = &nwb_table[i].beacon;

		if (!nwb_table[i].used) {
			continue;
		}
		if (!any) {
			print(context, "  Table (%d entries):", NWB_TABLE_SIZE);
			any = true;
		}
		print(context, "    Long RD ID %u (0x%08x): next cluster channel %u, period %u ms",
		      beacon->long_rd_id, beacon->long_rd_id, beacon->next_channel,
		      beacon->cluster_period_ms);
		print(context, "      Heard on channel %u, RSSI %d dBm, %lld ms ago%s",
		      beacon->channel, beacon->rssi_dbm, now_ms - nwb_table[i].seen_ms,
		      nwb_fresh(i, now_ms) ? "" : " (expired)");
		if (beacon->current_channel) {
			print(context, "      Current cluster channel %u", beacon->current_channel);
		}
		print(context, "      Scan tries %u of %d%s", nwb_table[i].tries, NWB_MAX_TRIES,
		      nwb_table[i].scanned ? ", scanned" : "");
	}
	k_spin_unlock(&nwb_lock, key);
	if (!any) {
		print(context, "  Table: empty");
	}
}

void dect_phy_mac_nwb_clear(void)
{
	k_spinlock_key_t key = k_spin_lock(&nwb_lock);

	memset(nwb_table, 0, sizeof(nwb_table));
	nwb_received = 0;
	k_spin_unlock(&nwb_lock, key);
}

uint32_t dect_phy_mac_nwb_received_count(void)
{
	return nwb_received;
}
