/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef TEST_MODEM_H_
#define TEST_MODEM_H_

#include <zephyr/kernel.h>
#include <nrf_modem_dect_phy.h>

struct test_modem_tx {
	uint64_t start_time;
	uint32_t handle;
	uint32_t lbt_period;
	bool combined;
	struct nrf_modem_dect_phy_rx_params response_rx;
	union nrf_modem_dect_phy_hdr phy;
	uint8_t phy_type;
	uint32_t network_id;
	uint16_t carrier;
	uint16_t length;
	uint8_t data[1536];
};

extern int test_configure_error;
extern int test_activate_error;
extern int test_deactivate_error;
extern int test_tx_error;
extern int test_rssi_error;
extern uint8_t test_configured_band_group;
extern atomic_t test_configure_calls;
extern atomic_t test_radio_operations;
extern uint16_t test_last_rx_channel;
extern atomic_t test_rssi_operations;
extern atomic_t test_peer_beacons_received;
extern atomic_t test_peer_responses;
extern atomic_t test_peer_response_misses;

void test_modem_boot(void);
void test_modem_receive(const uint8_t *data, uint16_t length, uint16_t short_id);
void test_modem_receive_harq(const uint8_t *data, uint16_t length, uint16_t short_id);
bool test_modem_receive_try(const uint8_t *data, uint16_t length, uint16_t short_id,
			    bool harq);
/* The Beacon Nonce of a plain-text cluster beacon that the stack sent in the last 3 seconds */
bool test_modem_beacon_nonce_get(uint32_t *nonce);
void test_modem_capture_start(void);
void test_modem_capture_stop(void);
int test_modem_tx_get(struct test_modem_tx *tx, k_timeout_t timeout);
void test_modem_rx_get(struct nrf_modem_dect_phy_rx_params *rx);
/* Records the distinct carriers of RX operations scheduled with handle. */
void test_modem_rx_watch_start(uint32_t handle);
int test_modem_rx_watch_stop(uint16_t *carriers, int max);
int test_modem_receive_frame(const struct test_modem_tx *frame, k_timeout_t timeout);
enum test_modem_peer_response {
	TEST_MODEM_PEER_ACCEPT,
	TEST_MODEM_PEER_REJECT,
	TEST_MODEM_PEER_SILENT,
};

void test_modem_peer_start(const struct test_modem_tx *beacon, uint32_t period_ms,
			   enum test_modem_peer_response response);
void test_modem_peer_response_set(enum test_modem_peer_response response);
void test_modem_peer_stop(void);

#endif /* TEST_MODEM_H_ */
