/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <nrf_modem_dect_phy.h>

#include "dect_common_settings.h"
#include "dect_phy_ctrl.h"
#include "dect_phy_mac_capability.h"
#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_security.h"

bool dect_phy_mac_capability_supports_dlc_service_1(
	const dect_phy_mac_rd_capability_ie_t *capability)
{
	/* TS 103 636-4 V2.2.1, Table 6.4.3.5-1: values 1, 3 and 4 include service 1. */
	return capability && (capability->dlc_service_type == 1 ||
			      capability->dlc_service_type == 3 ||
			      capability->dlc_service_type == 4);
}

uint8_t dect_phy_mac_capability_local_harq_limit(void)
{
	return IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE) &&
	       DECT_PHY_SETT_MDM_HARQ_RX_PROCESS_COUNT >= DECT_PHY_MAC_HARQ_PROCESS_COUNT &&
	       dect_phy_ctrl_modem_harq_soft_buf_size_get() >= 16000
		       ? DECT_PHY_MAC_HARQ_PROCESS_COUNT : 1;
}

uint8_t dect_phy_mac_capability_peer_harq_limit(const dect_phy_mac_rd_capability_ie_t *peer)
{
	/* TS 103 636-4 V2.2.1, Table 6.4.3.5-1: coded counts 1, 2, 4, 8;
	 * soft-buffer codes 0 through 8 are defined.
	 */
	return peer && peer->harq_process_count >= 1 && peer->harq_process_count <= 3 &&
	       peer->soft_buffer_size <= 8 ? DECT_PHY_MAC_HARQ_PROCESS_COUNT : 1;
}

int dect_phy_mac_capability_sdu_append(sys_dlist_t *sdus)
{
	dect_phy_mac_rd_capa_operating_mode_t mode;
	uint8_t max_mcs;

	switch (dect_common_settings_mac_device_type_get()) {
	case DECT_PHY_MAC_DEVICE_TYPE_PT:
		mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_ONLY;
		break;
	case DECT_PHY_MAC_DEVICE_TYPE_FT:
		mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_FT_ONLY;
		break;
	case DECT_PHY_MAC_DEVICE_TYPE_PT_FT:
		mode = DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_AND_FT;
		break;
	default:
		dect_mac_error("Cannot encode RD capability: invalid device type");
		return -EINVAL;
	}

	/* TS 103 636-4 V2.2.1, Table 6.4.3.5-1: Max MCS is the highest MCS for reception,
	 * coded values MCS0 to MCS11. Without the modem capability, the nRF91x1 value.
	 */
	int err = dect_phy_ctrl_modem_mcs_max_get(&max_mcs);

	if (err) {
		dect_mac_warn("Cannot read modem RX Max MCS (%d); using %u",
			      err, DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT);
		max_mcs = DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT;
	} else if (max_mcs > DECT_PHY_MAC_RD_CAPA_MAX_MCS_MAX) {
		dect_mac_warn("Invalid modem RX Max MCS %u; using %u",
			      max_mcs, DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT);
		max_mcs = DECT_PHY_MAC_RD_CAPA_MAX_MCS_DEFAULT;
	}

	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	if (!sdu) {
		dect_mac_error("Cannot allocate RD Capability IE");
		return -ENOMEM;
	}
	sdu->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE,
		.payload_length = DECT_PHY_MAC_RD_CAPABILITY_IE_LEN,
	};
	sdu->message_type = DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE;
	/* TS 103 636-4 V2.2.1, Table 6.4.3.5-1: service 1, without DLC ARQ.
	 * Retain Release 1 until the Release-2 procedures have been qualified.
	 * The nRF91x1 PHY profile is shared by requests and responses.
	 * Mesh: TS 103 636-4 V2.2.1, clause A.2.2, and TS 103 636-5 V2.1.1, clause B.1.3. The
	 * bit indicates support, independently of the runtime Mesh setting: the routed data
	 * path sends and receives Route Info IEs and DLC routing headers. A peer without Mesh
	 * support gets data without a routing header.
	 */
	sdu->message.rd_capability = (dect_phy_mac_rd_capability_ie_t){
		.release = 1,
		.paging = true,
		.operating_mode = mode,
		.mesh = true,
		.mac_security = dect_phy_mac_security_enabled() ? 1 : 0,
		.dlc_service_type = 1,
		.power_class = 1,
		.rx_gain = 3,
		.max_mcs = max_mcs,
		.soft_buffer_size = dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(
			dect_phy_ctrl_modem_harq_soft_buf_size_get()),
		.harq_process_count = LOG2(DECT_PHY_SETT_MDM_HARQ_RX_PROCESS_COUNT),
		.harq_feedback_delay = 2,
	};
	sys_dlist_append(sdus, &sdu->dnode);
	return 0;
}

int dect_phy_mac_association_control_sdu_append(
	sys_dlist_t *sdus, const dect_phy_mac_association_control_ie_t *control)
{
	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	if (!sdu) {
		dect_mac_error("Cannot allocate Association Control IE");
		return -ENOMEM;
	}
	sdu->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE,
		.ie_type = DECT_PHY_MAC_IE_TYPE_1BYTE_ASSOCIATION_CONTROL_IE,
		.payload_length = DECT_PHY_MAC_ASSOCIATION_CONTROL_IE_LEN,
	};
	sdu->message_type = DECT_PHY_MAC_MESSAGE_ASSOCIATION_CONTROL_IE;
	sdu->message.association_control = *control;
	sys_dlist_append(sdus, &sdu->dnode);
	return 0;
}

int dect_phy_mac_access_token_sdu_append(sys_dlist_t *sdus, uint32_t nonce)
{
	dect_phy_mac_sdu_t *sdu = dect_phy_mac_sdu_alloc(0);

	if (!sdu) {
		dect_mac_error("Cannot allocate Access Token IE");
		return -ENOMEM;
	}
	sdu->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE,
		.payload_length = DECT_PHY_MAC_ACCESS_TOKEN_LEN,
	};
	sdu->message_type = DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN;
	sdu->message.access_token.nonce = nonce;
	sys_dlist_append(sdus, &sdu->dnode);
	return 0;
}
