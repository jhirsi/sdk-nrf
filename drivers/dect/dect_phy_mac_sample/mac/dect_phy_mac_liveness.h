/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_LIVENESS_H
#define DECT_PHY_MAC_LIVENESS_H

#include <stdbool.h>
#include <stdint.h>

/* Liveness of the association of a PT to its parent, from the responses of the parent to the
 * uplink transmissions of the PT:
 * - A response, an ACK or a NACK, shows that the parent hears the PT and still has the
 *   association. It restarts the KeepAlivePeriod timer and clears the failures.
 * - A transmission that gets no response is a failure. The association is released when the
 *   failures last for the release window, which is the DLC SDU lifetime times the number of
 *   discard-timer expiries, as in the dect_mdm driver (dect_settings_dlc).
 * All times are k_uptime_get_32() values in milliseconds.
 */

struct dect_phy_mac_liveness {
	/* Time of the last response, or of the start of the association */
	uint32_t last_response_ms;
	/* Time of the first failure since the last response */
	uint32_t failure_start_ms;
	bool failing;
};

/* DLC SDU lifetime in milliseconds for an enum dect_dlc_sdu_lifetime value, rounded up, or 0
 * for infinity and for values that are not defined.
 */
uint32_t dect_phy_mac_sdu_lifetime_ms(uint8_t code);

/* UL_PERIOD in milliseconds for the ULPeriod field value of the Association Control IE (ETSI
 * TS 103 636-4 V2.2.1, Table 6.4.3.18-1), or 0 for reserved values.
 */
uint32_t dect_phy_mac_ul_period_ms(uint8_t code);

/* Release window in milliseconds for the DLC settings, or 0 for never */
uint32_t dect_phy_mac_liveness_release_window_ms(uint8_t sdu_lifetime_code, uint8_t count);

void dect_phy_mac_liveness_start(struct dect_phy_mac_liveness *liveness, uint32_t now_ms);

/* The parent responded to an uplink transmission */
void dect_phy_mac_liveness_response(struct dect_phy_mac_liveness *liveness, uint32_t now_ms);

/* An uplink transmission got no response. Returns true if the association is to be released:
 * the failures have lasted for release_window_ms, and 0 never releases.
 */
bool dect_phy_mac_liveness_failure(struct dect_phy_mac_liveness *liveness, uint32_t now_ms,
				   uint32_t release_window_ms);

/* True if the failures have lasted for release_window_ms, without a new failure */
bool dect_phy_mac_liveness_release_due(const struct dect_phy_mac_liveness *liveness,
				       uint32_t now_ms, uint32_t release_window_ms);

/* Time in milliseconds without uplink after which an FT releases a child PT, or 0 when the
 * timer is disabled by setting_ms 0. The timeout is at least the ULPeriod of the PT plus the
 * allowance for retransmissions (ETSI TS 103 636-4 V2.2.1, clause 5.8.7), so that an idle PT
 * with a long negotiated period is not released.
 */
uint32_t dect_phy_mac_ft_inactivity_timeout_ms(uint32_t setting_ms, uint32_t ul_period_ms,
					       uint32_t allowance_ms);

/* Time until the KeepAlivePeriod timer expires: 0 if it has, UINT32_MAX if ul_period_ms is 0 */
uint32_t dect_phy_mac_liveness_keep_alive_wait_ms(const struct dect_phy_mac_liveness *liveness,
						  uint32_t now_ms, uint32_t ul_period_ms);

#endif /* DECT_PHY_MAC_LIVENESS_H */
