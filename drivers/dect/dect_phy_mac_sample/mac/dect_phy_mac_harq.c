/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <stdint.h>
#include <string.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_stats.h"
#include "dect_common.h"
#include "dect_phy_ops.h"

#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_link.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_sec.h"

#define DECT_PHY_MAC_HARQ_MAX_PEERS (DECT_PHY_MAC_FT_ASSOC_MAX_PTS + DECT_PHY_MAC_MAX_NEIGBORS)

/* Received PCCs with HARQ feedback requested, kept until the PDC of the same packet */
#define DECT_PHY_MAC_HARQ_RX_INFO_COUNT 4

/* ETSI TS 103 636-4 V1.5.1, 5.5.1: redundancy versions follow {0, 2, 3, 1, 0, ...}. */
static const uint8_t dect_phy_mac_harq_rv_table[4] = {0, 2, 3, 1};

struct dect_phy_mac_harq_tx {
	enum dect_phy_mac_harq_tx_state state;
	uint8_t ndi;
	uint8_t rv_index;
	uint8_t tx_count;
	uint64_t attempt;
	union nrf_modem_dect_phy_hdr phy_header;
	uint8_t *pdu;
	uint16_t pdu_len;
	uint32_t security_epoch;
	int64_t feedback_deadline_ms;
};

struct dect_phy_mac_harq_rx {
	uint8_t ndi;
	uint16_t seq_nbr;
	bool ndi_valid;

	bool feedback_pending;
	bool feedback_ack;
	uint64_t feedback_time;
};

struct dect_phy_mac_harq_peer {
	bool in_use;
	uint32_t long_rd_id;
	uint8_t tx_limit;
	uint8_t rx_limit;
	struct dect_phy_mac_harq_tx tx[DECT_PHY_MAC_HARQ_PROCESS_COUNT];
	struct dect_phy_mac_harq_rx rx[DECT_PHY_MAC_HARQ_PROCESS_COUNT];
};

static struct dect_phy_mac_harq_data {
	struct dect_phy_mac_harq_peer peers[DECT_PHY_MAC_HARQ_MAX_PEERS];

	struct {
		bool in_use;
		uint64_t stf_start_time;
		uint32_t peer_long_rd_id;
		uint8_t process;
		uint8_t ndi;
	} rx_info[DECT_PHY_MAC_HARQ_RX_INFO_COUNT];
	uint8_t next_rx_info;

	struct {
		uint32_t handle;
		uint32_t peer_long_rd_id;
		uint64_t attempt; /* Zero for a response without data. */
		uint8_t process;
	} responses[DECT_PHY_MAC_HARQ_RESP_MAX_OPS];
	uint32_t next_response_handle;
	uint64_t next_attempt;

	struct k_spinlock lock;
} harq_data;

/**************************************************************************************************/

static struct dect_phy_mac_harq_peer *dect_phy_mac_harq_peer_get(uint32_t long_rd_id, bool alloc)
{
	struct dect_phy_mac_harq_peer *free_peer = NULL;

	for (int i = 0; i < DECT_PHY_MAC_HARQ_MAX_PEERS; i++) {
		if (harq_data.peers[i].in_use) {
			if (harq_data.peers[i].long_rd_id == long_rd_id) {
				return &harq_data.peers[i];
			}
		} else if (free_peer == NULL) {
			free_peer = &harq_data.peers[i];
		}
	}
	if (!alloc || free_peer == NULL) {
		return NULL;
	}
	memset(free_peer, 0, sizeof(*free_peer));
	free_peer->in_use = true;
	free_peer->long_rd_id = long_rd_id;
	free_peer->tx_limit = 1;
	free_peer->rx_limit = 1;
	return free_peer;
}

void dect_phy_mac_harq_peer_limits_get(uint32_t id, uint8_t *tx, uint8_t *rx)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, false);

	*tx = peer ? peer->tx_limit : 1;
	*rx = peer ? peer->rx_limit : 1;
	k_spin_unlock(&harq_data.lock, key);
}

int dect_phy_mac_harq_peer_limits_set(uint32_t id, uint8_t tx_count, uint8_t rx_count)
{
	if (tx_count < 1 || tx_count > DECT_PHY_MAC_HARQ_PROCESS_COUNT || rx_count < 1 ||
	    rx_count > DECT_PHY_MAC_HARQ_PROCESS_COUNT) {
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, true);
	int ret = 0;

	if (peer == NULL) {
		ret = -ENOMEM;
		goto exit;
	}
	for (int p = tx_count; p < ARRAY_SIZE(peer->tx); p++) {
		if (peer->tx[p].state != DECT_PHY_MAC_HARQ_TX_STATE_FREE) {
			ret = -EBUSY;
			goto exit;
		}
	}
	for (int p = rx_count; p < ARRAY_SIZE(peer->rx); p++) {
		if (peer->rx[p].feedback_pending) {
			ret = -EBUSY;
			goto exit;
		}
	}
	for (int i = 0; i < ARRAY_SIZE(harq_data.rx_info); i++) {
		if (harq_data.rx_info[i].in_use && harq_data.rx_info[i].peer_long_rd_id == id &&
		    harq_data.rx_info[i].process >= rx_count) {
			ret = -EBUSY;
			goto exit;
		}
	}
	peer->tx_limit = tx_count;
	peer->rx_limit = rx_count;
	for (int p = rx_count; p < ARRAY_SIZE(peer->rx); p++) {
		memset(&peer->rx[p], 0, sizeof(peer->rx[p]));
	}
exit:
	k_spin_unlock(&harq_data.lock, key);
	return ret;
}

