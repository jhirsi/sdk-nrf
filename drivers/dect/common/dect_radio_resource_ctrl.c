/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dect_radio_resource_ctrl.h>

LOG_MODULE_REGISTER(dect_radio_resource_ctrl, LOG_LEVEL_INF);

/* Static capacity for simultaneous reservations and in-flight operations across all owners.
 * The modem keeps at most about 31 PHY operations pending; this table must also cover
 * forward reservations (scheduler horizon, periodic beacon/RACH windows, and concurrent
 * roles). Sized to roughly three times that in-flight bound. Exhaustion returns -ENOMEM
 * from reserve/admit paths (see radio_resource_ctrl tests).
 */
#define RADIO_ENTRY_COUNT 96

enum radio_entry_state {
	RADIO_FREE,
	RADIO_RESERVED,
	RADIO_ACQUIRED,
	RADIO_SUBMITTED,
	RADIO_CANCEL_PENDING,
};

struct radio_entry {
	struct dect_radio_resource_ctrl_window window;
	dect_radio_resource_ctrl_token_t reservation;
	uint32_t serial;
	uint32_t handle;
	enum radio_entry_state state;
	bool preemptible;
	bool binding;
	bool generated_handle;
	dect_radio_resource_ctrl_event_cb_t callback;
	void *context;
};

static struct radio_entry entries[RADIO_ENTRY_COUNT];
static struct k_spinlock radio_lock;
static uint32_t handle_sequence;

static void log_radio_failure(const char *what, int ret)
{
	if (ret == -EBUSY) {
		LOG_DBG("%s deferred: %d", what, ret);
	} else if (ret) {
		LOG_WRN("%s failed: %d", what, ret);
	}
}

struct owner_notification {
	dect_radio_resource_ctrl_event_cb_t callback;
	void *context;
	dect_radio_resource_ctrl_token_t token;
	struct dect_radio_resource_ctrl_owner owner;
};

static struct owner_notification notification_get(const struct radio_entry *entry)
{
	return (struct owner_notification){
		.callback = entry->callback,
		.context = entry->context,
		.token = ((uint64_t)entry->serial << 32) | (uint32_t)(entry - entries + 1),
		.owner = entry->window.owner,
	};
}

static void notify(const struct owner_notification *notification,
		   enum dect_radio_resource_ctrl_event event, int status)
{
	if (notification->callback) {
		notification->callback(notification->token, &notification->owner, event,
				       status, notification->context);
	}
}

static bool owner_equal(const struct dect_radio_resource_ctrl_owner *a,
			const struct dect_radio_resource_ctrl_owner *b)
{
	return a->role == b->role && a->link_id == b->link_id &&
	       a->generation == b->generation;
}

static bool window_valid(const struct dect_radio_resource_ctrl_window *window)
{
	if (!window || window->owner.generation == 0 || window->channel == 0 ||
	    window->owner.role < DECT_RADIO_RESOURCE_CTRL_PARENT ||
	    window->owner.role > DECT_RADIO_RESOURCE_CTRL_SCHEDULED ||
	    window->duration == 0 || window->start < window->before ||
	    window->duration > UINT64_MAX - window->start ||
	    window->after > UINT64_MAX - window->start - window->duration ||
	    window->duration > UINT64_MAX - window->before - window->after) {
		return false;
	}

	uint64_t length = window->duration + window->before + window->after;

	return window->period == 0 || length <= window->period;
}

/* Greatest common divisor (Euclid). Used when both windows repeat: their relative phase
 * repeats every gcd(period_a, period_b) modem ticks, so overlap checks need only that
 * modulus instead of simulating unbounded occurrences.
 */
static uint64_t gcd(uint64_t a, uint64_t b)
{
	while (b) {
		uint64_t remainder = a % b;

		a = b;
		b = remainder;
	}
	return a;
}

