/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_FT_ASSOC_H
#define DECT_PHY_MAC_FT_ASSOC_H

#include <zephyr/kernel.h>
#include <zephyr/sys/dlist.h>

#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sample_log.h"

/* FT side bookkeeping of associated PTs. All functions are safe to call from ISR context
 * except dect_phy_mac_ft_assoc_paging_rd_ids_get() and dect_phy_mac_ft_assoc_status_print().
 */

#define DECT_PHY_MAC_FT_ASSOC_MAX_PTS 16
#define DECT_PHY_MAC_FT_RELEASE_MAX_FAILURES 3

/* TX parameters for one TX occasion towards a PT */
struct dect_phy_mac_ft_assoc_tx_info {
	uint32_t security_epoch;
	uint16_t short_rd_id;
	uint8_t mcs;
	int8_t tx_power_dbm;
	/* Cause of a Release (enum dect_phy_mac_association_rel_cause) */
	uint8_t release_cause;

	/* No more queued data for the PT after this TX occasion */
	bool queue_empty;
};

/******************************************************************************/

/* Existing children may re-associate even when the configured child limit is reached. */
bool dect_phy_mac_ft_assoc_pt_add_allowed(uint32_t long_rd_id);

/* flow_id: MAC MUX IE type of the flow requested in the association request, used for the data
 * to the PT. Defaults to user plane data flow 1 if not a data flow.
 */
int dect_phy_mac_ft_assoc_pt_add(uint32_t long_rd_id, uint16_t short_rd_id, uint8_t flow_id);
/* peer_mesh: Mesh bit of the RD Capability IE that came with the association request. */
int dect_phy_mac_ft_assoc_pt_add_with_mcs_limit(uint32_t long_rd_id, uint16_t short_rd_id,
						uint8_t flow_id, uint8_t peer_max_mcs,
						bool peer_mesh);
int dect_phy_mac_ft_assoc_pt_add_negotiated(uint32_t id, uint16_t short_id, uint8_t flow_id,
					  uint8_t peer_max_mcs, bool peer_mesh,
					  uint8_t harq_tx, uint8_t harq_rx);
/* Records the RD Capability IE of the child for the status, and whether the FT accepted the
 * association request without a Beacon Nonce.
 */
void dect_phy_mac_ft_assoc_peer_capability_set(uint32_t long_rd_id,
					       const dect_phy_mac_rd_capability_ie_t *capability,
					       bool nonce_waived);
/* Returns 1 when a lower-limit update is reserved, 0 when no reservation is needed, or errno. */
int dect_phy_mac_ft_assoc_peer_mcs_update_begin(uint32_t long_rd_id, uint8_t peer_max_mcs);
void dect_phy_mac_ft_assoc_peer_mcs_update_complete(uint32_t long_rd_id, uint16_t short_rd_id,
						    uint8_t peer_max_mcs);
void dect_phy_mac_ft_assoc_peer_mcs_update_cancel(uint32_t long_rd_id);
/* Ends the dequeue-to-encoding interval for an FT TX occasion. */
void dect_phy_mac_ft_assoc_tx_occasion_complete(uint32_t long_rd_id);
int dect_phy_mac_ft_assoc_mode_update(uint32_t long_rd_id, uint16_t short_rd_id,
				    const dect_phy_mac_association_req_t *request);
void dect_phy_mac_ft_assoc_pt_remove(uint32_t long_rd_id);
void dect_phy_mac_ft_assoc_pt_remove_reason(uint32_t long_rd_id, uint8_t cause,
					   bool neighbor_initiated);
void dect_phy_mac_ft_assoc_clear_all(void);

/* The PT was heard: an uplink transmission from it restarts the inactivity time. */
void dect_phy_mac_ft_assoc_pt_heard(uint32_t long_rd_id);
/* ULPeriod of the PT in milliseconds from its association request, 0 when it gave none.
 * An FT that does not hear the PT for this period and the retransmission allowance releases it
 * with the long inactivity cause.
 */