/* Returns the PDU buffer to be freed by the caller outside of the lock */
static uint8_t *dect_phy_mac_harq_tx_reset(struct dect_phy_mac_harq_tx *tx)
{
	uint8_t *pdu = tx->pdu;

	/* Prepared data was not transmitted, so the peer has not seen its new data indication */
	if (tx->state == DECT_PHY_MAC_HARQ_TX_STATE_BUSY ||
	    tx->state == DECT_PHY_MAC_HARQ_TX_STATE_RETX) {
		tx->ndi = !tx->ndi;
	}
	tx->state = DECT_PHY_MAC_HARQ_TX_STATE_FREE;
	tx->rv_index = 0;
	tx->tx_count = 0;
	tx->feedback_deadline_ms = 0;
	tx->pdu = NULL;
	tx->pdu_len = 0;
	return pdu;
}

/* Returns the PDU buffer to be freed by the caller outside of the lock, if the data was
 * discarded
 */
static uint8_t *dect_phy_mac_harq_tx_to_retx(struct dect_phy_mac_harq_tx *tx,
					     enum dect_phy_mac_harq_tx_result *result)
{
	if (tx->tx_count > CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX) {
		*result = DECT_PHY_MAC_HARQ_TX_RESULT_FAILED;
		return dect_phy_mac_harq_tx_reset(tx);
	}
	tx->state = DECT_PHY_MAC_HARQ_TX_STATE_RETX;
	*result = DECT_PHY_MAC_HARQ_TX_RESULT_RETX;
	return NULL;
}

/**************************************************************************************************/

static int dect_phy_mac_harq_tx_store(uint32_t peer_long_rd_id, const uint8_t *pdu,
				      uint16_t pdu_len, union nrf_modem_dect_phy_hdr *phy_header,
				      bool prepared, uint32_t epoch, uint8_t process)
{
	struct dect_phy_header_type2_format0_t *header = (void *)phy_header;
	struct dect_phy_mac_harq_peer *peer;
	uint8_t *pdu_copy;
	k_spinlock_key_t key;
	int ret = 0;

	if (process >= DECT_PHY_MAC_HARQ_PROCESS_COUNT) {
		return -EINVAL;
	}
	pdu_copy = dect_phy_mac_mem_alloc(pdu_len);
	if (pdu_copy == NULL) {
		return -ENOMEM;
	}
	memcpy(pdu_copy, pdu, pdu_len);

	key = k_spin_lock(&harq_data.lock);
	if ((dect_phy_mac_security_enabled() && !epoch) ||
	    epoch != dect_phy_mac_security_epoch_get(peer_long_rd_id)) {
		ret = -ESTALE;
		goto exit;
	}
	peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, true);
	if (peer == NULL) {
		ret = -ENOMEM;
		goto exit;
	}
	if (process >= peer->tx_limit) {
		ret = -EINVAL;
		goto exit;
	}
	struct dect_phy_mac_harq_tx *tx = &peer->tx[process];

	if (tx->state != DECT_PHY_MAC_HARQ_TX_STATE_FREE) {
		ret = -EBUSY;
		goto exit;
	}
	header->format = DECT_PHY_HEADER_FORMAT_000;
	header->df_harq_process_number = process;
	header->df_new_data_indication_toggle = tx->ndi;
	header->df_redundancy_version = dect_phy_mac_harq_rv_table[0];

	tx->state =
		prepared ? DECT_PHY_MAC_HARQ_TX_STATE_PREPARED : DECT_PHY_MAC_HARQ_TX_STATE_BUSY;
	tx->rv_index = 0;
	tx->tx_count = prepared ? 0 : 1;
	tx->attempt = ++harq_data.next_attempt;
	tx->phy_header = *phy_header;
	tx->pdu = pdu_copy;
	tx->pdu_len = pdu_len;
	tx->security_epoch = epoch;
	pdu_copy = NULL;
exit:
	k_spin_unlock(&harq_data.lock, key);
	dect_phy_mac_mem_free(pdu_copy);
	return ret;
}

