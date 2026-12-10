/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/irq_offload.h>
#include <zephyr/ztest.h>
#include <dect_radio_resource_ctrl.h>

static dect_radio_resource_ctrl_token_t tokens[100];
static size_t token_count;
static int callback_count;
static int callback_status;
static enum dect_radio_resource_ctrl_event last_event;
static uint32_t last_generation;
static dect_radio_resource_ctrl_token_t bind_token;
static int bind_mode;
static size_t observed_capacity;

static struct dect_radio_resource_ctrl_window window(uint64_t start, uint64_t duration,
						    uint64_t period)
{
	return (struct dect_radio_resource_ctrl_window){
		.owner = {
			.role = DECT_RADIO_RESOURCE_CTRL_DRIVER,
			.link_id = 7,
			.generation = 9,
		},
		.channel = 1665,
		.start = start,
		.duration = duration,
		.period = period,
	};
}

static void track(dect_radio_resource_ctrl_token_t token)
{
	zassert_true(token_count < ARRAY_SIZE(tokens));
	tokens[token_count++] = token;
}

static dect_radio_resource_ctrl_token_t reserve(struct dect_radio_resource_ctrl_window work)
{
	dect_radio_resource_ctrl_token_t token;

	zassert_ok(dect_radio_resource_ctrl_reserve(&work, &token));
	track(token);
	return token;
}

static void event(dect_radio_resource_ctrl_token_t token,
		  const struct dect_radio_resource_ctrl_owner *owner,
		  enum dect_radio_resource_ctrl_event type, int status, void *context)
{
	struct dect_radio_resource_ctrl_status counts;

	/* Reentry proves callbacks do not run under the admission lock. */
	dect_radio_resource_ctrl_status_get(&counts);
	callback_count++;
	callback_status = status;
	last_event = type;
	last_generation = owner->generation;
	zassert_equal(context, &callback_count);
}

static void after(void *fixture)
{
	for (size_t i = token_count; i; i--) {
		int ret = dect_radio_resource_ctrl_cancel(tokens[i - 1]);

		if (ret == -EINPROGRESS) {
			zassert_ok(dect_radio_resource_ctrl_complete(tokens[i - 1]));
		} else {
			zassert_true(ret == 0 || ret == -ENOENT);
		}
	}
	token_count = 0;
	struct dect_radio_resource_ctrl_status status;

	dect_radio_resource_ctrl_status_get(&status);
	zassert_equal(status.operations, 0);
	zassert_equal(status.reservations, 0);
	callback_count = 0;
}

ZTEST(radio_resource_ctrl, test_gcd_conflict_and_overflow)
{
	dect_radio_resource_ctrl_token_t token;
	struct dect_radio_resource_ctrl_window candidate = window(13, 1, 21);

	reserve(window(10, 1, 15));
	zassert_equal(dect_radio_resource_ctrl_reserve(&candidate, &token), -EBUSY);
	candidate = window(11, 1, 15);
	zassert_ok(dect_radio_resource_ctrl_reserve(&candidate, &token));
	track(token);
	candidate = window(UINT64_MAX - 2, 4, 0);
	zassert_equal(dect_radio_resource_ctrl_reserve(&candidate, &token), -EINVAL);
	candidate = window(0, 1, 0);
	candidate.before = 1;
	zassert_equal(dect_radio_resource_ctrl_reserve(&candidate, &token), -EINVAL);
}

