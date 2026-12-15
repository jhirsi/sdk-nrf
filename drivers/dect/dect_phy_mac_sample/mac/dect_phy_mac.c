/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <zephyr/sys/util.h>
#include <nrf_modem_dect_phy.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_sample_events.h"
#include "dect_phy_mac_mem.h"
#include "dect_app_time.h"
#include "dect_common.h"
#include "dect_phy_common.h"
#include "dect_common_utils.h"
#include "dect_common_pdu.h"
#include "dect_common_settings.h"
#include "dect_phy_ctrl.h"

#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac_nbr.h"
#include "dect_phy_mac_nbr_bg_scan.h"
#include "dect_phy_mac_cluster_beacon.h"
#include "dect_phy_mac_client.h"
#include "dect_phy_mac_ctrl.h"
#include "dect_phy_mac_ft_assoc.h"
#include "dect_phy_mac_harq.h"
#include "dect_phy_mac_route.h"
#include "dect_phy_mac_ssr.h"
#include "dect_phy_mac_mesh.h"
#include "dect_phy_mac_rd_id.h"
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
#include "../dect_phy_mac_sample.h"
#endif
#include "dect_phy_mac_dlc_rx.h"
#include "dect_phy_mac.h"
#include "dect_phy_mac_link.h"
#include "dect_phy_mac_nwb.h"
#include "dect_phy_mac_security.h"
#include "dect_phy_mac_sa.h"

/**************************************************************************************************/

void dect_phy_mac_route_sdu_received(const struct dect_phy_mac_route_header *header,
				    const uint8_t *data, uint16_t length)
{
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
	dect_phy_mac_sample_recv(header->source, header->destination, data, length);
#else
	char hex[65];
	uint16_t count = MIN(length, 32);

	bin2hex(data, count, hex, sizeof(hex));
	dect_mac_print("Routed SDU from %u to %u: routing type %u, %u bytes",
		   header->source, header->destination, header->routing_type, length);
	if (header->hop_count_present) {
		dect_mac_print("  Hops %u/%u", header->hops, header->limit);
	}
	if (header->routing_type == DECT_PHY_MAC_ROUTE_RD_TO_RD) {
		dect_mac_print("  Seq %u", header->sequence);
	}
	dect_mac_print("  Upper-layer payload (hex%s): %s", count < length ? ", truncated" : "",
		       hex);
#endif
}

static bool dect_phy_mac_broadcast_ind_is_own_paging(const dect_phy_mac_broadcast_ind_ie_t *ie)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();

	if (ie->indication_type != DECT_PHY_MAC_BROADCAST_IND_TYPE_PAGING) {
		return false;
	}
	if (ie->long_id) {
		return ie->rd_id == current_settings->common.transmitter_id;
	}
	return ie->rd_id == current_settings->common.short_rd_id;
}

#define DECT_PHY_MAC_DATA_HEX_PRINT_MAX_LEN 32

/* Text data, e.g. from dect_shell or the L2 shell, may end with NUL characters */
static bool dect_phy_mac_data_is_printable(const unsigned char *data, uint16_t len)
{
	while (len > 0 && data[len - 1] == '\0') {
		len--;
	}
	for (uint16_t i = 0; i < len; i++) {
		if (!isprint(data[i]) && data[i] != '\n' && data[i] != '\r') {
			return false;
		}
	}
	return true;
}

static void dect_phy_mac_data_print(const uint8_t *data, uint16_t length)
{
	unsigned char ascii_data[DECT_DATA_MAX_LEN];
	uint16_t print_len = MIN(length, sizeof(ascii_data) - 1);

	memcpy(ascii_data, data, print_len);
	ascii_data[print_len] = '\0';
	if (dect_phy_mac_data_is_printable(ascii_data, print_len)) {
		dect_mac_print("        Received data, len %d, payload as ascii string print%s:\n"
			   "          %s", length, print_len < length ? " (truncated)" : "",
			   ascii_data);
	} else {
		char hex_data[3 * DECT_PHY_MAC_DATA_HEX_PRINT_MAX_LEN + 1];
		uint16_t hex_len = MIN(print_len, DECT_PHY_MAC_DATA_HEX_PRINT_MAX_LEN);
		size_t off = 0;

		for (uint16_t i = 0; i < hex_len; i++) {
			off += snprintk(hex_data + off, sizeof(hex_data) - off, "%02x ",
					ascii_data[i]);
		}
		dect_mac_print("        Received data, len %d, payload as hex print%s:\n"
			   "          %s", length, hex_len < length ? " (truncated)" : "",
			   hex_data);
	}
}