int dect_phy_mac_harq_tx_new(uint32_t peer_long_rd_id, const uint8_t *pdu, uint16_t pdu_len,
			     union nrf_modem_dect_phy_hdr *phy_header)
{
	return dect_phy_mac_harq_tx_new_epoch(peer_long_rd_id, pdu, pdu_len, phy_header, 0);
}

int dect_phy_mac_harq_tx_prepare(uint32_t peer_long_rd_id, const uint8_t *pdu, uint16_t pdu_len,
				 union nrf_modem_dect_phy_hdr *phy_header)
{
	return dect_phy_mac_harq_tx_prepare_epoch(peer_long_rd_id, pdu, pdu_len, phy_header, 0);
}

int dect_phy_mac_harq_tx_new_epoch(uint32_t id, const uint8_t *pdu, uint16_t length,
				  union nrf_modem_dect_phy_hdr *header, uint32_t epoch)
{
	return dect_phy_mac_harq_tx_new_process(id, 0, pdu, length, header, epoch);
}

int dect_phy_mac_harq_tx_new_process(uint32_t id, uint8_t process, const uint8_t *pdu,
				     uint16_t length, union nrf_modem_dect_phy_hdr *header,
				     uint32_t epoch)
{
	return dect_phy_mac_harq_tx_store(id, pdu, length, header, false, epoch, process);
}

int dect_phy_mac_harq_tx_prepare_epoch(uint32_t id, const uint8_t *pdu, uint16_t length,
				      union nrf_modem_dect_phy_hdr *header, uint32_t epoch)
{
	return dect_phy_mac_harq_tx_prepare_process(id, 0, pdu, length, header, epoch);
}

int dect_phy_mac_harq_tx_prepare_process(uint32_t id, uint8_t process, const uint8_t *pdu,
					 uint16_t length, union nrf_modem_dect_phy_hdr *header,
					 uint32_t epoch)
{
	return dect_phy_mac_harq_tx_store(id, pdu, length, header, true, epoch, process);
}

static int dect_phy_mac_harq_tx_get_locked(struct dect_phy_mac_harq_peer *peer, uint8_t process,
					   bool retransmission, uint8_t *pdu_out,
					   uint16_t pdu_out_size, uint16_t *pdu_len_out,
					   union nrf_modem_dect_phy_hdr *phy_header_out)
{
	enum dect_phy_mac_harq_tx_state expected =
		retransmission ? DECT_PHY_MAC_HARQ_TX_STATE_RETX :
				 DECT_PHY_MAC_HARQ_TX_STATE_PREPARED;

	if (peer == NULL) {
		return -ENOENT;
	}
	struct dect_phy_mac_harq_tx *tx = &peer->tx[process];

	if (tx->state != expected) {
		return -ENOENT;
	}
	if (tx->security_epoch != dect_phy_mac_security_epoch_get(peer->long_rd_id)) {
		return -ESTALE;
	}
	if (tx->pdu_len > pdu_out_size) {
		return -ENOMEM;
	}
	memcpy(pdu_out, tx->pdu, tx->pdu_len);
	*pdu_len_out = tx->pdu_len;
	*phy_header_out = tx->phy_header;
	if (retransmission) {
		struct dect_phy_header_type2_format0_t *header = (void *)phy_header_out;

		header->df_redundancy_version = dect_phy_mac_harq_rv_table[tx->rv_index];
	}
	tx->state = DECT_PHY_MAC_HARQ_TX_STATE_BUSY;
	tx->tx_count++;
	tx->attempt = ++harq_data.next_attempt;
	return 0;
}

int dect_phy_mac_harq_tx_prepared_get(uint32_t peer_long_rd_id, uint8_t *pdu_out,
				      uint16_t pdu_out_size, uint16_t *pdu_len_out,
				      union nrf_modem_dect_phy_hdr *phy_header_out)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	int ret = dect_phy_mac_harq_tx_get_locked(
		dect_phy_mac_harq_peer_get(peer_long_rd_id, false), 0, false, pdu_out, pdu_out_size,
		pdu_len_out, phy_header_out);

	k_spin_unlock(&harq_data.lock, key);
	return ret;
}

static void dect_phy_mac_harq_tx_start_failed_locked(struct dect_phy_mac_harq_tx *tx)
{
	if (tx != NULL && tx->state == DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		tx->tx_count--;
		tx->state = (tx->tx_count == 0) ? DECT_PHY_MAC_HARQ_TX_STATE_PREPARED
						: DECT_PHY_MAC_HARQ_TX_STATE_RETX;
	}
}

void dect_phy_mac_harq_tx_start_failed(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);

	dect_phy_mac_harq_tx_start_failed_locked(peer ? &peer->tx[0] : NULL);
	k_spin_unlock(&harq_data.lock, key);
}

void dect_phy_mac_harq_tx_not_sent(uint32_t peer_long_rd_id)
{
	dect_phy_mac_harq_tx_process_not_sent(peer_long_rd_id, 0);
}

