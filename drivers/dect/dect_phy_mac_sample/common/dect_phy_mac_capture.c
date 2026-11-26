/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>

#include "dect_common.h"
#include "dect_phy_common_rx.h"
#include "dect_phy_mac_capture.h"

LOG_MODULE_REGISTER(dect_phy_mac_capture, CONFIG_DECT_PHY_MAC_SAMPLE_LOG_LEVEL);

/* The capture UART and the UART backend of the modem trace must not be used together. Both use
 * a UART at 1 Mbaud and different binary protocols, so the host cannot tell them apart.
 */
#define CAPTURE_UART_NODE DT_CHOSEN(nordic_dect_mac_capture_uart)

BUILD_ASSERT(!IS_ENABLED(CONFIG_NRF_MODEM_LIB_TRACE_BACKEND_UART),
	     "The DECT MAC capture and the modem trace UART backend cannot be enabled together. "
	     "Remove either the nrf91-dect-mac-capture-uart or the nrf91-modem-trace-uart "
	     "snippet.");
#if DT_HAS_CHOSEN(nordic_modem_trace_uart)
BUILD_ASSERT(!DT_SAME_NODE(CAPTURE_UART_NODE, DT_CHOSEN(nordic_modem_trace_uart)),
	     "The DECT MAC capture and the modem trace cannot use the same UART.");
#endif

/* UART record, all fields little-endian:
 *   magic[2]            0xd3 0xec
 *   length              u16, length of the capture record below
 *   dropped             u16, frames lost in the capture buffer since boot, modulo 65536
 *   capture record      see CAPTURE_REC_*
 *   crc32               u32, IEEE CRC-32 over length, dropped and the capture record
 *
 * Capture record:
 *   version             u8, 1
 *   flags               u8, bit 0: transmitted frame, bits 1..2: enum capture_kind
 *   phy_type            u8, 0: PHY header type 1 (5 bytes), 1: type 2 (10 bytes)
 *   header_status       u8, enum nrf_modem_dect_phy_hdr_status
 *   transaction_id      u16
 *   channel             u16
 *   pcc_rssi2           s16, 0.5 dBm units
 *   pcc_snr             s16, 0.25 dB units
 *   pdc_rssi2           s16, 0.5 dBm units
 *   pdc_snr             s16, 0.25 dB units
 *   modem_time          u64, modem time ticks of the start of the frame
 *   phy header          5 or 10 bytes by phy_type, absent when kind is CAPTURE_KIND_NONE
 *   MAC PDU             rest of the record, present only when kind is CAPTURE_KIND_PCC_PDC
 */
#define CAPTURE_MAGIC0 0xd3
#define CAPTURE_MAGIC1 0xec
#define CAPTURE_REC_VERSION 1
#define CAPTURE_REC_FIXED_SIZE 24
#define CAPTURE_UART_HEADER_SIZE 6
#define CAPTURE_UART_TRAILER_SIZE 4

#define CAPTURE_FLAG_TX BIT(0)
#define CAPTURE_FLAG_KIND_SHIFT 1

/* The modem reports the PCC and the PDC of a frame in separate events. A PCC that is not
 * followed by a PDC, for example a frame addressed to another device, is captured after this
 * time.
 */
#define CAPTURE_PCC_FLUSH_MS 50

/* The modem sets the ACK or NACK of a HARQ response from the PDC reception result of the frame it
 * answers. The capture holds the response until that result is known, and captures it unchanged
 * after this time if the result does not arrive.
 */
#define CAPTURE_HARQ_TX_FLUSH_MS 50

#define CAPTURE_PHF_TYPE1_SIZE 5
#define CAPTURE_PHF_TYPE2_SIZE 10

enum capture_kind {
	CAPTURE_KIND_PCC_PDC,
	CAPTURE_KIND_PCC_ONLY,
	CAPTURE_KIND_NONE,
};

struct capture_frame {
	bool tx;
	enum capture_kind kind;
	uint8_t phy_type;
	uint8_t header_status;
	uint16_t transaction_id;
	uint16_t channel;
	int16_t pcc_rssi2;
	int16_t pcc_snr;
	int16_t pdc_rssi2;
	int16_t pdc_snr;
	uint64_t modem_time;
	const uint8_t *phy_header;
	const uint8_t *mac_pdu;
	size_t mac_pdu_len;
};

