/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <limits.h>
#include <string.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_common.h"
#include "dect_common_settings.h"
#include "dect_common_utils.h"
#include "dect_app_time.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_scan.h"
#include "dect_phy_api_scheduler.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nwb.h"
#include "dect_phy_mac_channel.h"
#include "dect_phy_mac_radio.h"
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_mem.h"
#include "dect_phy_mac_sa.h"
#endif

extern struct k_work_q dect_phy_ctrl_work_q;

/* Below a quarter of the scheduler window, so scheduler flow control does not defer it. */
#define CHANNEL_LEAD_MS 50
#define CHANNEL_START_SPAN_MS 2000
/* Reselection samples are single frames placed in the radio gaps of a running cluster. */
#define CHANNEL_RESELECT_DWELL_MS 10
#define CHANNEL_RESELECT_SPAN_MS 5000
#define CHANNEL_RESELECT_RETRY_MS 100
/* Peak RSSI margin (dB) within which equal-possible usable channels prefer larger separation
 * from excluded channels (parents, other clusters, and the fixed Network Beacon channel).
 * Absorbs normal noise-floor jitter across quiet carriers while keeping genuinely quieter
 * channels (> 4 dB lower peak RSSI) preferred.
 */
#define CHANNEL_DISTANCE_RSSI_MARGIN_DB 4

struct channel_candidate {
	uint16_t channel;
	uint16_t samples;
	uint16_t distance;
	bool usable;
	/* The channel of the running cluster, sampled to rank the others against it */
	bool current;
	int possible;
	int8_t peak;
};

static struct {
	struct k_spinlock lock;
	bool active;
	bool stopping;
	bool pending;
	bool completed;
	bool timed_out;
	bool reselect;
	uint8_t candidate_count;
	uint8_t candidate_index;
	struct channel_candidate candidates[DECT_PHY_MAC_CHANNEL_RESELECT_MAX + 1];
	int status;
	uint32_t handle;
	uint16_t band;
	uint16_t channel;
	int busy_threshold;
	int free_threshold;
	uint32_t dwell_ms;
	uint32_t expected_symbols;
	uint16_t best_channel;
	int best_possible;
	int8_t best_rssi;
	int8_t best_min_rssi;
	/* The channels that the survey leaves out: the parents, the clusters of the network and
	 * the Network Beacon channel, with the channels next to them
	 */
	uint16_t parents[DECT_PHY_MAC_CHANNEL_EXCLUDED_MAX];
	int parent_count;
	uint16_t previous_channel;
	/* The channel dwell can span several frame-aligned measurement windows. */
	uint64_t start;
	uint64_t window_start;
	uint32_t window_first_symbol;
	uint32_t window_end_symbol;
	uint16_t windows;
	uint32_t symbols;
	bool invalid;
	int8_t highs[DECT_RADIO_FRAME_SUBSLOT_COUNT];
	struct {
		int8_t high;
		int8_t low;
		int8_t subslot_high;
		bool subslot_missing;
		bool subslot_saturated;
		uint32_t reports;
		uint32_t saturated;
		uint32_t missing;
		uint32_t free;
		uint32_t possible;
		uint32_t busy;
		uint32_t missing_subslots;
		uint32_t saturated_subslots;
	} diagnostics;
	void (*callback)(int status, uint16_t channel);
} survey;
static uint32_t next_channel_handle = DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START;

static uint16_t channel_next(void)
{
	uint16_t maximum = dect_common_utils_channel_max_on_band(survey.band);

	for (uint16_t ch = dect_common_utils_channel_min_on_band(survey.band);
	     ch && ch <= maximum; ch++) {
		bool parent = false;

		if (ch <= survey.previous_channel ||
		    !dect_common_utils_channel_is_supported(survey.band, ch, true)) {
			continue;
		}
		for (int i = 0; i < survey.parent_count; i++) {
			parent = parent || ch == survey.parents[i];
		}
		if (parent) {
			continue;
		}
		survey.previous_channel = ch;
		return ch;
	}
	return 0;
}

static void channel_worker(struct k_work *work);
static K_WORK_DEFINE(channel_work, channel_worker);

static void channel_retry(struct k_work *work)
{
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &channel_work);
}

static K_WORK_DELAYABLE_DEFINE(channel_retry_work, channel_retry);