void dect_phy_mac_harq_tx_process_not_sent(uint32_t peer_long_rd_id, uint8_t process)
{
	if (process >= DECT_PHY_MAC_HARQ_PROCESS_COUNT) {
		dect_mac_warn("Cannot mark unsupported HARQ process %u unsent", process);
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);

	if (peer != NULL && peer->tx[process].state == DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		if (peer->tx[process].tx_count > 0) {
			peer->tx[process].tx_count--;
		}
		peer->tx[process].state = DECT_PHY_MAC_HARQ_TX_STATE_RETX;
	}
	k_spin_unlock(&harq_data.lock, key);
}

enum dect_phy_mac_harq_tx_state dect_phy_mac_harq_tx_state_get(uint32_t peer_long_rd_id)
{
	return dect_phy_mac_harq_tx_process_state_get(peer_long_rd_id, 0);
}

bool dect_phy_mac_harq_tx_pending(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, false);
	bool pending = false;

	for (int p = 0; peer != NULL && p < peer->tx_limit; p++) {
		pending |= peer->tx[p].state != DECT_PHY_MAC_HARQ_TX_STATE_FREE;
	}
	k_spin_unlock(&harq_data.lock, key);
	return pending;
}

bool dect_phy_mac_harq_tx_pipeline_enabled(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, false);
	bool enabled = peer != NULL && peer->tx_limit > 1;

	k_spin_unlock(&harq_data.lock, key);
	return enabled;
}

bool dect_phy_mac_harq_tx_oldest_counter(uint32_t id, uint32_t *hpc, uint16_t *sequence)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, false);
	bool found = false;

	for (int p = 0; peer != NULL && peer->tx_limit > 1 && p < peer->tx_limit; p++) {
		const struct dect_phy_mac_harq_tx *tx = &peer->tx[p];

		if (!tx->security_epoch || !tx->pdu || tx->pdu_len < 3) {
			continue;
		}
		uint8_t header_len =
			dect_phy_mac_pdy_type_n_common_header_len_get(tx->pdu[0] & 0xf);

		if (!header_len || tx->pdu_len < header_len + 2 + DECT_PHY_MAC_SEC_INFO_SIZE ||
		    (tx->pdu[header_len] & 0x3f) != DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE ||
		    tx->pdu[header_len + 1] != DECT_PHY_MAC_SEC_INFO_SIZE) {
			continue;
		}
		/* Locally secured HARQ PDUs always begin their IE list with Security Info. */
		uint32_t counter = sys_get_be32(tx->pdu + header_len + 3);
		uint16_t seq = sys_get_be16(tx->pdu + 1) & 0xfff;

		if (!found || counter < *hpc || (counter == *hpc && seq < *sequence)) {
			*hpc = counter;
			*sequence = seq;
			found = true;
		}
	}
	k_spin_unlock(&harq_data.lock, key);
	return found;
}

int dect_phy_mac_harq_tx_free_process_get(uint32_t id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, false);
	int process = peer == NULL ? 0 : -EBUSY;

	for (int p = 0; peer != NULL && p < peer->tx_limit; p++) {
		if (peer->tx[p].state == DECT_PHY_MAC_HARQ_TX_STATE_FREE) {
			process = p;
			break;
		}
	}
	k_spin_unlock(&harq_data.lock, key);
	return process;
}

enum dect_phy_mac_harq_tx_state dect_phy_mac_harq_tx_process_state_get(uint32_t peer_long_rd_id,
								       uint8_t process)
{
	__ASSERT_NO_MSG(process < DECT_PHY_MAC_HARQ_PROCESS_COUNT);
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	enum dect_phy_mac_harq_tx_state state =
		(peer != NULL) ? peer->tx[process].state : DECT_PHY_MAC_HARQ_TX_STATE_FREE;

	k_spin_unlock(&harq_data.lock, key);
	return state;
}

uint8_t dect_phy_mac_harq_tx_count_get(uint32_t peer_long_rd_id)
{
	return dect_phy_mac_harq_tx_process_count_get(peer_long_rd_id, 0);
}

uint8_t dect_phy_mac_harq_tx_process_count_get(uint32_t peer_long_rd_id, uint8_t process)
{
	__ASSERT_NO_MSG(process < DECT_PHY_MAC_HARQ_PROCESS_COUNT);
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	uint8_t count = (peer != NULL) ? peer->tx[process].tx_count : 0;

	k_spin_unlock(&harq_data.lock, key);
	return count;
}

uint16_t dect_phy_mac_harq_tx_unsent_bytes_get(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	uint16_t bytes = 0;

	for (int i = 0; peer != NULL && i < ARRAY_SIZE(peer->tx); i++) {
		if (peer->tx[i].state == DECT_PHY_MAC_HARQ_TX_STATE_PREPARED ||
		    peer->tx[i].state == DECT_PHY_MAC_HARQ_TX_STATE_RETX) {
			bytes += peer->tx[i].pdu_len;
		}
	}
	k_spin_unlock(&harq_data.lock, key);
	return bytes;
}

