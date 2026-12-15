/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <stdint.h>
#include <string.h>
#include <nrf_modem_dect_phy.h>

#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_mac_sample_log.h"

#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_link.h"

#define LINK_PEERS (DECT_PHY_MAC_FT_ASSOC_MAX_PTS + DECT_PHY_MAC_MAX_PARENTS)

/* Path loss average in 0.5 dB << LINK_Q, weighted by the time since the previous sample */
#define LINK_Q		     12
#define LINK_PATH_LOSS_TAU_MS 1000

/* MCS steps from the HARQ results, as in the dect_phy_raw driver */
#define LINK_MCS_MAX		4
#define LINK_ACK_UP_THRESHOLD	5
#define LINK_ACK_UP_EXTRA	3
#define LINK_NACK_DOWN_THRESHOLD 2
/* Hold off RX-SNR MCS climb after a HARQ NACK so HARQ adaptation stays in control */
#define LINK_RX_UP_HOLDOFF_MS	5000

/* Lowest SNR (dB) of the received packets for MCS n. Starting values; calibrate on target. */
static const int8_t link_mcs_min_snr_db[LINK_MCS_MAX + 1] = {INT8_MIN, 6, 10, 14, 20};

struct link_peer {
	uint32_t long_rd_id;
	int32_t path_loss_q; /* Peer TX power minus RSSI */
	uint32_t rx_ms;
	uint32_t power_ms;
	uint32_t nack_ms;
	int16_t snr_x4;
	int8_t tx_dbm;
	uint8_t mcs;
	uint8_t ack_streak;
	uint8_t nack_streak;
	uint8_t rx_up_streak;
	uint8_t in_use: 1;
	uint8_t path_loss_valid: 1;
	uint8_t snr_valid: 1;
	uint8_t power_valid: 1;
	uint8_t mcs_valid: 1;
	uint8_t last_rx_rssi_valid: 1;
	uint8_t dropped_recently: 1;
	int16_t last_rx_rssi_2;
	int16_t last_rx_snr_x4;
	int8_t last_rx_peer_tx_dbm;
};

static struct k_spinlock link_lock;
static struct link_peer link_peers[LINK_PEERS];

/* Time since then_ms. A stamp taken in another context can be a few ms later than now_ms, which
 * is no age at all and must not wrap around to about 49 days.
 */
static uint32_t link_age_ms(uint32_t now_ms, uint32_t then_ms)
{
	return (int32_t)(now_ms - then_ms) < 0 ? 0 : now_ms - then_ms;
}

/* Takes a free entry, or the one with the oldest RX when none is free */
static struct link_peer *link_peer_get_locked(uint32_t long_rd_id, bool create, uint32_t now_ms)
{
	struct link_peer *free_peer = NULL;
	struct link_peer *oldest = NULL;
	struct link_peer *peer;

	for (int i = 0; i < ARRAY_SIZE(link_peers); i++) {
		peer = &link_peers[i];
		if (!peer->in_use) {
			if (free_peer == NULL) {
				free_peer = peer;
			}
		} else if (peer->long_rd_id == long_rd_id) {
			return peer;
		} else if (oldest == NULL || (int32_t)(peer->rx_ms - oldest->rx_ms) < 0) {
			oldest = peer;
		}
	}
	if (!create) {
		return NULL;
	}
	peer = (free_peer != NULL) ? free_peer : oldest;
	memset(peer, 0, sizeof(*peer));
	peer->in_use = 1;
	peer->long_rd_id = long_rd_id;
	peer->rx_ms = now_ms;
	return peer;
}

/* The setting, limited by the power class of the modem band */
static int8_t link_max_tx_dbm(void)
{
	return MIN(dect_common_settings_ref_get()->tx.power_dbm,
		   dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get());
}

static uint8_t link_mcs_ceiling(const struct link_peer *peer)
{
	uint8_t mcs = 0;

	for (uint8_t i = 1; i < ARRAY_SIZE(link_mcs_min_snr_db); i++) {
		if (peer->snr_x4 / 4 >= link_mcs_min_snr_db[i]) {
			mcs = i;
		}
	}
	return MIN(mcs, dect_common_settings_ref_get()->tx.mcs);
}

/* The PHY power step at or above the target, at most the maximum */
static int8_t link_power_quantize(int32_t target, int8_t max_dbm)
{
	int8_t min_dbm = MIN(CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_MIN_TX_DBM, max_dbm);
	uint8_t idx;
	int8_t dbm;

	target = CLAMP(target, min_dbm, max_dbm);
	idx = dect_common_utils_dbm_to_phy_tx_power((int8_t)target);
	dbm = dect_common_utils_phy_tx_power_to_dbm(idx);
	while (dbm > max_dbm && idx > 0) {
		dbm = dect_common_utils_phy_tx_power_to_dbm(--idx);
	}
	return dbm;
}