static void dect_phy_mac_message_print(dect_phy_mac_message_type_t message_type,
				       dect_phy_mac_message_t *message)
{
	switch (message_type) {
	case DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING:
		dect_mac_print("Source Routing: RD %u, hops %u/%u, validity %u",
			       message->source_routing.id, message->source_routing.hop_count,
			       message->source_routing.hop_limit, message->source_routing.validity);
		break;
	case DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN:
		dect_mac_print("      Access Token: nonce 0x%08x", message->access_token.nonce);
		break;
	case DECT_PHY_MAC_MESSAGE_ROUTE_INFO:
		dect_mac_print("      Route Info: sink %u, cost %u, application sequence %u",
			   message->route_info.sink, message->route_info.cost,
			   message->route_info.application_sequence);
		break;
	case DECT_PHY_MAC_MESSAGE_NETWORK_BEACON:
		dect_mac_print("      Network Beacon: next cluster channel %u, time to next %u us",
			   message->network_beacon.next_channel,
			   message->network_beacon.time_to_next);
		break;
	case DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU: {
		dect_mac_print("        DLC IE type: %s (0x%02x)",
			   dect_phy_mac_dlc_pdu_ie_type_string_get(message->data_sdu.dlc_ie_type),
			   message->data_sdu.dlc_ie_type);
		if (message->data_sdu.dlc_ie_type ==
		    DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING ||
		    message->data_sdu.dlc_ie_type ==
		    DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING ||
		    message->data_sdu.dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION) {
			uint8_t seg_info = message->data_sdu.seg_info;

			dect_mac_print("        DLC SN %d, segmentation: %s",
				       message->data_sdu.seq_nbr,
				       dect_phy_mac_dlc_seg_info_string_get(seg_info));
			if (seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT ||
			    seg_info == DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT) {
				dect_mac_print("        Segmentation offset: %d",
					   message->data_sdu.seg_offset);
			}
			break;
		} else if (message->data_sdu.dlc_ie_type !=
			   DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING) {
			dect_mac_print(
				"        Unsupported DLC IE type, len %d, payload not printed",
				message->data_sdu.data_length);
			break;
		}
		dect_phy_mac_data_print(message->data_sdu.data, message->data_sdu.data_length);
		break;
	}

	case DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ: {
		dect_mac_print("      Received Association Request message:");
		dect_mac_print("        Setup cause:      %s (0x%02x)",
			   dect_phy_mac_pdu_association_req_setup_cause_string_get(
				   message->association_req.setup_cause),
			   message->association_req.setup_cause);
		dect_mac_print("        Flow count:       %d", message->association_req.flow_count);
		dect_mac_print("        Flow id[0]:       %d (0x%02x)",
			   message->association_req.flow_id, message->association_req.flow_id);
		if (message->association_req.pwr_const_bit) {
			dect_mac_print("        Power const:      has power constraints.");
		} else {
			dect_mac_print("        Power const:      no power constraints.");
		}
		if (message->association_req.ft_mode_bit) {
			dect_mac_print(
				"        FT mode:          The RD operates also in FT mode.");
			dect_mac_print("          Network Beacon period: %d ms",
				   dect_phy_mac_pdu_nw_beacon_period_in_ms(
					   message->association_req.nw_beacon_period));
			dect_mac_print("          Cluster Beacon period: %d ms",
				   dect_phy_mac_pdu_cluster_beacon_period_in_ms(
					   message->association_req.cluster_beacon_period));
			dect_mac_print("          Next cluster channel:  %d",
				   message->association_req.next_cluster_channel);
			dect_mac_print("          Time to next next:     %d microseconds",
				   message->association_req.time_to_next);
		} else {
			dect_mac_print(
				"        FT mode:          The RD operates only in PT Mode.");
		}
		if (message->association_req.current_cluster_channel_bit) {
			dect_mac_print("        Current cluster channel: %d",
				   message->association_req.current_cluster_channel);
		}
		dect_mac_print("        HARQ Process TX:  %d (0x%02x)",
			   message->association_req.harq_tx_process_count,
			   message->association_req.harq_tx_process_count);
		dect_mac_print("        MAX HARQ RE-TX:   %d (0x%02x)",
			   message->association_req.max_harq_tx_retransmission_delay,
			   message->association_req.max_harq_tx_retransmission_delay);

		dect_mac_print("        HARQ Process RX:  %d (0x%02x)",
			   message->association_req.harq_rx_process_count,
			   message->association_req.harq_rx_process_count);
		dect_mac_print("        MAX HARQ RE-RX:   %d (0x%02x)",
			   message->association_req.max_harq_rx_retransmission_delay,
			   message->association_req.max_harq_rx_retransmission_delay);
		break;
	}
	case DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP: {
		dect_mac_print("      Received Association Response message:");
		if (message->association_resp.ack_bit) {
			dect_mac_print("        Acknowledgment:  ACK");
			if (message->association_resp.flow_count == 7) {
				/* 0b111 */
				dect_mac_print(
					"        Flow count: 0b111: "
					"All flows accepted as configured in association request.");
			} else {
				dect_mac_print("        Flow count: %d",
					   message->association_resp.flow_count);
			}
		} else {
			dect_mac_print("        Acknowledgment:  NACK");
			dect_mac_print("        NACK cause:       %d",
				   message->association_resp.reject_cause);
		}
		if (message->association_resp.harq_conf_bit) {
			dect_mac_print("        HARQ Process TX:  %d (0x%02x)",
				   message->association_resp.harq_tx_process_count,
				   message->association_resp.harq_tx_process_count);
			dect_mac_print("        MAX HARQ RE-TX:   %d (0x%02x)",
				   message->association_resp.max_harq_tx_retransmission_delay,
				   message->association_resp.max_harq_tx_retransmission_delay);

			dect_mac_print("        HARQ Process RX:  %d (0x%02x)",
				   message->association_resp.harq_rx_process_count,
				   message->association_resp.harq_rx_process_count);
			dect_mac_print("        MAX HARQ RE-RX:   %d (0x%02x)",
				   message->association_resp.max_harq_rx_retransmission_delay,
				   message->association_resp.max_harq_rx_retransmission_delay);
		}
		break;
	}
	case DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL: {
		dect_mac_print("      Received Association Release message:");
		dect_mac_print("        Release Cause:  %s (value: %d)",
			   dect_phy_mac_pdu_association_rel_cause_string_get(
				   message->association_rel.rel_cause),
			   message->association_rel.rel_cause);
		break;
	}
	case DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON: {
		int beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
			message->cluster_beacon.cluster_beacon_period);
		uint64_t beacon_interval_mdm_ticks = MS_TO_MODEM_TICKS(beacon_interval_ms);

		dect_mac_print("      Received cluster beacon:");
		dect_mac_print("        System frame number:  %d",
			   message->cluster_beacon.system_frame_number);
		if (message->cluster_beacon.tx_pwr_bit) {
			dect_mac_print("        Max TX power:         %d dBm",
				   dect_common_utils_phy_tx_power_to_dbm(
					   message->cluster_beacon.max_phy_tx_power));
		} else {
			dect_mac_print("        Max PHY TX power:     not included in the beacon");
		}

		if (message->cluster_beacon.pwr_const_bit) {
			dect_mac_print(
				"        Power const:          The RD operating in FT mode has "
				"power constraints.");
		} else {
			dect_mac_print(
				"        Power const:          The RD operating in FT mode does "
				"not have power constraints.");
		}
		if (message->cluster_beacon.frame_offset_bit) {
			dect_mac_print("        Frame offset:         %d subslots",
				   message->cluster_beacon.frame_offset);
		} else {
			dect_mac_print("        Frame offset:         not included in the beacon");
		}
		if (message->cluster_beacon.next_channel_bit) {
			dect_mac_print("        Next cluster channel: %d (different than current "
				   "cluster channel)",
				   message->cluster_beacon.next_cluster_channel);
		} else {
			dect_mac_print("        Next cluster channel: current cluster channel.");
		}
		if (message->cluster_beacon.time_to_next_next) {
			dect_mac_print("        Time to next next:    %d microseconds",
				   message->cluster_beacon.time_to_next);
		} else {
			dect_mac_print("        Time to next next:    not included in the beacon.\n"
				   "                              The next cluster beacon is\n"
				   "                              transmitted based on Cluster "
				   "beacon period.");
		}
		dect_mac_print("        Network Beacon period %d ms",
			   dect_phy_mac_pdu_nw_beacon_period_in_ms(
				   message->cluster_beacon.nw_beacon_period));
		dect_mac_print("        Cluster Beacon period %d ms (%lld mdm ticks)",
			   beacon_interval_ms, beacon_interval_mdm_ticks);
		dect_mac_print("        Count to trigger:     %d (coded value)",
			   message->cluster_beacon.count_to_trigger);
		dect_mac_print("        Relative quality:     %d (coded value)",
			   message->cluster_beacon.relative_quality);
		dect_mac_print("        Min quality:          %d (coded value)",
			   message->cluster_beacon.min_quality);
		break;
	}
	case DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE: {
		char tmp_str[128] = {0};

		dect_mac_print("      Received RACH IE data:");
		dect_mac_print(
			"        Repeat:               %s",
			dect_phy_mac_pdu_cluster_beacon_repeat_string_get(message->rach_ie.repeat));
		if (message->rach_ie.repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE) {
			dect_mac_print("          Repetition:         %d",
				       message->rach_ie.repetition);
			dect_mac_print("          Validity:           %d",
				       message->rach_ie.validity);
		}
		if (message->rach_ie.sfn_included) {
			dect_mac_print(
				"        System frame number:   %d - resource allocation valid "
				"from this SFN onwards",
				message->rach_ie.system_frame_number);
		} else {
			dect_mac_print("        System frame number:  Not included - resource "
				   "allocation immediately valid",
				   message->rach_ie.system_frame_number);
		}
		if (message->rach_ie.channel_included) {
			dect_mac_print("        RA Channel:           %d - resource allocation is "
				   "valid in indicated channel",
				   message->rach_ie.channel1);
		} else {
			dect_mac_print("        RA Channel:           Not included - resource "
				   "allocation is valid for current channel");
		}
		if (message->rach_ie.channel2_included) {
			dect_mac_print("        RA Response Channel:  %d - response is sent in "
				   "indicated channel",
				   message->rach_ie.channel2);
		} else {
			dect_mac_print(
				"        RA Response Channel:  Not included - response is sent "
				"in same channel as this IE");
		}
		dect_mac_print("        Start subslot:        %d", message->rach_ie.start_subslot);
		dect_mac_print("        Length type:          %s",
			   dect_common_utils_packet_length_type_to_string(
				   message->rach_ie.length_type, tmp_str));
		dect_mac_print("        Length:               %d", message->rach_ie.length);

		dect_mac_print("        Max RACH length type: %s",
			   dect_common_utils_packet_length_type_to_string(
				   message->rach_ie.max_rach_length_type, tmp_str));
		dect_mac_print("        Max RACH length:      %d",
			       message->rach_ie.max_rach_length);
		dect_mac_print("        CW min sig:           %d", message->rach_ie.cw_min_sig);
		dect_mac_print(
			"        DECT delay:           %s",
			(!message->rach_ie.dect_delay)
				? "resp win starts 3 subslots after the last subslot of the RA TX"
				: "resp win starts 0.5 frames after the start of the RA TX");
		dect_mac_print("        Response win:         %d subslots",
			   (message->rach_ie.response_win + 1));
		dect_mac_print("        CW max sig:           %d", message->rach_ie.cw_max_sig);
		break;
	}
	case DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE: {
		dect_mac_print("      Received Broadcast Indication IE:");
		dect_mac_print("        Indication type:      %s",
			   (message->broadcast_ind.indication_type ==
			    DECT_PHY_MAC_BROADCAST_IND_TYPE_PAGING)
				   ? "paging"
				   : "random access response");
		dect_mac_print("        %s RD ID:        %u (0x%08x)",
			   message->broadcast_ind.long_id ? "Long " : "Short",
			   message->broadcast_ind.rd_id, message->broadcast_ind.rd_id);
		break;
	}
	case DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE: {
		dect_mac_print("      Received Keep Alive IE");
		break;
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	case DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE: {
		const dect_phy_mac_resource_alloc_ie_t *ra = &message->resource_alloc;

		dect_mac_print("      Received Resource Allocation IE:");
		if (ra->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE) {
			dect_mac_print("        Release of all scheduled resources");
			break;
		}
		if (ra->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL ||
		    ra->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL) {
			dect_mac_print("        DL: start subslot %u, length %u %s",
				       ra->dl.start_subslot, ra->dl.length,
				       ra->dl.length_in_slots ? "slots" : "subslots");
		}
		if (ra->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL ||
		    ra->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL) {
			dect_mac_print("        UL: start subslot %u, length %u %s",
				       ra->ul.start_subslot, ra->ul.length,
				       ra->ul.length_in_slots ? "slots" : "subslots");
		}
		dect_mac_print("        Repeat %d, repetition %u, validity %u, SFN %s %u%s",
			       ra->repeat, ra->repetition, ra->validity,
			       ra->sfn_present ? "from" : "now", ra->sfn_value,
			       ra->add ? ", addition to the existing" : "");
		break;
	}
#endif
	case DECT_PHY_MAC_MESSAGE_PADDING: {
		dect_mac_print("      Received padding data, len %d, payload is not printed",
			   message->common_msg.data_length);
		break;
	}
	default:
		break;
	}
}