/* ETSI TS 103 636-4 V1.5.1, 5.5.1: process ACK/NACK and select retransmission RV.
 * A missing response also drives the separate RACH contention procedure in 5.3.4.
 */
enum dect_phy_mac_harq_tx_result
dect_phy_mac_harq_tx_feedback_handle(uint32_t peer_long_rd_id, const dect_phy_feedback_t *feedback)
{
	uint8_t process = dect_phy_mac_harq_tx_feedback_is_valid(feedback)
				  ? feedback->format1.harq_process_number0
				  : 0;

	return dect_phy_mac_harq_tx_process_feedback_handle(peer_long_rd_id, process, feedback);
}

enum dect_phy_mac_harq_tx_result
dect_phy_mac_harq_tx_process_feedback_handle(uint32_t peer_long_rd_id, uint8_t process,
					     const dect_phy_feedback_t *feedback)
{
	if (process >= DECT_PHY_MAC_HARQ_PROCESS_COUNT ||
	    (feedback && (!dect_phy_mac_harq_tx_feedback_is_valid(feedback) ||
			  feedback->format1.harq_process_number0 != process))) {
		return DECT_PHY_MAC_HARQ_TX_RESULT_NONE;
	}
	enum dect_phy_mac_harq_tx_result result = DECT_PHY_MAC_HARQ_TX_RESULT_NONE;
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	uint8_t *pdu_to_free = NULL;

	if (peer == NULL || peer->tx[process].state != DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
		goto exit;
	}
	struct dect_phy_mac_harq_tx *tx = &peer->tx[process];

	if (!dect_phy_mac_harq_tx_feedback_is_valid(feedback)) {
		/* The peer missed the TX: retransmit with the same redundancy version */
		pdu_to_free = dect_phy_mac_harq_tx_to_retx(tx, &result);
	} else if (feedback->format1.transmission_feedback0) {
		pdu_to_free = dect_phy_mac_harq_tx_reset(tx);
		result = DECT_PHY_MAC_HARQ_TX_RESULT_ACK;
	} else {
		pdu_to_free = dect_phy_mac_harq_tx_to_retx(tx, &result);
		if (result == DECT_PHY_MAC_HARQ_TX_RESULT_RETX) {
			tx->rv_index = (tx->rv_index + 1) & 0x03;
		}
	}
exit:
	k_spin_unlock(&harq_data.lock, key);
	dect_phy_mac_mem_free(pdu_to_free);
	if (result != DECT_PHY_MAC_HARQ_TX_RESULT_NONE) {
		dect_phy_mac_link_harq_result(peer_long_rd_id,
					      result == DECT_PHY_MAC_HARQ_TX_RESULT_ACK);
	}
	return result;
}

enum dect_phy_mac_harq_tx_result dect_phy_mac_harq_ft_feedback_expire(uint32_t id, int64_t now_ms)
{
	uint8_t *released[DECT_PHY_MAC_HARQ_PROCESS_COUNT] = {0};
	enum dect_phy_mac_harq_tx_result result = DECT_PHY_MAC_HARQ_TX_RESULT_NONE;
	unsigned int expired = 0;
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(id, false);

	for (int p = 0; peer != NULL && peer->tx_limit > 1 && p < peer->tx_limit; p++) {
		struct dect_phy_mac_harq_tx *tx = &peer->tx[p];
		enum dect_phy_mac_harq_tx_result attempt_result;

		if (tx->state != DECT_PHY_MAC_HARQ_TX_STATE_BUSY ||
		    !tx->feedback_deadline_ms || now_ms < tx->feedback_deadline_ms) {
			continue;
		}
		tx->feedback_deadline_ms = 0;
		released[p] = dect_phy_mac_harq_tx_to_retx(tx, &attempt_result);
		if (result != DECT_PHY_MAC_HARQ_TX_RESULT_FAILED) {
			result = attempt_result;
		}
		expired++;
	}
	k_spin_unlock(&harq_data.lock, key);
	for (int p = 0; p < ARRAY_SIZE(released); p++) {
		dect_phy_mac_mem_free(released[p]);
	}
	for (unsigned int p = 0; p < expired; p++) {
		dect_phy_mac_link_harq_result(id, false);
	}
	return result;
}

void dect_phy_mac_harq_tx_result_print(uint32_t peer_long_rd_id,
				       enum dect_phy_mac_harq_tx_result result, bool nack)
{
	const char *cause = nack ? "HARQ NACK" : "No HARQ feedback";

	if (result == DECT_PHY_MAC_HARQ_TX_RESULT_ACK) {
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			dect_mac_print("HARQ ACK from RD ID %u", peer_long_rd_id);
		}
	} else if (result == DECT_PHY_MAC_HARQ_TX_RESULT_RETX) {
		dect_mac_print("%s from RD ID %u: data to be retransmitted", cause,
			       peer_long_rd_id);
	} else if (result == DECT_PHY_MAC_HARQ_TX_RESULT_FAILED) {
		dect_phy_mac_stats_count(DECT_PHY_MAC_STATS_HARQ_DISCARD);
		dect_mac_warn("%s from RD ID %u after %d retransmissions: data discarded", cause,
			  peer_long_rd_id, CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_MAX_RETX);
	}
}