ZTEST(radio_resource_ctrl, test_cancel_retains_exact_airtime_and_stale_handle)
{
	struct dect_radio_resource_ctrl_window operation = window(100, 20, 0);
	dect_radio_resource_ctrl_token_t token;
	uint32_t handle;

	zassert_ok(dect_radio_resource_ctrl_admit(&operation, event, &callback_count,
						 &token, &handle));
	track(token);
	zassert_ok(dect_radio_resource_ctrl_commit(token, 10, operation.channel));
	zassert_equal(dect_radio_resource_ctrl_cancel(token), -EINPROGRESS);
	operation = window(110, 10, 0);
	zassert_true(dect_radio_resource_ctrl_available(&operation));
	operation.start = 109;
	zassert_false(dect_radio_resource_ctrl_available(&operation));
	zassert_ok(dect_radio_resource_ctrl_complete_handle(handle, -ECANCELED));
	zassert_equal(callback_count, 1);
	zassert_equal(callback_status, -ECANCELED);
	zassert_equal(last_event, DECT_RADIO_RESOURCE_CTRL_COMPLETED);
	zassert_equal(last_generation, 9);
	dect_radio_resource_ctrl_token_t next;
	uint32_t next_handle;

	zassert_ok(dect_radio_resource_ctrl_admit(&operation, NULL, NULL, &next, &next_handle));
	track(next);
	zassert_not_equal(token, next);
	zassert_not_equal(handle, next_handle);
	zassert_equal(dect_radio_resource_ctrl_complete_handle(handle, 0), -ENOENT);
	zassert_false(dect_radio_resource_ctrl_available(&operation));
}

ZTEST(radio_resource_ctrl, test_displacement_only_before_protocol_commit)
{
	struct dect_radio_resource_ctrl_window work = window(100, 10, 0);
	dect_radio_resource_ctrl_token_t token;
	dect_radio_resource_ctrl_token_t replacement;

	zassert_ok(dect_radio_resource_ctrl_reserve_work(&work, true, false, event, &callback_count,
						&token));
	track(token);
	zassert_ok(dect_radio_resource_ctrl_reserve_work(&work, false, true, NULL, NULL,
							&replacement));
	track(replacement);
	zassert_equal(callback_count, 1);
	zassert_equal(last_event, DECT_RADIO_RESOURCE_CTRL_DISPLACED);
	zassert_equal(dect_radio_resource_ctrl_cancel(token), -ENOENT);
	zassert_equal(dect_radio_resource_ctrl_reserve_work(&work, false, true, NULL, NULL, &token),
		      -EBUSY);
	zassert_ok(dect_radio_resource_ctrl_cancel(replacement));
	zassert_ok(dect_radio_resource_ctrl_reserve_work(&work, true, false, event, &callback_count,
						&token));
	track(token);
	zassert_ok(dect_radio_resource_ctrl_acquire(token, &work, &replacement));
	track(replacement);
	zassert_equal(dect_radio_resource_ctrl_reserve_work(&work, false, true, NULL, NULL, &token),
		      -EBUSY);
	zassert_ok(dect_radio_resource_ctrl_cancel(replacement));
	zassert_equal(dect_radio_resource_ctrl_reserve_work(&work, false, true, NULL, NULL,
							   &replacement),
		      -EBUSY);
}

static void fill_isr(const void *argument)
{
	struct dect_radio_resource_ctrl_window work = window(100, 1, 0);
	dect_radio_resource_ctrl_token_t token;

	zassert_true(k_is_in_isr());
	for (size_t i = 0; i < 96; i++) {
		work.start = 100 + i;
		zassert_ok(dect_radio_resource_ctrl_reserve(&work, &token));
		track(token);
	}
	work.start++;
	zassert_equal(dect_radio_resource_ctrl_reserve(&work, &token), -ENOMEM);
}

ZTEST(radio_resource_ctrl, test_isr_bounded_capacity)
{
	irq_offload(fill_isr, NULL);
}

static int payload(uint8_t *buffer, size_t capacity, uint64_t start, size_t *length, void *context)
{
	struct dect_radio_resource_ctrl_window conflict = window(start, 1, 0);

	zassert_false(dect_radio_resource_ctrl_available(&conflict));
	observed_capacity = capacity;
	if (bind_mode == 1) {
		return -ENODATA;
	}
	if (bind_mode == 2) {
		return -EIO;
	}
	if (bind_mode == 3) {
		*length = capacity + 1;
		return 0;
	}
	if (bind_mode == 4) {
		return 0;
	}
	if (bind_mode == 5) {
		zassert_equal(dect_radio_resource_ctrl_cancel(bind_token), -EINPROGRESS);
	}
	memset(buffer, 0x5a, capacity);
	*length = capacity;
	return 0;
}

