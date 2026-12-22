/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <zephyr/irq_offload.h>
#include <zephyr/ztest.h>

#include "dect_phy_mac_radio.h"

static dect_phy_mac_radio_token_t tokens[128];
static size_t token_count;

static struct dect_phy_mac_radio_window window_make(uint64_t start, uint64_t duration,
						   uint64_t period)
{
	return (struct dect_phy_mac_radio_window){
		.owner = {
			.role = DECT_PHY_MAC_RADIO_PARENT,
			.link_id = 42,
			.generation = 1,
		},
		.start = start,
		.duration = duration,
		.period = period,
		.channel = 1665,
	};
}

static dect_phy_mac_radio_token_t reserve(struct dect_phy_mac_radio_window window)
{
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve(&window, &token));
	zassert_not_equal(token, 0);
	zassert_true(token_count < ARRAY_SIZE(tokens));
	tokens[token_count++] = token;
	return token;
}

static dect_phy_mac_radio_token_t acquire(dect_phy_mac_radio_token_t reservation,
					 struct dect_phy_mac_radio_window window)
{
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_acquire(reservation, &window, &token));
	zassert_true(token_count < ARRAY_SIZE(tokens));
	tokens[token_count++] = token;
	return token;
}

static void after(void *fixture)
{
	for (size_t i = token_count; i > 0; i--) {
		int ret = dect_phy_mac_radio_cancel(tokens[i - 1]);

		if (ret == -EINPROGRESS) {
			zassert_ok(dect_phy_mac_radio_complete(tokens[i - 1]));
		} else {
			zassert_true(ret == 0 || ret == -ENOENT);
		}
	}
	token_count = 0;
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 0);
}

ZTEST(radio, test_adjacent_windows_and_transition_guards)
{
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window window = window_make(110, 10, 0);

	reserve(window_make(100, 10, 0));
	token = reserve(window);
	zassert_ok(dect_phy_mac_radio_cancel(token));
	window.before = 1;
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
}

ZTEST(radio, test_half_duplex_also_applies_across_carriers)
{
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window window = window_make(105, 10, 0);

	reserve(window_make(100, 10, 0));
	window.channel++;
	window.owner.role = DECT_PHY_MAC_RADIO_CLUSTER;
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
}

ZTEST(radio, test_same_owner_does_not_allow_overlap)
{
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window window = window_make(100, 10, 0);

	reserve(window);
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
}

ZTEST(radio, test_conflict_beyond_dispatch_horizon)
{
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window window = window_make(1040, 5, 101);

	reserve(window_make(1000, 5, 100));
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
}

static void assert_calendar_match(struct dect_phy_mac_radio_window a,
				  struct dect_phy_mac_radio_window b)
{
	dect_phy_mac_radio_token_t a_token, b_token;
	bool overlap = false;

	/* Covers the largest LCM (56) and both starts in the enumerated cases. */
	for (uint64_t t = b.start; t < 1100; t++) {
		if ((t - a.start) % a.period < a.duration &&
		    (t - b.start) % b.period < b.duration) {
			overlap = true;
			break;
		}
	}
	zassert_ok(dect_phy_mac_radio_reserve(&a, &a_token));
	int ret = dect_phy_mac_radio_reserve(&b, &b_token);

	if (!ret) {
		zassert_ok(dect_phy_mac_radio_cancel(b_token));
	}
	zassert_ok(dect_phy_mac_radio_cancel(a_token));
	zassert_equal(ret, overlap ? -EBUSY : 0, "Periods %llu/%llu, starts %llu/%llu",
		      a.period, b.period, a.start, b.start);
}

ZTEST(radio, test_periodic_admission_matches_enumerated_calendar)
{
	for (uint64_t a_period = 2; a_period <= 8; a_period++) {
		for (uint64_t b_period = 2; b_period <= 8; b_period++) {
			for (uint64_t phase = 0; phase <= 8; phase++) {
				assert_calendar_match(window_make(1000, 1, a_period),
						      window_make(1000 + phase, 1, b_period));
				assert_calendar_match(window_make(1000, 1, a_period),
						      window_make(1000 + phase, 2, b_period));
				assert_calendar_match(window_make(1000, 2, a_period),
						      window_make(1000 + phase, 1, b_period));
				assert_calendar_match(window_make(1000, 2, a_period),
						      window_make(1000 + phase, 2, b_period));
			}
		}
	}
}

