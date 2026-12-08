/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>

#include "dect_phy_mac_slot_status.h"

#define SLOT_MASK ((uint32_t)((1U << DECT_PHY_MAC_SLOT_STATUS_SLOTS) - 1U))

struct slot_state {
	uint8_t class;
	uint64_t measured_ms;
};

static struct {
	struct k_spinlock lock;
	bool active;
	uint16_t band;
	int free_threshold;
	int busy_threshold;
	struct slot_state slots[DECT_PHY_MAC_SLOT_STATUS_SLOTS];
} status;

uint32_t dect_phy_mac_slot_status_scan_valid_ms(uint16_t band)
{
	/* ETSI TS 103 636-4 V2.2.1 Table 7.3-1 */
	switch (band) {
	case 1:
	case 2:
	case 9:
	case 22:
	case 23:
		return 300U * MSEC_PER_SEC;
	default:
		return 600U * MSEC_PER_SEC;
	}
}

int dect_phy_mac_slot_status_busy_threshold(uint16_t band, int max_tx_power_dbm)
{
	/* ETSI TS 103 636-4 V2.2.1 Table 7.2-1 */
	bool protected_band = band == 1 || band == 2 || band == 9 || band == 22 || band == 23;

	return (protected_band ? -52 : -40) - max_tx_power_dbm;
}

uint8_t dect_phy_mac_slot_status_first_run(uint32_t mask, uint8_t max_len, uint8_t *first_slot)
{
	uint8_t length = 0;

	for (uint8_t i = 0; i < DECT_PHY_MAC_SLOT_STATUS_SLOTS; i++) {
		if (!(mask & BIT(i))) {
			if (length) {
				break;
			}
			continue;
		}
		if (!length) {
			*first_slot = i;
		}
		if (++length == max_len) {
			break;
		}
	}
	return length;
}

uint32_t dect_phy_mac_slot_status_pro_time_ms(void)
{
	return CONFIG_DECT_PHY_MAC_SAMPLE_SA_PRO_TIME_MS;
}

static uint32_t refresh_margin_ms(void)
{
	return dect_phy_mac_slot_status_scan_valid_ms(status.band) / 10U;
}

void dect_phy_mac_slot_status_start(uint16_t band, int free_threshold, int busy_threshold)
{
	k_spinlock_key_t key = k_spin_lock(&status.lock);

	memset(status.slots, 0, sizeof(status.slots));
	status.band = band;
	status.free_threshold = free_threshold;
	status.busy_threshold = busy_threshold;
	status.active = true;
	k_spin_unlock(&status.lock, key);
}

void dect_phy_mac_slot_status_stop(void)
{
	k_spinlock_key_t key = k_spin_lock(&status.lock);

	memset(status.slots, 0, sizeof(status.slots));
	status.active = false;
	k_spin_unlock(&status.lock, key);
}

bool dect_phy_mac_slot_status_active(void)
{
	return status.active;
}

int dect_phy_mac_slot_status_record(uint8_t first_slot, uint8_t slot_count,
				    const int8_t *subslot_high, uint64_t now_ms)
{
	int updated = 0;
	k_spinlock_key_t key;

	if (!subslot_high || !slot_count ||
	    first_slot + slot_count > DECT_PHY_MAC_SLOT_STATUS_SLOTS) {
		return -EINVAL;
	}
	key = k_spin_lock(&status.lock);
	if (!status.active) {
		k_spin_unlock(&status.lock, key);
		return -EPERM;
	}
	for (int i = 0; i < slot_count; i++) {
		int8_t first = subslot_high[2 * i];
		int8_t second = subslot_high[2 * i + 1];
		struct slot_state *slot = &status.slots[first_slot + i];
		int high;

		if (first == DECT_PHY_MAC_SLOT_STATUS_NOT_MEASURED ||
		    second == DECT_PHY_MAC_SLOT_STATUS_NOT_MEASURED) {
			continue;
		}
		high = MAX(first, second);
		if (high > status.busy_threshold) {
			slot->class = DECT_PHY_MAC_SLOT_BUSY;
		} else if (high <= status.free_threshold) {
			slot->class = DECT_PHY_MAC_SLOT_FREE;
		} else {
			slot->class = DECT_PHY_MAC_SLOT_POSSIBLE;
		}
		slot->measured_ms = now_ms;
		updated++;
	}
	k_spin_unlock(&status.lock, key);
	return updated;
}

enum dect_phy_mac_slot_class dect_phy_mac_slot_status_class(uint8_t slot)
{
	enum dect_phy_mac_slot_class class;
	k_spinlock_key_t key;

	if (slot >= DECT_PHY_MAC_SLOT_STATUS_SLOTS) {
		return DECT_PHY_MAC_SLOT_UNKNOWN;
	}
	key = k_spin_lock(&status.lock);
	class = status.slots[slot].class;
	k_spin_unlock(&status.lock, key);
	return class;
}

/* The caller holds the lock. A slot that was measured at or before now has an age. */
static uint64_t slot_age_ms(const struct slot_state *slot, uint64_t now_ms)
{
	return now_ms > slot->measured_ms ? now_ms - slot->measured_ms : 0;
}