int dect_phy_mac_harq_tx_retx_get(uint32_t peer_long_rd_id, uint8_t *pdu_out,
				  uint16_t pdu_out_size, uint16_t *pdu_len_out,
				  union nrf_modem_dect_phy_hdr *phy_header_out)
{
	return dect_phy_mac_harq_tx_process_retx_get(peer_long_rd_id, 0, pdu_out, pdu_out_size,
						     pdu_len_out, phy_header_out);
}

int dect_phy_mac_harq_tx_process_retx_get(uint32_t peer_long_rd_id, uint8_t process,
					  uint8_t *pdu_out, uint16_t pdu_out_size,
					  uint16_t *pdu_len_out,
					  union nrf_modem_dect_phy_hdr *phy_header_out)
{
	if (process >= DECT_PHY_MAC_HARQ_PROCESS_COUNT) {
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	int ret = dect_phy_mac_harq_tx_get_locked(
		dect_phy_mac_harq_peer_get(peer_long_rd_id, false), process, true, pdu_out,
		pdu_out_size, pdu_len_out, phy_header_out);

	k_spin_unlock(&harq_data.lock, key);
	return ret;
}

static void dect_phy_mac_harq_resp_complete_locked(int index, bool success)
{
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(
		harq_data.responses[index].peer_long_rd_id, false);

	if (peer != NULL && harq_data.responses[index].attempt != 0 &&
	    peer->tx[harq_data.responses[index].process].attempt ==
		    harq_data.responses[index].attempt) {
		struct dect_phy_mac_harq_tx *tx = &peer->tx[harq_data.responses[index].process];

		if (!success) {
			dect_phy_mac_harq_tx_start_failed_locked(tx);
		} else if (peer->tx_limit > 1 && tx->state == DECT_PHY_MAC_HARQ_TX_STATE_BUSY) {
			/* Local watchdog, not the negotiated modem soft-buffer lifetime. */
			tx->feedback_deadline_ms = k_uptime_get() + MSEC_PER_SEC;
		}
	}
	harq_data.responses[index].handle = 0;
}

static void dect_phy_mac_harq_resp_retire_locked(uint32_t peer_long_rd_id)
{
	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		if (harq_data.responses[i].handle != 0 &&
		    harq_data.responses[i].peer_long_rd_id == peer_long_rd_id) {
			harq_data.responses[i].handle = 0;
		}
	}
}

void dect_phy_mac_harq_resp_retire(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);

	dect_phy_mac_harq_resp_retire_locked(peer_long_rd_id);
	k_spin_unlock(&harq_data.lock, key);
}

int dect_phy_mac_harq_resp_reserve(uint32_t peer_long_rd_id, uint32_t *handle)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	int free_index = -1;
	uint32_t candidate;
	bool used;

	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		if (harq_data.responses[i].handle == 0) {
			free_index = i;
			break;
		}
	}
	if (free_index < 0) {
		k_spin_unlock(&harq_data.lock, key);
		return -ENOSPC;
	}
	do {
		candidate = harq_data.next_response_handle;
		if (!DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_IN_RANGE(candidate)) {
			candidate = DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START;
		}
		harq_data.next_response_handle =
			(candidate == DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_END)
				? DECT_PHY_MAC_BEACON_HARQ_TX_HANDLE_START : candidate + 1;
		used = false;
		for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
			if (harq_data.responses[i].handle == candidate) {
				used = true;
				break;
			}
		}
	} while (used);
	harq_data.responses[free_index].handle = candidate;
	harq_data.responses[free_index].peer_long_rd_id = peer_long_rd_id;
	harq_data.responses[free_index].attempt = 0;
	*handle = candidate;
	k_spin_unlock(&harq_data.lock, key);
	return 0;
}