static bool windows_overlap(const struct dect_radio_resource_ctrl_window *a,
			    const struct dect_radio_resource_ctrl_window *b)
{
	uint64_t a_start = a->start - a->before;
	uint64_t b_start = b->start - b->before;
	uint64_t a_length = a->duration + a->before + a->after;
	uint64_t b_length = b->duration + b->before + b->after;

	if (a->period && b->period) {
		/* Infinite repetitions meet at every relative phase modulo the periods' GCD. */
		uint64_t divisor = gcd(a->period, b->period);
		uint64_t a_phase = a_start % divisor;
		uint64_t b_phase = b_start % divisor;
		uint64_t distance = b_phase >= a_phase ? b_phase - a_phase :
						       divisor - (a_phase - b_phase);

		return distance < a_length || (distance != 0 && divisor - distance < b_length);
	}
	if (a->period) {
		uint64_t b_end = b_start + b_length;

		if (b_end <= a_start) {
			return false;
		}
		uint64_t occurrence = a_start + ((b_end - 1 - a_start) / a->period) * a->period;

		/* Subtraction avoids overflowing the end of a distant periodic occurrence. */
		return occurrence >= b_start || b_start - occurrence < a_length;
	}
	if (b->period) {
		return windows_overlap(b, a);
	}
	return a_start < b_start + b_length && b_start < a_start + a_length;
}

static dect_radio_resource_ctrl_token_t entry_token(const struct radio_entry *entry)
{
	return ((uint64_t)entry->serial << 32) | (uint32_t)(entry - entries + 1);
}

static struct radio_entry *entry_get(dect_radio_resource_ctrl_token_t token)
{
	uint32_t index = (uint32_t)token;

	if (index == 0 || index > ARRAY_SIZE(entries)) {
		return NULL;
	}
	struct radio_entry *entry = &entries[index - 1];

	return entry->state != RADIO_FREE && entry_token(entry) == token ? entry : NULL;
}

static int entry_add(const struct dect_radio_resource_ctrl_window *window,
		     dect_radio_resource_ctrl_token_t reservation, enum radio_entry_state state,
		     dect_radio_resource_ctrl_token_t *token)
{
	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		struct radio_entry *entry = &entries[i];

		/* Retire a slot rather than allow an old token to become valid after wrap. */
		if (entry->state != RADIO_FREE || entry->serial == UINT32_MAX) {
			continue;
		}
		entry->window = *window;
		entry->reservation = reservation;
		entry->handle = 0;
		entry->preemptible = false;
		entry->binding = false;
		entry->generated_handle = false;
		entry->callback = NULL;
		entry->context = NULL;
		entry->serial++;
		entry->state = state;
		*token = entry_token(entry);
		return 0;
	}
	return -ENOMEM;
}

/* A block that yields to the places (the frames of the own cluster of a relay, in the reservation
 * or when it is acquired for an occurrence) and a window in a place do not conflict, for either
 * of them being the one that is added. The window in a place has been checked against the busy
 * slots of the block, which are only a part of its frames.
 */
static bool place_exempt(const struct dect_radio_resource_ctrl_window *window,
			 const struct radio_entry *entry)
{
	return (entry->window.yields_to_place && window->in_place) ||
	       (window->yields_to_place && entry->window.in_place);
}

static bool conflicts(const struct dect_radio_resource_ctrl_window *window,
		      dect_radio_resource_ctrl_token_t ignore)
{
	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		const struct radio_entry *entry = &entries[i];

		if (entry->state == RADIO_FREE || entry_token(entry) == ignore ||
		    (ignore && entry->reservation == ignore)) {
			continue;
		}
		if (windows_overlap(window, &entry->window) && !place_exempt(window, entry)) {
			return true;
		}
	}
	return false;
}

