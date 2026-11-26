/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_HARQ_H
#define DECT_PHY_MAC_HARQ_H

#include <zephyr/kernel.h>
#include <nrf_modem_dect_phy.h>

#include "dect_common.h"

/* HARQ for unicast data between an FT and its associated PTs, as in the modem MAC:
 * The feedback is carried in the PHY header of the peer's next TX.
 * All functions are safe to call from the modem event context.
 */

#define DECT_PHY_MAC_HARQ_TX_PROCESS 0
#define DECT_PHY_MAC_HARQ_PROCESS_COUNT 2
#define DECT_PHY_MAC_HARQ_RESP_MAX_OPS 32

enum dect_phy_mac_harq_tx_state {
	DECT_PHY_MAC_HARQ_TX_STATE_FREE,
	DECT_PHY_MAC_HARQ_TX_STATE_BUSY, /* Transmitted, waiting for feedback */
	DECT_PHY_MAC_HARQ_TX_STATE_RETX, /* Retransmission pending */
	DECT_PHY_MAC_HARQ_TX_STATE_PREPARED, /* New data prepared, not yet transmitted */
};

enum dect_phy_mac_harq_tx_result {
	DECT_PHY_MAC_HARQ_TX_RESULT_NONE, /* The process was not waiting for feedback */
	DECT_PHY_MAC_HARQ_TX_RESULT_ACK,
	DECT_PHY_MAC_HARQ_TX_RESULT_RETX,
	DECT_PHY_MAC_HARQ_TX_RESULT_FAILED, /* No ACK after max retransmissions: data discarded */
};

/******************************************************************************/

/* Takes the TX of a new PDU to a peer into the HARQ TX process of the peer and converts the
 * type 2 phy_header into header format 000 with the HARQ fields of the initial TX.
 * Returns -EBUSY if the process is in use, or -ENOMEM.
 */
int dect_phy_mac_harq_tx_new(uint32_t peer_long_rd_id, const uint8_t *pdu, uint16_t pdu_len,
			     union nrf_modem_dect_phy_hdr *phy_header);

/* As dect_phy_mac_harq_tx_new(), but the PDU is only stored for a later TX that is time
 * critical, e.g. a HARQ response from the modem event context. Not to be called from the modem
 * event context. The TX is started with dect_phy_mac_harq_tx_prepared_get().
 */
int dect_phy_mac_harq_tx_prepare(uint32_t peer_long_rd_id, const uint8_t *pdu, uint16_t pdu_len,
				 union nrf_modem_dect_phy_hdr *phy_header);
/* Secured PDUs must supply the epoch returned by encryption, not a later lookup. */
int dect_phy_mac_harq_tx_new_epoch(uint32_t id, const uint8_t *pdu, uint16_t length,
				  union nrf_modem_dect_phy_hdr *header, uint32_t epoch);
int dect_phy_mac_harq_tx_prepare_epoch(uint32_t id, const uint8_t *pdu, uint16_t length,
				      union nrf_modem_dect_phy_hdr *header, uint32_t epoch);
int dect_phy_mac_harq_tx_new_process(uint32_t id, uint8_t process, const uint8_t *pdu,
				     uint16_t length, union nrf_modem_dect_phy_hdr *header,
				     uint32_t epoch);
int dect_phy_mac_harq_tx_prepare_process(uint32_t id, uint8_t process, const uint8_t *pdu,
					 uint16_t length, union nrf_modem_dect_phy_hdr *header,
					 uint32_t epoch);
enum dect_phy_mac_harq_tx_state dect_phy_mac_harq_tx_process_state_get(uint32_t id,
								       uint8_t process);
uint8_t dect_phy_mac_harq_tx_process_count_get(uint32_t id, uint8_t process);
void dect_phy_mac_harq_tx_process_not_sent(uint32_t id, uint8_t process);
void dect_phy_mac_harq_tx_process_flush(uint32_t id, uint8_t process);
int dect_phy_mac_harq_tx_process_retx_get(uint32_t id, uint8_t process, uint8_t *pdu,
					  uint16_t capacity, uint16_t *length,
					  union nrf_modem_dect_phy_hdr *header);