static int32_t link_ewma_step(int32_t avg, int32_t sample, uint32_t dt_ms, uint32_t tau_ms)
{
	return avg + (int32_t)(((int64_t)(sample - avg) * dt_ms) / (tau_ms + dt_ms));
}

/* Returns true when the TX power changed */
static bool link_power_update_locked(struct link_peer *peer, uint32_t now_ms)
{
	int8_t max_dbm = link_max_tx_dbm();
	int32_t target_2 = 2 * CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_EXPECTED_RSSI_DBM +
			   peer->path_loss_q / (1 << LINK_Q);
	int32_t target = target_2 / 2;
	int8_t quantized = link_power_quantize(target, max_dbm);
	int8_t old = peer->tx_dbm;

	peer->power_ms = now_ms;
	if (!peer->power_valid || peer->tx_dbm > max_dbm) {
		/* The first packet of the peer, or a lowered L2 maximum: set at once */
		bool first = !peer->power_valid;

		peer->tx_dbm = quantized;
		peer->power_valid = 1;
		return first || peer->tx_dbm != old;
	}
	/*
	 * Hysteresis on the unrounded target: PHY power steps are 3 to 10 dB apart, so comparing
	 * steps would flip between two of them when the target sits between. Up needs the target
	 * a hysteresis above the current step, down a hysteresis below the lower step.
	 */
	if (quantized > peer->tx_dbm) {
		/* Up at once so the link holds */
		if (target_2 - 2 * peer->tx_dbm >=
			    2 * CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_HYSTERESIS_DB ||
		    target >= max_dbm) {
			peer->tx_dbm = quantized;
		}
	} else {
		/* Down one PHY power step per update */
		uint8_t idx = dect_common_utils_dbm_to_phy_tx_power(peer->tx_dbm);
		int8_t lower = (idx > 0) ? dect_common_utils_phy_tx_power_to_dbm(idx - 1)
					 : peer->tx_dbm;

		if (lower < peer->tx_dbm && lower >= quantized &&
		    2 * lower - target_2 >= 2 * CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_HYSTERESIS_DB) {
			peer->tx_dbm = lower;
		}
	}
	return peer->tx_dbm != old;
}