struct capture_item {
	uint8_t *buf;
	uint16_t len;
};

struct capture_pending_pcc {
	bool valid;
	struct nrf_modem_dect_phy_pcc_event evt;
};

/* The captured HARQ response, encoded as an UART record that is waiting for the ACK or NACK */
struct capture_pending_harq_tx {
	bool valid;
	uint16_t rx_transmitter_id;
	struct capture_item item;
};

static const struct device *const capture_uart = DEVICE_DT_GET(CAPTURE_UART_NODE);

K_HEAP_DEFINE(capture_heap, CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_BUFFER_SIZE);
K_MSGQ_DEFINE(capture_msgq, sizeof(struct capture_item),
	      CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_QUEUE_LEN, sizeof(void *));
static K_SEM_DEFINE(capture_tx_done, 0, 1);

static struct k_spinlock pending_lock;
static struct capture_pending_pcc pending_pcc;
static struct k_work_delayable pending_flush_work;
static struct capture_pending_harq_tx pending_harq_tx;
static struct k_work_delayable pending_harq_tx_flush_work;

static atomic_t capture_dropped;
static bool capture_ready;

static size_t phy_header_size(uint8_t phy_type)
{
	return phy_type == 0 ? CAPTURE_PHF_TYPE1_SIZE : CAPTURE_PHF_TYPE2_SIZE;
}

/* Encodes a frame to an UART record. The CRC is added when the record is put to the queue. */
static int capture_frame_encode(const struct capture_frame *frame, struct capture_item *item)
{
	size_t phf_len = 0;
	size_t pdu_len = 0;
	size_t rec_len;
	uint8_t *p;

	if (!capture_ready) {
		return -ENODEV;
	}

	if (frame->kind != CAPTURE_KIND_NONE && frame->phy_header != NULL) {
		phf_len = phy_header_size(frame->phy_type);
	}
	if (frame->kind == CAPTURE_KIND_PCC_PDC && frame->mac_pdu != NULL) {
		pdu_len = frame->mac_pdu_len;
	}

	rec_len = CAPTURE_REC_FIXED_SIZE + phf_len + pdu_len;
	if (rec_len > UINT16_MAX) {
		atomic_inc(&capture_dropped);
		return -EMSGSIZE;
	}

	item->len = CAPTURE_UART_HEADER_SIZE + rec_len + CAPTURE_UART_TRAILER_SIZE;
	item->buf = k_heap_alloc(&capture_heap, item->len, K_NO_WAIT);
	if (item->buf == NULL) {
		atomic_inc(&capture_dropped);
		return -ENOMEM;
	}

	p = item->buf;
	*p++ = CAPTURE_MAGIC0;
	*p++ = CAPTURE_MAGIC1;
	sys_put_le16(rec_len, p);
	p += 2;
	sys_put_le16((uint16_t)atomic_get(&capture_dropped), p);
	p += 2;

	*p++ = CAPTURE_REC_VERSION;
	*p++ = (frame->tx ? CAPTURE_FLAG_TX : 0) | (frame->kind << CAPTURE_FLAG_KIND_SHIFT);
	*p++ = frame->phy_type;
	*p++ = frame->header_status;
	sys_put_le16(frame->transaction_id, p);
	p += 2;
	sys_put_le16(frame->channel, p);
	p += 2;
	sys_put_le16(frame->pcc_rssi2, p);
	p += 2;
	sys_put_le16(frame->pcc_snr, p);
	p += 2;
	sys_put_le16(frame->pdc_rssi2, p);
	p += 2;
	sys_put_le16(frame->pdc_snr, p);
	p += 2;
	sys_put_le64(frame->modem_time, p);
	p += 8;

	if (phf_len > 0) {
		memcpy(p, frame->phy_header, phf_len);
		p += phf_len;
	}
	if (pdu_len > 0) {
		memcpy(p, frame->mac_pdu, pdu_len);
	}
	return 0;
}