int dect_phy_mac_harq_resp_data_get(uint32_t handle, uint8_t *pdu_out, uint16_t pdu_out_size,
				  uint16_t *pdu_len_out,
				  union nrf_modem_dect_phy_hdr *phy_header_out)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	int ret = -ENOENT;

	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		if (harq_data.responses[i].handle != handle || handle == 0) {
			continue;
		}
		struct dect_phy_mac_harq_peer *peer =
			dect_phy_mac_harq_peer_get(harq_data.responses[i].peer_long_rd_id, false);

		if (harq_data.responses[i].attempt != 0) {
			ret = -EALREADY;
			break;
		}
		int process = -1;

		for (int p = 0; peer != NULL && p < ARRAY_SIZE(peer->tx); p++) {
			enum dect_phy_mac_harq_tx_state state = peer->tx[p].state;

			if (state != DECT_PHY_MAC_HARQ_TX_STATE_RETX &&
			    state != DECT_PHY_MAC_HARQ_TX_STATE_PREPARED) {
				continue;
			}
			if (process < 0 ||
			    (state == DECT_PHY_MAC_HARQ_TX_STATE_RETX &&
			     peer->tx[process].state != DECT_PHY_MAC_HARQ_TX_STATE_RETX) ||
			    (state == peer->tx[process].state &&
			     peer->tx[p].attempt < peer->tx[process].attempt)) {
				process = p;
			}
		}
		if (process < 0) {
			ret = -ENODATA;
			break;
		}
		bool retransmission = peer->tx[process].state == DECT_PHY_MAC_HARQ_TX_STATE_RETX;

		ret = dect_phy_mac_harq_tx_get_locked(peer, process, retransmission, pdu_out,
						      pdu_out_size, pdu_len_out, phy_header_out);
		if (ret == 0) {
			peer->tx[process].feedback_deadline_ms = 0;
			harq_data.responses[i].attempt = peer->tx[process].attempt;
			harq_data.responses[i].process = process;
		} else if (ret == -ENOENT) {
			ret = -ENODATA;
		}
		break;
	}
	k_spin_unlock(&harq_data.lock, key);
	return ret;
}

void dect_phy_mac_harq_resp_complete(uint32_t handle, bool success)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);

	for (int i = 0; i < ARRAY_SIZE(harq_data.responses); i++) {
		if (handle != 0 && harq_data.responses[i].handle == handle) {
			dect_phy_mac_harq_resp_complete_locked(i, success);
			break;
		}
	}
	k_spin_unlock(&harq_data.lock, key);
}

void dect_phy_mac_harq_tx_flush(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	uint8_t *pdu_to_free[DECT_PHY_MAC_HARQ_PROCESS_COUNT] = {0};

	dect_phy_mac_harq_resp_retire_locked(peer_long_rd_id);
	if (peer != NULL) {
		for (int i = 0; i < ARRAY_SIZE(peer->tx); i++) {
			pdu_to_free[i] = dect_phy_mac_harq_tx_reset(&peer->tx[i]);
		}
	}
	k_spin_unlock(&harq_data.lock, key);
	for (int i = 0; i < ARRAY_SIZE(pdu_to_free); i++) {
		dect_phy_mac_mem_free(pdu_to_free[i]);
	}
}

void dect_phy_mac_harq_tx_process_flush(uint32_t peer_long_rd_id, uint8_t process)
{
	__ASSERT_NO_MSG(process < DECT_PHY_MAC_HARQ_PROCESS_COUNT);
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	uint8_t *pdu_to_free = NULL;

	if (peer != NULL) {
		pdu_to_free = dect_phy_mac_harq_tx_reset(&peer->tx[process]);
	}
	k_spin_unlock(&harq_data.lock, key);
	dect_phy_mac_mem_free(pdu_to_free);
}

/**************************************************************************************************/

void dect_phy_mac_harq_rx_pcc_handle(uint64_t stf_start_time, uint32_t peer_long_rd_id,
				     const struct dect_phy_header_type2_format0_t *header)
{
	uint8_t process = header->df_harq_process_number;

	if (process >= DECT_PHY_MAC_HARQ_PROCESS_COUNT) {
		dect_mac_warn("Unsupported HARQ RX process %u from RD %u", process,
			      peer_long_rd_id);
		return;
	}
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, true);
	uint8_t i = harq_data.next_rx_info;

	if (peer != NULL && process >= peer->rx_limit) {
		k_spin_unlock(&harq_data.lock, key);
		dect_mac_warn("HARQ RX process %u exceeds RD %u association limit", process,
			      peer_long_rd_id);
		return;
	}
	if (peer != NULL) {
		peer->rx[process].feedback_pending = true;
		peer->rx[process].feedback_ack = false;
		peer->rx[process].feedback_time = stf_start_time;
	}
	harq_data.rx_info[i].in_use = true;
	harq_data.rx_info[i].stf_start_time = stf_start_time;
	harq_data.rx_info[i].peer_long_rd_id = peer_long_rd_id;
	harq_data.rx_info[i].process = header->df_harq_process_number;
	harq_data.rx_info[i].ndi = header->df_new_data_indication_toggle;
	harq_data.next_rx_info = (i + 1) % DECT_PHY_MAC_HARQ_RX_INFO_COUNT;
	k_spin_unlock(&harq_data.lock, key);
}

bool dect_phy_mac_harq_rx_is_harq(uint64_t stf_start_time)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	bool found = false;

	for (int i = 0; i < DECT_PHY_MAC_HARQ_RX_INFO_COUNT; i++) {
		if (harq_data.rx_info[i].in_use &&
		    harq_data.rx_info[i].stf_start_time == stf_start_time) {
			found = true;
			break;
		}
	}
	k_spin_unlock(&harq_data.lock, key);
	return found;
}