int dect_radio_resource_ctrl_reserve(const struct dect_radio_resource_ctrl_window *window,
			     dect_radio_resource_ctrl_token_t *token)
{
	if (!token || !window_valid(window)) {
		LOG_ERR("Invalid radio reservation");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	int ret = conflicts(window, 0) ? -EBUSY : entry_add(window, 0, RADIO_RESERVED, token);

	k_spin_unlock(&radio_lock, key);
	if (ret) {
		log_radio_failure("Radio reservation", ret);
	}
	return ret;
}

int dect_radio_resource_ctrl_replan(dect_radio_resource_ctrl_token_t token,
			    const struct dect_radio_resource_ctrl_window *window)
{
	if (!window_valid(window)) {
		LOG_ERR("Invalid radio replan");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(token);
	int ret;

	if (!entry || entry->state != RADIO_RESERVED) {
		ret = -ENOENT;
	} else if (!owner_equal(&entry->window.owner, &window->owner)) {
		ret = -EINVAL;
	} else if (conflicts(window, token)) {
		ret = -EBUSY;
	} else {
		entry->window = *window;
		ret = 0;
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Radio replan failed: %d", ret);
	}
	return ret;
}

int dect_radio_resource_ctrl_reserve_next(struct dect_radio_resource_ctrl_window *window,
				   uint64_t latest_start, uint64_t step,
				   dect_radio_resource_ctrl_token_t *token)
{
	if (!token || !window_valid(window) || !step || latest_start < window->start ||
	    (latest_start - window->start) / step >= 1024) {
		LOG_ERR("Invalid radio admission search");
		return -EINVAL;
	}
	struct dect_radio_resource_ctrl_window candidate = *window;
	int ret = -EBUSY;
	k_spinlock_key_t key = k_spin_lock(&radio_lock);

	while (window_valid(&candidate)) {
		if (!conflicts(&candidate, 0)) {
			ret = entry_add(&candidate, 0, RADIO_RESERVED, token);
			if (!ret) {
				*window = candidate;
			}
			break;
		}
		if (latest_start - candidate.start < step) {
			break;
		}
		candidate.start += step;
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		if (latest_start > window->start) {
			LOG_WRN("No admitted radio phase: %d", ret);
		} else {
			LOG_DBG("No admitted radio phase: %d", ret);
		}
	}
	return ret;
}

bool dect_radio_resource_ctrl_available(const struct dect_radio_resource_ctrl_window *window)
{
	if (!window_valid(window)) {
		LOG_ERR("Invalid radio availability query");
		return false;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	bool available = !conflicts(window, 0);

	k_spin_unlock(&radio_lock, key);
	return available;
}

static bool contains(const struct dect_radio_resource_ctrl_window *envelope,
		     const struct dect_radio_resource_ctrl_window *window)
{
	uint64_t start = window->start - window->before;
	uint64_t base = envelope->start - envelope->before;
	uint64_t length = envelope->duration + envelope->operation_reach + envelope->before +
			  envelope->after;
	uint64_t duration = window->duration + window->before + window->after;

	if (start < base || duration > length) {
		return false;
	}
	uint64_t offset = start - base;

	if (envelope->period) {
		offset %= envelope->period;
	}
	return offset <= length - duration;
}

int dect_radio_resource_ctrl_acquire(dect_radio_resource_ctrl_token_t reservation,
			     const struct dect_radio_resource_ctrl_window *window,
			     dect_radio_resource_ctrl_token_t *token)
{
	if (!token || !window_valid(window) || window->period != 0) {
		LOG_ERR("Invalid radio operation");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *envelope = entry_get(reservation);
	int ret = 0;

	if (!envelope || envelope->state != RADIO_RESERVED) {
		ret = -ENOENT;
	} else if (!owner_equal(&envelope->window.owner, &window->owner) ||
		   envelope->window.channel != window->channel ||
		   !contains(&envelope->window, window)) {
		ret = -EINVAL;
	} else {
		for (int i = 0; i < ARRAY_SIZE(entries); i++) {
			const struct radio_entry *entry = &entries[i];

			if (entry->state == RADIO_FREE || entry_token(entry) == reservation) {
				continue;
			}
			struct dect_radio_resource_ctrl_window candidate = *window;
			struct dect_radio_resource_ctrl_window occupied = entry->window;

			/* An operation in a place of its envelope may be over a reservation that
			 * yields to the places.
			 */
			candidate.in_place = envelope->window.in_place;
			if (place_exempt(&candidate, entry)) {
				continue;
			}

			/* The envelope guards other owners. Its protocol supplies internal
			 * TX/RX transition timing, without charging the guard twice.
			 */
			if (entry->reservation == reservation) {
				candidate.before = 0;
				candidate.after = 0;
				occupied.before = 0;
				occupied.after = 0;
			}
			if (windows_overlap(&candidate, &occupied)) {
				ret = -EBUSY;
				break;
			}
		}
		if (!ret) {
			ret = entry_add(window, reservation, RADIO_ACQUIRED, token);
			if (!ret) {
				/* Once committed to an operation, never displace this protocol. */
				envelope->preemptible = false;
			}
		}
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Radio operation admission failed: %d", ret);
	}
	return ret;
}

int dect_radio_resource_ctrl_submitted(dect_radio_resource_ctrl_token_t token)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(token);
	int ret = 0;

	if (!entry) {
		ret = -ENOENT;
	} else if (entry->binding || entry->state != RADIO_ACQUIRED) {
		ret = -EINVAL;
	} else {
		entry->state = RADIO_SUBMITTED;
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Radio submission ownership failed: %d", ret);
	}
	return ret;
}

static void entry_release_unsubmitted(struct radio_entry *entry)
{
	if (entry->state == RADIO_RESERVED) {
		dect_radio_resource_ctrl_token_t token = entry_token(entry);

		for (int i = 0; i < ARRAY_SIZE(entries); i++) {
			if (entries[i].state == RADIO_ACQUIRED && entries[i].reservation == token) {
				entries[i].state = entries[i].binding ?
					RADIO_CANCEL_PENDING : RADIO_FREE;
			}
		}
	}
	entry->state = RADIO_FREE;
}

int dect_radio_resource_ctrl_cancel(dect_radio_resource_ctrl_token_t token)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(token);
	int ret = 0;

	if (!entry) {
		ret = -ENOENT;
	} else if (entry->binding || entry->state == RADIO_SUBMITTED ||
		   entry->state == RADIO_CANCEL_PENDING) {
		entry->state = RADIO_CANCEL_PENDING;
		ret = -EINPROGRESS;
	} else {
		entry_release_unsubmitted(entry);
	}
	k_spin_unlock(&radio_lock, key);
	if (ret && ret != -EINPROGRESS) {
		LOG_WRN("Radio cancellation ownership failed: %d", ret);
	}
	return ret;
}

void dect_radio_resource_ctrl_release(uint64_t reservation)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(reservation);
	bool invalid = entry && entry->state != RADIO_RESERVED;

	/* Link teardown may have invalidated this queued reservation already. */
	if (entry && !invalid) {
		entry_release_unsubmitted(entry);
	}
	k_spin_unlock(&radio_lock, key);
	if (invalid) {
		LOG_ERR("Queued reservation cleanup received an operation token");
	}
}

void dect_radio_resource_ctrl_parent_retire(uint32_t link_id)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);

	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		struct radio_entry *entry = &entries[i];

		if (entry->window.owner.role == DECT_RADIO_RESOURCE_CTRL_PARENT &&
		    entry->window.owner.link_id == link_id &&
		    !entry->binding &&
		    (entry->state == RADIO_RESERVED || entry->state == RADIO_ACQUIRED)) {
			entry->state = RADIO_FREE;
		}
	}
	k_spin_unlock(&radio_lock, key);
}