/* Adds the CRC to the record and queues it for the UART. Takes the ownership of the buffer. */
static void capture_item_put(struct capture_item *item)
{
	uint32_t crc = crc32_ieee(&item->buf[2], item->len - CAPTURE_UART_HEADER_SIZE -
						   CAPTURE_UART_TRAILER_SIZE + 4);

	sys_put_le32(crc, &item->buf[item->len - CAPTURE_UART_TRAILER_SIZE]);

	if (k_msgq_put(&capture_msgq, item, K_NO_WAIT) != 0) {
		k_heap_free(&capture_heap, item->buf);
		atomic_inc(&capture_dropped);
	}
}

static void capture_frame_put(const struct capture_frame *frame)
{
	struct capture_item item;

	if (capture_frame_encode(frame, &item) == 0) {
		capture_item_put(&item);
	}
}

static uint16_t capture_rx_channel(uint32_t handle)
{
	uint16_t channel = 0;

	if (dect_phy_common_rx_op_handle_to_channel_get(handle, &channel) != 0) {
		channel = 0;
	}
	return channel;
}

static void capture_pcc_put(const struct nrf_modem_dect_phy_pcc_event *pcc, enum capture_kind kind,
			    const struct nrf_modem_dect_phy_pdc_event *pdc)
{
	struct capture_frame frame = {
		.tx = false,
		.kind = kind,
		.phy_type = pcc->phy_type,
		.header_status = pcc->header_status,
		.transaction_id = pcc->transaction_id,
		.channel = capture_rx_channel(pcc->handle),
		.pcc_rssi2 = pcc->rssi_2,
		.pcc_snr = pcc->snr,
		.modem_time = pcc->stf_start_time,
		.phy_header = (const uint8_t *)&pcc->hdr,
	};

	if (pdc != NULL) {
		frame.pdc_rssi2 = pdc->rssi_2;
		frame.pdc_snr = pdc->snr;
		frame.mac_pdu = pdc->data;
		frame.mac_pdu_len = pdc->len;
	}
	capture_frame_put(&frame);
}

static uint16_t capture_phy_header_transmitter_id(const void *phy_header)
{
	const struct dect_phy_header_type2_format0_t *header = phy_header;

	return (header->transmitter_identity_hi << 8) | header->transmitter_identity_lo;
}

/* The PDC reception result of the frame from rx_transmitter_id is known: the ACK or NACK that the
 * modem put into the HARQ response to that frame. The held response is captured with it.
 */
static void capture_harq_tx_resolve(uint16_t rx_transmitter_id, bool ack)
{
	struct capture_item item;
	k_spinlock_key_t key = k_spin_lock(&pending_lock);
	bool match = pending_harq_tx.valid &&
		     pending_harq_tx.rx_transmitter_id == rx_transmitter_id;

	if (match) {
		item = pending_harq_tx.item;
		pending_harq_tx.valid = false;
	}
	k_spin_unlock(&pending_lock, key);

	if (match) {
		struct dect_phy_header_type2_format0_t *header = (void *)&item.buf[
			CAPTURE_UART_HEADER_SIZE + CAPTURE_REC_FIXED_SIZE];

		header->feedback.format1.transmission_feedback0 = ack;
		capture_item_put(&item);
	}
}

static void pending_harq_tx_flush_work_handler(struct k_work *work)
{
	struct capture_item item;
	k_spinlock_key_t key = k_spin_lock(&pending_lock);
	bool valid = pending_harq_tx.valid;

	if (valid) {
		item = pending_harq_tx.item;
		pending_harq_tx.valid = false;
	}
	k_spin_unlock(&pending_lock, key);

	if (valid) {
		capture_item_put(&item);
	}
}

static void pending_flush_work_handler(struct k_work *work)
{
	struct nrf_modem_dect_phy_pcc_event pcc;
	k_spinlock_key_t key = k_spin_lock(&pending_lock);
	bool valid = pending_pcc.valid;

	if (valid) {
		pcc = pending_pcc.evt;
		pending_pcc.valid = false;
	}
	k_spin_unlock(&pending_lock, key);

	if (valid) {
		capture_pcc_put(&pcc, CAPTURE_KIND_PCC_ONLY, NULL);
		capture_harq_tx_resolve(capture_phy_header_transmitter_id(&pcc.hdr), false);
	}
}