static void channel_watchdog(struct k_work *work)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);
	bool missing = survey.active && survey.pending && !survey.completed;
	uint32_t handle = survey.handle;

	if (missing) {
		survey.stopping = true;
		survey.timed_out = true;
	}
	k_spin_unlock(&survey.lock, key);
	if (missing) {
		dect_mac_error("Cluster scan %u completion missing; "
			   "waiting for radio ownership to drain",
			   handle);
		int ret = nrf_modem_dect_phy_cancel(handle);

		if (ret) {
			dect_mac_warn("Cannot cancel cluster scan %u: %d", handle, ret);
		}
	}
}

static K_WORK_DELAYABLE_DEFINE(channel_watchdog_work, channel_watchdog);

static void channel_complete(struct dect_phy_common_op_completed_params *params,
			     uint64_t frame_time)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	if (survey.active && survey.pending && params->handle == survey.handle) {
		survey.status = params->status ? -EIO : 0;
		survey.completed = true;
		k_work_submit_to_queue(&dect_phy_ctrl_work_q, &channel_work);
	}
	k_spin_unlock(&survey.lock, key);
}

bool dect_phy_mac_channel_rssi(const struct nrf_modem_dect_phy_rssi_event *event)
{
	if (event->handle < DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START ||
	    event->handle > DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END) {
		return false;
	}
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	if (survey.active && survey.pending && survey.handle == event->handle &&
	    !survey.completed && !survey.stopping) {
		uint64_t expected = survey.window_start +
			(uint64_t)(survey.symbols - survey.window_first_symbol) *
			NRF_MODEM_DECT_SYMBOL_DURATION;

		if (event->carrier != survey.channel || event->meas_start_time != expected ||
		    !event->meas || !event->meas_len ||
		    event->meas_len > survey.window_end_symbol - survey.symbols) {
			survey.invalid = true;
		} else {
			survey.diagnostics.reports++;
			for (int i = 0; i < event->meas_len; i++) {
				int8_t value = event->meas[i];
				int subslot = (survey.symbols % DECT_RADIO_FRAME_SYMBOL_COUNT) /
					      DECT_RADIO_SUBSLOT_SYMBOL_COUNT;

				if (value == NRF_MODEM_DECT_PHY_RSSI_NOT_MEASURED) {
					survey.invalid = true;
					survey.diagnostics.missing++;
					survey.diagnostics.subslot_missing = true;
				} else {
					survey.highs[subslot] = MAX(survey.highs[subslot], value);
					if (value > 0) {
						survey.diagnostics.saturated++;
						survey.diagnostics.subslot_saturated = true;
					} else {
						survey.diagnostics.high =
							MAX(survey.diagnostics.high, value);
						survey.diagnostics.low =
							MIN(survey.diagnostics.low, value);
						survey.diagnostics.subslot_high =
							MAX(survey.diagnostics.subslot_high, value);
					}
				}
				survey.symbols++;
				if (!(survey.symbols % DECT_RADIO_SUBSLOT_SYMBOL_COUNT)) {
					if (survey.diagnostics.subslot_saturated) {
						survey.diagnostics.saturated_subslots++;
						survey.diagnostics.busy++;
					} else if (survey.diagnostics.subslot_missing) {
						survey.diagnostics.missing_subslots++;
					} else if (survey.diagnostics.subslot_high >
						   survey.busy_threshold) {
						survey.diagnostics.busy++;
					} else if (survey.diagnostics.subslot_high <=
						   survey.free_threshold) {
						survey.diagnostics.free++;
					} else {
						survey.diagnostics.possible++;
					}
					survey.diagnostics.subslot_high = -127;
					survey.diagnostics.subslot_missing = false;
					survey.diagnostics.subslot_saturated = false;
				}
			}
		}
	}
	k_spin_unlock(&survey.lock, key);
	return true;
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
static bool channel_window_overlaps_parent(const struct dect_phy_mac_sa_map *parent,
					   uint64_t map_base,
					   const struct dect_phy_mac_radio_window *window)
{
	const int64_t slot = DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	const int64_t cycle_slots = (int64_t)parent->frames * DECT_PHY_MAC_SA_FRAME_SLOTS;
	uint64_t start = window->start - window->before;
	uint64_t end = window->start + window->duration + window->after;
	int64_t s_diff = (int64_t)(start - map_base);
	int64_t e_diff = (int64_t)(end - map_base) + slot - 1;
	int64_t first = (s_diff >= 0 ? s_diff / slot : -((-s_diff + slot - 1) / slot)) - 1;
	int64_t last = (e_diff >= 0 ? e_diff / slot : -((-e_diff + slot - 1) / slot)) + 1;

	for (int64_t idx = first; idx < last; idx++) {
		int64_t wrapped = ((idx % cycle_slots) + cycle_slots) % cycle_slots;

		if (parent->busy[wrapped / DECT_PHY_MAC_SA_FRAME_SLOTS] &
		    BIT(wrapped % DECT_PHY_MAC_SA_FRAME_SLOTS)) {
			return true;
		}
	}

	return false;
}
#endif

/* Admit RSSI survey airtime in dect_radio_resource_ctrl before queueing the scheduler item.
 * Steps along the frame grid up to latest_start and binary-searches the longest contiguous
 * span of frames that fits without conflicting with other owners (beacon, parent, raw PHY).
 * On a PT-FT relay during channel reselection, also avoids parent scheduled access places
 * and RA windows so background reselection scans do not block relay PT burst traffic.
 * On success, window->duration and *token are filled for channel_schedule() to copy into
 * sched_config.radio_reservation; list_item_add only orders dispatch and does not reserve.
 */
static int channel_window_reserve(struct dect_phy_mac_radio_window *window, uint32_t frames,
				  uint64_t latest_start, bool reselect,
				  dect_phy_mac_radio_token_t *token)
{
	const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	uint64_t step = frame;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	struct dect_phy_mac_sa_map *parent = NULL;
	uint64_t map_base = window->start;

	if (reselect &&
	    dect_common_settings_mac_device_type_get() == DECT_PHY_MAC_DEVICE_TYPE_PT_FT) {
		parent = dect_phy_mac_mem_alloc(sizeof(*parent));
		if (parent) {
			if (dect_phy_mac_sa_map_init(parent, DECT_PHY_MAC_SA_MAP_FRAMES_MAX) ||
			    dect_phy_mac_client_sa_map_busy_parents(parent, map_base)) {
				dect_phy_mac_mem_free(parent);
				parent = NULL;
			} else {
				/* Reselection samples are single frames with no grid anchor,
				 * so half-frame stepping fits gaps regardless of phase.
				 */
				step = frame / 2;
			}
		}
	}
#else
	ARG_UNUSED(reselect);
#endif

	for (; window->start <= latest_start; window->start += step) {
		uint32_t fit = 1;
		uint32_t limit = frames;

		window->duration = frame;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		if (parent && channel_window_overlaps_parent(parent, map_base, window)) {
			continue;
		}
#endif
		if (!dect_phy_mac_radio_available(window)) {
			continue;
		}
		while (fit < limit) {
			uint32_t trial = fit + (limit - fit + 1) / 2;

			window->duration = trial * frame;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			if (parent && channel_window_overlaps_parent(parent, map_base, window)) {
				limit = trial - 1;
				continue;
			}
#endif
			if (dect_phy_mac_radio_available(window)) {
				fit = trial;
			} else {
				limit = trial - 1;
			}
		}
		window->duration = fit * frame;
		if (!dect_phy_mac_radio_reserve(window, token)) {
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			if (parent) {
				dect_phy_mac_mem_free(parent);
			}
#endif
			return 0;
		}
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (parent) {
		dect_phy_mac_mem_free(parent);
	}
#endif
	return -EBUSY;
}

static int channel_schedule(bool next_window)
{
	struct dect_phy_api_scheduler_list_item_config *conf;
	struct dect_phy_api_scheduler_list_item *item;
	struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t margin = MAX(dect_phy_ctrl_modem_latency_rx_to_rx_idle_get(),
			      dect_phy_ctrl_modem_latency_tx_to_rx_idle_get());
	uint64_t lead = dect_phy_ctrl_modem_latency_for_next_op_get(false) +
		US_TO_MODEM_TICKS(settings->scheduler.scheduling_delay_us);
	uint64_t now = dect_app_modem_time_now();
	uint32_t span_ms = survey.reselect ? CHANNEL_RESELECT_SPAN_MS : CHANNEL_START_SPAN_MS;
	uint32_t measured = next_window ? survey.symbols : 0;
	uint32_t frames = (survey.expected_symbols - measured) / DECT_RADIO_FRAME_SYMBOL_COUNT;
	struct dect_phy_mac_radio_window window = {
		.owner = {.role = DECT_PHY_MAC_RADIO_CLUSTER, .generation = survey.handle},
		.start = now + lead + MS_TO_MODEM_TICKS(CHANNEL_LEAD_MS),
		.channel = survey.channel,
	};
	dect_phy_mac_radio_token_t token;
	int ret;

	/* Table 7.2-1: SCAN_RSSI_MAX subtracts the RD maximum transmit power. */
	bool protected = survey.band == 1 || survey.band == 2 ||
			 survey.band == 9 || survey.band == 22;

	survey.busy_threshold = MIN(settings->rssi_scan.busy_threshold,
		(protected ? -52 : -40) -
		dect_phy_ctrl_utils_mdm_max_tx_pwr_dbm_get_by_channel(survey.channel));
	if (margin > UINT32_MAX || window.start < now || !frames) {
		return -ERANGE;
	}
	if (next_window) {
		const uint64_t frame = DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;

		const uint64_t offset = window.start - survey.start;

		/* Later windows keep the first window's frame grid and subslot positions. */
		window.start = survey.start + DIV_ROUND_UP(offset, frame) * frame;
	}
	window.before = margin;
	window.after = margin;
	/* 1) Reserve global airtime, then 2) enqueue for PHY dispatch. Roll back the
	 * reservation if allocation or list_item_add fails (scheduler queue overlap).
	 */
	ret = channel_window_reserve(&window, frames,
		window.start + MS_TO_MODEM_TICKS(span_ms), survey.reselect, &token);
	if (ret) {
		return ret;
	}
	frames = window.duration / DECT_RADIO_FRAME_DURATION_IN_MODEM_TICKS;
	item = dect_phy_api_scheduler_list_item_alloc_rssi_element(&conf);
	if (!item) {
		dect_phy_mac_radio_release(token);
		return -ENOMEM;
	}
	item->phy_op_handle = survey.handle;
	conf->frame_time = window.start;
	conf->channel = survey.channel;
	conf->subslot_used = true;
	conf->length_subslots = DECT_RADIO_FRAME_SUBSLOT_COUNT;
	conf->duration = window.duration;
	conf->cb_op_completed = channel_complete;
	conf->radio_reservation = token;
	conf->cb_radio_prepare = dect_phy_mac_radio_prepare;
	conf->cb_radio_retire = dect_phy_mac_radio_retire;
	conf->cb_radio_release = dect_phy_mac_radio_release;
	conf->rssi.rssi_op_params = (struct nrf_modem_dect_phy_rssi_params) {
		.handle = survey.handle,
		.start_time = window.start,
		.carrier = survey.channel,
		.duration = frames * DECT_RADIO_FRAME_SUBSLOT_COUNT,
		.reporting_interval = NRF_MODEM_DECT_PHY_RSSI_INTERVAL_24_SLOTS,
	};
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	if (!next_window) {
		survey.start = window.start;
		survey.windows = 0;
		survey.symbols = 0;
		survey.invalid = false;
		memset(survey.highs, INT8_MIN, sizeof(survey.highs));
		memset(&survey.diagnostics, 0, sizeof(survey.diagnostics));
		survey.diagnostics.high = -127;
		survey.diagnostics.low = 1;
		survey.diagnostics.subslot_high = -127;
	}
	survey.window_start = window.start;
	survey.window_first_symbol = survey.symbols;
	survey.window_end_symbol = survey.symbols + frames * DECT_RADIO_FRAME_SYMBOL_COUNT;
	survey.windows++;
	survey.pending = true;
	survey.completed = false;
	k_spin_unlock(&survey.lock, key);
	if (!dect_phy_api_scheduler_list_item_add(item)) {
		key = k_spin_lock(&survey.lock);
		survey.pending = false;
		k_spin_unlock(&survey.lock, key);
		dect_phy_api_scheduler_list_item_dealloc(item);
		return -EBUSY;
	}
	k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &channel_watchdog_work,
		K_MSEC((window.start - now) / MS_TO_MODEM_TICKS(1) + frames * 10U + 2000));
	return 0;
}

static void channel_results_print(void)
{
	uint32_t total = survey.expected_symbols / DECT_RADIO_SUBSLOT_SYMBOL_COUNT;
	float free_percent = 100.0f * survey.diagnostics.free / total;
	float possible_percent = 100.0f *
		(survey.diagnostics.free + survey.diagnostics.possible) / total;
	int suitable = dect_common_settings_ref_get()->rssi_scan.type_subslots_params
		.scan_suitable_percent;
	const char *verdict = free_percent >= suitable ? "FREE" :
			      possible_percent >= suitable ? "POSSIBLE" : "BUSY";
	const char *color = free_percent >= suitable ? ANSI_COLOR_GREEN :
			    possible_percent >= suitable ? ANSI_COLOR_YELLOW : ANSI_COLOR_RED;
	const char *rssi_color = survey.diagnostics.high > survey.busy_threshold ? ANSI_COLOR_RED :
		survey.diagnostics.high <= survey.free_threshold ? ANSI_COLOR_GREEN :
		ANSI_COLOR_YELLOW;

	dect_mac_print(
		"-----------------------------------------------------------------------------");
	dect_mac_print("RSSI scanning results (meas #1 mdm time %llu):", survey.start);
	dect_mac_print("  channel                               %d", survey.channel);
	dect_mac_print("  total scanning count                  %d", survey.diagnostics.reports);
	if (survey.windows > 1) {
		dect_mac_print("    measurement windows                 %d", survey.windows);
	}
	if (survey.diagnostics.saturated) {
		dect_mac_print("    saturations                         %d",
			   survey.diagnostics.saturated);
	}
	if (survey.diagnostics.missing) {
		dect_mac_print("    not measured                        %d",
			   survey.diagnostics.missing);
	}
	if (survey.invalid || survey.symbols != survey.expected_symbols) {
		dect_mac_print("    measurement failed                  %d", 1);
	}
	dect_mac_print("%s  highest RSSI                          %d%s", rssi_color,
		   survey.diagnostics.high, ANSI_RESET_ALL);
	dect_mac_print("  lowest RSSI                           %d", survey.diagnostics.low);
	dect_mac_print("Subslot count based results:");
	dect_mac_print("  total subslots: %d", total);
	dect_mac_print("  free subslots: %d, possible subslots: %d, busy subslots: %d",
		   survey.diagnostics.free, survey.diagnostics.possible, survey.diagnostics.busy);
	dect_mac_print("  not measured subslots: %d, saturated subslots: %d",
		   survey.diagnostics.missing_subslots,
		   survey.diagnostics.saturated_subslots);
	dect_mac_print("  Final verdict %s%s%s based on SCAN_SUITABLE %d%%:",
		   color, verdict, ANSI_RESET_ALL, suitable);
	dect_mac_print("    free: %.02f%%, possible: %.02f%%",
		   (double)free_percent, (double)possible_percent);
}

static void channel_finish(int status, uint16_t channel)
{
	void (*callback)(int, uint16_t) = survey.callback;
	bool reselect = survey.reselect;
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	survey.active = false;
	survey.pending = false;
	k_spin_unlock(&survey.lock, key);
	k_work_cancel_delayable(&channel_watchdog_work);
	k_work_cancel_delayable(&channel_retry_work);
	if (!reselect && (!status || status == -ENODATA)) {
		dect_mac_print("RSSI scan DONE.");
	}
	if (callback) {
		callback(status, channel);
	}
}

static void channel_reselect_record(bool valid, bool usable, int possible)
{
	struct channel_candidate *candidate = &survey.candidates[survey.candidate_index];
	k_spinlock_key_t key;

	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
		dect_mac_print("Cluster reselection sample: channel %u, %s, possible %d, peak %d",
			       survey.channel, !valid ? "invalid" : usable ? "usable" : "busy",
			       possible, survey.diagnostics.high);
	}
	if (!valid) {
		return;
	}
	key = k_spin_lock(&survey.lock);
	candidate->usable = candidate->usable && usable;
	candidate->possible = MAX(candidate->possible, possible);
	candidate->peak = candidate->samples ?
		MAX(candidate->peak, survey.diagnostics.high) : survey.diagnostics.high;
	candidate->samples++;
	k_spin_unlock(&survey.lock, key);
}