static void dect_phy_mac_type_header_print(dect_phy_mac_type_header_t *type_header)
{
	char tmp_str[128] = {0};

	dect_mac_print(" DECT NR+ MAC PDU:");
	dect_mac_print("  MAC header:");
	dect_mac_print("    Version: %d", type_header->version);
	dect_mac_print("    Security: %s",
		   dect_phy_mac_pdu_security_to_string(type_header->security, tmp_str));
	dect_mac_print("    Type: %s",
		   dect_phy_mac_pdu_header_type_to_string(type_header->type, tmp_str));
}

static void dect_phy_mac_common_header_print(dect_phy_mac_type_header_t *type_header,
					     dect_phy_mac_common_header_t *common_header)
{
	if (type_header->type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		dect_mac_print("      Network ID (24bit MSB):  %u (0x%06x)", common_header->nw_id,
			   common_header->nw_id);
		dect_mac_print("      Transmitter ID:          %u (0x%08x)",
			   common_header->transmitter_id, common_header->transmitter_id);
	} else {
		dect_mac_print("      Reset: %s", (common_header->reset > 0) ? "yes" : "no");
		dect_mac_print("      Seq Nbr: %u", common_header->seq_nbr);

		if (type_header->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
			dect_mac_print("      Receiver: %u (0x%08x)", common_header->receiver_id,
				   common_header->receiver_id);
			dect_mac_print("      Transmitter: %u (0x%08x)",
				       common_header->transmitter_id,
				       common_header->transmitter_id);
		} else if (type_header->type == DECT_PHY_MAC_HEADER_TYPE_BROADCAST) {
			dect_mac_print("      Transmitter: %u (0x%08x)",
				       common_header->transmitter_id,
				       common_header->transmitter_id);
		}
	}
}

