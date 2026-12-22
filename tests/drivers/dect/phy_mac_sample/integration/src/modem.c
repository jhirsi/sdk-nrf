/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <modem/nrf_modem_lib.h>
#include <nrf_modem_at.h>
#include <nrf_modem_dect_phy.h>
#include "dect_common.h"
#include "modem.h"

static nrf_modem_dect_phy_event_handler_t handler;
K_MUTEX_DEFINE(callback_lock);

static void dispatch(const struct nrf_modem_dect_phy_event *event)
{
	k_mutex_lock(&callback_lock, K_FOREVER);
	handler(event);
	k_mutex_unlock(&callback_lock);
}

int test_configure_error;
int test_activate_error;
int test_deactivate_error;
uint8_t test_configured_band_group;
atomic_t test_configure_calls;
uint16_t test_last_rx_channel;
atomic_t test_radio_operations;
atomic_t test_rssi_operations;
atomic_t test_peer_beacons_received;
atomic_t test_peer_responses;
atomic_t test_peer_response_misses;
static void peer_response_schedule(const struct nrf_modem_dect_phy_tx_params *tx,
				   const struct nrf_modem_dect_phy_rx_params *rx);
#if defined(CONFIG_NET_L2_DECT_CVG) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
static void peer_harq_response_schedule(const struct nrf_modem_dect_phy_rx_params *rx);
static struct {
	union nrf_modem_dect_phy_hdr phy;
	uint32_t network_id;
	uint16_t carrier;
	bool pending;
} peer_harq_tx;
#endif
static uint16_t local_short_id;
int test_tx_error;
int test_rssi_error;
static bool feedback_pending;
static uint8_t feedback_process;

K_MSGQ_DEFINE(tx_captures, sizeof(struct test_modem_tx), 32, 4);
static struct k_spinlock capture_lock;
static bool capturing;
static uint32_t beacon_nonce;
static int64_t beacon_nonce_ms;
static bool capture_overflow;
static struct nrf_modem_dect_phy_rx_params last_scheduled_rx;
static uint32_t rx_watch_handle;
static uint16_t rx_watch_carriers[32];
static int rx_watch_count;

void test_modem_rx_get(struct nrf_modem_dect_phy_rx_params *rx)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);

	*rx = last_scheduled_rx;
	k_spin_unlock(&capture_lock, key);
}

void test_modem_rx_watch_start(uint32_t handle)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);

	rx_watch_handle = handle;
	rx_watch_count = 0;
	k_spin_unlock(&capture_lock, key);
}

int test_modem_rx_watch_stop(uint16_t *carriers, int max)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);
	int count = MIN(rx_watch_count, max);

	memcpy(carriers, rx_watch_carriers, count * sizeof(carriers[0]));
	rx_watch_handle = 0;
	k_spin_unlock(&capture_lock, key);
	return count;
}

/* Caller holds capture_lock. */
static void rx_watch_record(const struct nrf_modem_dect_phy_rx_params *params)
{
	if (!rx_watch_handle || params->handle != rx_watch_handle) {
		return;
	}
	for (int i = 0; i < rx_watch_count; i++) {
		if (rx_watch_carriers[i] == params->carrier) {
			return;
		}
	}
	if (rx_watch_count < ARRAY_SIZE(rx_watch_carriers)) {
		rx_watch_carriers[rx_watch_count++] = params->carrier;
	}
}

static bool beacon_access_token_parse(const uint8_t *data, size_t size, uint32_t *nonce)
{
	if (size < 10 || data[0] != 1) {
		return false;
	}
	for (size_t pos = 8; pos < size; ) {
		uint8_t mac_ext = data[pos] >> 6;
		uint8_t ie_type = data[pos] & 0x3f;

		if (mac_ext == 3) {
			size_t len = (data[pos] >> 5) & 1;

			if (pos + 1 + len > size) {
				break;
			}
			pos += 1 + len;
		} else if (mac_ext == 1) {
			if (pos + 2 > size) {
				break;
			}
			size_t len = data[pos + 1];

			if (pos + 2 + len > size) {
				break;
			}
			if (ie_type == 29 && len == 4) {
				*nonce = sys_get_be32(data + pos + 2);
				return true;
			}
			pos += 2 + len;
		} else if (mac_ext == 2) {
			if (pos + 3 > size) {
				break;
			}
			size_t len = sys_get_be16(data + pos + 1);

			if (pos + 3 + len > size) {
				break;
			}
			pos += 3 + len;
		} else {
			break;
		}
	}
	return false;
}