ZTEST(radio, test_periodic_phase_admission_and_guards)
{
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window window = window_make(150, 10, 100);

	reserve(window_make(100, 10, 100));
	token = reserve(window);
	zassert_ok(dect_phy_mac_radio_cancel(token));
	window.after = 41;
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
}

ZTEST(radio, test_single_window_before_first_period)
{
	reserve(window_make(100, 10, 20));
	reserve(window_make(80, 20, 0));
	reserve(window_make(110, 10, 0));
}

ZTEST(radio, test_single_window_overlaps_distant_period)
{
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window window = window_make(1000000000105ULL, 2, 0);

	reserve(window_make(100, 10, 100));
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
}

ZTEST(radio, test_replan_conflict_leaves_old_reservation_intact)
{
	dect_phy_mac_radio_token_t parent = reserve(window_make(100, 10, 100));
	struct dect_phy_mac_radio_window moved = window_make(150, 10, 100);
	dect_phy_mac_radio_token_t token;

	reserve(moved);
	zassert_equal(dect_phy_mac_radio_replan(parent, &moved), -EBUSY);
	struct dect_phy_mac_radio_window old = window_make(105, 1, 0);

	zassert_equal(dect_phy_mac_radio_reserve(&old, &token), -EBUSY);
}

ZTEST(radio, test_replan_cannot_change_link_or_generation)
{
	struct dect_phy_mac_radio_window window = window_make(100, 10, 100);
	dect_phy_mac_radio_token_t parent = reserve(window);

	window.owner.generation++;
	zassert_equal(dect_phy_mac_radio_replan(parent, &window), -EINVAL);
	window.owner.generation--;
	window.owner.link_id++;
	zassert_equal(dect_phy_mac_radio_replan(parent, &window), -EINVAL);
}

ZTEST(radio, test_acquire_must_fit_complete_envelope)
{
	dect_phy_mac_radio_token_t reservation = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window operation = window_make(205, 15, 0);

	token = acquire(reservation, operation);
	zassert_ok(dect_phy_mac_radio_cancel(token));
	operation.after = 1;
	zassert_equal(dect_phy_mac_radio_acquire(reservation, &operation, &token), -EINVAL);
	operation.after = 0;
	operation.start = 90;
	zassert_equal(dect_phy_mac_radio_acquire(reservation, &operation, &token), -EINVAL);
	operation.start = 205;
	operation.channel++;
	zassert_equal(dect_phy_mac_radio_acquire(reservation, &operation, &token), -EINVAL);
}

ZTEST(radio, test_operations_inside_same_envelope_still_cannot_overlap)
{
	dect_phy_mac_radio_token_t reservation = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window operation = window_make(105, 5, 0);

	acquire(reservation, operation);
	zassert_equal(dect_phy_mac_radio_acquire(reservation, &operation, &token), -EBUSY);
}

ZTEST(radio, test_cancel_waits_for_completion_before_releasing_airtime)
{
	struct dect_phy_mac_radio_window window = window_make(100, 20, 100);
	dect_phy_mac_radio_token_t reservation = reserve(window);
	dect_phy_mac_radio_token_t operation = acquire(reservation, window_make(105, 5, 0));
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_status status;

	zassert_ok(dect_phy_mac_radio_submitted(operation));
	zassert_ok(dect_phy_mac_radio_cancel(reservation));
	zassert_equal(dect_phy_mac_radio_cancel(operation), -EINPROGRESS);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 0);
	zassert_equal(status.operations, 1);
	zassert_equal(status.submitted, 1);
	zassert_equal(status.cancel_pending, 1);
	window = window_make(105, 5, 0);
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EBUSY);
	zassert_ok(dect_phy_mac_radio_complete(operation));
	reserve(window);
}

ZTEST(radio, test_cancel_reservation_retires_unsubmitted_operations)
{
	dect_phy_mac_radio_token_t reservation = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t operation = acquire(reservation, window_make(105, 5, 0));

	zassert_ok(dect_phy_mac_radio_cancel(reservation));
	zassert_equal(dect_phy_mac_radio_submitted(operation), -ENOENT);
}