static void dect_phy_mac_mux_header_print(dect_phy_mac_mux_header_t *mux_header)
{
	char tmp_str[128] = {0};

	dect_mac_print("    MAC MUX header:");
	dect_mac_print("      IE type: %s", dect_phy_mac_pdu_ie_type_to_string(
						mux_header->mac_ext, mux_header->payload_length,
						mux_header->ie_type, tmp_str));
	dect_mac_print("      Payload length: %u", mux_header->payload_length);
	if (mux_header->ie_type == DECT_PHY_MAC_IE_TYPE_EXTENSION) {
		dect_mac_print("      IE extension: 0x%02x", mux_header->ie_ext);
	}
}

static void dect_phy_mac_sdu_print(dect_phy_mac_sdu_t *sdu_list_item, int sdu_nbr)
{
	dect_mac_print("  SDU %u:", sdu_nbr);
	dect_phy_mac_mux_header_print(&sdu_list_item->mux_header);
	if (sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_ESCAPE ||
	    sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_TYPE_NONE) {
		/* Not decoded, e.g. proprietary content in the escape IE */
		dect_mac_print("      IE not decoded: IE type %u (0x%02x)%s, len %d, "
			   "payload is not printed",
			   sdu_list_item->mux_header.ie_type, sdu_list_item->mux_header.ie_type,
			   (sdu_list_item->mux_header.mac_ext == DECT_PHY_MAC_EXT_SHORT_IE)
				   ? " (short IE)"
				   : "",
			   sdu_list_item->message.common_msg.data_length);
		return;
	}
	dect_phy_mac_message_print(sdu_list_item->message_type, &sdu_list_item->message);
}

static bool dect_phy_mac_sdu_list_is_routine(sys_dlist_t *sdu_list, bool allow_keep_alive)
{
	dect_phy_mac_sdu_t *sdu_list_item;

	SYS_DLIST_FOR_EACH_CONTAINER(sdu_list, sdu_list_item, dnode) {
		if (sdu_list_item->message_type != DECT_PHY_MAC_MESSAGE_PADDING &&
		    sdu_list_item->message_type != DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE &&
		    !(allow_keep_alive &&
		      sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE)) {
			return false;
		}
	}
	return !sys_dlist_is_empty(sdu_list);
}

static bool dect_phy_mac_association_rel_is_from_own_pt(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_type_header_t *type_header, dect_phy_mac_common_header_t *common_header);

/* An Association Release from our FT, when we are a PT, or from a PT associated with our
 * cluster beacon
 */
static void dect_phy_mac_association_rel_handle(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_type_header_t *type_header, dect_phy_mac_common_header_t *common_header,
	dect_phy_mac_association_rel_t *association_rel)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint16_t short_rd_id = rcv_params->last_received_pcc_transmitter_short_rd_id;

	if (dect_phy_mac_client_associated_by_target_short_rd_id(short_rd_id)) {
		if (type_header->type == DECT_PHY_MAC_HEADER_TYPE_PDU ||
		    (type_header->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST &&
		     common_header->receiver_id == current_settings->common.transmitter_id)) {
			dect_phy_mac_client_association_rel_handle(short_rd_id, association_rel);
		}
	} else if (dect_phy_mac_cluster_beacon_is_running() &&
		   dect_phy_mac_association_rel_is_from_own_pt(rcv_params, type_header,
							       common_header)) {
		dect_phy_mac_ft_assoc_pt_remove_reason(common_header->transmitter_id,
						      association_rel->rel_cause, true);
		dect_mac_print("Association released by PT %u: cause %s",
			   common_header->transmitter_id,
			   dect_phy_mac_pdu_association_rel_cause_string_get(
				   association_rel->rel_cause));
	}
}

/* RX metrics for the link adaptation. Data MAC PDUs carry no long RD IDs, so their sender is
 * found from the PCC short RD ID among the associated peers. That takes the client mutex, so
 * from the modem event context only for PDUs with a MAC common header with long RD IDs.
 */
static void dect_phy_mac_link_rx_handle(
	const struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	const dect_phy_mac_type_header_t *type_header,
	const dect_phy_mac_common_header_t *common_header)
{
	uint16_t short_id = rcv_params->last_received_pcc_transmitter_short_rd_id;
	uint32_t sender = common_header->transmitter_id;

	if (type_header->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST &&
	    common_header->receiver_id != dect_common_settings_ref_get()->common.transmitter_id) {
		return;
	}
	if (type_header->type == DECT_PHY_MAC_HEADER_TYPE_PDU &&
	    dect_phy_mac_ft_assoc_long_rd_id_get(short_id, &sender)) {
		uint32_t ids[DECT_PHY_MAC_MAX_PARENTS];
		int count = dect_phy_mac_client_parent_ids_get(ids);

		sender = 0;
		for (int i = 0; i < count; i++) {
			if (dect_phy_mac_client_parent_matches(ids[i], short_id)) {
				sender = ids[i];
				break;
			}
		}
	}
	if (sender == 0) {
		return;
	}
	/* An uplink transmission from a child restarts its inactivity time (clause 5.8.7) */
	dect_phy_mac_ft_assoc_pt_heard(sender);
	dect_phy_mac_link_rx(sender, rcv_params->rx_pwr_dbm, rcv_params->rx_status.rssi_2,
			     rcv_params->rx_status.snr);
}

static bool association_capability_get(sys_dlist_t *sdus,
				      const dect_phy_mac_rd_capability_ie_t **capability)
{
	dect_phy_mac_sdu_t *sdu;
	bool association = false;
	unsigned int capabilities = 0;

	*capability = NULL;
	SYS_DLIST_FOR_EACH_CONTAINER(sdus, sdu, dnode) {
		association |= sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ ||
			       sdu->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP;
		capabilities += sdu->message_type == DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE;
		if (sdu->message_type == DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE) {
			*capability = &sdu->message.rd_capability;
		}
	}
	/* TS 103 636-4 V2.2.1, clause 6.4.3.5: both association messages contain this IE. */
	if (association && capabilities != 1) {
		dect_mac_warn("Discard association PDU: expected one RD Capability IE, got %u",
			      capabilities);
		return false;
	}
	/* The optional Association Control IE (clause 6.4.3.18) accompanies the message */
	SYS_DLIST_FOR_EACH_CONTAINER(sdus, sdu, dnode) {
		if (sdu->message_type != DECT_PHY_MAC_MESSAGE_ASSOCIATION_CONTROL_IE) {
			continue;
		}
		dect_phy_mac_sdu_t *msg;

		SYS_DLIST_FOR_EACH_CONTAINER(sdus, msg, dnode) {
			if (msg->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ) {
				msg->message.association_req.control_present = true;
				msg->message.association_req.control =
					sdu->message.association_control;
			} else if (msg->message_type ==
				   DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP) {
				msg->message.association_resp.control_present = true;
				msg->message.association_resp.control =
					sdu->message.association_control;
			}
		}
	}
	/* The Access Token IE (clause 6.4.3.19) carries the Beacon Nonce in a request and the
	 * Association Nonce in a response.
	 */
	SYS_DLIST_FOR_EACH_CONTAINER(sdus, sdu, dnode) {
		if (sdu->message_type != DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN) {
			continue;
		}
		dect_phy_mac_sdu_t *msg;

		SYS_DLIST_FOR_EACH_CONTAINER(sdus, msg, dnode) {
			if (msg->message_type == DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ) {
				msg->message.association_req.token_present = true;
				msg->message.association_req.token_nonce =
					sdu->message.access_token.nonce;
			} else if (msg->message_type ==
				   DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP) {
				msg->message.association_resp.token_present = true;
				msg->message.association_resp.token_nonce =
					sdu->message.access_token.nonce;
			}
		}
	}
	return true;
}