enum dect_phy_mac_harq_tx_result
dect_phy_mac_harq_tx_process_feedback_handle(uint32_t id, uint8_t process,
					     const dect_phy_feedback_t *feedback);

/* Gets the prepared PDU and PHY header for the initial TX. Returns -ENOENT if no PDU is
 * prepared.
 */
int dect_phy_mac_harq_tx_prepared_get(uint32_t peer_long_rd_id, uint8_t *pdu_out,
				      uint16_t pdu_out_size, uint16_t *pdu_len_out,
				      union nrf_modem_dect_phy_hdr *phy_header_out);

/* The TX got from dect_phy_mac_harq_tx_prepared_get() or dect_phy_mac_harq_tx_retx_get() did
 * not start: the PDU is again prepared or pending for retransmission. Feedback from the peer
 * before the next TX is then for older data, and it is ignored.
 */
void dect_phy_mac_harq_tx_start_failed(uint32_t peer_long_rd_id);

/* The TX got from dect_phy_mac_harq_tx_new() or dect_phy_mac_harq_tx_retx_get() did not start:
 * the PDU is pending for retransmission with the same redundancy version, and the TX is not
 * counted.
 */
void dect_phy_mac_harq_tx_not_sent(uint32_t peer_long_rd_id);

enum dect_phy_mac_harq_tx_state dect_phy_mac_harq_tx_state_get(uint32_t peer_long_rd_id);
bool dect_phy_mac_harq_tx_pending(uint32_t id);
bool dect_phy_mac_harq_tx_pipeline_enabled(uint32_t id);
/* Snapshot the oldest secured PDU that still occupies a negotiated pipeline slot. */
bool dect_phy_mac_harq_tx_oldest_counter(uint32_t id, uint32_t *hpc, uint16_t *sequence);
enum dect_phy_mac_harq_tx_result dect_phy_mac_harq_ft_feedback_expire(uint32_t id,
								    int64_t now_ms);
int dect_phy_mac_harq_tx_free_process_get(uint32_t id);

/* Number of transmissions of the data in the TX process, including the initial TX */
uint8_t dect_phy_mac_harq_tx_count_get(uint32_t peer_long_rd_id);

/* PDU length in the TX process while it waits for its first TX or a retransmission, else 0 */
uint16_t dect_phy_mac_harq_tx_unsent_bytes_get(uint32_t peer_long_rd_id);

/* HARQ feedback for the TX process of the peer from a received PHY header of the peer.
 * NULL feedback: the peer did not send feedback (e.g. it did not receive the TX), in a TX of
 * its own or within the RX window for the feedback.
 */
enum dect_phy_mac_harq_tx_result
dect_phy_mac_harq_tx_feedback_handle(uint32_t peer_long_rd_id, const dect_phy_feedback_t *feedback);

/* True if the feedback is ACK or NACK for our HARQ TX process */
static inline bool dect_phy_mac_harq_tx_feedback_is_valid(const dect_phy_feedback_t *feedback)
{
	return feedback != NULL && feedback->format1.format == 1 &&
	       feedback->format1.harq_process_number0 < DECT_PHY_MAC_HARQ_PROCESS_COUNT;
}

/* Buffer status of feedback format 1 (ETSI TS 103 636-4) for the given number of buffered
 * bytes: 0 for none, otherwise the smallest level 16 << (n - 1) that covers them, and 15 for
 * more than 131072 bytes.
 */
uint8_t dect_phy_mac_harq_buffer_status_get(uint32_t bytes);

/* Prints the result of dect_phy_mac_harq_tx_feedback_handle(). nack: the result was caused by
 * a received NACK instead of missing feedback. Not to be called from the modem event context.
 */
void dect_phy_mac_harq_tx_result_print(uint32_t peer_long_rd_id,
				       enum dect_phy_mac_harq_tx_result result, bool nack);