ZTEST(radio, test_parent_retirement_invalidates_future_work_but_keeps_accepted_airtime)
{
	dect_phy_mac_radio_token_t parent = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t submitted = acquire(parent, window_make(105, 5, 0));
	dect_phy_mac_radio_token_t queued = acquire(parent, window_make(115, 5, 0));
	struct dect_phy_mac_radio_window other = window_make(150, 20, 100);
	dect_phy_mac_radio_token_t operation;
	struct dect_phy_mac_radio_status status;

	other.owner.link_id = 43;
	dect_phy_mac_radio_token_t other_parent = reserve(other);

	zassert_ok(dect_phy_mac_radio_submitted(submitted));
	dect_phy_mac_radio_parent_retire(42);
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_equal(status.operations, 1);
	zassert_equal(status.submitted, 1);
	zassert_equal(dect_phy_mac_radio_submitted(queued), -ENOENT);
	other.period = 0;
	zassert_equal(dect_phy_mac_radio_acquire(parent, &other, &operation), -ENOENT);
	dect_phy_mac_radio_release(parent);
	zassert_false(dect_phy_mac_radio_available(
		&(struct dect_phy_mac_radio_window) {
			.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = 1},
			.start = 105, .duration = 5, .channel = 1667,
		}));
	zassert_ok(dect_phy_mac_radio_complete(submitted));
	acquire(other_parent, other);
}

ZTEST(radio, test_replan_keeps_submitted_window_immutable)
{
	dect_phy_mac_radio_token_t reservation = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t operation = acquire(reservation, window_make(105, 5, 0));
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window moved = window_make(150, 20, 100);
	struct dect_phy_mac_radio_window old = window_make(105, 5, 0);

	zassert_ok(dect_phy_mac_radio_submitted(operation));
	zassert_ok(dect_phy_mac_radio_replan(reservation, &moved));
	zassert_equal(dect_phy_mac_radio_reserve(&old, &token), -EBUSY);
	zassert_ok(dect_phy_mac_radio_complete(operation));
	reserve(old);
}

ZTEST(radio, test_old_operation_does_not_belong_to_reused_reservation_slot)
{
	dect_phy_mac_radio_token_t old = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t operation = acquire(old, window_make(105, 5, 0));
	struct dect_phy_mac_radio_window new_window = window_make(150, 20, 100);
	dect_phy_mac_radio_token_t token;
	struct dect_phy_mac_radio_window occupied = window_make(105, 5, 0);

	zassert_ok(dect_phy_mac_radio_submitted(operation));
	zassert_ok(dect_phy_mac_radio_cancel(old));
	new_window.owner.generation++;
	dect_phy_mac_radio_token_t current = reserve(new_window);

	zassert_not_equal(old, current);
	zassert_equal(dect_phy_mac_radio_replan(current, &occupied), -EINVAL);
	occupied.owner.generation++;
	zassert_equal(dect_phy_mac_radio_replan(current, &occupied), -EBUSY);
	zassert_ok(dect_phy_mac_radio_complete(operation));
	zassert_ok(dect_phy_mac_radio_replan(current, &occupied));
	zassert_equal(dect_phy_mac_radio_reserve(&occupied, &token), -EBUSY);
}

ZTEST(radio, test_stale_token_cannot_retire_reused_slot)
{
	struct dect_phy_mac_radio_window window = window_make(100, 20, 100);
	dect_phy_mac_radio_token_t old = reserve(window);

	zassert_ok(dect_phy_mac_radio_cancel(old));
	window.owner.generation++;
	dect_phy_mac_radio_token_t current = reserve(window);

	zassert_not_equal(old, current);
	zassert_equal(dect_phy_mac_radio_cancel(old), -ENOENT);
	zassert_equal(dect_phy_mac_radio_complete(old), -ENOENT);
	zassert_ok(dect_phy_mac_radio_cancel(current));
}

ZTEST(radio, test_independent_parent_and_child_release)
{
	dect_phy_mac_radio_token_t parent = reserve(window_make(100, 20, 100));
	struct dect_phy_mac_radio_window child = window_make(150, 20, 100);
	struct dect_phy_mac_radio_status status;

	child.owner.role = DECT_PHY_MAC_RADIO_CLUSTER;
	child.owner.link_id = 0;
	child.channel++;
	dect_phy_mac_radio_token_t cluster = reserve(child);
	struct dect_phy_mac_radio_window child_operation = child;

	child_operation.period = 0;
	child_operation.start = 155;
	child_operation.duration = 5;
	acquire(cluster, child_operation);
	zassert_ok(dect_phy_mac_radio_cancel(parent));
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_equal(status.operations, 1);
}