static void channel_reselect_next(void)
{
	survey.candidate_index = (survey.candidate_index + 1) % survey.candidate_count;
	survey.channel = survey.candidates[survey.candidate_index].channel;
	survey.handle = dect_phy_ops_handle_next(&next_channel_handle,
						 DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START,
						 DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END);
	if (channel_schedule(false)) {
		/* A busy radio only delays the next sample; the survey runs until stopped. */
		k_work_reschedule_for_queue(&dect_phy_ctrl_work_q, &channel_retry_work,
					    K_MSEC(CHANNEL_RESELECT_RETRY_MS));
	}
}

static uint16_t channel_min_distance(uint16_t channel, const uint16_t *excluded, int count)
{
	uint16_t min_dist = UINT16_MAX;

	if (!count) {
		return 0;
	}
	for (int i = 0; i < count; i++) {
		uint16_t dist = channel > excluded[i] ?
			channel - excluded[i] : excluded[i] - channel;

		if (dist < min_dist) {
			min_dist = dist;
		}
	}
	return min_dist;
}

/* Record one usable start-survey channel.
 * Primary key: fewest possible subslots. Within CHANNEL_DISTANCE_RSSI_MARGIN_DB of the lowest
 * peak RSSI for that possible count, prefer the largest distance from excluded channels so
 * multi-relay chains spread across the band, then lower peak RSSI, then scan order.
 * Keeps at most one candidate per integer peak in [best_min_rssi, best_min_rssi + margin].
 */
