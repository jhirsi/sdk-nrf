/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_CLIENT_H
#define DECT_PHY_MAC_CLIENT_H

#include <zephyr/kernel.h>
#include "dect_phy_common.h"
#include "dect_phy_mac_common.h"
#include "dect_phy_mac_sample_log.h"

#define DECT_PHY_MAC_CLIENT_ASSOCIATION_RESP_WAIT_TIME_SEC (3)

/******************************************************************************/

/* Association and HARQ entry points serialize client state and require thread context. */

struct dect_phy_mac_nbr_info_list_item;

int dect_phy_mac_client_rach_tx_start(
	struct dect_phy_mac_nbr_info_list_item *target_nbr,
	struct dect_phy_mac_rach_tx_params *params);

int dect_phy_mac_client_tx_raw(struct dect_phy_mac_nbr_info_list_item *target_nbr,
			       struct dect_phy_mac_tx_raw_params *params);

void dect_mac_client_rach_tx_stop(void);

/* True while a periodic rach_tx is scheduled */
bool dect_phy_mac_client_rach_tx_ongoing(void);

int dect_phy_mac_client_associate(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				  struct dect_phy_mac_associate_params *params);

bool dect_phy_mac_client_association_ongoing(void);
/* A Random Access Resource IE of the parent was received (TS 103 636-4 V2.2.1, clause 5.3.3) */
void dect_phy_mac_client_parent_resource_received(uint32_t long_rd_id);
/* Milliseconds until the Association Release TX that was scheduled last is over, 0 if none */
uint32_t dect_phy_mac_client_release_tx_wait_ms(void);
bool dect_phy_mac_client_is_active(void);
/* Reconcile associated parents after a successful own-cluster start or stop. */
void dect_phy_mac_client_cluster_state_changed(void);
/* Snapshot parent carriers for own-cluster selection; capacity is MAX_NEIGBORS. */
int dect_phy_mac_client_parent_channels_get(uint16_t *channels);
/* Associated parents only; capacity is MAX_NEIGBORS. */
int dect_phy_mac_client_parent_ids_get(uint32_t *ids);
bool dect_phy_mac_client_parent_matches(uint32_t id, uint16_t short_id);
/* True for an associated parent whose RD Capability IE indicates Mesh support. */
bool dect_phy_mac_client_parent_mesh(uint32_t id);
/* Release the association when an associated parent beacons with a new Short RD ID. */
void dect_phy_mac_client_parent_short_rd_id_check(uint32_t long_rd_id, uint16_t short_rd_id);
int dect_phy_mac_client_routed_tx(uint32_t id, const uint8_t *data, uint16_t length);
int dect_phy_mac_client_extension_tx(uint32_t id, const uint8_t *data, uint16_t length);
/* One-hop DLC data to an associated parent without a routing header. */
int dect_phy_mac_client_direct_tx(uint32_t id, const uint8_t *data, uint16_t length);
/* Probe a complete parent beacon period after not_before, not just free startup airtime. */
int dect_phy_mac_client_parent_service_check(uint64_t not_before);

/* Abort a pending exchange when its association request TX fails. */
void dect_phy_mac_client_association_op_completed(
	const struct dect_phy_common_op_completed_params *params);

int dect_phy_mac_client_dissociate(struct dect_phy_mac_nbr_info_list_item *target_nbr,
				   struct dect_phy_mac_associate_params *params);

void dect_phy_mac_client_associate_resp_handle(
	dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_resp_t *association_resp, uint32_t rx_handle,
	const dect_phy_mac_rd_capability_ie_t *capability);

/* Association Release from an associated FT: the association is removed locally */
void dect_phy_mac_client_association_rel_handle(uint16_t ft_short_rd_id,
						dect_phy_mac_association_rel_t *association_rel);

/* Paged by an associated FT: sends a Keep Alive to its random access resource and
 * receives the data in the response window.
 */
int dect_phy_mac_client_paging_handle(uint32_t ft_long_rd_id);

/* After a CDD/CVG uplink is queued: parent answers after HARQ; open RA occasions for the reply. */
void dect_phy_mac_client_cdd_request_queued(uint32_t parent_long_rd_id);

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
/* HARQ with associated FTs: takes the HARQ feedback for our data from a received PCC */
void dect_phy_mac_client_harq_pcc_handle(struct dect_phy_common_op_pcc_rcv_params *params);

/* Completes only the current attempt matching the RX handle; false for retired/unknown handles. */
bool dect_phy_mac_client_harq_rx_completed(uint32_t phy_op_handle);

/* Records completion timing before failure handling can retire the current operation handles. */
void dect_phy_mac_client_harq_op_completed(
	const struct dect_phy_common_op_completed_params *params);