ZTEST(radio_resource_ctrl, test_late_binding_order_capacity_skip_and_error)
{
	struct dect_radio_resource_ctrl_window work = window(100, 10, 0);
	uint32_t handle;
	uint8_t buffer[17];
	size_t length;

	zassert_ok(dect_radio_resource_ctrl_admit(&work, NULL, NULL, &bind_token, &handle));
	track(bind_token);
	bind_mode = 0;
	zassert_ok(dect_radio_resource_ctrl_bind(bind_token, payload, NULL,
					buffer, sizeof(buffer), &length));
	zassert_equal(observed_capacity, sizeof(buffer));
	zassert_equal(length, sizeof(buffer));
	zassert_equal(buffer[16], 0x5a);
	static const int results[] = {-ENODATA, -EIO, -EMSGSIZE, -ENODATA, -ECANCELED};

	for (bind_mode = 1; bind_mode <= ARRAY_SIZE(results); bind_mode++) {
		zassert_equal(dect_radio_resource_ctrl_bind(bind_token, payload, NULL,
						   buffer, sizeof(buffer),
						   &length), results[bind_mode - 1]);
	}
	zassert_equal(dect_radio_resource_ctrl_commit(bind_token, 10, work.channel), -EINVAL);
}

ZTEST(radio_resource_ctrl, test_submitted_descendant_survives_envelope_release)
{
	struct dect_radio_resource_ctrl_window work = window(100, 20, 50);
	dect_radio_resource_ctrl_token_t reservation = reserve(work);
	dect_radio_resource_ctrl_token_t operation;

	work.period = 0;
	work.duration = 5;
	zassert_ok(dect_radio_resource_ctrl_acquire(reservation, &work, &operation));
	track(operation);
	zassert_ok(dect_radio_resource_ctrl_submitted(operation));
	dect_radio_resource_ctrl_release(reservation);
	zassert_false(dect_radio_resource_ctrl_available(&work));
	work.start += 5;
	zassert_true(dect_radio_resource_ctrl_available(&work));
}

ZTEST(radio_resource_ctrl, test_adapter_handle_claim_uses_token_not_generated_handle_routing)
{
	struct dect_radio_resource_ctrl_window work = window(100, 10, 0);
	dect_radio_resource_ctrl_token_t first;
	dect_radio_resource_ctrl_token_t second;

	work.owner.role = DECT_RADIO_RESOURCE_CTRL_API;
	zassert_ok(dect_radio_resource_ctrl_claim(&work, 1006, &first));
	track(first);
	zassert_ok(dect_radio_resource_ctrl_submitted(first));
	zassert_equal(dect_radio_resource_ctrl_complete_handle(1006, 0), -ENOENT);
	zassert_equal(dect_radio_resource_ctrl_cancel(first), -EINPROGRESS);
	zassert_false(dect_radio_resource_ctrl_available(&work));
	zassert_ok(dect_radio_resource_ctrl_complete(first));
	zassert_ok(dect_radio_resource_ctrl_claim(&work, 1006, &second));
	track(second);
	zassert_not_equal(first, second);
	zassert_equal(dect_radio_resource_ctrl_complete(first), -ENOENT);
	zassert_false(dect_radio_resource_ctrl_available(&work));
}