static void channel_start_record(uint16_t channel, int possible, int8_t peak)
{
	uint16_t distance = channel_min_distance(channel, survey.parents, survey.parent_count);

	if (survey.candidate_count && possible > survey.best_possible) {
		return;
	}
	if (!survey.candidate_count || possible < survey.best_possible) {
		survey.best_possible = possible;
		survey.best_min_rssi = peak;
		survey.candidate_count = 0;
	} else if (peak < survey.best_min_rssi) {
		survey.best_min_rssi = peak;
	}

	int limit = (int)survey.best_min_rssi + CHANNEL_DISTANCE_RSSI_MARGIN_DB;
	int kept = 0;
	bool updated = false;

	for (int i = 0; i < survey.candidate_count; i++) {
		struct channel_candidate c = survey.candidates[i];

		if ((int)c.peak > limit) {
			continue;
		}
		if (c.peak == peak) {
			if (distance > c.distance) {
				c.channel = channel;
				c.distance = distance;
			}
			updated = true;
		}
		survey.candidates[kept++] = c;
	}
	if (!updated && (int)peak <= limit && kept < ARRAY_SIZE(survey.candidates)) {
		survey.candidates[kept++] = (struct channel_candidate) {
			.channel = channel,
			.distance = distance,
			.possible = possible,
			.peak = peak,
		};
	}
	survey.candidate_count = kept;

	const struct channel_candidate *best = NULL;

	for (int i = 0; i < survey.candidate_count; i++) {
		const struct channel_candidate *c = &survey.candidates[i];

		if (!best || c->distance > best->distance ||
		    (c->distance == best->distance && c->peak < best->peak)) {
			best = c;
		}
	}
	if (best) {
		survey.best_channel = best->channel;
		survey.best_rssi = best->peak;
	}
}