bool dect_phy_mac_slot_status_fresh(uint8_t slot, uint64_t now_ms)
{
	bool fresh;
	k_spinlock_key_t key;

	if (slot >= DECT_PHY_MAC_SLOT_STATUS_SLOTS) {
		return false;
	}
	key = k_spin_lock(&status.lock);
	fresh = status.slots[slot].class != DECT_PHY_MAC_SLOT_UNKNOWN &&
		slot_age_ms(&status.slots[slot], now_ms) < dect_phy_mac_slot_status_pro_time_ms();
	k_spin_unlock(&status.lock, key);
	return fresh;
}

bool dect_phy_mac_slot_status_needs_measure(uint8_t slot, uint64_t now_ms)
{
	return slot < DECT_PHY_MAC_SLOT_STATUS_SLOTS &&
	       dect_phy_mac_slot_status_class(slot) != DECT_PHY_MAC_SLOT_BUSY &&
	       !dect_phy_mac_slot_status_fresh(slot, now_ms);
}

uint32_t dect_phy_mac_slot_status_stale_mask(uint64_t now_ms, uint32_t excluded_mask,
					     uint32_t age_ms)
{
	uint32_t mask = 0;
	k_spinlock_key_t key = k_spin_lock(&status.lock);

	for (int i = 0; status.active && i < DECT_PHY_MAC_SLOT_STATUS_SLOTS; i++) {
		const struct slot_state *slot = &status.slots[i];

		if ((excluded_mask & BIT(i)) || slot->class == DECT_PHY_MAC_SLOT_BUSY) {
			continue;
		}
		if (slot->class == DECT_PHY_MAC_SLOT_UNKNOWN ||
		    slot_age_ms(slot, now_ms) >= age_ms) {
			mask |= BIT(i);
		}
	}
	k_spin_unlock(&status.lock, key);
	return mask;
}

bool dect_phy_mac_slot_status_scan_valid(uint64_t now_ms, uint32_t excluded_mask)
{
	uint32_t valid_ms;
	bool measured = false;
	bool valid;
	k_spinlock_key_t key = k_spin_lock(&status.lock);

	valid_ms = dect_phy_mac_slot_status_scan_valid_ms(status.band);
	valid = status.active;
	for (int i = 0; valid && i < DECT_PHY_MAC_SLOT_STATUS_SLOTS; i++) {
		const struct slot_state *slot = &status.slots[i];

		if (excluded_mask & BIT(i)) {
			continue;
		}
		if (slot->class != DECT_PHY_MAC_SLOT_UNKNOWN) {
			measured = true;
		}
		if (slot->class == DECT_PHY_MAC_SLOT_BUSY) {
			continue;
		}
		if (slot->class == DECT_PHY_MAC_SLOT_UNKNOWN ||
		    slot_age_ms(slot, now_ms) >= valid_ms) {
			valid = false;
		}
	}
	k_spin_unlock(&status.lock, key);
	return valid && measured;
}

uint32_t dect_phy_mac_slot_status_refresh_in_ms(uint64_t now_ms, uint32_t excluded_mask)
{
	uint32_t valid_ms = dect_phy_mac_slot_status_scan_valid_ms(status.band);
	uint32_t margin = refresh_margin_ms();
	uint64_t oldest = 0;
	bool any = false;
	k_spinlock_key_t key;

	if (!dect_phy_mac_slot_status_scan_valid(now_ms, excluded_mask)) {
		return 0;
	}
	key = k_spin_lock(&status.lock);
	for (int i = 0; i < DECT_PHY_MAC_SLOT_STATUS_SLOTS; i++) {
		const struct slot_state *slot = &status.slots[i];

		if ((excluded_mask & BIT(i)) || slot->class == DECT_PHY_MAC_SLOT_BUSY ||
		    slot->class == DECT_PHY_MAC_SLOT_UNKNOWN) {
			continue;
		}
		oldest = MAX(oldest, slot_age_ms(slot, now_ms));
		any = true;
	}
	k_spin_unlock(&status.lock, key);
	if (!any) {
		return UINT32_MAX;
	}
	if (oldest + margin >= valid_ms) {
		return 0;
	}
	return valid_ms - margin - (uint32_t)oldest;
}

bool dect_phy_mac_slot_status_candidates(uint64_t now_ms, uint32_t excluded_mask,
					 uint32_t *free_mask, uint32_t *possible_mask)
{
	uint32_t free_slots = 0;
	uint32_t possible_slots = 0;
	bool valid = dect_phy_mac_slot_status_scan_valid(now_ms, excluded_mask);
	k_spinlock_key_t key = k_spin_lock(&status.lock);

	for (int i = 0; valid && i < DECT_PHY_MAC_SLOT_STATUS_SLOTS; i++) {
		if (excluded_mask & BIT(i)) {
			continue;
		}
		if (status.slots[i].class == DECT_PHY_MAC_SLOT_FREE) {
			free_slots |= BIT(i);
		} else if (status.slots[i].class == DECT_PHY_MAC_SLOT_POSSIBLE) {
			possible_slots |= BIT(i);
		}
	}
	k_spin_unlock(&status.lock, key);
	*free_mask = free_slots & SLOT_MASK;
	*possible_mask = possible_slots & SLOT_MASK;
	return valid;
}