ZTEST(radio_resource_ctrl, test_scheduled_role_is_admitted_and_conflicts)
{
	struct dect_radio_resource_ctrl_window scheduled = window(1000, 50, 5000);
	struct dect_radio_resource_ctrl_window cluster = window(1020, 10, 4000);
	struct dect_radio_resource_ctrl_window next = window(1000, 50, 5000);
	dect_radio_resource_ctrl_token_t token;

	scheduled.owner.role = DECT_RADIO_RESOURCE_CTRL_SCHEDULED;
	scheduled.owner.link_id = 0x12345678;
	zassert_false(dect_radio_resource_ctrl_role_active(DECT_RADIO_RESOURCE_CTRL_SCHEDULED));
	reserve(scheduled);

	/* The comparison of the periodic windows uses the greatest common divisor of the
	 * periods, so a window of another role with another period meets the scheduled one
	 */
	zassert_equal(dect_radio_resource_ctrl_reserve(&cluster, &token), -EBUSY);
	zassert_false(dect_radio_resource_ctrl_available(&cluster));
	cluster.start = 1100;
	zassert_true(dect_radio_resource_ctrl_available(&cluster));
	cluster.owner.role = DECT_RADIO_RESOURCE_CTRL_CLUSTER;
	cluster.period = 5000;
	zassert_ok(dect_radio_resource_ctrl_reserve(&cluster, &token));
	track(token);

	/* The first free place after the scheduled window and the cluster window */
	next.owner.role = DECT_RADIO_RESOURCE_CTRL_SCHEDULED;
	next.owner.link_id = 0x9abcdef0;
	next.period = 5000;
	next.duration = 60;
	zassert_ok(dect_radio_resource_ctrl_reserve_next(&next, 1000 + 4000, 10, &token));
	track(token);
	/* The gap between the two windows is 50 ticks, so the 60 ticks start after the cluster */
	zassert_equal(next.start, 1110, "start %llu", (unsigned long long)next.start);
	zassert_false(dect_radio_resource_ctrl_role_active(DECT_RADIO_RESOURCE_CTRL_SCHEDULED),
		      "A reservation is not an active operation");
}

ZTEST(radio_resource_ctrl, test_scheduled_role_occurrence_is_acquired_like_other_roles)
{
	struct dect_radio_resource_ctrl_window envelope = window(2000, 100, 5000);
	struct dect_radio_resource_ctrl_window occurrence = window(2000, 40, 0);
	dect_radio_resource_ctrl_token_t reservation;
	dect_radio_resource_ctrl_token_t operation;

	envelope.owner.role = DECT_RADIO_RESOURCE_CTRL_SCHEDULED;
	envelope.owner.link_id = 0x12345678;
	occurrence.owner = envelope.owner;
	reservation = reserve(envelope);
	zassert_ok(dect_radio_resource_ctrl_acquire(reservation, &occurrence, &operation));
	track(operation);
	zassert_true(dect_radio_resource_ctrl_role_active(DECT_RADIO_RESOURCE_CTRL_SCHEDULED));

	/* The role does not clash with the roles that are already in use */
	zassert_false(dect_radio_resource_ctrl_role_active(DECT_RADIO_RESOURCE_CTRL_CLUSTER));
	zassert_false(dect_radio_resource_ctrl_role_active(DECT_RADIO_RESOURCE_CTRL_API));
	zassert_ok(dect_radio_resource_ctrl_cancel(operation));
	zassert_false(dect_radio_resource_ctrl_role_active(DECT_RADIO_RESOURCE_CTRL_SCHEDULED));

	/* A role after the last one is still refused */
	envelope.owner.role = DECT_RADIO_RESOURCE_CTRL_SCHEDULED + 1;
	zassert_equal(dect_radio_resource_ctrl_reserve(&envelope, &reservation), -EINVAL);
}