static void channel_worker(struct k_work *work)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);
	bool active = survey.active;
	bool stopping = survey.stopping;
	bool pending = survey.pending;
	bool completed = survey.completed;
	int status = survey.status;
	bool valid = !survey.invalid && survey.symbols == survey.expected_symbols;
	bool next_window = !survey.invalid && survey.symbols == survey.window_end_symbol &&
			   survey.symbols < survey.expected_symbols;
	bool usable = valid;
	int possible = 0;

	for (int i = 0; i < ARRAY_SIZE(survey.highs); i++) {
		usable = usable && survey.highs[i] < 0 &&
			 survey.highs[i] <= survey.busy_threshold;
		possible += survey.highs[i] > survey.free_threshold;
	}
	if (completed) {
		survey.pending = false;
		survey.completed = false;
	}
	k_spin_unlock(&survey.lock, key);
	if (!active || (pending && !completed)) {
		return;
	}
	if (stopping || (!survey.reselect && completed && status)) {
		channel_finish(survey.timed_out ? -ETIMEDOUT : (stopping ? -ECANCELED : status), 0);
		return;
	}
	if (survey.reselect) {
		if (completed) {
			channel_reselect_record(valid && !status, usable, possible);
		}
		channel_reselect_next();
		return;
	}
	if (completed && next_window) {
		survey.handle = dect_phy_ops_handle_next(&next_channel_handle,
							 DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START,
							 DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END);
		status = channel_schedule(true);
		if (status) {
			channel_finish(status, 0);
		}
		return;
	}
	if (completed) {
		channel_results_print();
	}
	if (completed && usable) {
		/* The fixed layout cannot omit busy subslots. Among usable channels,
		 * prefer fewer possible subslots, then larger separation from excluded
		 * channels within CHANNEL_DISTANCE_RSSI_MARGIN_DB, then lower peak RSSI.
		 */
		channel_start_record(survey.channel, possible, survey.diagnostics.high);
	} else if (completed) {
		dect_mac_print("Cluster channel %u rejected: busy or incomplete RSSI measurement",
			   survey.channel);
	}
	survey.channel = channel_next();
	if (!survey.channel) {
		channel_finish(survey.best_channel ? 0 : -ENODATA, survey.best_channel);
		return;
	}
	survey.handle = dect_phy_ops_handle_next(&next_channel_handle,
						 DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_START,
						 DECT_PHY_MAC_CHANNEL_SURVEY_HANDLE_END);
	status = channel_schedule(false);
	if (status) {
		channel_finish(status, 0);
	}
}