static void beacon_report(const struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
			  const dect_phy_mac_common_header_t *common_header,
			  const dect_phy_mac_network_beacon_t *nw_beacon,
			  const dect_phy_mac_route_info_t *route_info)
{
	struct dect_phy_mac_sample_beacon beacon = {
		.network_beacon = nw_beacon != NULL,
		.channel = rcv_params->rx_channel,
		.short_rd_id = rcv_params->last_received_pcc_transmitter_short_rd_id,
		.long_rd_id = common_header->transmitter_id,
		.network_id = (common_header->nw_id << 8) |
			      rcv_params->last_received_pcc_short_nw_id,
		.mcs = rcv_params->rx_mcs,
		.transmit_power = dect_common_utils_dbm_to_phy_tx_power(rcv_params->rx_pwr_dbm),
		.rssi_2 = rcv_params->rx_status.rssi_2,
		.snr = rcv_params->rx_status.snr,
		.has_route_info = route_info != NULL,
	};

	if (route_info) {
		beacon.route_cost = route_info->cost;
		beacon.route_sequence = route_info->application_sequence;
		beacon.route_sink = route_info->sink;
	}
	if (nw_beacon) {
		beacon.current_channel =
			nw_beacon->current_channel_present ? nw_beacon->current_channel : 0;
		beacon.next_channel = nw_beacon->next_channel;
		beacon.channel_count = MIN(nw_beacon->channel_count,
					   ARRAY_SIZE(beacon.channels));
		for (int i = 0; i < beacon.channel_count; i++) {
			beacon.channels[i] = nw_beacon->channels[i];
		}
	}
	dect_phy_mac_sample_beacon_received(&beacon);
}

bool dect_phy_mac_handle(struct dect_phy_commmon_op_pdc_rcv_params *rcv_params)
{
	/* A PDC from another RD with the local Long RD ID is dropped before it updates the
	 * security, neighbor or mesh state of that Long RD ID.
	 */
	if (dect_phy_mac_rd_id_rx_check(rcv_params)) {
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ)) {
			(void)dect_phy_mac_harq_rx_pdc_handle_authenticated(rcv_params->time, -1,
									    false);
		}
		return true;
	}
#if defined(DECT_PHY_MAC_SECURITY_AVAILABLE)
	int security_result = dect_phy_mac_security_rx(rcv_params);

	if (security_result < 0) {
		dect_phy_mac_harq_rx_pdc_handle_authenticated(rcv_params->time, -1, false);
		dect_mac_warn("MAC security rejected PDC from short RD ID %u: %d",
			      rcv_params->last_received_pcc_transmitter_short_rd_id,
			      security_result);
		return true;
	}
#else
	int security_result = 0;
#endif
	dect_phy_mac_type_header_t type_header;
	bool handled = false;
	uint8_t *data_ptr = rcv_params->data;
	uint32_t data_len = rcv_params->data_length;
	bool print = false;

	handled = dect_phy_mac_pdu_type_header_decode(data_ptr, data_len, &type_header);
	if (!handled) {
		return false;
	}
	if (!dect_phy_mac_security_enabled() &&
	    type_header.security != DECT_PHY_MAC_SECURITY_NOT_USED) {
		dect_mac_warn("Secured PDC rejected while Mode 1 is disabled");
		return true;
	}
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	if (dect_phy_mac_sa_burst_enabled() &&
	    type_header.type != DECT_PHY_MAC_HEADER_TYPE_BEACON &&
	    !dect_phy_mac_cluster_beacon_is_running()) {
		dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_PT_DL_RX_PDUS, 1);
		dect_phy_mac_sa_burst_stat_add(DECT_PHY_MAC_SA_STAT_PT_DL_RX_BYTES, data_len);
	}