ZTEST(radio, test_invalid_windows_and_overflow)
{
	struct dect_phy_mac_radio_window window = window_make(100, 0, 0);
	dect_phy_mac_radio_token_t token;

	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EINVAL);
	window = window_make(UINT64_MAX - 5, 10, 0);
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EINVAL);
	window = window_make(100, 10, 5);
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EINVAL);
	window = window_make(100, 10, 0);
	window.before = 101;
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EINVAL);
	window.before = 0;
	window.after = UINT32_MAX;
	window.start = UINT64_MAX - 10;
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EINVAL);
	window = window_make(100, 10, 0);
	window.owner.generation = 0;
	zassert_equal(dect_phy_mac_radio_reserve(&window, &token), -EINVAL);
}

ZTEST(radio, test_modem_rejection_releases_operation_not_recurring_reservation)
{
	dect_phy_mac_radio_token_t reservation = reserve(window_make(100, 20, 100));
	dect_phy_mac_radio_token_t operation = acquire(reservation, window_make(105, 5, 0));
	struct dect_phy_mac_radio_status status;

	zassert_equal(dect_phy_mac_radio_complete(operation), -EINVAL);
	zassert_ok(dect_phy_mac_radio_submitted(operation));
	zassert_ok(dect_phy_mac_radio_complete(operation));
	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.reservations, 1);
	zassert_equal(status.operations, 0);
}

ZTEST(radio, test_bounded_pool_reports_exhaustion_and_recovers)
{
	bool exhausted = false;
	struct dect_phy_mac_radio_window window;
	dect_phy_mac_radio_token_t token;

	for (size_t i = 0; i < ARRAY_SIZE(tokens); i++) {
		window = window_make(100 + i * 2, 1, 0);
		int ret = dect_phy_mac_radio_reserve(&window, &token);

		if (ret == -ENOMEM) {
			exhausted = true;
			break;
		}
		zassert_ok(ret);
		tokens[token_count++] = token;
	}
	zassert_true(exhausted);
	zassert_true(token_count > 0);
	zassert_ok(dect_phy_mac_radio_cancel(tokens[--token_count]));
	reserve(window);
}

static void irq_lifecycle(const void *parameter)
{
	dect_phy_mac_radio_token_t reservation =
		*(const dect_phy_mac_radio_token_t *)parameter;
	struct dect_phy_mac_radio_window operation = window_make(105, 5, 0);
	dect_phy_mac_radio_token_t token;

	zassert_true(k_is_in_isr());
	zassert_ok(dect_phy_mac_radio_acquire(reservation, &operation, &token));
	zassert_ok(dect_phy_mac_radio_submitted(token));
	zassert_equal(dect_phy_mac_radio_cancel(token), -EINPROGRESS);
	zassert_ok(dect_phy_mac_radio_complete(token));
}

ZTEST(radio, test_response_ownership_lifecycle_is_interrupt_safe)
{
	dect_phy_mac_radio_token_t reservation = reserve(window_make(100, 20, 100));

	irq_offload(irq_lifecycle, &reservation);
}

ZTEST(radio, test_phase_search_selects_earliest_complete_envelope)
{
	reserve(window_make(100, 25, 100));
	struct dect_phy_mac_radio_window window = window_make(110, 10, 100);
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_reserve_next(&window, 180, 10, &token));
	tokens[token_count++] = token;
	zassert_equal(window.start, 130);
	zassert_false(dect_phy_mac_radio_available(&window));
	window.start = 150;
	zassert_true(dect_phy_mac_radio_available(&window));
}

ZTEST(radio, test_phase_search_failure_preserves_caller_window_and_token)
{
	reserve(window_make(100, 50, 100));
	struct dect_phy_mac_radio_window window = window_make(110, 60, 100);
	dect_phy_mac_radio_token_t token = UINT64_MAX;

	zassert_equal(dect_phy_mac_radio_reserve_next(&window, 200, 10, &token), -EBUSY);
	zassert_equal(window.start, 110);
	zassert_equal(token, UINT64_MAX);
	zassert_equal(dect_phy_mac_radio_reserve_next(&window, 200, 0, &token), -EINVAL);
	zassert_equal(dect_phy_mac_radio_reserve_next(&window, 2000, 1, &token), -EINVAL);
}