static int complete_locked(struct radio_entry *entry, struct owner_notification *notification)
{
	if (!entry) {
		return -ENOENT;
	}
	if (entry->binding) {
		return -EBUSY;
	}
	if (entry->state != RADIO_SUBMITTED && entry->state != RADIO_CANCEL_PENDING) {
		return -EINVAL;
	}
	*notification = notification_get(entry);
	entry->state = RADIO_FREE;
	return 0;
}

int dect_radio_resource_ctrl_complete(dect_radio_resource_ctrl_token_t token)
{
	struct owner_notification notification;
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(token);
	int ret = complete_locked(entry, &notification);

	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Radio completion ownership failed: %d", ret);
	} else {
		notify(&notification, DECT_RADIO_RESOURCE_CTRL_COMPLETED, 0);
	}
	return ret;
}

void dect_radio_resource_ctrl_status_get(struct dect_radio_resource_ctrl_status *status)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);

	*status = (struct dect_radio_resource_ctrl_status){0};
	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		switch (entries[i].state) {
		case RADIO_RESERVED:
			status->reservations++;
			break;
		case RADIO_ACQUIRED:
			status->operations++;
			break;
		case RADIO_SUBMITTED:
			status->operations++;
			status->submitted++;
			break;
		case RADIO_CANCEL_PENDING:
			status->operations++;
			status->submitted++;
			status->cancel_pending++;
			break;
		case RADIO_FREE:
			break;
		}
	}
	k_spin_unlock(&radio_lock, key);
}

bool dect_radio_resource_ctrl_role_active(enum dect_radio_resource_ctrl_role role)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	bool active = false;

	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		active |= entries[i].state != RADIO_FREE && entries[i].state != RADIO_RESERVED &&
			entries[i].window.owner.role == role;
	}
	k_spin_unlock(&radio_lock, key);
	return active;
}

