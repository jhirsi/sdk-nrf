/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_RADIO_RESOURCE_CTRL_H
#define DECT_RADIO_RESOURCE_CTRL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Shared, allocation-free radio resource controller: admission, overlap checks, and
 * operation ownership. It does not queue or dispatch modem work; PHY adapters and
 * dect_phy_api_scheduler reserve or claim airtime here, then submit through their
 * own dispatch policy.
 * All time quantities are modem ticks, independent of the calling protocol.
 * APIs may be called from ISR context. Callbacks run unlocked in the caller's context.
 */
enum dect_radio_resource_ctrl_role {
	DECT_RADIO_RESOURCE_CTRL_PARENT,
	DECT_RADIO_RESOURCE_CTRL_CLUSTER,
	DECT_RADIO_RESOURCE_CTRL_DISCOVERY,
	DECT_RADIO_RESOURCE_CTRL_RAW,
	DECT_RADIO_RESOURCE_CTRL_DRIVER,
	DECT_RADIO_RESOURCE_CTRL_API,
	/* Scheduled access resources of one peer (link_id is the long RD ID of the peer),
	 * ETSI TS 103 636-4 V2.2.1 clause 5.4. Only added at the end, so the values of the
	 * other roles do not change.
	 */
	DECT_RADIO_RESOURCE_CTRL_SCHEDULED,
};

struct dect_radio_resource_ctrl_owner {
	enum dect_radio_resource_ctrl_role role;
	uint32_t link_id;
	uint32_t generation;
};

struct dect_radio_resource_ctrl_window {
	struct dect_radio_resource_ctrl_owner owner;
	uint64_t start;
	uint64_t duration;
	uint64_t period;
	uint32_t before;
	uint32_t after;
	uint16_t channel;
	/* Time past the end of the duration, in which operations of the owner may be acquired. It
	 * is not reserved: the operations in it are checked against every other window, as the
	 * operations of any envelope are. A cluster has a block that its protocol keeps free, and
	 * operations in the rest of the cycle, such as the receptions of the places.
	 */
	uint32_t operation_reach;
	/* A reservation that yields to scheduled access places: a window that is in_place may
	 * overlap it (and an operation acquired in such a window too). The owner of the
	 * reservation keeps its own operations away from the places, because an operation that is
	 * acquired is checked against every other window as usual. The relay is the case: its
	 * cluster reservation is one block of time, and its PT has the places of its parent in it.
	 */
	bool yields_to_place;
	/* The window is in a scheduled access place of its owner, see yields_to_place */
	bool in_place;
};

typedef uint64_t dect_radio_resource_ctrl_token_t;

struct dect_radio_resource_ctrl_status {
	uint16_t reservations;
	uint16_t operations;
	uint16_t submitted;
	uint16_t cancel_pending;
};

int dect_radio_resource_ctrl_reserve(const struct dect_radio_resource_ctrl_window *window,
			    dect_radio_resource_ctrl_token_t *token);
int dect_radio_resource_ctrl_reserve_next(struct dect_radio_resource_ctrl_window *window,
				 uint64_t latest_start, uint64_t step,
				 dect_radio_resource_ctrl_token_t *token);
bool dect_radio_resource_ctrl_available(const struct dect_radio_resource_ctrl_window *window);
int dect_radio_resource_ctrl_replan(dect_radio_resource_ctrl_token_t token,
			   const struct dect_radio_resource_ctrl_window *window);
int dect_radio_resource_ctrl_acquire(dect_radio_resource_ctrl_token_t reservation,
			    const struct dect_radio_resource_ctrl_window *window,
			    dect_radio_resource_ctrl_token_t *token);
int dect_radio_resource_ctrl_submitted(dect_radio_resource_ctrl_token_t token);
/* -EINPROGRESS means airtime remains pinned until confirmed completion. */
int dect_radio_resource_ctrl_cancel(dect_radio_resource_ctrl_token_t token);
void dect_radio_resource_ctrl_release(uint64_t reservation);
void dect_radio_resource_ctrl_parent_retire(uint32_t link_id);
int dect_radio_resource_ctrl_complete(dect_radio_resource_ctrl_token_t token);
int dect_radio_resource_ctrl_prepare(uint64_t reservation, uint32_t handle, uint64_t start,
			    uint64_t duration, uint16_t channel, uint64_t *cookie);
/* Only for RX confirmed stopped at a PDC or cancellation. */
void dect_radio_resource_ctrl_rx_shorten(uint64_t reservation, uint32_t handle, uint64_t end);
void dect_radio_resource_ctrl_retire(uint64_t cookie);
void dect_radio_resource_ctrl_status_get(struct dect_radio_resource_ctrl_status *status);
bool dect_radio_resource_ctrl_role_active(enum dect_radio_resource_ctrl_role role);

enum dect_radio_resource_ctrl_event {
	DECT_RADIO_RESOURCE_CTRL_DISPLACED,
	DECT_RADIO_RESOURCE_CTRL_COMPLETED,
};

typedef void (*dect_radio_resource_ctrl_event_cb_t)(dect_radio_resource_ctrl_token_t token,
					 const struct dect_radio_resource_ctrl_owner *owner,
					 enum dect_radio_resource_ctrl_event event,
					 int status, void *context);

/* Only unacquired reservations explicitly opted in here can be displaced.
 * Admission is atomic; displaced notifications finish before this function returns.
 * No submitted, acquired, cancelling, or committed protocol work is displaced.
 */
int dect_radio_resource_ctrl_reserve_work(const struct dect_radio_resource_ctrl_window *window,
				bool preemptible, bool displace,
				dect_radio_resource_ctrl_event_cb_t callback, void *context,
				dect_radio_resource_ctrl_token_t *token);

/* Atomic one-shot admission for adapters without a persistent envelope.
 * Generated handles never repeat; exhausted handle space returns -EOVERFLOW.
 * The 0x5c prefix is reserved for raw; other owners use 0x5d.
 * This pins airtime before payload preparation and modem submission.
 */
int dect_radio_resource_ctrl_admit(const struct dect_radio_resource_ctrl_window *window,
			  dect_radio_resource_ctrl_event_cb_t callback, void *context,
			  dect_radio_resource_ctrl_token_t *token, uint32_t *handle);
/* Preserve an adapter's existing modem handle. Completion must use its token;
 * the adapter must exclude duplicate in-flight handles and validate event timestamps.
 */
int dect_radio_resource_ctrl_claim(const struct dect_radio_resource_ctrl_window *window,
				  uint32_t handle, dect_radio_resource_ctrl_token_t *token);
/* Pin the final, no-longer-than-admitted duration after a dynamic payload build. */
int dect_radio_resource_ctrl_commit(dect_radio_resource_ctrl_token_t token, uint64_t duration,
			   uint16_t channel);
int dect_radio_resource_ctrl_complete_handle(uint32_t handle, int status);

/* Return zero with 1..capacity bytes, -ENODATA to skip, or another negative error.
 * The callback must not change the admitted operation's timing/carrier.
 */
typedef int (*dect_radio_resource_ctrl_payload_cb_t)(uint8_t *buffer, size_t capacity,
					  uint64_t start, size_t *length, void *context);
int dect_radio_resource_ctrl_bind(dect_radio_resource_ctrl_token_t token,
			 dect_radio_resource_ctrl_payload_cb_t callback, void *context,
			 uint8_t *buffer, size_t capacity, size_t *length);

#endif /* DECT_RADIO_RESOURCE_CTRL_H */