static dect_phy_mac_radio_token_t prepare_rx(dect_phy_mac_radio_token_t reservation,
					    uint32_t handle, uint64_t start, uint64_t duration)
{
	dect_phy_mac_radio_token_t token;

	zassert_ok(dect_phy_mac_radio_prepare(reservation, handle, start, duration, 1665, &token));
	tokens[token_count++] = token;
	return token;
}

ZTEST(radio, test_rx_handoff_releases_only_tail_and_keeps_submitted_prefix)
{
	struct dect_phy_mac_radio_window envelope = window_make(100, 100, 1000);

	envelope.before = 10;
	envelope.after = 10;
	dect_phy_mac_radio_token_t root = reserve(envelope);
	dect_phy_mac_radio_token_t rx = prepare_rx(root, 101, 110, 60);
	struct dect_phy_mac_radio_window response = window_make(135, 10, 0);
	dect_phy_mac_radio_token_t token;

	zassert_equal(dect_phy_mac_radio_acquire(root, &response, &token), -EBUSY);
	dect_phy_mac_radio_rx_shorten(root, 101, 130);
	token = acquire(root, response);
	zassert_ok(dect_phy_mac_radio_submitted(token));
	struct dect_phy_mac_radio_status status;

	dect_phy_mac_radio_status_get(&status);
	zassert_equal(status.submitted, 2);
	zassert_ok(dect_phy_mac_radio_cancel(root));
	response = window_make(131, 1, 0);
	response.owner.link_id++;
	zassert_equal(dect_phy_mac_radio_reserve(&response, &root), -EBUSY);
	zassert_ok(dect_phy_mac_radio_complete(rx));
	zassert_equal(dect_phy_mac_radio_reserve(&response, &root), 0);
	tokens[token_count++] = root;
}

ZTEST(radio, test_rx_handoff_does_not_match_another_reservation_or_handle)
{
	dect_phy_mac_radio_token_t root = reserve(window_make(100, 100, 1000));

	prepare_rx(root, 101, 110, 60);
	dect_phy_mac_radio_rx_shorten(root + 1, 101, 130);
	dect_phy_mac_radio_rx_shorten(root, 102, 130);
	dect_phy_mac_radio_rx_shorten(root, 101, 109);
	struct dect_phy_mac_radio_window response = window_make(135, 10, 0);
	dect_phy_mac_radio_token_t token;

	zassert_equal(dect_phy_mac_radio_acquire(root, &response, &token), -EBUSY);
}

ZTEST(radio, test_rx_handoff_never_extends_released_tail_or_frees_prefix)
{
	dect_phy_mac_radio_token_t root = reserve(window_make(100, 100, 1000));

	prepare_rx(root, 101, 110, 60);
	dect_phy_mac_radio_rx_shorten(root, 101, 130);
	dect_phy_mac_radio_rx_shorten(root, 101, 160);
	struct dect_phy_mac_radio_window response = window_make(125, 10, 0);
	dect_phy_mac_radio_token_t token;

	zassert_equal(dect_phy_mac_radio_acquire(root, &response, &token), -EBUSY);
	response.start = 135;
	acquire(root, response);
}

ZTEST(radio, test_role_activity_survives_envelope_removal_until_operation_completes)
{
	dect_phy_mac_radio_token_t root = reserve(window_make(100, 100, 1000));

	zassert_false(dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_PARENT));
	dect_phy_mac_radio_token_t rx = prepare_rx(root, 101, 110, 60);

	zassert_true(dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_PARENT));
	zassert_false(dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_CLUSTER));
	zassert_ok(dect_phy_mac_radio_cancel(root));
	zassert_true(dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_PARENT));
	zassert_ok(dect_phy_mac_radio_complete(rx));
	zassert_false(dect_phy_mac_radio_role_active(DECT_PHY_MAC_RADIO_PARENT));
}

ZTEST_SUITE(radio, NULL, NULL, NULL, after, NULL);