/* True when the operation handle belongs to a current association's HARQ attempt */
bool dect_phy_mac_client_harq_phy_op_is_tx(uint32_t phy_op_handle);
bool dect_phy_mac_client_harq_phy_op_is_rx(uint32_t phy_op_handle);

/* Returns true and the long RD ID of the parent when the handle is a HARQ TX or RX attempt. */
bool dect_phy_mac_client_harq_op_peer_get(uint32_t phy_op_handle, uint32_t *long_rd_id);

/* A PHY operation failed or was cancelled: if it was the TX of the data in HARQ, the TX did not
 * start and the data is retransmitted without counting the TX.
 */
void dect_phy_mac_client_harq_tx_op_failed(uint32_t phy_op_handle);

/* True while an attempt, retransmission or deferred HARQ occasion is pending */
bool dect_phy_mac_client_harq_tx_ongoing(void);

/* Drop a precomputed RACH exchange plan when the parent beacon time changes. */
void dect_phy_mac_client_parent_beacon_timing_updated(uint32_t long_rd_id);

/* Authenticated unicast traffic received from the parent refreshes PT liveness. */
void dect_phy_mac_client_parent_rx_activity(uint16_t parent_short_rd_id);
#else
static inline void dect_phy_mac_client_parent_rx_activity(uint16_t parent_short_rd_id)
{
	(void)parent_short_rd_id;
}
static inline bool dect_phy_mac_client_harq_tx_ongoing(void)
{
	return false;
}

static inline bool dect_phy_mac_client_harq_phy_op_is_tx(uint32_t phy_op_handle)
{
	(void)phy_op_handle;
	return false;
}

static inline bool dect_phy_mac_client_harq_phy_op_is_rx(uint32_t phy_op_handle)
{
	(void)phy_op_handle;
	return false;
}

static inline bool dect_phy_mac_client_harq_op_peer_get(uint32_t phy_op_handle,
							 uint32_t *long_rd_id)
{
	(void)phy_op_handle;
	(void)long_rd_id;
	return false;
}
#endif

void dect_phy_mac_client_status_print(dect_phy_mac_print_fn print, const void *context);

/******************************************************************************/

bool dect_phy_mac_client_associated_by_target_short_rd_id(uint16_t target_short_rd_id);
/* Highest fill of the DLC queues to the associated parents, in percent of SDUs or bytes */
uint8_t dect_phy_mac_client_parent_queue_fill_percent(void);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
/* A Resource Allocation IE of the parent, the places that the PT uses in place of the random
 * access resource. The parent is the one with the long RD ID, or when that is 0 the one with the
 * short RD ID (a unicast PDU has only the short RD IDs).
 */
void dect_phy_mac_client_sa_resource_alloc_rx(uint32_t parent_long_rd_id,
					      uint16_t parent_short_rd_id,
					      const dect_phy_mac_resource_alloc_ie_t *ie);
/* Marks the slots of the places of the parents in the map of the cycle of the own cluster of a
 * relay, whose first frame starts at own_beacon_time, so that the places of its own PTs are
 * where the places of its parents are not.
 */
struct dect_phy_mac_sa_map;
struct dect_phy_mac_sa_cap;
int dect_phy_mac_client_sa_map_busy_parents(struct dect_phy_mac_sa_map *map,
					    uint64_t own_beacon_time);
/* Computes the relay's current PT-side scheduled-access capacity from its associated parent(s),
 * normalized to own_cycle_frames. Sets cap_out->active to false when the device has no parent
 * (root FT / sink).
 */
void dect_phy_mac_client_sa_parent_cap_get(uint16_t own_cycle_frames,
					   struct dect_phy_mac_sa_cap *cap_out);
/* The time to add to time so that the frames of the own cluster of a relay start with the frames
 * of the first parent that has places, which is 0 when no parent has places. The places of the
 * parent are whole frames, so the own frames between them leave no part of a place of the parent
 * to the own cluster.
 */
uint64_t dect_phy_mac_client_sa_parent_frame_align(uint64_t time);
#endif
/* Radio Device Status IE (ETSI TS 103 636-4 V2.2.1, clause 6.4.3.13) from the FT with the given
 * short RD ID: the PT holds new MAC PDUs while the FT reports memory full.
 */
void dect_phy_mac_client_radio_status_rx(uint16_t short_rd_id,
					 const dect_phy_mac_radio_device_status_ie_t *status);
bool dect_phy_mac_client_associated_by_target_long_rd_id(uint32_t target_long_rd_id);
/* Includes a pending association, so dissociation can still cancel acquisition. */
bool dect_phy_mac_client_association_exists(uint32_t target_long_rd_id);

#endif /* DECT_PHY_MAC_CLIENT_H */