#endif

	/* Print only if:
	 * - beacon tx ongoing and we have announced RA resources.
	 * - client is associating/associated with the target device and
	 *   the received message is not a beacon from target
	 * - beacon scan / rx cmd is ongoing
	 */
	if (dect_phy_mac_cluster_beacon_is_running()) {
		print = true;
	}

	if (dect_phy_mac_client_associated_by_target_short_rd_id(
		rcv_params->last_received_pcc_transmitter_short_rd_id)) {
		print = true;
		if (type_header.type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
			print = false;
		}
	}

	if (dect_phy_ctrl_rx_is_ongoing()) {
		print = true;
	}

	const uint8_t *p_ptr = data_ptr + 1;
	struct nrf_modem_dect_phy_pdc_event *p_rx_status = &(rcv_params->rx_status);
	dect_phy_mac_common_header_t common_header = {0};
	int16_t rssi_level = p_rx_status->rssi_2 / 2;
	double snr = (double)p_rx_status->snr / 4.0;

	/* Then continue on: ch. 6.3.3, MAC Common header */
	handled = dect_phy_mac_pdu_common_header_decode(p_ptr, data_len - 1, &type_header,
							&common_header);
	if (handled) {
		dect_phy_mac_link_rx_handle(rcv_params, &type_header, &common_header);
		dect_phy_mac_mesh_parent_heard(
			rcv_params->last_received_pcc_transmitter_short_rd_id);
	}
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) &&
	    dect_phy_mac_harq_rx_pdc_handle_authenticated(
		    rcv_params->time, handled ? common_header.seq_nbr : -1,
		    security_result == 1)) {
		dect_mac_print("HARQ retransmission of already received data from short RD ID %u "
			   "discarded (stf start time %llu, seq nbr %u)",
			   rcv_params->last_received_pcc_transmitter_short_rd_id, rcv_params->time,
			   common_header.seq_nbr);
		return true;
	}
	if (security_result == 1) {
		if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
			dect_mac_print("Authenticated duplicate from short RD ID %u: "
				       "thread delivery skipped",
				       rcv_params->last_received_pcc_transmitter_short_rd_id);
		}
		return true;
	}
	if (!handled) {
		/* In failure, we want to print what we got */
		dect_mac_print("PDC received (stf start time %llu, handle %d): snr %.2f dB, "
			"RSSI-2 %d dBm, len %d",
			rcv_params->time, p_rx_status->handle,
			snr, rssi_level,
			rcv_params->data_length);
		if (print) {
			dect_phy_mac_type_header_print(&type_header);
		}
		dect_mac_error("Failed to decode MAC Common header");
		return false;
	}

	sys_dlist_t sdu_list;
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type_header.type);
	uint8_t *payload_ptr = rcv_params->data + header_len;
	dect_phy_mac_sdu_t *sdu_list_item;
	const dect_phy_mac_rd_capability_ie_t *capability = NULL;

	sys_dlist_init(&sdu_list);
	handled = dect_phy_mac_pdu_sdus_decode(payload_ptr, rcv_params->data_length - header_len,
					       &sdu_list);
	if (handled) {
		handled = association_capability_get(&sdu_list, &capability);
	}
	if (handled && !IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS) &&
	    !dect_phy_ctrl_rx_is_ongoing()) {
		print = false;
	}
	if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_HARQ) && handled &&
	    dect_phy_mac_sdu_list_is_routine(&sdu_list, false)) {
		/* A HARQ response without data: the HARQ feedback has been printed */
		print = false;
	}
	if (print && !handled) {
		dect_mac_print("PDC received (stf start time %llu, handle %d): snr %.2f dB, "
			"RSSI-2 %d dBm, len %d",
			rcv_params->time, p_rx_status->handle,
			snr, rssi_level, rcv_params->data_length);

		dect_phy_mac_type_header_print(&type_header);
		dect_phy_mac_common_header_print(&type_header, &common_header);
	}
	if (!handled) {
		dect_mac_error("Failed to decode MAC SDUs");
	} else {
		dect_phy_mac_cluster_beacon_t *beacon_msg = NULL;
		dect_phy_mac_network_beacon_t *nw_beacon = NULL;
		dect_phy_mac_random_access_resource_ie_t *ra_ie = NULL;
		dect_phy_mac_route_info_t *route_info = NULL;
		dect_phy_mac_source_routing_t *source_routing = NULL;
		dect_phy_mac_association_resp_t *association_resp = NULL;
		dect_phy_mac_association_rel_t *association_rel = NULL;
		const dect_phy_mac_access_token_t *beacon_token = NULL;
		bool paged = false;
		uint32_t sdu_count = 0;

		SYS_DLIST_FOR_EACH_CONTAINER(&sdu_list, sdu_list_item, dnode) {
			if (sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU &&
			    (sdu_list_item->message.data_sdu.dlc_ie_type ==
				     DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING ||
			     sdu_list_item->message.data_sdu.dlc_ie_type ==
				     DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING ||
			     sdu_list_item->message.data_sdu.dlc_ie_type ==
				     DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION)) {
				struct dect_phy_mac_dlc_rx_result *result = NULL;
				uint16_t short_id =
					rcv_params->last_received_pcc_transmitter_short_rd_id;
				int ret = dect_phy_mac_dlc_rx_receive_alloc(
					&type_header, &common_header, short_id,
					rcv_params->last_received_pcc_short_nw_id,
					sdu_list_item->mux_header.ie_type,
					&sdu_list_item->message.data_sdu, &result);

				if (ret != 1) {
					if (ret == -ENOMEM) {
						dect_mac_error("DLC RX result allocation failed");
					}
					continue;
				}
				if (result->extension) {
					ret = dect_phy_mac_ssr_rx(result->peer, short_id,
								result->data, result->length);
					if (ret) {
						dect_mac_error("DLC extension from %u rejected: %d",
							       short_id, ret);
					}
				} else if (result->routed) {
					ret = dect_phy_mac_route_pdu_rx(
						&type_header, &common_header, short_id,
						result->data, result->length);
					if (ret) {
						dect_mac_error("Reassembled routed SDU from %u "
							   "rejected: %d", short_id, ret);
					}
#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
				} else {
					dect_phy_mac_sample_recv(result->peer, 0, result->data,
								 result->length);
				}
#else
				} else if (print) {
					dect_phy_mac_data_print(result->data, result->length);
				}
#endif
				dect_phy_mac_dlc_rx_release(
					result->peer, sdu_list_item->mux_header.ie_type,
					sdu_list_item->message.data_sdu.seq_nbr,
					sdu_list_item->message.data_sdu.dlc_ie_type);
				dect_phy_mac_mem_free(result);
				continue;
			}
			if (sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU &&
			    sdu_list_item->message.data_sdu.dlc_ie_type ==
				    DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_EXTENSION) {
				int ret = dect_phy_mac_route_extension_pdu_rx(
					&type_header, &common_header,
					rcv_params->last_received_pcc_transmitter_short_rd_id,
					sdu_list_item->message.data_sdu.data,
					sdu_list_item->message.data_sdu.data_length);

				if (ret) {
					dect_mac_error("DLC extension rejected: %d", ret);
				}
				continue;
			}
			if (sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU &&
			    sdu_list_item->message.data_sdu.dlc_ie_type ==
				    DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITH_ROUTING) {
				uint16_t short_id =
					rcv_params->last_received_pcc_transmitter_short_rd_id;
				int ret = dect_phy_mac_route_pdu_rx(
					&type_header, &common_header, short_id,
					sdu_list_item->message.data_sdu.data,
					sdu_list_item->message.data_sdu.data_length);

				if (ret) {
					dect_mac_error(
						"Routed data from short RD ID %u rejected: %d",
						short_id, ret);
				}
				continue;
			}
			if (sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING) {
				source_routing = &sdu_list_item->message.source_routing;
			} else if (sdu_list_item->message_type == DECT_PHY_MAC_MESSAGE_ROUTE_INFO) {
				route_info = &sdu_list_item->message.route_info;
			} else if (sdu_list_item->message_type ==
			    DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON) {
				beacon_msg = &sdu_list_item->message.cluster_beacon;
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_NETWORK_BEACON) {
				nw_beacon = &sdu_list_item->message.network_beacon;
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN) {
				beacon_token = &sdu_list_item->message.access_token;
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE) {
				/* Note: there could be many of these,
				 * but this takes only the last
				 */
				ra_ie = &sdu_list_item->message.rach_ie;
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP) {
				association_resp = &sdu_list_item->message.association_resp;
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL) {
				association_rel = &sdu_list_item->message.association_rel;
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE) {
				dect_phy_mac_client_radio_status_rx(
					rcv_params->last_received_pcc_transmitter_short_rd_id,
					&sdu_list_item->message.radio_status);
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE) {
				const dect_phy_mac_resource_alloc_ie_t *alloc =
					&sdu_list_item->message.resource_alloc;

				dect_mac_print("Resource Allocation IE from the FT: type %d, "
					       "add %d, DL subslot %u length %u, UL subslot %u "
					       "length %u, repetition %u, validity %u, SFN %u",
					       alloc->alloc_type, alloc->add,
					       alloc->dl.start_subslot, alloc->dl.length,
					       alloc->ul.start_subslot, alloc->ul.length,
					       alloc->repetition, alloc->validity,
					       alloc->sfn_value);
				/* A unicast header has the short RD IDs only */
				dect_phy_mac_client_sa_resource_alloc_rx(
					type_header.type == DECT_PHY_MAC_HEADER_TYPE_BEACON ?
						common_header.transmitter_id : 0,
					rcv_params->last_received_pcc_transmitter_short_rd_id,
					alloc);
#endif
			} else if (sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE) {
				if (dect_phy_mac_broadcast_ind_is_own_paging(
					    &sdu_list_item->message.broadcast_ind)) {
					paged = true;
				}
			}
		}
		if (type_header.type != DECT_PHY_MAC_HEADER_TYPE_BEACON &&
		    dect_phy_mac_client_associated_by_target_short_rd_id(
			    rcv_params->last_received_pcc_transmitter_short_rd_id)) {
			dect_phy_mac_client_parent_rx_activity(
				rcv_params->last_received_pcc_transmitter_short_rd_id);
		}
		if (beacon_msg != NULL && beacon_token != NULL &&
		    type_header.type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
			/* TS 103 636-4 V2.2.1, clause 5.8.4: a PT without security copies the
			 * Beacon Nonce into its Association Request.
			 */
			beacon_msg->token_present = true;
			beacon_msg->token_nonce = beacon_token->nonce;
		}
		if (type_header.type == DECT_PHY_MAC_HEADER_TYPE_BEACON &&
		    (beacon_msg != NULL || nw_beacon != NULL)) {
			beacon_report(rcv_params, &common_header, nw_beacon, route_info);
		}
		/* Only a Network Beacon of the configured network tells where to find the cluster
		 * of this network, see dect_phy_mac_nwb.h.
		 */
		if (nw_beacon != NULL && type_header.type == DECT_PHY_MAC_HEADER_TYPE_BEACON &&
		    ((common_header.nw_id << 8) | rcv_params->last_received_pcc_short_nw_id) ==
			    dect_common_settings_ref_get()->common.network_id) {
			struct dect_phy_mac_nwb_beacon observed = {
				.long_rd_id = common_header.transmitter_id,
				.network_id = dect_common_settings_ref_get()->common.network_id,
				.channel = rcv_params->rx_channel,
				.next_channel = nw_beacon->next_channel,
				.current_channel = nw_beacon->current_channel_present ?
					nw_beacon->current_channel : 0,
				.rx_time = rcv_params->time,
				.time_to_next_us = nw_beacon->time_to_next,
				.cluster_period_ms = MAX(0,
					dect_phy_mac_pdu_cluster_beacon_period_in_ms(
						nw_beacon->cluster_period)),
				.rssi_2 = rcv_params->rx_status.rssi_2,
				/* Despite its name, rx_pwr_dbm is the TX power of the PHY header */
				.tx_power_dbm = rcv_params->rx_pwr_dbm,
			};

			dect_phy_mac_nwb_observe(&observed, k_uptime_get());
		}
		/* If received cluster beacon with RA IE, store as a neighbor */
		if (beacon_msg != NULL && ra_ie != NULL &&
		    type_header.type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
			bool stored = dect_phy_mac_nbr_info_store_n_update(
				&rcv_params->time, rcv_params->rx_channel,
				common_header.nw_id, rcv_params->last_received_pcc_short_nw_id,
				common_header.transmitter_id,
				rcv_params->last_received_pcc_transmitter_short_rd_id,
				rcv_params->rx_pwr_dbm, beacon_msg,
				ra_ie, /* Note: storing only the last RA IE */
				false);
			int beacon_interval_ms = dect_phy_mac_pdu_cluster_beacon_period_in_ms(
				beacon_msg->cluster_beacon_period);

			if (stored) {
				/* Clause 5.3.3: the Random Access Resource IE stops the timer
				 * dectRachResourceFailure.
				 */
				dect_phy_mac_client_parent_resource_received(
					common_header.transmitter_id);
				dect_phy_mac_client_parent_short_rd_id_check(
					common_header.transmitter_id,
					rcv_params->last_received_pcc_transmitter_short_rd_id);
				/* Follow a parent to the channel of its next beacon period. */
				dect_phy_mac_nbr_bg_scan_parent_channel_set(
					common_header.transmitter_id,
					beacon_msg->next_channel_bit ?
						beacon_msg->next_cluster_channel :
						rcv_params->rx_channel);
			}
			if (stored && beacon_interval_ms > 0 &&
			    dect_phy_mac_cluster_beacon_interval_valid(beacon_interval_ms)) {
				dect_phy_mac_mesh_observe(
					(common_header.nw_id << 8) |
						rcv_params->last_received_pcc_short_nw_id,
					common_header.transmitter_id,
					rcv_params->last_received_pcc_transmitter_short_rd_id,
					rcv_params->rx_channel, rcv_params->time, route_info,
					rcv_params->rx_status.rssi_2, beacon_msg->min_quality,
					rcv_params->rx_pwr_dbm);
				dect_phy_mac_ssr_observe(
					(common_header.nw_id << 8) |
						rcv_params->last_received_pcc_short_nw_id,
					common_header.transmitter_id,
					rcv_params->last_received_pcc_transmitter_short_rd_id,
					route_info, source_routing);
			}
		}
		if (source_routing && type_header.type == DECT_PHY_MAC_HEADER_TYPE_UNICAST &&
		    common_header.receiver_id ==
			    dect_common_settings_ref_get()->common.transmitter_id) {
			dect_phy_mac_route_info_t route;

			dect_phy_mac_ssr_observe(
				dect_common_settings_ref_get()->common.network_id,
				common_header.transmitter_id,
				rcv_params->last_received_pcc_transmitter_short_rd_id,
				dect_phy_mac_mesh_route_get(&route) ? &route : NULL,
				source_routing);
		}
		if (association_resp != NULL) {
			dect_phy_mac_client_associate_resp_handle(
				&common_header, association_resp, rcv_params->rx_status.handle,
				capability);
		}
		if (association_rel != NULL) {
			dect_phy_mac_association_rel_handle(rcv_params, &type_header,
							    &common_header, association_rel);
		}
		if (paged && beacon_msg != NULL) {
			/* Schedule from the fresh beacon before spending time on shell output. */
			dect_phy_mac_ctrl_paging_handle(common_header.transmitter_id);
			if (IS_ENABLED(CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS)) {
				dect_mac_print("Paging received in cluster beacon from FT %u "
					   "(stf start time %llu, SFN %d, channel %d)",
					   common_header.transmitter_id, rcv_params->time,
					   beacon_msg->system_frame_number, rcv_params->rx_channel);
			}
		}
		if (print) {
			dect_mac_print(
				"PDC received (stf start time %llu, handle %d): snr %.2f dB, "
				"RSSI-2 %d dBm, len %d",
				rcv_params->time, p_rx_status->handle, snr, rssi_level,
				rcv_params->data_length);
			dect_phy_mac_type_header_print(&type_header);
			dect_phy_mac_common_header_print(&type_header, &common_header);
			SYS_DLIST_FOR_EACH_CONTAINER(&sdu_list, sdu_list_item, dnode) {
				if (sdu_list_item->message_type ==
					    DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU &&
				    sdu_list_item->message.data_sdu.dlc_ie_type ==
					    DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITH_ROUTING) {
					continue;
				}
				dect_phy_mac_sdu_print(sdu_list_item, ++sdu_count);
			}
		}
	}
	/* Remove all nodes from the list and dealloc */
	while (!sys_dlist_is_empty(&sdu_list)) {
		/* Remove 1st item from the list and get the node */
		sys_dnode_t *node = sys_dlist_get(&sdu_list);

		if (node != NULL) {
			sdu_list_item = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);
			dect_phy_mac_mem_free(sdu_list_item);
		}
	}

	return handled;
}