void dect_phy_mac_capture_rx_pcc(const struct nrf_modem_dect_phy_pcc_event *evt)
{
	struct nrf_modem_dect_phy_pcc_event previous;
	bool previous_valid;
	k_spinlock_key_t key;

	if (!capture_ready) {
		return;
	}

	/* A PCC without a following PDC: the modem does not decode PDCs of invalid headers or
	 * when the RX operation ended before the PDC.
	 */
	if (evt->header_status == NRF_MODEM_DECT_PHY_HDR_STATUS_INVALID) {
		capture_pcc_put(evt, CAPTURE_KIND_NONE, NULL);
		return;
	}
	if (evt->header_status != NRF_MODEM_DECT_PHY_HDR_STATUS_VALID) {
		capture_pcc_put(evt, CAPTURE_KIND_PCC_ONLY, NULL);
		return;
	}

	key = k_spin_lock(&pending_lock);
	previous_valid = pending_pcc.valid;
	if (previous_valid) {
		previous = pending_pcc.evt;
	}
	pending_pcc.evt = *evt;
	pending_pcc.valid = true;
	k_spin_unlock(&pending_lock, key);

	if (previous_valid) {
		capture_pcc_put(&previous, CAPTURE_KIND_PCC_ONLY, NULL);
		capture_harq_tx_resolve(capture_phy_header_transmitter_id(&previous.hdr), false);
	}
	k_work_reschedule(&pending_flush_work, K_MSEC(CAPTURE_PCC_FLUSH_MS));
}

void dect_phy_mac_capture_rx_pdc(const struct nrf_modem_dect_phy_pdc_event *evt)
{
	struct nrf_modem_dect_phy_pcc_event pcc;
	k_spinlock_key_t key;
	bool match;

	if (!capture_ready) {
		return;
	}

	key = k_spin_lock(&pending_lock);
	match = pending_pcc.valid && pending_pcc.evt.transaction_id == evt->transaction_id;
	if (match) {
		pcc = pending_pcc.evt;
		pending_pcc.valid = false;
	}
	k_spin_unlock(&pending_lock, key);

	if (match) {
		capture_pcc_put(&pcc, CAPTURE_KIND_PCC_PDC, evt);
		capture_harq_tx_resolve(capture_phy_header_transmitter_id(&pcc.hdr), true);
	} else {
		/* The PCC was already captured without PDC. */
		atomic_inc(&capture_dropped);
	}
}

void dect_phy_mac_capture_rx_pcc_crc_fail(
	const struct nrf_modem_dect_phy_pcc_crc_failure_event *evt)
{
	struct capture_frame frame = {
		.tx = false,
		.kind = CAPTURE_KIND_NONE,
		.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_INVALID,
		.transaction_id = evt->transaction_id,
		.pcc_rssi2 = evt->rssi_2,
		.pcc_snr = evt->snr,
		.modem_time = evt->stf_start_time,
	};

	if (!capture_ready) {
		return;
	}
	frame.channel = capture_rx_channel(evt->handle);
	capture_frame_put(&frame);
}

void dect_phy_mac_capture_rx_pdc_crc_fail(
	const struct nrf_modem_dect_phy_pdc_crc_failure_event *evt)
{
	struct nrf_modem_dect_phy_pcc_event pcc;
	k_spinlock_key_t key;
	bool match;

	if (!capture_ready) {
		return;
	}

	key = k_spin_lock(&pending_lock);
	match = pending_pcc.valid && pending_pcc.evt.transaction_id == evt->transaction_id;
	if (match) {
		pcc = pending_pcc.evt;
		pending_pcc.valid = false;
	}
	k_spin_unlock(&pending_lock, key);

	if (match) {
		capture_pcc_put(&pcc, CAPTURE_KIND_PCC_ONLY, NULL);
		capture_harq_tx_resolve(capture_phy_header_transmitter_id(&pcc.hdr), false);
	}
}