int dect_radio_resource_ctrl_prepare(uint64_t reservation, uint32_t handle, uint64_t start,
			       uint64_t duration, uint16_t channel, uint64_t *cookie)
{
	struct dect_radio_resource_ctrl_window operation;
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(reservation);
	bool valid = entry && entry->state == RADIO_RESERVED;

	if (valid) {
		operation = entry->window;
	}
	k_spin_unlock(&radio_lock, key);
	if (!valid) {
		LOG_WRN("Reservation retired before dispatch of handle %u", handle);
		return -ENOENT;
	}
	operation.start = start;
	operation.duration = duration;
	operation.period = 0;
	operation.channel = channel;
	int ret = dect_radio_resource_ctrl_acquire(reservation, &operation, cookie);

	if (!ret) {
		key = k_spin_lock(&radio_lock);
		entry = entry_get(*cookie);
		if (entry) {
			entry->handle = handle;
		}
		k_spin_unlock(&radio_lock, key);
		ret = dect_radio_resource_ctrl_submitted(*cookie);
		if (ret) {
			int cancel_ret = dect_radio_resource_ctrl_cancel(*cookie);

			if (cancel_ret && cancel_ret != -ENOENT) {
				LOG_ERR("Cannot retire rejected radio operation: %d", cancel_ret);
			}
		}
	}
	return ret;
}

void dect_radio_resource_ctrl_rx_shorten(uint64_t reservation, uint32_t handle, uint64_t end)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);

	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		struct radio_entry *entry = &entries[i];

		if ((entry->state == RADIO_SUBMITTED || entry->state == RADIO_CANCEL_PENDING) &&
		    entry->reservation == reservation && entry->handle == handle &&
		    end > entry->window.start &&
		    end - entry->window.start < entry->window.duration) {
			entry->window.duration = end - entry->window.start;
		}
	}
	k_spin_unlock(&radio_lock, key);
}

void dect_radio_resource_ctrl_retire(uint64_t cookie)
{
	(void)dect_radio_resource_ctrl_complete(cookie);
}

int dect_radio_resource_ctrl_reserve_work(const struct dect_radio_resource_ctrl_window *window,
				bool preemptible, bool displace,
				dect_radio_resource_ctrl_event_cb_t callback, void *context,
				dect_radio_resource_ctrl_token_t *token)
{
	/* Bounded stack and callback count, including from an ISR. */
	struct owner_notification notifications[8];
	int displaced[ARRAY_SIZE(notifications)];
	int count = 0;
	int ret = 0;
	bool capacity = false;

	if (!token || !window_valid(window) || (preemptible && !callback)) {
		LOG_ERR("Invalid optional radio work");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);

	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		const struct radio_entry *entry = &entries[i];

		if (entry->state == RADIO_FREE) {
			capacity |= entry->serial != UINT32_MAX;
			continue;
		}
		if (!windows_overlap(window, &entry->window)) {
			continue;
		}
		if (!displace || entry->state != RADIO_RESERVED || !entry->preemptible) {
			ret = -EBUSY;
			break;
		}
		if (count == ARRAY_SIZE(notifications)) {
			ret = -E2BIG;
			break;
		}
		displaced[count++] = i;
		capacity |= entry->serial != UINT32_MAX;
	}
	if (!ret && !capacity) {
		ret = -ENOMEM;
	}
	if (!ret) {
		for (int i = 0; i < count; i++) {
			struct radio_entry *entry = &entries[displaced[i]];

			notifications[i] = notification_get(entry);
			entry->state = RADIO_FREE;
		}
		ret = entry_add(window, 0, RADIO_RESERVED, token);
		if (!ret) {
			struct radio_entry *entry = entry_get(*token);

			entry->preemptible = preemptible;
			entry->callback = callback;
			entry->context = context;
		}
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		log_radio_failure("Optional radio work admission", ret);
		return ret;
	}
	for (int i = 0; i < count; i++) {
		notify(&notifications[i], DECT_RADIO_RESOURCE_CTRL_DISPLACED, -ECANCELED);
	}
	return 0;
}