bool test_modem_beacon_nonce_get(uint32_t *nonce)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);
	/* A nonce of an earlier cluster is too old for the FT */
	bool seen = beacon_nonce_ms && k_uptime_get() - beacon_nonce_ms < 3000;

	*nonce = beacon_nonce;
	k_spin_unlock(&capture_lock, key);
	return seen;
}

void test_modem_capture_start(void)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);

	k_msgq_purge(&tx_captures);
	capture_overflow = false;
	capturing = true;
	k_spin_unlock(&capture_lock, key);
}

void test_modem_capture_stop(void)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);

	capturing = false;
	k_spin_unlock(&capture_lock, key);
}

int test_modem_tx_get(struct test_modem_tx *tx, k_timeout_t timeout)
{
	int ret = k_msgq_get(&tx_captures, tx, timeout);
	k_spinlock_key_t key = k_spin_lock(&capture_lock);
	bool overflow = capture_overflow;

	k_spin_unlock(&capture_lock, key);
	return overflow ? -ENOBUFS : ret;
}

struct radio_job {
	struct k_work_delayable work;
	bool used;
	bool rssi;
	bool rx;
	uint32_t handle;
	uint64_t start;
	uint16_t channel;
	uint32_t duration;
	struct nrf_modem_dect_phy_rx_params rx_params;
	enum nrf_modem_dect_phy_err error;
	bool cancel_event;
};
static struct radio_job jobs[128];
static struct k_work_q radio_queue;
K_MUTEX_DEFINE(radio_lock);
K_THREAD_STACK_DEFINE(radio_stack, 4096);

static uint64_t modem_time(void)
{
	return k_ticks_to_us_floor64(k_uptime_ticks()) * 69120 / 1000;
}

static void radio_complete(struct k_work *work)
{
	struct radio_job *pending =
		CONTAINER_OF(k_work_delayable_from_work(work), struct radio_job, work);
	struct radio_job job;
	int8_t measurements[DECT_RADIO_FRAME_SYMBOL_COUNT];

	k_mutex_lock(&radio_lock, K_FOREVER);
	job = *pending;
	pending->used = false;
	k_mutex_unlock(&radio_lock);
	memset(measurements, -100, sizeof(measurements));
	if (job.rssi) {
		uint32_t count = job.duration * DECT_RADIO_SUBSLOT_SYMBOL_COUNT;

		for (uint32_t offset = 0; offset < count; offset += sizeof(measurements)) {
			struct nrf_modem_dect_phy_event event = {
				.id = NRF_MODEM_DECT_PHY_EVT_RSSI,
				.time = modem_time(),
				.rssi = {
					.handle = job.handle,
					.carrier = job.channel,
					.meas_start_time =
						job.start + offset * NRF_MODEM_DECT_SYMBOL_DURATION,
					.meas = measurements,
					.meas_len = MIN(count - offset, sizeof(measurements)),
				},
			};

			dispatch(&event);
		}
	}
	struct nrf_modem_dect_phy_event done = {
		.id = NRF_MODEM_DECT_PHY_EVT_COMPLETED,
		.time = modem_time(),
		.op_complete = {
			.handle = job.handle,
			.err = job.error,
			.temp = NRF_MODEM_DECT_PHY_TEMP_NOT_MEASURED,
		},
	};

	dispatch(&done);
	if (job.cancel_event) {
		/* As in the modem: after the canceled operation completes, never synchronously */
		struct nrf_modem_dect_phy_event canceled = {
			.id = NRF_MODEM_DECT_PHY_EVT_CANCELED,
			.time = modem_time(),
			.cancel.handle = job.handle,
		};

		dispatch(&canceled);
	}
}

static int radio_submit(struct radio_job *job, uint64_t end)
{
	k_mutex_lock(&radio_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(jobs); i++) {
		if (!jobs[i].used) {
			jobs[i].rssi = job->rssi;
			jobs[i].rx = job->rx;
			jobs[i].handle = job->handle;
			jobs[i].start = job->start;
			jobs[i].channel = job->channel;
			jobs[i].duration = job->duration;
			jobs[i].error = job->error;
			jobs[i].cancel_event = job->cancel_event;
			jobs[i].rx_params = job->rx_params;
			jobs[i].used = true;
			uint64_t now = modem_time();

			k_work_schedule_for_queue(
				&radio_queue, &jobs[i].work,
				K_USEC(end > now ? (end - now) * 1000 / 69120 : 1));
			k_mutex_unlock(&radio_lock);
			return 0;
		}
	}
	k_mutex_unlock(&radio_lock);
	return -ENOMEM;
}