void dect_phy_mac_link_rx(uint32_t long_rd_id, int8_t peer_tx_dbm, int16_t rssi_2,
			  int16_t snr_x4)
{
	bool rssi_valid = rssi_2 != NRF_MODEM_DECT_PHY_RSSI2_NOT_MEASURED;
	bool snr_valid = snr_x4 != NRF_MODEM_DECT_PHY_SNR_NOT_MEASURED;
	uint32_t now_ms = k_uptime_get_32();
	bool power_changed = false;
	bool power_first = false;
	bool mcs_changed = false;
	bool mcs_first = false;
	struct link_peer *peer;
	k_spinlock_key_t key;
	int8_t old_dbm = 0;
	uint8_t old_mcs = 0;
	struct link_peer copy;
	bool stale;

	if (!rssi_valid && !snr_valid) {
		return;
	}
	key = k_spin_lock(&link_lock);
	peer = link_peer_get_locked(long_rd_id, true, now_ms);
	stale = link_age_ms(now_ms, peer->rx_ms) > CONFIG_DECT_PHY_MAC_SAMPLE_LINK_MAX_AGE_MS;
	if (rssi_valid) {
		int32_t sample_q = (2 * peer_tx_dbm - rssi_2) * (1 << LINK_Q);

		if (!peer->path_loss_valid || stale) {
			peer->path_loss_q = sample_q;
		} else {
			peer->path_loss_q = link_ewma_step(peer->path_loss_q, sample_q,
							   link_age_ms(now_ms, peer->rx_ms),
							   LINK_PATH_LOSS_TAU_MS);
		}
		peer->path_loss_valid = 1;
		peer->last_rx_rssi_2 = rssi_2;
		peer->last_rx_rssi_valid = 1;
	}
	if (snr_valid) {
		uint8_t ceiling;

		peer->last_rx_snr_x4 = snr_x4;
		if (!peer->snr_valid || stale) {
			peer->snr_x4 = snr_x4;
		} else {
			peer->snr_x4 += (snr_x4 - peer->snr_x4) / 4;
		}
		peer->snr_valid = 1;
		ceiling = link_mcs_ceiling(peer);
		old_mcs = peer->mcs;
		if (!peer->mcs_valid || peer->mcs > ceiling) {
			/* The first packet of the peer starts at the MCS for its SNR */
			mcs_first = !peer->mcs_valid;
			mcs_changed = true;
			peer->mcs = ceiling;
			peer->mcs_valid = 1;
			peer->rx_up_streak = 0;
		} else if (peer->mcs < ceiling &&
			   (!peer->dropped_recently ||
			    link_age_ms(now_ms, peer->nack_ms) >= LINK_RX_UP_HOLDOFF_MS)) {
			/* Recover MCS on sustained high-SNR RX when HARQ is idle (e.g. SA burst) */
			uint8_t need = LINK_ACK_UP_THRESHOLD +
				       (peer->dropped_recently ? LINK_ACK_UP_EXTRA : 0);

			if (peer->rx_up_streak < UINT8_MAX) {
				peer->rx_up_streak++;
			}
			if (peer->rx_up_streak >= need) {
				peer->mcs++;
				peer->rx_up_streak = 0;
				peer->dropped_recently = 0;
				mcs_changed = true;
			}
		} else {
			peer->rx_up_streak = 0;
		}
	}
	peer->rx_ms = now_ms;
	peer->last_rx_peer_tx_dbm = peer_tx_dbm;
	if (peer->path_loss_valid &&
	    (!peer->power_valid ||
	     now_ms - peer->power_ms >= CONFIG_DECT_PHY_MAC_SAMPLE_LINK_UPDATE_INTERVAL_MS)) {
		power_first = !peer->power_valid;
		old_dbm = peer->tx_dbm;
		power_changed = link_power_update_locked(peer, now_ms);
	}
	copy = *peer;
	k_spin_unlock(&link_lock, key);

	if (power_changed) {
		if (power_first) {
			dect_mac_print("Link to RD ID %u: TX power %d dBm (path loss %d dB)",
				       long_rd_id, copy.tx_dbm, copy.path_loss_q / (2 << LINK_Q));
		} else {
			dect_mac_print("Link to RD ID %u: TX power %d -> %d dBm (path loss %d dB)",
				       long_rd_id, old_dbm, copy.tx_dbm,
				       copy.path_loss_q / (2 << LINK_Q));
		}
	}
	if (mcs_first) {
		dect_mac_print("Link to RD ID %u: MCS %u (SNR %d dB)", long_rd_id, copy.mcs,
			       copy.snr_x4 / 4);
	} else if (mcs_changed) {
		dect_mac_print("Link to RD ID %u: MCS %u -> %u (SNR %d dB)", long_rd_id, old_mcs,
			       copy.mcs, copy.snr_x4 / 4);
	}
}

void dect_phy_mac_link_harq_result(uint32_t long_rd_id, bool ack)
{
	uint32_t now_ms = k_uptime_get_32();
	k_spinlock_key_t key = k_spin_lock(&link_lock);
	struct link_peer *peer = link_peer_get_locked(long_rd_id, false, 0);
	uint8_t ceiling;
	uint8_t old_mcs;
	uint8_t new_mcs;

	if (peer == NULL || !peer->mcs_valid) {
		k_spin_unlock(&link_lock, key);
		return;
	}
	ceiling = link_mcs_ceiling(peer);
	old_mcs = peer->mcs;
	if (ack) {
		uint8_t need = LINK_ACK_UP_THRESHOLD +
			       (peer->dropped_recently ? LINK_ACK_UP_EXTRA : 0);

		peer->nack_streak = 0;
		if (peer->ack_streak < UINT8_MAX) {
			peer->ack_streak++;
		}
		if (peer->ack_streak >= need && peer->mcs < ceiling) {
			peer->mcs++;
			peer->ack_streak = 0;
			peer->rx_up_streak = 0;
			peer->dropped_recently = 0;
		}
	} else {
		peer->ack_streak = 0;
		peer->rx_up_streak = 0;
		peer->nack_ms = now_ms;
		if (peer->nack_streak < UINT8_MAX) {
			peer->nack_streak++;
		}
		if (peer->nack_streak >= LINK_NACK_DOWN_THRESHOLD && peer->mcs > 0) {
			peer->mcs--;
			peer->nack_streak = 0;
			peer->dropped_recently = 1;
		}
	}
	peer->mcs = MIN(peer->mcs, ceiling);
	new_mcs = peer->mcs;
	k_spin_unlock(&link_lock, key);

	if (new_mcs != old_mcs) {
		dect_mac_print("Link to RD ID %u: MCS %u -> %u (HARQ %s)", long_rd_id, old_mcs,
			       new_mcs, ack ? "ACKs" : "NACKs");
	}
}