int dect_radio_resource_ctrl_admit(const struct dect_radio_resource_ctrl_window *window,
			  dect_radio_resource_ctrl_event_cb_t callback, void *context,
			  dect_radio_resource_ctrl_token_t *token, uint32_t *handle)
{
	if (!token || !handle || !window_valid(window) || window->period) {
		LOG_ERR("Invalid direct radio operation");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	int ret;

	if (handle_sequence == 0x00ffffff) {
		ret = -EOVERFLOW;
	} else {
		ret = conflicts(window, 0) ? -EBUSY :
			entry_add(window, 0, RADIO_ACQUIRED, token);
	}
	if (!ret) {
		struct radio_entry *entry = entry_get(*token);

		/* Keep raw event classification distinct from future driver owners. */
		uint32_t prefix = window->owner.role == DECT_RADIO_RESOURCE_CTRL_RAW ?
			0x5c000000 : 0x5d000000;

		entry->handle = prefix | ++handle_sequence;
		entry->generated_handle = true;
		entry->callback = callback;
		entry->context = context;
		*handle = entry->handle;
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		log_radio_failure("Direct radio admission", ret);
	}
	return ret;
}

int dect_radio_resource_ctrl_claim(const struct dect_radio_resource_ctrl_window *window,
				  uint32_t handle, dect_radio_resource_ctrl_token_t *token)
{
	if (!token || !window_valid(window) || window->period) {
		LOG_ERR("Invalid adapter radio claim");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	int ret = conflicts(window, 0) ? -EBUSY :
		entry_add(window, 0, RADIO_ACQUIRED, token);

	if (!ret) {
		entry_get(*token)->handle = handle;
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Adapter radio admission failed: %d", ret);
	}
	return ret;
}

int dect_radio_resource_ctrl_complete_handle(uint32_t handle, int status)
{
	struct owner_notification notification;
	int ret = -ENOENT;
	k_spinlock_key_t key = k_spin_lock(&radio_lock);

	for (int i = 0; i < ARRAY_SIZE(entries); i++) {
		if (entries[i].state != RADIO_FREE && entries[i].generated_handle &&
		    entries[i].handle == handle) {
			ret = complete_locked(&entries[i], &notification);
			break;
		}
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Unknown or inactive radio handle %u: %d", handle, ret);
	} else {
		notify(&notification, DECT_RADIO_RESOURCE_CTRL_COMPLETED, status);
	}
	return ret;
}

int dect_radio_resource_ctrl_commit(dect_radio_resource_ctrl_token_t token, uint64_t duration,
			   uint16_t channel)
{
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(token);
	int ret = 0;

	if (!entry) {
		ret = -ENOENT;
	} else if (entry->binding || entry->state != RADIO_ACQUIRED || !duration ||
		   !channel || duration > entry->window.duration) {
		ret = -EINVAL;
	} else {
		entry->window.duration = duration;
		entry->window.channel = channel;
		entry->state = RADIO_SUBMITTED;
	}
	k_spin_unlock(&radio_lock, key);
	if (ret) {
		LOG_WRN("Radio operation commit failed: %d", ret);
	}
	return ret;
}

int dect_radio_resource_ctrl_bind(dect_radio_resource_ctrl_token_t token,
			 dect_radio_resource_ctrl_payload_cb_t callback, void *context,
			 uint8_t *buffer, size_t capacity, size_t *length)
{
	if (!callback || !buffer || !capacity || !length) {
		LOG_ERR("Invalid late payload binding");
		return -EINVAL;
	}
	k_spinlock_key_t key = k_spin_lock(&radio_lock);
	struct radio_entry *entry = entry_get(token);
	int ret = 0;
	uint64_t start = 0;

	if (!entry) {
		ret = -ENOENT;
	} else if (entry->binding || (entry->state != RADIO_ACQUIRED &&
				    entry->state != RADIO_SUBMITTED)) {
		ret = -EBUSY;
	} else {
		entry->binding = true;
		start = entry->window.start;
	}
	k_spin_unlock(&radio_lock, key);
	if (!ret) {
		*length = 0;
		ret = callback(buffer, capacity, start, length, context);
		if (!ret && *length == 0) {
			ret = -ENODATA;
		} else if (!ret && *length > capacity) {
			ret = -EMSGSIZE;
		}
		key = k_spin_lock(&radio_lock);
		entry = entry_get(token);
		entry->binding = false;
		if (entry->state == RADIO_CANCEL_PENDING) {
			ret = -ECANCELED;
		}
		k_spin_unlock(&radio_lock, key);
	}
	if (ret && ret != -ENODATA) {
		LOG_WRN("Late payload binding failed: %d", ret);
	}
	return ret;
}