int dect_phy_mac_channel_start(uint16_t band, const uint16_t *parents, int parent_count,
			      uint32_t min_dwell_ms,
			      void (*completed)(int status, uint16_t channel))
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint64_t dwell = MAX(MAX(settings->rssi_scan.time_per_channel_ms, min_dwell_ms), 10U);

	dwell = DIV_ROUND_UP(dwell, 10) * 10;
	if (!completed || parent_count < 0 || parent_count > ARRAY_SIZE(survey.parents) ||
	    (parent_count && !parents) || !dect_common_utils_channel_count_on_band(band, true)) {
		return -EINVAL;
	}
	if (dwell / 10 * DECT_RADIO_FRAME_SUBSLOT_COUNT > 297600) {
		return -ERANGE;
	}
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	if (survey.active) {
		k_spin_unlock(&survey.lock, key);
		return -EBUSY;
	}
	survey.active = true;
	survey.stopping = false;
	survey.pending = false;
	survey.completed = false;
	survey.timed_out = false;
	survey.reselect = false;
	survey.callback = completed;
	survey.band = band;
	survey.dwell_ms = dwell;
	survey.expected_symbols = dwell / 10 * DECT_RADIO_FRAME_SYMBOL_COUNT;
	survey.free_threshold = MIN(settings->rssi_scan.free_threshold, -85);
	survey.best_channel = 0;
	survey.best_possible = INT_MAX;
	survey.best_rssi = INT8_MAX;
	survey.best_min_rssi = INT8_MAX;
	survey.candidate_count = 0;
	survey.parent_count = parent_count;
	if (parent_count) {
		memcpy(survey.parents, parents, parent_count * sizeof(*parents));
	}
	survey.previous_channel = 0;
	k_spin_unlock(&survey.lock, key);
	dect_mac_print("RSSI scan duration: scan_time_ms %d (subslots %d)",
		   survey.dwell_ms, survey.expected_symbols / DECT_RADIO_SUBSLOT_SYMBOL_COUNT);
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &channel_work);
	return 0;
}