void dect_phy_mac_ft_assoc_pt_ul_period_set(uint32_t long_rd_id, uint32_t ul_period_ms);

bool dect_phy_mac_ft_assoc_pt_is_associated(uint32_t long_rd_id);
bool dect_phy_mac_ft_assoc_peer_matches(uint32_t id, uint16_t short_id);
bool dect_phy_mac_ft_assoc_peer_is_ft(uint32_t id);
/* The PT operates in the FT mode, or has told in its RD Capability IE that it can (FT and PT). */
bool dect_phy_mac_ft_assoc_peer_relay_capable(uint32_t id);
/* True when the child indicated Mesh support and so takes DLC routing headers. */
bool dect_phy_mac_ft_assoc_peer_mesh(uint32_t id);

/* Discard application traffic and page for one Release TX, without expecting a response. */
int dect_phy_mac_ft_assoc_release_start(uint32_t long_rd_id, uint8_t mcs, int8_t power_dbm);
/* Claim one response opportunity. Before submission it can expire with the paging budget. */
int dect_phy_mac_ft_assoc_release_claim(uint32_t long_rd_id,
				      struct dect_phy_mac_ft_assoc_tx_info *info,
				      uint32_t *handle);
void dect_phy_mac_ft_assoc_release_complete(uint32_t handle, bool success);
bool dect_phy_mac_ft_assoc_release_is_current(uint32_t handle);
/* Pin the logical procedure before modem submission; rejection must call complete(false). */
bool dect_phy_mac_ft_assoc_release_submitting(uint32_t handle);

/* Writes the long RD IDs of the associated PTs and returns their count */
int dect_phy_mac_ft_assoc_long_rd_ids_get(uint32_t *long_rd_ids, int max_count);

/* Returns 0 and the long RD ID of an associated PT, or -ENOENT */
int dect_phy_mac_ft_assoc_long_rd_id_get(uint16_t short_rd_id, uint32_t *long_rd_id_out);

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* Resolves the PT, reserves any requested response, and processes feedback atomically with
 * association lifecycle changes. On -ENOSPC, no feedback or HARQ data is consumed.
 */
int dect_phy_mac_ft_assoc_harq_pcc_handle(
	uint16_t short_rd_id, uint64_t stf_start_time,
	const struct dect_phy_header_type2_format0_t *header, uint32_t *long_rd_id_out,
	uint32_t *handle, enum dect_phy_mac_harq_tx_result *result);
/* Serialize preparation with release, including data taken from an earlier TX occasion. */
int dect_phy_mac_ft_assoc_harq_tx_prepare(uint32_t long_rd_id, const uint8_t *data,
					uint16_t length,
					union nrf_modem_dect_phy_hdr *header);
int dect_phy_mac_ft_assoc_harq_tx_prepare_epoch(uint32_t id, const uint8_t *data, uint16_t length,
					      union nrf_modem_dect_phy_hdr *header, uint32_t epoch);
/* Bytes of queued data for the PT, not yet in HARQ, or 0 during release */
uint32_t dect_phy_mac_ft_assoc_tx_queue_bytes_get(uint32_t long_rd_id);
/* Bytes of data for the PT that are not yet sent, or 0 during release: queued, taken by a TX
 * occasion and not yet stored in HARQ, or waiting in HARQ for the first TX or a retransmission.
 * Reported as the buffer status in the HARQ response, so that the PT polls for the data without
 * waiting for paging.
 */
uint32_t dect_phy_mac_ft_assoc_tx_buffered_bytes_get(uint32_t long_rd_id);
#endif
/* Highest fill of the DLC queues to the associated children, in percent of SDUs or bytes */
uint8_t dect_phy_mac_ft_assoc_tx_queue_fill_percent(void);

/* The PT has responded to paging, e.g. with a HARQ retransmission as the response */
void dect_phy_mac_ft_assoc_paging_reset(uint32_t long_rd_id);