static void emit(enum nrf_modem_dect_phy_event_id id)
{
	struct nrf_modem_dect_phy_event event = {.id = id};

	event.time = modem_time();
	dispatch(&event);
}

int nrf_modem_dect_phy_event_handler_set(nrf_modem_dect_phy_event_handler_t cb)
{
	handler = cb;
	return 0;
}

int nrf_modem_dect_phy_stf_cover_seq_control(bool rx, bool tx)
{
	ARG_UNUSED(rx);
	ARG_UNUSED(tx);
	emit(NRF_MODEM_DECT_PHY_EVT_STF_CONFIG);
	return 0;
}

int nrf_modem_dect_phy_init(void)
{
	emit(NRF_MODEM_DECT_PHY_EVT_INIT);
	return 0;
}

int nrf_modem_dect_phy_capability_get(void)
{
	/* nRF9151 values */
	static struct nrf_modem_dect_phy_capability capability = {
		.dect_version = 1,
		.variant_count = 1,
		.variant = {{
			.rx_spatial_streams = 1,
			.rx_tx_diversity = 1,
			.mcs_max = 4,
			.harq_soft_buf_size = 25344,
			.harq_process_count_max = 8,
			.harq_feedback_delay = 2,
			.mu = 1,
			.beta = 1,
		}},
	};
	struct nrf_modem_dect_phy_event event = {
		.id = NRF_MODEM_DECT_PHY_EVT_CAPABILITY,
		.capability_get.capability = &capability,
	};

	event.time = modem_time();
	dispatch(&event);
	return 0;
}

int nrf_modem_dect_phy_latency_get(void)
{
	/* nRF9151 modem latency info */
	static struct nrf_modem_dect_phy_latency_info latency = {
		.radio_mode[NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY] = {
			.scheduled_operation_startup = 0,
			.scheduled_operation_transition = 25920,
			.radio_mode_transition = {6912, 6912, 34905},
		},
		.radio_mode[NRF_MODEM_DECT_PHY_RADIO_MODE_LOW_LATENCY_WITH_STANDBY] = {
			.scheduled_operation_startup = 87782,
			.scheduled_operation_transition = 25920,
			.radio_mode_transition = {47001, 6912, 21427},
		},
		.radio_mode[NRF_MODEM_DECT_PHY_RADIO_MODE_NON_LBT_WITH_STANDBY] = {
			.scheduled_operation_startup = 42854,
			.scheduled_operation_transition = 26956,
			.radio_mode_transition = {47001, 41472, 21427},
		},
		.operation.receive = {
			.idle_to_active = 24192,
			.active_to_idle_rssi = 13824,
			.active_to_idle_rx = 12441,
			.stop_to_rf_off = 14169,
		},
		.operation.transmit = {.idle_to_active = 29030, .active_to_idle = 7603},
	};
	struct nrf_modem_dect_phy_event event = {
		.id = NRF_MODEM_DECT_PHY_EVT_LATENCY,
		.latency_get.latency_info = &latency,
	};

	dispatch(&event);
	return 0;
}

int nrf_modem_dect_phy_band_get(void)
{
	emit(NRF_MODEM_DECT_PHY_EVT_BANDS);
	return 0;
}

int nrf_modem_dect_phy_configure(const struct nrf_modem_dect_phy_config_params *params)
{
	atomic_inc(&test_configure_calls);
	if (test_configure_error) {
		return test_configure_error;
	}
	test_configured_band_group = params->band_group_index;
	emit(NRF_MODEM_DECT_PHY_EVT_CONFIGURE);
	return 0;
}

int nrf_modem_dect_phy_activate(enum nrf_modem_dect_phy_radio_mode mode)
{
	ARG_UNUSED(mode);
	if (test_activate_error) {
		return test_activate_error;
	}
	emit(NRF_MODEM_DECT_PHY_EVT_ACTIVATE);
	return 0;
}

int nrf_modem_dect_phy_deactivate(void)
{
	if (test_deactivate_error) {
		return test_deactivate_error;
	}
	emit(NRF_MODEM_DECT_PHY_EVT_DEACTIVATE);
	return 0;
}

int nrf_modem_dect_phy_time_get(void)
{
	emit(NRF_MODEM_DECT_PHY_EVT_TIME);
	return 0;
}

int nrf_modem_dect_phy_radio_config(const struct nrf_modem_dect_phy_radio_config_params *params)
{
	ARG_UNUSED(params);
	emit(NRF_MODEM_DECT_PHY_EVT_RADIO_CONFIG);
	return 0;
}