void dect_phy_mac_channel_stop(void)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	survey.stopping = true;
	k_spin_unlock(&survey.lock, key);
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &channel_work);
}

static bool channel_excluded(uint16_t channel, const uint16_t *excluded, int count)
{
	for (int i = 0; i < count; i++) {
		if (excluded[i] == channel) {
			return true;
		}
	}
	return false;
}

int dect_phy_mac_channel_reselect_start(uint16_t band, uint16_t current,
					const uint16_t *excluded, int excluded_count)
{
	const struct dect_phy_settings *settings = dect_common_settings_ref_get();
	uint16_t minimum = dect_common_utils_channel_min_on_band(band);
	uint16_t maximum = dect_common_utils_channel_max_on_band(band);
	struct channel_candidate candidates[DECT_PHY_MAC_CHANNEL_RESELECT_MAX + 1];
	int count = 0;

	if (excluded_count < 0 || (excluded_count && !excluded) || !minimum ||
	    current < minimum || current > maximum) {
		return -EINVAL;
	}
	/* Candidates follow the current channel in band order, which bounds wide bands. */
	for (uint32_t ch = current + 1; ch != current && count < DECT_PHY_MAC_CHANNEL_RESELECT_MAX;
	     ch++) {
		if (ch > maximum) {
			ch = minimum;
			if (ch == current) {
				break;
			}
		}
		if (!dect_common_utils_channel_is_supported(band, ch, true) ||
		    channel_excluded(ch, excluded, excluded_count)) {
			continue;
		}
		candidates[count++] = (struct channel_candidate) {
			.channel = ch,
			.distance = channel_min_distance(ch, excluded, excluded_count),
			.usable = true,
		};
	}
	if (!count) {
		return -ENODATA;
	}
	/* The current channel is the last sample of a round. It is only a reference for
	 * dect_phy_mac_channel_reselect_least_busy(), and is never chosen.
	 */
	candidates[count++] = (struct channel_candidate) {
		.channel = current,
		.usable = true,
		.current = true,
	};
	k_spinlock_key_t key = k_spin_lock(&survey.lock);

	if (survey.active) {
		k_spin_unlock(&survey.lock, key);
		return -EBUSY;
	}
	survey.active = true;
	survey.stopping = false;
	survey.pending = false;
	survey.completed = false;
	survey.timed_out = false;
	survey.reselect = true;
	survey.callback = NULL;
	survey.band = band;
	survey.dwell_ms = CHANNEL_RESELECT_DWELL_MS;
	survey.expected_symbols = DECT_RADIO_FRAME_SYMBOL_COUNT;
	survey.free_threshold = MIN(settings->rssi_scan.free_threshold, -85);
	memcpy(survey.candidates, candidates, count * sizeof(candidates[0]));
	survey.candidate_count = count;
	survey.candidate_index = count - 1;
	k_spin_unlock(&survey.lock, key);
	k_work_submit_to_queue(&dect_phy_ctrl_work_q, &channel_work);
	return 0;
}