/* Queues data for a PT. Returns -ESHUTDOWN during release.
 * mcs and tx_power_dbm are used in the following TX occasions.
 */
int dect_phy_mac_ft_assoc_tx_data_add(uint32_t long_rd_id, const uint8_t *data, uint16_t data_len,
				      uint8_t mcs, int8_t tx_power_dbm);
int dect_phy_mac_ft_assoc_tx_extension_add(uint32_t id, const uint8_t *data, uint16_t length,
					 uint8_t mcs, int8_t power_dbm);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* Queues a Resource Allocation IE for a PT, which is sent as a MAC IE in the next TX occasion
 * and pages the PT. Returns -ENOENT for a PT that is not associated.
 */
int dect_phy_mac_ft_assoc_tx_resource_alloc_add(uint32_t id,
						const dect_phy_mac_resource_alloc_ie_t *ie,
						uint8_t mcs, int8_t power_dbm);
/* True while a Resource Allocation IE or HARQ DL PDU is pending for the PT (must deliver over
 * HARQ with paging before sending unacknowledged burst DL in the updated places).
 */
bool dect_phy_mac_ft_assoc_pt_harq_dl_pending(uint32_t long_rd_id);
/* Notifies that a HARQ downlink transmission for a PT completed (ACKed or failed) so pending
 * scheduled access place announcements can either finish or be re-queued on failure.
 */
void dect_phy_mac_ft_assoc_sa_announce_harq_done(uint32_t long_rd_id, bool acked);
/* Returns true and clears the pending retry flag when a previous Resource Allocation IE delivery
 * for the PT was discarded (paging timeout or HARQ failure) and must be queued again.
 */
bool dect_phy_mac_ft_assoc_sa_announce_retry_take(uint32_t long_rd_id);
#endif
int dect_phy_mac_ft_assoc_tx_routed_data_add(uint32_t id, const uint8_t *data, uint16_t length,
					   uint8_t mcs, int8_t power_dbm);

/* Selects PTs with pending Release, queued data, or HARQ data waiting for feedback or
 * retransmission, to be paged in a cluster beacon. With new_round, called once per cluster beacon:
 * updates paging counters and the round robin. Without new_round, re-selects for the same
 * beacon without updating them, e.g. when the beacon is re-encoded after a TX occasion.
 * Returns the number of short RD IDs written to short_rd_ids.
 */
int dect_phy_mac_ft_assoc_paging_rd_ids_get(uint16_t *short_rd_ids, int max_count,
					    bool new_round);

/* TX occasion towards a PT, e.g. after a Keep Alive or for HARQ data prepared in advance: moves
 * queued data that fits into max_slots, after mac_header_len bytes of MAC headers,
 * to mac_sdu_list.
 * Returns the number of encoded SDU bytes, 0 if nothing to send, or negative errno.
 */
int dect_phy_mac_ft_assoc_tx_occasion(uint32_t long_rd_id, uint8_t max_slots,
				      uint16_t mac_header_len,
				      struct dect_phy_mac_ft_assoc_tx_info *tx_info_out,
				      sys_dlist_t *mac_sdu_list);

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* Returns link TX parameters for an associated PT without dequeuing DLC data, for sending
 * standalone MAC control IEs (such as Radio Device Status IE) in a scheduled access downlink
 * occurrence.
 */
int dect_phy_mac_ft_assoc_tx_info_get(uint32_t long_rd_id,
				      struct dect_phy_mac_ft_assoc_tx_info *tx_info_out);
#endif

/* Max DLC SDU data length that fits into one TX occasion with the given parameters */
int dect_phy_mac_ft_assoc_max_sdu_len_get(uint8_t max_slots, uint16_t mac_header_len,
					  uint8_t mcs);

void dect_phy_mac_ft_assoc_status_print(dect_phy_mac_print_fn print, const void *context);

#endif /* DECT_PHY_MAC_FT_ASSOC_H */