int8_t dect_phy_mac_link_tx_power_get(uint32_t long_rd_id, int8_t max_dbm)
{
	k_spinlock_key_t key = k_spin_lock(&link_lock);
	struct link_peer *peer = link_peer_get_locked(long_rd_id, false, 0);
	int8_t dbm = (peer != NULL && peer->power_valid) ? MIN(peer->tx_dbm, max_dbm) : max_dbm;

	k_spin_unlock(&link_lock, key);
	return dbm;
}

int8_t dect_phy_mac_link_retx_tx_power_get(uint32_t long_rd_id, int8_t max_dbm, uint8_t retx)
{
	int8_t dbm = dect_phy_mac_link_tx_power_get(long_rd_id, max_dbm);

	if (retx == 0 || CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_POWER_BOOST_DB == 0) {
		return dbm;
	}
	return link_power_quantize((int32_t)dbm + (int32_t)retx *
					   CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_POWER_BOOST_DB,
				   max_dbm);
}

uint8_t dect_phy_mac_link_mcs_get(uint32_t long_rd_id, uint8_t max_mcs)
{
	k_spinlock_key_t key = k_spin_lock(&link_lock);
	struct link_peer *peer = link_peer_get_locked(long_rd_id, false, 0);
	uint8_t mcs = (peer != NULL && peer->mcs_valid) ? MIN(peer->mcs, max_mcs) : max_mcs;

	k_spin_unlock(&link_lock, key);
	return mcs;
}

void dect_phy_mac_link_peer_reset(uint32_t long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&link_lock);
	struct link_peer *peer = link_peer_get_locked(long_rd_id, false, 0);

	if (peer != NULL) {
		peer->in_use = 0;
	}
	k_spin_unlock(&link_lock, key);
}

bool dect_phy_mac_link_peer_info_get(uint32_t long_rd_id,
				     struct dect_phy_mac_link_peer_info *info)
{
	uint32_t now_ms = k_uptime_get_32();
	k_spinlock_key_t key = k_spin_lock(&link_lock);
	struct link_peer *peer = link_peer_get_locked(long_rd_id, false, now_ms);
	bool found = peer != NULL;

	if (found) {
		info->rx_age_ms = link_age_ms(now_ms, peer->rx_ms);
		info->rssi_valid = peer->last_rx_rssi_valid;
		info->rssi_2 = peer->last_rx_rssi_2;
		info->snr_valid = peer->snr_valid;
		info->snr_x4 = peer->last_rx_snr_x4;
		info->peer_tx_dbm = peer->last_rx_peer_tx_dbm;
	}
	k_spin_unlock(&link_lock, key);
	return found;
}

void dect_phy_mac_link_status_print(dect_phy_mac_print_fn print, const void *context)
{
	uint32_t now_ms = k_uptime_get_32();
	bool found = false;

	print(context, "Link adaptation (expected RSSI %d dBm):",
	      CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_EXPECTED_RSSI_DBM);
	for (int i = 0; i < ARRAY_SIZE(link_peers); i++) {
		k_spinlock_key_t key = k_spin_lock(&link_lock);
		struct link_peer peer = link_peers[i];

		k_spin_unlock(&link_lock, key);
		if (!peer.in_use) {
			continue;
		}
		found = true;
		print(context, "  Peer long RD ID %u (0x%08x):", peer.long_rd_id, peer.long_rd_id);
		if (peer.power_valid) {
			print(context, "    TX power:  %d dBm (path loss %d dB)", peer.tx_dbm,
			      peer.path_loss_q / (2 << LINK_Q));
		} else {
			print(context, "    TX power:  L2 maximum");
		}
		if (peer.mcs_valid) {
			print(context, "    MCS:       %u (SNR %d dB, limit %u)", peer.mcs,
			      peer.snr_x4 / 4, link_mcs_ceiling(&peer));
		} else {
			print(context, "    MCS:       L2 maximum");
		}
		print(context, "    Last RX:       %u ms ago",
		      link_age_ms(now_ms, peer.rx_ms));
		if (peer.last_rx_rssi_valid) {
			print(context, "    Last RX RSSI:  %d dBm", peer.last_rx_rssi_2 / 2);
		} else {
			print(context, "    Last RX RSSI:  not measured");
		}
	}
	if (!found) {
		print(context, "  none");
	}
}