void dect_phy_mac_capture_tx(const struct nrf_modem_dect_phy_tx_params *tx)
{
	struct capture_frame frame = {
		.tx = true,
		.kind = CAPTURE_KIND_PCC_PDC,
		.phy_type = tx->phy_type,
		.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID,
		.transaction_id = (uint16_t)tx->handle,
		.channel = tx->carrier,
		.modem_time = tx->start_time,
		.phy_header = (const uint8_t *)tx->phy_header,
		.mac_pdu = tx->data,
		.mac_pdu_len = tx->data_size,
	};

	capture_frame_put(&frame);
}

void dect_phy_mac_capture_tx_harq(const struct nrf_modem_dect_phy_tx_params *tx)
{
	const struct dect_phy_header_type2_format0_t *header = (const void *)tx->phy_header;
	struct capture_frame frame = {
		.tx = true,
		.kind = CAPTURE_KIND_PCC_PDC,
		.phy_type = tx->phy_type,
		.header_status = NRF_MODEM_DECT_PHY_HDR_STATUS_VALID,
		.transaction_id = (uint16_t)tx->handle,
		.channel = tx->carrier,
		.modem_time = tx->start_time,
		.phy_header = (const uint8_t *)tx->phy_header,
		.mac_pdu = tx->data,
		.mac_pdu_len = tx->data_size,
	};
	struct capture_item item;
	struct capture_item previous;
	bool previous_valid;
	k_spinlock_key_t key;

	/* Only a PHY header type 2 has the feedback that the modem sets */
	if (tx->phy_type != DECT_PHY_HEADER_TYPE2 || header->feedback.format1.format != 1) {
		capture_frame_put(&frame);
		return;
	}
	if (capture_frame_encode(&frame, &item) != 0) {
		return;
	}

	key = k_spin_lock(&pending_lock);
	previous_valid = pending_harq_tx.valid;
	if (previous_valid) {
		previous = pending_harq_tx.item;
	}
	pending_harq_tx.item = item;
	pending_harq_tx.rx_transmitter_id = (header->receiver_identity_hi << 8) |
					    header->receiver_identity_lo;
	pending_harq_tx.valid = true;
	k_spin_unlock(&pending_lock, key);

	if (previous_valid) {
		capture_item_put(&previous);
	}
	k_work_reschedule(&pending_harq_tx_flush_work, K_MSEC(CAPTURE_HARQ_TX_FLUSH_MS));
}

static void capture_uart_callback(const struct device *dev, struct uart_event *evt,
				  void *user_data)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(user_data);

	if (evt->type == UART_TX_DONE || evt->type == UART_TX_ABORTED) {
		k_sem_give(&capture_tx_done);
	}
}

static void capture_thread_fn(void *p1, void *p2, void *p3)
{
	struct capture_item item;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (true) {
		int err;

		k_msgq_get(&capture_msgq, &item, K_FOREVER);

		err = uart_tx(capture_uart, item.buf, item.len, SYS_FOREVER_US);
		if (err == 0) {
			err = k_sem_take(&capture_tx_done, K_MSEC(1000));
			if (err != 0) {
				uart_tx_abort(capture_uart);
				k_sem_take(&capture_tx_done, K_MSEC(100));
			}
		}
		if (err != 0) {
			atomic_inc(&capture_dropped);
		}
		k_heap_free(&capture_heap, item.buf);
	}
}

K_THREAD_DEFINE(dect_phy_mac_capture_th, CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_STACK_SIZE,
		capture_thread_fn, NULL, NULL, NULL, K_LOWEST_APPLICATION_THREAD_PRIO, 0, 0);

static int dect_phy_mac_capture_init(void)
{
	int err;

	if (!device_is_ready(capture_uart)) {
		LOG_ERR("MAC capture UART not ready");
		return -ENODEV;
	}

	err = uart_callback_set(capture_uart, capture_uart_callback, NULL);
	if (err) {
		LOG_ERR("MAC capture UART callback set failed: %d", err);
		return err;
	}

	k_work_init_delayable(&pending_flush_work, pending_flush_work_handler);
	k_work_init_delayable(&pending_harq_tx_flush_work, pending_harq_tx_flush_work_handler);
	capture_ready = true;
	LOG_INF("MAC capture to %s", capture_uart->name);
	return 0;
}

SYS_INIT(dect_phy_mac_capture_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