/* Gets the stored PDU and PHY header for a pending retransmission, with the next redundancy
 * version. Returns -ENOENT if no retransmission is pending.
 */
int dect_phy_mac_harq_tx_retx_get(uint32_t peer_long_rd_id, uint8_t *pdu_out,
				  uint16_t pdu_out_size, uint16_t *pdu_len_out,
				  union nrf_modem_dect_phy_hdr *phy_header_out);

void dect_phy_mac_harq_tx_flush(uint32_t peer_long_rd_id);

/* Allocation-free FT response tracking. Reserve before changing feedback or TX state.
 * A response without data still owns an entry until completion. Returns -ENOSPC if full.
 */
int dect_phy_mac_harq_resp_reserve(uint32_t peer_long_rd_id, uint32_t *handle);
/* Selects prepared/retransmission data and binds its exact TX attempt to the reservation.
 * -ENODATA: send a padding-only response; -ENOENT: reservation was retired.
 */
int dect_phy_mac_harq_resp_data_get(uint32_t handle, uint8_t *pdu_out, uint16_t pdu_out_size,
				  uint16_t *pdu_len_out,
				  union nrf_modem_dect_phy_hdr *phy_header_out);
/* Retires only this response. A failure rolls back only its still-current data attempt. */
void dect_phy_mac_harq_resp_complete(uint32_t handle, bool success);
/* Retire response ownership on reassociation, preserving queued/prepared HARQ data.
 * Already submitted radio operations may finish, but their completions are ignored.
 */
void dect_phy_mac_harq_resp_retire(uint32_t peer_long_rd_id);

/******************************************************************************/

/* HARQ RX: called for a received PCC with header format 000 from the peer. Sets NACK as the
 * pending feedback to the peer until the PDC of the same packet has been received.
 */
void dect_phy_mac_harq_rx_pcc_handle(uint64_t stf_start_time, uint32_t peer_long_rd_id,
				     const struct dect_phy_header_type2_format0_t *header);

/* True if the packet with the given STF start time requested HARQ feedback */
bool dect_phy_mac_harq_rx_is_harq(uint64_t stf_start_time);

/* Called for each received PDC: sets ACK as the pending feedback to the peer. Returns true if
 * the PDC repeats the last received data of the HARQ process (same new data indication and
 * MAC sequence number), i.e. a retransmission after a lost ACK. seq_nbr: MAC common header
 * sequence number, or negative if the header could not be decoded.
 */
bool dect_phy_mac_harq_rx_pdc_handle(uint64_t stf_start_time, int32_t seq_nbr);
/* Replays are ACKed only when they repeat the current authenticated HARQ PDU. */
bool dect_phy_mac_harq_rx_pdc_handle_authenticated(uint64_t stf_start_time, int32_t seq_nbr,
						bool replay);
void dect_phy_mac_harq_rx_reset(uint32_t peer_long_rd_id);

/* Fills the feedback of a PHY header to the peer: feedback format 1 with the pending feedback,
 * or no feedback. The pending feedback is cleared.
 */
void dect_phy_mac_harq_rx_feedback_get(uint32_t peer_long_rd_id, dect_phy_feedback_t *feedback);

/* True if feedback for received data is waiting for the next TX to the peer */
bool dect_phy_mac_harq_rx_feedback_pending(uint32_t peer_long_rd_id);

/******************************************************************************/

/* Clears the HARQ state of a peer, e.g. when an association is created or released */
void dect_phy_mac_harq_peer_reset(uint32_t peer_long_rd_id);
/* Counts are local TX/RX directions and default to one. Lowering a limit requires the removed
 * processes and their pending RX feedback/PCC ownership to be idle.
 */
int dect_phy_mac_harq_peer_limits_set(uint32_t id, uint8_t tx_count, uint8_t rx_count);
void dect_phy_mac_harq_peer_limits_get(uint32_t id, uint8_t *tx, uint8_t *rx);

#endif /* DECT_PHY_MAC_HARQ_H */