uint16_t dect_phy_mac_channel_reselect_best(void)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);
	const struct channel_candidate *best = NULL;
	int min_possible = INT_MAX;
	int8_t min_peak = INT8_MAX;

	for (int i = 0; survey.active && survey.reselect && i < survey.candidate_count; i++) {
		const struct channel_candidate *candidate = &survey.candidates[i];

		if (!candidate->samples || !candidate->usable || candidate->current) {
			continue;
		}
		if (candidate->possible < min_possible ||
		    (candidate->possible == min_possible && candidate->peak < min_peak)) {
			min_possible = candidate->possible;
			min_peak = candidate->peak;
		}
	}
	for (int i = 0; survey.active && survey.reselect && i < survey.candidate_count &&
			min_possible < INT_MAX;
	     i++) {
		const struct channel_candidate *candidate = &survey.candidates[i];

		/* Same ranking as the start survey: fewer possible subslots, then larger
		 * distance from excluded channels within the RSSI margin, then lower peak.
		 */
		if (!candidate->samples || !candidate->usable || candidate->current ||
		    candidate->possible != min_possible ||
		    (int)candidate->peak > (int)min_peak + CHANNEL_DISTANCE_RSSI_MARGIN_DB) {
			continue;
		}
		if (!best || candidate->distance > best->distance ||
		    (candidate->distance == best->distance && candidate->peak < best->peak)) {
			best = candidate;
		}
	}
	uint16_t channel = best ? best->channel : 0;

	k_spin_unlock(&survey.lock, key);
	return channel;
}

uint16_t dect_phy_mac_channel_reselect_least_busy(void)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);
	const struct channel_candidate *current = NULL;
	const struct channel_candidate *best = NULL;

	for (int i = 0; survey.active && survey.reselect && i < survey.candidate_count; i++) {
		const struct channel_candidate *candidate = &survey.candidates[i];

		if (!candidate->samples) {
			continue;
		}
		if (candidate->current) {
			current = candidate;
		} else if (!best || candidate->possible < best->possible ||
			   (candidate->possible == best->possible &&
			    (candidate->peak < best->peak ||
			     (candidate->peak == best->peak &&
			      candidate->distance > best->distance)))) {
			best = candidate;
		}
	}
	/* Without a measurement of the current channel there is nothing to compare with. */
	if (!current || !best || best->possible > current->possible ||
	    (best->possible == current->possible && best->peak >= current->peak)) {
		best = NULL;
	}
	uint16_t channel = best ? best->channel : 0;

	k_spin_unlock(&survey.lock, key);
	return channel;
}

bool dect_phy_mac_channel_active(void)
{
	k_spinlock_key_t key = k_spin_lock(&survey.lock);
	bool active = survey.active;

	k_spin_unlock(&survey.lock, key);
	return active;
}