/**************************************************************************************************/

/* An association release is taken only from an associated PT, to us: the long RD ID in the MAC
 * header must belong to the short RD ID in the PHY header of the PT.
 */
static bool dect_phy_mac_association_rel_is_from_own_pt(
	struct dect_phy_commmon_op_pdc_rcv_params *rcv_params,
	dect_phy_mac_type_header_t *type_header, dect_phy_mac_common_header_t *common_header)
{
	struct dect_phy_settings *current_settings = dect_common_settings_ref_get();
	uint32_t pt_long_rd_id;

	if (type_header->type != DECT_PHY_MAC_HEADER_TYPE_UNICAST ||
	    common_header->receiver_id != current_settings->common.transmitter_id) {
		return false;
	}
	if (dect_phy_mac_ft_assoc_long_rd_id_get(
		    rcv_params->last_received_pcc_transmitter_short_rd_id, &pt_long_rd_id) ||
	    pt_long_rd_id != common_header->transmitter_id) {
		dect_mac_warn("Association Release from long RD ID %u (short RD ID %u) ignored: "
			  "not an associated PT",
			  common_header->transmitter_id,
			  rcv_params->last_received_pcc_transmitter_short_rd_id);
		return false;
	}
	return true;
}

bool dect_phy_mac_direct_pdc_handle(struct dect_phy_commmon_op_pdc_rcv_params *rcv_params)
{
	bool duplicate = false;
	uint64_t received_now = dect_app_modem_time_now();

#if defined(DECT_PHY_MAC_SECURITY_AVAILABLE)
	/* Only unicast controls need a PDC-time response. HARQ data is handled in the thread. */
	if (dect_phy_mac_security_enabled() &&
	    (!rcv_params->data_length ||
	     (rcv_params->data[0] & 0xf) != DECT_PHY_MAC_HEADER_TYPE_UNICAST)) {
		return false;
	}
	int result = dect_phy_mac_security_rx(rcv_params);

	if (result < 0) {
		return false;
	}
	duplicate = result == 1;
#endif
	dect_phy_mac_type_header_t type_header;
	bool handled = false;
	uint8_t *data_ptr = rcv_params->data;
	uint32_t data_len = rcv_params->data_length;

	handled = dect_phy_mac_pdu_type_header_decode(data_ptr, data_len, &type_header);
	if (!handled) {
		return false;
	}
	if (!dect_phy_mac_security_enabled() &&
	    type_header.security != DECT_PHY_MAC_SECURITY_NOT_USED) {
		return false;
	}
	const uint8_t *p_ptr = data_ptr + 1;
	dect_phy_mac_common_header_t common_header = {0};

	handled = dect_phy_mac_pdu_common_header_decode(p_ptr, data_len - 1, &type_header,
							&common_header);
	if (!handled) {
		return false;
	}

	sys_dlist_t sdu_list;
	uint8_t header_len = dect_phy_mac_pdy_type_n_common_header_len_get(type_header.type);
	uint8_t *payload_ptr = rcv_params->data + header_len;
	dect_phy_mac_sdu_t *sdu_list_item;
	const dect_phy_mac_rd_capability_ie_t *capability = NULL;

	sys_dlist_init(&sdu_list);
	handled = dect_phy_mac_pdu_sdus_decode(payload_ptr, rcv_params->data_length - header_len,
					       &sdu_list);
	if (handled) {
		handled = association_capability_get(&sdu_list, &capability);
	}
	if (handled) {
		dect_phy_mac_cluster_beacon_ra_pdc_timing_set(received_now,
							      dect_app_modem_time_now());
		SYS_DLIST_FOR_EACH_CONTAINER(&sdu_list, sdu_list_item, dnode) {
			if (sdu_list_item->message_type ==
			    DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ) {
				/* The response TX power follows the request */
				dect_phy_mac_link_rx_handle(rcv_params, &type_header,
							    &common_header);
				dect_phy_mac_cluster_beacon_association_req_handle(
					rcv_params, &common_header,
					&sdu_list_item->message.association_req, capability);
			} else if (!duplicate && sdu_list_item->message_type ==
				   DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE) {
				dect_phy_mac_cluster_beacon_keep_alive_handle(
					rcv_params, &type_header, &common_header);
			}
		}
	}
	/* Remove all nodes from the list and dealloc */
	while (!sys_dlist_is_empty(&sdu_list)) {
		/* Remove 1st item from the list and get the node */
		sys_dnode_t *node = sys_dlist_get(&sdu_list);

		if (node != NULL) {
			sdu_list_item = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);
			dect_phy_mac_mem_free(sdu_list_item);
		}
	}

	return handled;
}