int nrf_modem_dect_phy_rx(const struct nrf_modem_dect_phy_rx_params *params)
{
	k_spinlock_key_t key = k_spin_lock(&capture_lock);

	last_scheduled_rx = *params;
	rx_watch_record(params);
	k_spin_unlock(&capture_lock, key);
	atomic_inc(&test_radio_operations);
	struct radio_job job = {
		.rx = true,
		.handle = params->handle,
		.start = params->start_time,
		.duration = params->duration,
		.channel = params->carrier,
		.rx_params = *params,
	};

	job.start = params->start_time ? params->start_time : modem_time();
	int ret = radio_submit(&job, job.start + params->duration);

#if defined(CONFIG_NET_L2_DECT_CVG) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
	if (!ret) {
		peer_harq_response_schedule(params);
	}
#endif
	return ret;
}

static int transmit(const struct nrf_modem_dect_phy_tx_params *params,
		    const struct nrf_modem_dect_phy_rx_params *response_rx)
{
	if (test_tx_error) {
		return test_tx_error;
	}
	struct radio_job job = {.handle = params->handle};
	k_spinlock_key_t key = k_spin_lock(&capture_lock);
	const uint8_t *phy = (const uint8_t *)params->phy_header;

	local_short_id = ((uint16_t)phy[2] << 8) | phy[3];
	if (params->phy_type == 1 && (phy[0] >> 5) == 0) {
		feedback_pending = true;
		feedback_process = phy[7] & 7;
#if defined(CONFIG_NET_L2_DECT_CVG) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
		peer_harq_tx.phy = *params->phy_header;
		peer_harq_tx.network_id = params->network_id;
		peer_harq_tx.carrier = params->carrier;
		peer_harq_tx.pending = true;
#endif
	}

	/* Record the Beacon Nonce of a plain-text beacon carrying an Access Token IE (0x5d). */
	uint32_t parsed_nonce = 0;

	if (beacon_access_token_parse(params->data, params->data_size, &parsed_nonce)) {
		beacon_nonce = parsed_nonce;
		beacon_nonce_ms = k_uptime_get();
	}
	if (capturing) {
		struct test_modem_tx tx = {
			.start_time = params->start_time ? params->start_time : modem_time(),
			.handle = params->handle,
			.lbt_period = params->lbt_period,
			.combined = response_rx != NULL,
			.phy = *params->phy_header,
			.phy_type = params->phy_type,
			.network_id = params->network_id,
			.carrier = params->carrier,
			.length = params->data_size,
		};

		if (response_rx) {
			tx.response_rx = *response_rx;
		}
		if (params->data_size > sizeof(tx.data)) {
			k_spin_unlock(&capture_lock, key);
			return -EMSGSIZE;
		}
		memcpy(tx.data, params->data, params->data_size);
		if (k_msgq_put(&tx_captures, &tx, K_NO_WAIT)) {
			capture_overflow = true;
		}
	}
	k_spin_unlock(&capture_lock, key);
	if (response_rx) {
		peer_response_schedule(params, response_rx);
	}
#if defined(CONFIG_NET_L2_DECT_CVG) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
	if (!response_rx) {
		struct nrf_modem_dect_phy_rx_params rx;

		test_modem_rx_get(&rx);
		if (rx.mode == NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT &&
		    rx.start_time > params->start_time) {
			peer_harq_response_schedule(&rx);
		}
	}
#endif
	atomic_inc(&test_radio_operations);
	uint64_t duration = ((phy[0] & 0x0f) + 1) *
		((phy[0] & BIT(4)) ? DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
				     DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);

	return radio_submit(&job,
			    (params->start_time ? params->start_time : modem_time()) + duration);
}

int nrf_modem_dect_phy_tx(const struct nrf_modem_dect_phy_tx_params *params)
{
	return transmit(params, NULL);
}

int nrf_modem_dect_phy_tx_harq(const struct nrf_modem_dect_phy_tx_params *params)
{
	return nrf_modem_dect_phy_tx(params);
}

