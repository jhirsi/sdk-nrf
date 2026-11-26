/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_SECURITY_H
#define DECT_PHY_MAC_SECURITY_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include "dect_phy_mac_sample_log.h"

struct dect_phy_commmon_op_pdc_rcv_params;

/* Link TX state right after a prepared PDU: it is still the next PDU while the state is equal */
struct dect_phy_mac_security_tx_stamp {
	uint32_t epoch;
	uint32_t hpc;
	uint16_t tx_sequence;
};

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO) && \
	defined(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)
#define DECT_PHY_MAC_SECURITY_AVAILABLE 1

bool dect_phy_mac_security_enabled(void);
void dect_phy_mac_security_configure(uint32_t id, bool enabled,
				    const uint8_t integrity_key[16], const uint8_t cipher_key[16]);
int dect_phy_mac_security_overhead(void);
int dect_phy_mac_security_tx(uint32_t receiver, uint8_t *start, uint8_t **end,
			     bool association_request, bool association_response);
uint32_t dect_phy_mac_security_epoch_get(uint32_t id);
bool dect_phy_mac_security_tx_draining(uint32_t id);
int dect_phy_mac_security_tx_epoch(uint32_t receiver, uint8_t *start, uint8_t **end,
				   bool association_request, bool association_response,
				   uint32_t *epoch);
/* Secures a unicast PDU ahead of its TX. Returns -EAGAIN instead of starting an HPC
 * resynchronization, so in-flight HARQ data is never flushed. Send the PDU only while
 * dect_phy_mac_security_tx_is_latest() holds for the stamp, otherwise secure a new one.
 */
int dect_phy_mac_security_tx_prepare(uint32_t receiver, uint8_t *start, uint8_t **end,
				     struct dect_phy_mac_security_tx_stamp *stamp);
bool dect_phy_mac_security_tx_is_latest(uint32_t receiver,
					const struct dect_phy_mac_security_tx_stamp *stamp);
int dect_phy_mac_security_rx(struct dect_phy_commmon_op_pdc_rcv_params *params);
void dect_phy_mac_security_peer_retire(uint32_t id);
void dect_phy_mac_security_beacons_reset(void);
void dect_phy_mac_security_status_print(dect_phy_mac_print_fn print, const void *context);
#else
static inline bool dect_phy_mac_security_enabled(void)
{
	return false;
}

static inline void dect_phy_mac_security_configure(
	uint32_t id, bool enabled, const uint8_t integrity_key[16], const uint8_t cipher_key[16])
{
	(void)id;
	(void)enabled;
	(void)integrity_key;
	(void)cipher_key;
}

static inline int dect_phy_mac_security_overhead(void)
{
	return 0;
}

static inline int dect_phy_mac_security_tx(uint32_t receiver, uint8_t *start, uint8_t **end,
					  bool association_request, bool association_response)
{
	(void)receiver;
	(void)start;
	(void)end;
	(void)association_request;
	(void)association_response;
	return 0;
}

static inline uint32_t dect_phy_mac_security_epoch_get(uint32_t id)
{
	(void)id;
	return 0;
}

static inline bool dect_phy_mac_security_tx_draining(uint32_t id)
{
	(void)id;
	return false;
}

static inline int dect_phy_mac_security_tx_epoch(
	uint32_t receiver, uint8_t *start, uint8_t **end, bool association_request,
	bool association_response, uint32_t *epoch)
{
	if (epoch) {
		*epoch = 0;
	}
	return dect_phy_mac_security_tx(receiver, start, end, association_request,
					 association_response);
}

static inline int dect_phy_mac_security_tx_prepare(
	uint32_t receiver, uint8_t *start, uint8_t **end,
	struct dect_phy_mac_security_tx_stamp *stamp)
{
	(void)receiver;
	(void)start;
	(void)end;
	(void)stamp;
	return -ENOTSUP;
}

static inline bool dect_phy_mac_security_tx_is_latest(
	uint32_t receiver, const struct dect_phy_mac_security_tx_stamp *stamp)
{
	(void)receiver;
	(void)stamp;
	return false;
}

static inline void dect_phy_mac_security_peer_retire(uint32_t id)
{
	(void)id;
}

static inline void dect_phy_mac_security_beacons_reset(void)
{
}

static inline void dect_phy_mac_security_status_print(dect_phy_mac_print_fn print,
						     const void *context)
{
	print(context, "MAC security:");
	print(context, "  Mode: none (cleartext; Mode 1 unavailable in this build)");
}
#endif

#endif