ZTEST(radio_resource_ctrl, test_place_windows_overlap_a_reservation_that_yields)
{
	struct dect_radio_resource_ctrl_window block = window(1000, 800, 5000);
	struct dect_radio_resource_ctrl_window place = window(1200, 100, 5000);
	struct dect_radio_resource_ctrl_window occurrence = window(1200, 40, 0);
	struct dect_radio_resource_ctrl_window cluster_op = window(1500, 40, 0);
	dect_radio_resource_ctrl_token_t block_token;
	dect_radio_resource_ctrl_token_t place_token;
	dect_radio_resource_ctrl_token_t token;

	block.owner.role = DECT_RADIO_RESOURCE_CTRL_CLUSTER;
	place.owner.role = DECT_RADIO_RESOURCE_CTRL_PARENT;
	place.owner.link_id = 0x1234;
	occurrence.owner = place.owner;
	cluster_op.owner = block.owner;
	/* The window of another role meets the block */
	block.yields_to_place = false;
	block_token = reserve(block);
	zassert_false(dect_radio_resource_ctrl_available(&place));
	zassert_ok(dect_radio_resource_ctrl_cancel(block_token));
	/* A window that is not in a place does not overlap a block that yields */
	block.yields_to_place = true;
	block_token = reserve(block);
	zassert_false(dect_radio_resource_ctrl_available(&place));
	/* A window in a place does, and an operation in it too */
	place.in_place = true;
	zassert_true(dect_radio_resource_ctrl_available(&place));
	place_token = reserve(place);
	zassert_ok(dect_radio_resource_ctrl_acquire(place_token, &occurrence, &token));
	track(token);
	/* An operation of the block that meets the window in the place is refused */
	cluster_op.start = 1210;
	zassert_equal(dect_radio_resource_ctrl_acquire(block_token, &cluster_op, &token), -EBUSY);
	/* and one that does not meet it is admitted */
	cluster_op.start = 1600;
	zassert_ok(dect_radio_resource_ctrl_acquire(block_token, &cluster_op, &token));
	track(token);
	/* A window in a place of another owner than the block that does not yield stays refused */
	zassert_ok(dect_radio_resource_ctrl_cancel(block_token));
	block.yields_to_place = false;
	zassert_equal(dect_radio_resource_ctrl_reserve(&block, &token), -EBUSY);
}

ZTEST(radio_resource_ctrl, test_operation_reach_extends_where_operations_are_admitted)
{
	struct dect_radio_resource_ctrl_window block = window(1000, 200, 5000);
	struct dect_radio_resource_ctrl_window other = window(1500, 100, 5000);
	struct dect_radio_resource_ctrl_window inside = window(1100, 50, 0);
	struct dect_radio_resource_ctrl_window reach = window(2000, 50, 0);
	struct dect_radio_resource_ctrl_window beyond = window(3600, 50, 0);
	dect_radio_resource_ctrl_token_t block_token;
	dect_radio_resource_ctrl_token_t token;

	block.owner.role = DECT_RADIO_RESOURCE_CTRL_CLUSTER;
	inside.owner = block.owner;
	reach.owner = block.owner;
	beyond.owner = block.owner;
	block_token = reserve(block);
	/* Without a reach, an operation after the end of the block is not in the envelope */
	zassert_equal(dect_radio_resource_ctrl_acquire(block_token, &reach, &token), -EINVAL);
	zassert_ok(dect_radio_resource_ctrl_cancel(block_token));

	/* With the reach, it is admitted, and the reach is not reserved for the owner */
	block.operation_reach = 2000;
	block_token = reserve(block);
	zassert_true(dect_radio_resource_ctrl_available(&other));
	zassert_ok(dect_radio_resource_ctrl_acquire(block_token, &inside, &token));
	track(token);
	zassert_ok(dect_radio_resource_ctrl_acquire(block_token, &reach, &token));
	track(token);
	/* The operations of the reach are checked against the others as any operation is */
	other.start = 2020;
	other.period = 0;
	zassert_false(dect_radio_resource_ctrl_available(&other));
	/* and an operation after the reach is not in the envelope */
	zassert_equal(dect_radio_resource_ctrl_acquire(block_token, &beyond, &token), -EINVAL);
}

ZTEST_SUITE(radio_resource_ctrl, NULL, NULL, NULL, after, NULL);