int nrf_modem_dect_phy_tx_rx(const struct nrf_modem_dect_phy_tx_rx_params *params)
{
	if (test_tx_error) {
		return test_tx_error;
	}
	const uint8_t *phy = (const uint8_t *)params->tx.phy_header;
	uint64_t duration = ((phy[0] & 0x0f) + 1) *
		((phy[0] & BIT(4)) ? DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
				     DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	struct nrf_modem_dect_phy_rx_params rx = params->rx;

	rx.start_time += (params->tx.start_time ? params->tx.start_time : modem_time()) +
			 duration;
	int ret = nrf_modem_dect_phy_rx(&rx);

	return ret ? ret : transmit(&params->tx, &rx);
}

int nrf_modem_dect_phy_cancel(uint32_t handle)
{
	struct radio_job job = {
		.handle = handle,
		.error = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED,
		.cancel_event = true,
	};

	k_mutex_lock(&radio_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(jobs); i++) {
		if (jobs[i].used && jobs[i].handle == handle) {
			jobs[i].error = NRF_MODEM_DECT_PHY_ERR_OP_CANCELED;
			jobs[i].cancel_event = true;
			k_work_reschedule_for_queue(&radio_queue, &jobs[i].work, K_NO_WAIT);
			k_mutex_unlock(&radio_lock);
			return 0;
		}
	}
	k_mutex_unlock(&radio_lock);
	return radio_submit(&job, 0);
}

int nrf_modem_dect_phy_rssi(const struct nrf_modem_dect_phy_rssi_params *params)
{
	if (test_rssi_error) {
		return test_rssi_error;
	}
	atomic_inc(&test_rssi_operations);
	atomic_inc(&test_radio_operations);
	struct radio_job job = {
		.rssi = true,
		.handle = params->handle,
		.start = params->start_time,
		.channel = params->carrier,
		.duration = params->duration,
	};

	return radio_submit(&job,
			    params->start_time +
				    params->duration * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
}

int nrf_modem_dect_phy_test_rf_tx_cw_control(enum nrf_modem_dect_phy_test_rf_tx_cw_oper op,
					     uint16_t channel, int8_t power)
{
	ARG_UNUSED(op);
	ARG_UNUSED(channel);
	ARG_UNUSED(power);
	return -ENOTSUP;
}

int nrf_modem_at_scanf(const char *cmd, const char *fmt, ...)
{
	ARG_UNUSED(cmd);
	ARG_UNUSED(fmt);
	return -ENOTSUP;
}

void test_modem_boot(void)
{
	extern const struct nrf_modem_lib_init_cb nrf_modem_hook_dect_phy_ctrl_init_hook;

	for (int i = 0; i < ARRAY_SIZE(jobs); i++) {
		k_work_init_delayable(&jobs[i].work, radio_complete);
	}
	k_work_queue_start(&radio_queue, radio_stack, K_THREAD_STACK_SIZEOF(radio_stack), 5, NULL);
	nrf_modem_hook_dect_phy_ctrl_init_hook.callback(0, NULL);
}

static bool receive(const uint8_t *data, uint16_t length, uint16_t short_id, bool harq,
		    int32_t timeout_ms)
{
	uint64_t start = 0;
	uint32_t handle = 0;
	int index = 0;
	uint8_t packet_length = length <= 17 ? 0 : length <= 50 ? 1 : length <= 83 ? 2 : 3;
	uint64_t airtime = (packet_length + 1) * DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS;
	/* As the modem MAC PT does, leave room for the response delay and a minimum response */
	uint64_t response_room = ((harq ? 2 : 4) + 2) * DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;
	int64_t deadline = k_uptime_get() + timeout_ms;

	while (!handle) {
		uint64_t now = modem_time();

		k_mutex_lock(&radio_lock, K_FOREVER);
		for (int i = 0; i < ARRAY_SIZE(jobs); i++) {
			uint64_t candidate = MAX(now, jobs[i].start);
			uint64_t end = jobs[i].start + jobs[i].duration;

			if (jobs[i].used && jobs[i].rx && !jobs[i].error &&
			    candidate + airtime + response_room <= end &&
			    (!handle || candidate < start)) {
				handle = jobs[i].handle;
				index = i;
				start = candidate;
				test_last_rx_channel = jobs[i].channel;
			}
		}
		k_mutex_unlock(&radio_lock);
		if (!handle && k_uptime_get() < deadline) {
			k_sleep(K_MSEC(1));
		} else {
			break;
		}
	}
	if (!handle) {
		return false;
	}
	uint64_t now = modem_time();

	if (start > now) {
		k_usleep((start - now) * 1000 / 69120);
	}
	/* The modem stops a semi-continuous RX after a unicast PDC, such as this one */
	k_mutex_lock(&radio_lock, K_FOREVER);
	if (jobs[index].used && jobs[index].handle == handle &&
	    jobs[index].rx_params.mode == NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS) {
		now = modem_time();
		jobs[index].duration = start + airtime - jobs[index].start;
		k_work_reschedule_for_queue(&radio_queue, &jobs[index].work,
			K_USEC(start + airtime > now ?
				(start + airtime - now) * 1000 / 69120 : 1));
	}
	k_mutex_unlock(&radio_lock);
	k_spinlock_key_t key = k_spin_lock(&capture_lock);
	struct dect_phy_header_type2_format0_t phy = {
		.packet_length = packet_length,
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = harq ? DECT_PHY_HEADER_FORMAT_000 : DECT_PHY_HEADER_FORMAT_001,
		.short_network_id = 0x78,
		.transmitter_identity_hi = short_id >> 8,
		.transmitter_identity_lo = short_id,
		.transmit_power = 4,
		.receiver_identity_hi = local_short_id >> 8,
		.receiver_identity_lo = local_short_id,
	};
	if (harq && feedback_pending) {
		phy.feedback.format1.format = 1;
		phy.feedback.format1.transmission_feedback0 = 1;
		phy.feedback.format1.harq_process_number0 = feedback_process;
		phy.feedback.format1.CQI = 1;
		feedback_pending = false;
	}
	k_spin_unlock(&capture_lock, key);
	struct nrf_modem_dect_phy_event pcc = {
		.id = NRF_MODEM_DECT_PHY_EVT_PCC,
		.time = k_ticks_to_us_floor64(k_uptime_ticks()) * 69120 / 1000,
		.pcc = {
			.handle = handle,
			.stf_start_time = start,
			.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID,
			.phy_type = 1,
			.rssi_2 = -120,
		},
	};
	struct nrf_modem_dect_phy_event pdc = {
		.id = NRF_MODEM_DECT_PHY_EVT_PDC,
		.time = pcc.time,
		.pdc = {
			.handle = handle,
			.data = (uint8_t *)data,
			.len = length,
			.rssi_2 = -120,
		},
	};

	memcpy(&pcc.pcc.hdr, &phy, sizeof(phy));
	k_mutex_lock(&callback_lock, K_FOREVER);
	dispatch(&pcc);
	dispatch(&pdc);
	k_mutex_unlock(&callback_lock);
	return true;
}

void test_modem_receive(const uint8_t *data, uint16_t length, uint16_t short_id)
{
	bool received = receive(data, length, short_id, false, 3000);

	__ASSERT(received, "No scheduled RX window for peer frame");
}

void test_modem_receive_harq(const uint8_t *data, uint16_t length, uint16_t short_id)
{
	bool received = receive(data, length, short_id, true, 3000);

	__ASSERT(received, "No scheduled RX window for peer frame");
}

bool test_modem_receive_try(const uint8_t *data, uint16_t length, uint16_t short_id,
			    bool harq)
{
	return receive(data, length, short_id, harq, 10);
}

static bool frame_deliver(const struct test_modem_tx *frame, uint64_t start)
{
	const uint8_t *phy = (const uint8_t *)&frame->phy;
	uint64_t airtime = ((phy[0] & 0x0f) + 1) *
		((phy[0] & BIT(4)) ? DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS :
				     DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS);
	uint16_t receiver = frame->phy_type ? sys_get_be16(phy + 5) : 0;
	uint32_t handle = 0;

	k_mutex_lock(&radio_lock, K_FOREVER);
	for (int i = 0; i < ARRAY_SIZE(jobs); i++) {
		struct radio_job *job = &jobs[i];
		const struct nrf_modem_dect_phy_rx_filter *filter = &job->rx_params.filter;

		if (!job->used || !job->rx || job->error || job->channel != frame->carrier ||
		    (frame->handle && job->handle != frame->handle) ||
		    start < job->start || start + airtime > job->start + job->duration ||
		    (job->rx_params.network_id &&
		     job->rx_params.network_id != frame->network_id) ||
		    (filter->is_short_network_id_used && filter->short_network_id != phy[1]) ||
		    (frame->phy_type && receiver != 0 && receiver != UINT16_MAX &&
		     filter->receiver_identity && receiver != filter->receiver_identity)) {
			continue;
		}
		handle = job->handle;
		/* The modem stops a semi-continuous RX after a unicast PDC, as a single-shot RX
		 * after any PDC
		 */
		if (job->rx_params.mode == NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT ||
		    (job->rx_params.mode == NRF_MODEM_DECT_PHY_RX_MODE_SEMICONTINUOUS &&
		     frame->phy_type && filter->receiver_identity &&
		     receiver == filter->receiver_identity)) {
			uint64_t now = modem_time();

			job->duration = start + airtime - job->start;
			k_work_reschedule_for_queue(&radio_queue, &job->work,
				K_USEC(start + airtime > now ?
					(start + airtime - now) * 1000 / 69120 : 1));
		}
		break;
	}
	k_mutex_unlock(&radio_lock);
	if (!handle) {
		return false;
	}
	struct nrf_modem_dect_phy_event pcc = {
		.id = NRF_MODEM_DECT_PHY_EVT_PCC,
		.time = modem_time(),
		.pcc = {
			.handle = handle,
			.stf_start_time = start,
			.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID,
			.phy_type = frame->phy_type,
			.hdr = frame->phy,
			.rssi_2 = -120,
		},
	};
	struct nrf_modem_dect_phy_event pdc = {
		.id = NRF_MODEM_DECT_PHY_EVT_PDC,
		.time = pcc.time,
		.pdc = {
			.handle = handle,
			.data = (uint8_t *)frame->data,
			.len = frame->length,
			.rssi_2 = -120,
		},
	};

	test_last_rx_channel = frame->carrier;
	k_mutex_lock(&callback_lock, K_FOREVER);
	dispatch(&pcc);
	dispatch(&pdc);
	k_mutex_unlock(&callback_lock);
	return true;
}

int test_modem_receive_frame(const struct test_modem_tx *frame, k_timeout_t timeout)
{
	k_timepoint_t deadline = sys_timepoint_calc(timeout);

	do {
		if (frame_deliver(frame, modem_time())) {
			return 0;
		}
		k_sleep(K_MSEC(1));
	} while (!sys_timepoint_expired(deadline));
	return -ETIMEDOUT;
}

static struct test_modem_tx peer_beacon;
static uint64_t peer_next_beacon;
static uint32_t peer_period_ms;
static atomic_t peer_running;
static atomic_t peer_response_mode;
static struct test_modem_tx peer_response;
static void peer_beacon_send(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(peer_work, peer_beacon_send);
static void peer_response_send(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(peer_response_work, peer_response_send);

static void peer_response_send(struct k_work *work)
{
	ARG_UNUSED(work);
	if (frame_deliver(&peer_response, modem_time())) {
		atomic_inc(&test_peer_responses);
	} else {
		atomic_inc(&test_peer_response_misses);
	}
}

static void peer_response_schedule(const struct nrf_modem_dect_phy_tx_params *tx,
				   const struct nrf_modem_dect_phy_rx_params *rx)
{
	static const uint8_t accepted[] = {
		0x02, 0x10, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0x4b, 1, 0x9c,
		0x54, 7, 1, 0x16, 0x10, 0x10, 0x34, 0x14, 0x20,
	};

	enum test_modem_peer_response response = atomic_get(&peer_response_mode);

	if (!atomic_get(&peer_running) || response == TEST_MODEM_PEER_SILENT ||
	    tx->data_size < 13 ||
	    tx->data[0] != 2 || sys_get_be32(tx->data + 3) != 1 ||
	    tx->data[11] != 0x4a || tx->phy_type != 1 ||
	    tx->carrier != peer_beacon.carrier || tx->network_id != peer_beacon.network_id ||
	    memcmp((const uint8_t *)tx->phy_header + 5,
		   (const uint8_t *)&peer_beacon.phy + 2, 2)) {
		return;
	}
	peer_response = (struct test_modem_tx){
		.handle = rx->handle,
		.phy_type = 1,
		.network_id = tx->network_id,
		.carrier = tx->carrier,
		.length = 50,
	};
	uint8_t *phy = (uint8_t *)&peer_response.phy;

	phy[0] = 0x31;
	phy[1] = 0x78;
	memcpy(phy + 2, (const uint8_t *)&peer_beacon.phy + 2, 2);
	phy[4] = 0x40;
	memcpy(phy + 5, (const uint8_t *)tx->phy_header + 2, 2);
	memcpy(peer_response.data, accepted, sizeof(accepted));
	size_t used = sizeof(accepted);

	if (response == TEST_MODEM_PEER_REJECT) {
		peer_response.data[12] = 2;
		peer_response.data[13] = 0;
		memmove(peer_response.data + 15, peer_response.data + 14, 9);
		peer_response.data[14] = 0x13; /* No hardware capacity, retry after 30 seconds. */
		used++;
	}
	peer_response.data[used] = 0x40;
	peer_response.data[used + 1] = peer_response.length - used - 2;
	uint64_t now = modem_time();
	uint64_t start = rx->start_time + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	k_work_reschedule_for_queue(&radio_queue, &peer_response_work,
		K_USEC(start > now ? (start - now) * 1000 / 69120 : 1));
}

#if defined(CONFIG_NET_L2_DECT_CVG) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
/* HARQ feedback has its own slot, so it cannot replace a pending association response. */
static struct test_modem_tx peer_harq_response;

static void peer_harq_response_send(struct k_work *work)
{
	ARG_UNUSED(work);
	if (frame_deliver(&peer_harq_response, modem_time())) {
		atomic_inc(&test_peer_responses);
	} else {
		atomic_inc(&test_peer_response_misses);
	}
}

static K_WORK_DELAYABLE_DEFINE(peer_harq_response_work, peer_harq_response_send);

static void peer_harq_response_schedule(const struct nrf_modem_dect_phy_rx_params *rx)
{
	const uint8_t *tx_phy = (const uint8_t *)&peer_harq_tx.phy;
	const uint8_t *parent_phy = (const uint8_t *)&peer_beacon.phy;

	if (!peer_harq_tx.pending || !atomic_get(&peer_running) ||
	    atomic_get(&peer_response_mode) != TEST_MODEM_PEER_ACCEPT ||
	    rx->mode != NRF_MODEM_DECT_PHY_RX_MODE_SINGLE_SHOT ||
	    peer_harq_tx.carrier != peer_beacon.carrier ||
	    peer_harq_tx.network_id != peer_beacon.network_id ||
	    rx->carrier != peer_harq_tx.carrier ||
	    rx->filter.receiver_identity != sys_get_be16(tx_phy + 2) ||
	    memcmp(tx_phy + 5, parent_phy + 2, 2)) {
		return;
	}
	peer_harq_tx.pending = false;
	peer_harq_response = (struct test_modem_tx){
		.handle = rx->handle,
		.phy_type = 1,
		.network_id = peer_harq_tx.network_id,
		.carrier = rx->carrier,
		.length = 17,
		.data = {0, 0, 0, 0x40, 12},
	};
	struct dect_phy_header_type2_format1_t header = {
		.packet_length_type = DECT_PHY_HEADER_PKT_LENGTH_TYPE_SLOTS,
		.format = DECT_PHY_HEADER_FORMAT_001,
		.short_network_id = 0x78,
		.transmitter_identity_hi = parent_phy[2],
		.transmitter_identity_lo = parent_phy[3],
		.receiver_identity_hi = tx_phy[2],
		.receiver_identity_lo = tx_phy[3],
		/* Same power as the association response, so link path loss stays consistent. */
		.transmit_power = 4,
	};

	header.feedback.format1.format = 1;
	header.feedback.format1.transmission_feedback0 = 1;
	header.feedback.format1.harq_process_number0 = tx_phy[7] & 7;
	memcpy(&peer_harq_response.phy, &header, sizeof(header));
	uint64_t now = modem_time();
	uint64_t start = rx->start_time + DECT_RADIO_SUBSLOT_DURATION_IN_MODEM_TICKS;

	k_work_reschedule_for_queue(&radio_queue, &peer_harq_response_work,
		K_USEC(start > now ? (start - now) * 1000 / 69120 : 1));
}
#endif

static void peer_beacon_send(struct k_work *work)
{
	ARG_UNUSED(work);
	if (frame_deliver(&peer_beacon, peer_next_beacon)) {
		atomic_inc(&test_peer_beacons_received);
	}
	peer_beacon.data[10] += peer_period_ms / 10;
	peer_next_beacon += (uint64_t)peer_period_ms * 69120;
	uint64_t now = modem_time();

	k_work_schedule_for_queue(&radio_queue, &peer_work,
		K_USEC(peer_next_beacon > now ? (peer_next_beacon - now) * 1000 / 69120 : 1));
}

void test_modem_peer_start(const struct test_modem_tx *beacon, uint32_t period_ms,
			   enum test_modem_peer_response response)
{
	peer_beacon = *beacon;
	peer_beacon.handle = 0;
	peer_period_ms = period_ms;
	test_modem_peer_response_set(response);
	peer_next_beacon = modem_time() + 100 * 69120;
	atomic_clear(&test_peer_beacons_received);
	atomic_clear(&test_peer_responses);
	atomic_clear(&test_peer_response_misses);
	atomic_set(&peer_running, 1);
	k_work_schedule_for_queue(&radio_queue, &peer_work, K_MSEC(100));
}

void test_modem_peer_response_set(enum test_modem_peer_response response)
{
	atomic_set(&peer_response_mode, response);
}

void test_modem_peer_stop(void)
{
	struct k_work_sync sync;

	atomic_clear(&peer_running);
#if defined(CONFIG_NET_L2_DECT_CVG) || defined(CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR)
	peer_harq_tx.pending = false;
	k_work_cancel_delayable_sync(&peer_harq_response_work, &sync);
#endif
	k_work_cancel_delayable_sync(&peer_work, &sync);
	k_work_cancel_delayable_sync(&peer_response_work, &sync);
}