bool dect_phy_mac_harq_rx_pdc_handle(uint64_t stf_start_time, int32_t seq_nbr)
{
	return dect_phy_mac_harq_rx_pdc_handle_authenticated(stf_start_time, seq_nbr, false);
}

void dect_phy_mac_harq_rx_reset(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);

	if (peer) {
		memset(peer->rx, 0, sizeof(peer->rx));
	}
	k_spin_unlock(&harq_data.lock, key);
}

bool dect_phy_mac_harq_rx_pdc_handle_authenticated(uint64_t stf_start_time, int32_t seq_nbr,
						bool replay)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer;
	bool duplicate = false;

	for (int i = 0; i < DECT_PHY_MAC_HARQ_RX_INFO_COUNT; i++) {
		if (!harq_data.rx_info[i].in_use ||
		    harq_data.rx_info[i].stf_start_time != stf_start_time) {
			continue;
		}
		harq_data.rx_info[i].in_use = false;

		peer = dect_phy_mac_harq_peer_get(harq_data.rx_info[i].peer_long_rd_id, false);
		if (peer == NULL) {
			break;
		}
		struct dect_phy_mac_harq_rx *rx = &peer->rx[harq_data.rx_info[i].process];

		rx->feedback_pending = true;
		rx->feedback_ack = false;
		rx->feedback_time = stf_start_time;

		/* TS 103 636-4 V2.2.1, clause 5.5.2: duplicate identity belongs to a process.
		 * Also compare the MAC sequence for peers that reuse NDI for Keep Alive.
		 */
		if (seq_nbr < 0) {
			break;
		}
		duplicate = rx->ndi_valid && rx->ndi == harq_data.rx_info[i].ndi &&
			    rx->seq_nbr == seq_nbr;
		if (replay && !duplicate) {
			break;
		}
		rx->feedback_ack = true;
		rx->ndi = harq_data.rx_info[i].ndi;
		rx->seq_nbr = seq_nbr;
		rx->ndi_valid = true;
		break;
	}
	k_spin_unlock(&harq_data.lock, key);
	return duplicate;
}

void dect_phy_mac_harq_rx_feedback_get(uint32_t peer_long_rd_id, dect_phy_feedback_t *feedback)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);

	memset(feedback, 0, sizeof(*feedback));
	struct dect_phy_mac_harq_rx *rx = NULL;

	for (int i = 0; peer != NULL && i < ARRAY_SIZE(peer->rx); i++) {
		if (peer->rx[i].feedback_pending &&
		    (!rx || peer->rx[i].feedback_time < rx->feedback_time)) {
			rx = &peer->rx[i];
		}
	}
	if (rx) {
		feedback->format1.format = 1;
		feedback->format1.harq_process_number0 = rx - peer->rx;
		feedback->format1.transmission_feedback0 = rx->feedback_ack;
		feedback->format1.CQI = 1;
		rx->feedback_pending = false;
	}
	k_spin_unlock(&harq_data.lock, key);
}

uint8_t dect_phy_mac_harq_buffer_status_get(uint32_t bytes)
{
	uint8_t status = 0;

	while (status < 15 && bytes > (status == 0 ? 0 : 16U << (status - 1))) {
		status++;
	}
	return status;
}

bool dect_phy_mac_harq_rx_feedback_pending(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	bool pending = false;

	for (int i = 0; peer != NULL && i < ARRAY_SIZE(peer->rx); i++) {
		pending |= peer->rx[i].feedback_pending;
	}
	k_spin_unlock(&harq_data.lock, key);
	return pending;
}

/**************************************************************************************************/

void dect_phy_mac_harq_peer_reset(uint32_t peer_long_rd_id)
{
	k_spinlock_key_t key = k_spin_lock(&harq_data.lock);
	struct dect_phy_mac_harq_peer *peer = dect_phy_mac_harq_peer_get(peer_long_rd_id, false);
	uint8_t *pdu_to_free[DECT_PHY_MAC_HARQ_PROCESS_COUNT] = {0};

	dect_phy_mac_harq_resp_retire_locked(peer_long_rd_id);
	if (peer != NULL) {
		for (int i = 0; i < ARRAY_SIZE(peer->tx); i++) {
			pdu_to_free[i] = peer->tx[i].pdu;
		}
		peer->in_use = false;
	}
	for (int i = 0; i < DECT_PHY_MAC_HARQ_RX_INFO_COUNT; i++) {
		if (harq_data.rx_info[i].peer_long_rd_id == peer_long_rd_id) {
			harq_data.rx_info[i].in_use = false;
		}
	}
	k_spin_unlock(&harq_data.lock, key);
	for (int i = 0; i < ARRAY_SIZE(pdu_to_free); i++) {
		dect_phy_mac_mem_free(pdu_to_free[i]);
	}
}
