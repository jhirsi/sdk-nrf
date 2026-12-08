/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <nrf_modem_dect_phy.h>

#include "dect_phy_mac_sample_log.h"
#include "dect_phy_mac_mem.h"
#include "dect_common.h"
#include "dect_common_utils.h"
#include "dect_common_pdu.h"

#include "dect_phy_mac_pdu.h"
#include "dect_phy_mac.h"

/**************************************************************************************************/

const char *dect_phy_mac_pdu_header_type_to_string(int type, char *out_str_buff)
{
	struct mapping_tbl_item const mapping_table[] = {
		{DECT_PHY_MAC_HEADER_TYPE_PDU, "DATA MAC PDU header"},
		{DECT_PHY_MAC_HEADER_TYPE_BEACON, "Beacon Header"},
		{DECT_PHY_MAC_HEADER_TYPE_UNICAST, "Unicast Header"},
		{DECT_PHY_MAC_HEADER_TYPE_BROADCAST, "RD Broadcasting Header"},
		{DECT_PHY_MAC_HEADER_ESCAPE, "Escape"},
		{-1, NULL}};

	return dect_common_utils_map_to_string(mapping_table, type, out_str_buff);
}

const char *dect_phy_mac_pdu_security_to_string(int type, char *out_str_buff)
{
	struct mapping_tbl_item const mapping_table[] = {
		{DECT_PHY_MAC_SECURITY_NOT_USED, "MAC security is not used"},
		{DECT_PHY_MAC_SECURITY_USED, "MAC security, no IE"},
		{DECT_PHY_MAC_SECURITY_USED_WITH_IE, "MAC security with IE"},
		{DECT_PHY_MAC_HEADER_TYPE_BROADCAST, "RD Broadcasting Header"},
		{DECT_PHY_MAC_SECURITY_RESERVED, "Reserved"},
		{-1, NULL}};

	return dect_common_utils_map_to_string(mapping_table, type, out_str_buff);
}

/**************************************************************************************************/

bool dect_phy_mac_pdu_header_type_value_valid(uint8_t type_value)
{
	bool valid;

	switch (type_value) {
	case DECT_PHY_MAC_HEADER_TYPE_PDU:
	case DECT_PHY_MAC_HEADER_TYPE_BEACON:
	case DECT_PHY_MAC_HEADER_TYPE_UNICAST:
	case DECT_PHY_MAC_HEADER_TYPE_BROADCAST:
	case DECT_PHY_MAC_HEADER_ESCAPE:
		valid = true;
		break;

	default:
		valid = false;
		break;
	}

	return valid;
}

bool dect_phy_mac_pdu_type_header_decode(uint8_t *header_ptr, uint32_t data_len,
					 dect_phy_mac_type_header_t *type_header)
{
	if (data_len == 0) {
		return false;
	}
	uint8_t type;

	/* MAC spec: 6.3.2 MAC Header type */
	type_header->version = (*header_ptr >> 6) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	type_header->security = (*header_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	type = *header_ptr & DECT_COMMON_UTILS_BIT_MASK_4BIT;

	/* Validate header so far  */
	if (type_header->version != 0 ||
	    type_header->security > DECT_PHY_MAC_SECURITY_USED_WITH_IE ||
	    !dect_phy_mac_pdu_header_type_value_valid(type)) {
		return false;
	}
	type_header->type = type;

	return true;
}

uint8_t *dect_phy_mac_pdu_type_header_encode(dect_phy_mac_type_header_t *type_header_in,
					     uint8_t *target_ptr)
{
	*target_ptr++ = ((type_header_in->version & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 6) +
			((type_header_in->security & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 4) +
			(type_header_in->type & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	return target_ptr;
}

/**************************************************************************************************/

bool dect_phy_mac_pdu_ie_type_value_0byte_len_valid(uint8_t type_value)
{
	bool valid;

	switch (type_value) {
	case DECT_PHY_MAC_IE_TYPE_0BYTE_PADDING:
	case DECT_PHY_MAC_IE_TYPE_0BYTE_CONFIG_REQ_IE:
	case DECT_PHY_MAC_IE_TYPE_0BYTE_KEEP_ALIVE_IE:
	case DECT_PHY_MAC_IE_TYPE_0BYTE_SECURITY_INFO_IE:
	case DECT_PHY_MAC_IE_TYPE_0BYTE_ESCAPE:
		valid = true;
		break;

	default:
		valid = false;
		break;
	}

	return valid;
}

bool dect_phy_mac_pdu_ie_type_value_1byte_len_valid(uint8_t type_value)
{
	bool valid;

	switch (type_value) {
	case DECT_PHY_MAC_IE_TYPE_1BYTE_PADDING:
	case DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE:
	case DECT_PHY_MAC_IE_TYPE_1BYTE_ASSOCIATION_CONTROL_IE:
	case DECT_PHY_MAC_IE_TYPE_1BYTE_ESCAPE:
		valid = true;
		break;

	default:
		valid = false;
		break;
	}

	return valid;
}

bool dect_phy_mac_pdu_ie_type_value_valid(uint8_t type_value)
{
	bool valid;

	switch (type_value) {
	case DECT_PHY_MAC_IE_TYPE_PADDING:
	case DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1:
	case DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW2:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW2:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW3:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4:
	case DECT_PHY_MAC_IE_TYPE_NETWORK_BEACON:
	case DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON:
	case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REQ:
	case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_RESP:
	case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL:
	case DECT_PHY_MAC_IE_TYPE_RECONFIG_REQ:
	case DECT_PHY_MAC_IE_TYPE_RECONFIG_RESP:
	case DECT_PHY_MAC_IE_TYPE_ADDITIONAL_MAC_MESSAGES:
	case DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE:
	case DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE:
	case DECT_PHY_MAC_IE_TYPE_SOURCE_ROUTING:
	case DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE:
	case DECT_PHY_MAC_IE_TYPE_RESOURCE_ALLOCATION_IE:
	case DECT_PHY_MAC_IE_TYPE_RANDOM_ACCESS_RESOURCE_IE:
	case DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE:
	case DECT_PHY_MAC_IE_TYPE_NEIGHBOURING_IE:
	case DECT_PHY_MAC_IE_TYPE_BROADCAST_IND_IE:
	case DECT_PHY_MAC_IE_TYPE_GROUP_ASSIGNMENT_IE:
	case DECT_PHY_MAC_IE_TYPE_LOAD_INFO_IE:
	case DECT_PHY_MAC_IE_TYPE_MEASUREMENT_REPORT:
	case DECT_PHY_MAC_IE_TYPE_ESCAPE:
	case DECT_PHY_MAC_IE_TYPE_EXTENSION:
		valid = true;
		break;

	default:
		valid = false;
		break;
	}

	return valid;
}

const char *dect_phy_mac_pdu_ie_type_to_string(dect_phy_mac_ext_field_t mac_ext, int len, int type,
					       char *out_str_buff)
{
	struct mapping_tbl_item const mapping_table1[] = {
		{DECT_PHY_MAC_IE_TYPE_PADDING, "Padding"},
		{DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1,
		 "Higher layer signalling - flow 1"},
		{DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW2,
		 "Higher layer signalling - flow 2"},
		{DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1, "User plane data - flow 1"},
		{DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW2, "User plane data - flow 2"},
		{DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW3, "User plane data - flow 3"},
		{DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4, "User plane data - flow 4"},
		{DECT_PHY_MAC_IE_TYPE_NETWORK_BEACON, "Network Beacon message"},
		{DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON, "Cluster Beacon message"},
		{DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REQ, "Association Request message"},
		{DECT_PHY_MAC_IE_TYPE_ASSOCIATION_RESP, "Association Response message"},
		{DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL, "Association Release message"},
		{DECT_PHY_MAC_IE_TYPE_RECONFIG_REQ, "Reconfiguration Request message"},
		{DECT_PHY_MAC_IE_TYPE_RECONFIG_RESP, "Reconfiguration Response message"},
		{DECT_PHY_MAC_IE_TYPE_ADDITIONAL_MAC_MESSAGES, "Additional MAC messages"},
		{DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE, "MAC Security Info IE"},
		{DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE, "Route Info IE"},
		{DECT_PHY_MAC_IE_TYPE_SOURCE_ROUTING, "Source Routing IE"},
		{DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE, "Access Token IE"},
		{DECT_PHY_MAC_IE_TYPE_RESOURCE_ALLOCATION_IE, "Resource allocation IE"},
		{DECT_PHY_MAC_IE_TYPE_RANDOM_ACCESS_RESOURCE_IE, "Random Access Resource IE"},
		{DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE, "RD capability IE"},
		{DECT_PHY_MAC_IE_TYPE_NEIGHBOURING_IE, "Neighbouring IE"},
		{DECT_PHY_MAC_IE_TYPE_BROADCAST_IND_IE, "Broadcast Indication IE"},
		{DECT_PHY_MAC_IE_TYPE_GROUP_ASSIGNMENT_IE, "Group Assignment IE"},
		{DECT_PHY_MAC_IE_TYPE_LOAD_INFO_IE, "Load Info IE"},
		{DECT_PHY_MAC_IE_TYPE_ESCAPE, "Escape"},
		{DECT_PHY_MAC_IE_TYPE_EXTENSION, "IE type extension"},
		{-1, NULL}};
	struct mapping_tbl_item const mapping_table2[] = {
		{DECT_PHY_MAC_IE_TYPE_0BYTE_PADDING, "Padding (0 byte)"},
		{DECT_PHY_MAC_IE_TYPE_0BYTE_CONFIG_REQ_IE, "Configuration Request IE"},
		{DECT_PHY_MAC_IE_TYPE_0BYTE_KEEP_ALIVE_IE, "Keep alive IE"},
		{DECT_PHY_MAC_IE_TYPE_0BYTE_SECURITY_INFO_IE, "MAC Security Info IE"},
		{DECT_PHY_MAC_IE_TYPE_0BYTE_ESCAPE, "Escape"},
		{-1, NULL}};
	struct mapping_tbl_item const mapping_table3[] = {
		{DECT_PHY_MAC_IE_TYPE_1BYTE_PADDING, "Padding (1 byte)"},
		{DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE, "Radio Device Status IE"},
		{DECT_PHY_MAC_IE_TYPE_1BYTE_ASSOCIATION_CONTROL_IE, "Association Control IE"},
		{DECT_PHY_MAC_IE_TYPE_1BYTE_ESCAPE, "Escape"},
		{-1, NULL}};

	if (mac_ext == DECT_PHY_MAC_EXT_SHORT_IE) {
		if (len == 0) {
			return dect_common_utils_map_to_string(mapping_table2, type, out_str_buff);
		} else {
			return dect_common_utils_map_to_string(mapping_table3, type, out_str_buff);
		}
	} else {
		return dect_common_utils_map_to_string(mapping_table1, type, out_str_buff);
	}
}

/**************************************************************************************************/

uint8_t dect_phy_mac_pdy_type_n_common_header_len_get(dect_phy_mac_header_type_t type)
{
	uint8_t len;

	switch (type) {
	case DECT_PHY_MAC_HEADER_TYPE_PDU:
		len = DECT_PHY_MAC_PDU_HEADER_SIZE;
		break;
	case DECT_PHY_MAC_HEADER_TYPE_BEACON:
		len = DECT_PHY_MAC_BEACON_HEADER_SIZE;
		break;

	case DECT_PHY_MAC_HEADER_TYPE_UNICAST:
		len = DECT_PHY_MAC_UNICAST_HEADER_SIZE;
		break;

	case DECT_PHY_MAC_HEADER_TYPE_BROADCAST:
		len = DECT_PHY_MAC_BROADCAST_HEADER_SIZE;
		break;

	default:
		len = 0;
		break;
	}

	return len;
}

bool dect_phy_mac_pdu_common_header_decode(const uint8_t *header_ptr, uint32_t data_len,
					   dect_phy_mac_type_header_t *type_header_in,
					   dect_phy_mac_common_header_t *common_header_out)
{
	if (data_len < 2) {
		return false;
	}
	const uint8_t *p_ptr = header_ptr;
	uint8_t header_size = 2;

	common_header_out->type = type_header_in->type;
	if (type_header_in->type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		header_size = 7;
		if (header_size > data_len) {
			return false;
		}
		common_header_out->nw_id = dect_common_utils_24bit_be_read(&p_ptr);
		common_header_out->transmitter_id = dect_common_utils_32bit_be_read(&p_ptr);
	} else {
		uint16_t common_header_value = dect_common_utils_16bit_be_read(&p_ptr);

		common_header_out->reset =
			(common_header_value >> 12) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
		common_header_out->seq_nbr = common_header_value & DECT_COMMON_UTILS_BIT_MASK_12BIT;
		if (type_header_in->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
			header_size += 8;
			if (header_size > data_len) {
				return false;
			}
			common_header_out->receiver_id = dect_common_utils_32bit_be_read(&p_ptr);
			common_header_out->transmitter_id = dect_common_utils_32bit_be_read(&p_ptr);
		} else if (type_header_in->type == DECT_PHY_MAC_HEADER_TYPE_BROADCAST) {
			header_size += 4;
			if (header_size > data_len) {
				return false;
			}
			common_header_out->transmitter_id = dect_common_utils_32bit_be_read(&p_ptr);
		}
	}

	return true;
}

uint8_t *dect_phy_mac_pdu_common_header_encode(dect_phy_mac_common_header_t *common_header_in,
					       uint8_t *target_ptr)
{
	if (common_header_in->type == DECT_PHY_MAC_HEADER_TYPE_BEACON) {
		target_ptr = dect_common_utils_24bit_be_write(target_ptr, common_header_in->nw_id);
		target_ptr = dect_common_utils_32bit_be_write(target_ptr,
							      common_header_in->transmitter_id);
	} else {
		uint16_t value =
			((common_header_in->reset & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 12) +
			(common_header_in->seq_nbr & DECT_COMMON_UTILS_BIT_MASK_12BIT);

		target_ptr = dect_common_utils_16bit_be_write(target_ptr, value);
		if (common_header_in->type == DECT_PHY_MAC_HEADER_TYPE_UNICAST) {
			target_ptr = dect_common_utils_32bit_be_write(
				target_ptr, common_header_in->receiver_id);
			target_ptr = dect_common_utils_32bit_be_write(
				target_ptr, common_header_in->transmitter_id);
		} else if (common_header_in->type == DECT_PHY_MAC_HEADER_TYPE_BROADCAST) {
			target_ptr = dect_common_utils_32bit_be_write(
				target_ptr, common_header_in->transmitter_id);
		}
	}

	return target_ptr;
}

/**************************************************************************************************/

uint8_t dect_phy_mac_pdu_fixed_size_ie_length_get(uint8_t ie_type)
{
	uint8_t length;

	switch (ie_type) {
	case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL:
		length = 1;
		break;
	case DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE:
		length = 5;
		break;
	case DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE:
		length = 5;
		break;
	case DECT_PHY_MAC_IE_TYPE_SOURCE_ROUTING:
		length = DECT_PHY_MAC_SOURCE_ROUTING_LEN;
		break;
	case DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE:
		length = DECT_PHY_MAC_ACCESS_TOKEN_LEN;
		break;

	default:
		length = 0;
		break;
	}

	return length;
}

static bool dect_phy_mac_pdu_ie_type_is_data_flow(dect_phy_mac_ie_type_t ie_type)
{
	switch (ie_type) {
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW2:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW3:
	case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4:
	case DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1:
	case DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW2:
		return true;
	default:
		return false;
	}
}

/**************************************************************************************************/

bool dect_phy_mac_pdu_mux_header_decode(uint8_t *header_ptr, uint32_t data_len,
					dect_phy_mac_mux_header_t *mux_header_out)
{
	if (data_len < 1) {
		return false;
	}

	const uint8_t *p_ptr = header_ptr;
	uint8_t mac_ext = (*p_ptr >> 6) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	uint8_t ie_type;
	uint8_t header_size = 1;

	if (mac_ext == DECT_PHY_MAC_EXT_SHORT_IE) {
		/* MAC spec: Figure 6.3.4-1: Option a & b (DECT_PHY_MAC_EXT_SHORT_IE) */
		mux_header_out->mac_ext = mac_ext;
		mux_header_out->payload_length = *p_ptr >> 5 & DECT_COMMON_UTILS_BIT_MASK_1BIT;
		ie_type = *p_ptr & DECT_COMMON_UTILS_BIT_MASK_5BIT;

		if (mux_header_out->payload_length == 0) {
			/* Only values from MAC spec Table 6.3.4-3 are accepted */
			if (!dect_phy_mac_pdu_ie_type_value_0byte_len_valid(ie_type)) {
				return false;
			}
			mux_header_out->payload_ptr = NULL;
		} else {
			header_size = 2;

			/* Only values from MAC spec Table 6.3.4-4 are accepted */
			if (!dect_phy_mac_pdu_ie_type_value_1byte_len_valid(ie_type)) {
				return false;
			}
			if (header_size > data_len) {
				return false;
			}
			p_ptr++;
			mux_header_out->payload_ptr = p_ptr;
		}
		mux_header_out->ie_type = ie_type;
		return true;
	}
	/* MAC spec: Figure 6.3.4-1: Options c-f */

	/* MAC spec, Table 6.3.4-2 */
	mux_header_out->ie_type = *p_ptr++ & DECT_COMMON_UTILS_BIT_MASK_6BIT;

	if (!dect_phy_mac_pdu_ie_type_value_valid(mux_header_out->ie_type)) {
		return false;
	}

	if (mac_ext == DECT_PHY_MAC_EXT_NO_LENGTH) {
		/* Option 'c': fixed size MAC SDU */
		if (mux_header_out->ie_type == DECT_PHY_MAC_IE_TYPE_EXTENSION) {
			return false;
		}
		mux_header_out->payload_length =
			dect_phy_mac_pdu_fixed_size_ie_length_get(mux_header_out->ie_type);
		mux_header_out->payload_ptr = p_ptr;
		mux_header_out->mac_ext = mac_ext;
	} else if (mac_ext == DECT_PHY_MAC_EXT_8BIT_LEN) {
		/* Option 'd': variable size MAC SDU with 8bit length */
		if (data_len < 2) {
			return false;
		}
		mux_header_out->payload_length = *p_ptr++;
		mux_header_out->payload_ptr = p_ptr;
		mux_header_out->mac_ext = mac_ext;
	} else if (mac_ext == DECT_PHY_MAC_EXT_16BIT_LEN) {
		/* Option 'e' and 'f': variable size MAC SDU with 16bit length */
		uint32_t min_mux_hdr_len = 3;

		/* Option f: 16-bit length + ie_ext byte before payload. */
		if (mux_header_out->ie_type == DECT_PHY_MAC_IE_TYPE_EXTENSION) {
			min_mux_hdr_len = 4;
		}
		if (data_len < min_mux_hdr_len) {
			return false;
		}
		mux_header_out->ie_ext = 0;
		mux_header_out->payload_length = dect_common_utils_16bit_be_read(&p_ptr);
		if (mux_header_out->ie_type == DECT_PHY_MAC_IE_TYPE_EXTENSION) {
			mux_header_out->ie_ext = *p_ptr++;
		}
		mux_header_out->payload_ptr = p_ptr;
		mux_header_out->mac_ext = mac_ext;
	} else {
		/* Unknown mac extension */
		return false;
	}
	/* payload_length must not exceed bytes left after this MUX header variant. */
	{
		uint32_t mux_hdr_len = mux_header_out->payload_ptr - header_ptr;

		if (mux_header_out->payload_length > data_len - mux_hdr_len) {
			return false;
		}
	}

	/* Data-flow SDU length is payload_length minus DLC header; zero MUX length is invalid. */
	if (mux_header_out->payload_length == 0 &&
	    dect_phy_mac_pdu_ie_type_is_data_flow(mux_header_out->ie_type)) {
		return false;
	}

	return true;
}

uint8_t *dect_phy_mac_mux_header_header_encode(dect_phy_mac_mux_header_t *mux_header_in,
					       uint8_t *target_ptr)
{
	*target_ptr = (mux_header_in->mac_ext & DECT_COMMON_UTILS_BIT_MASK_2BIT)
		      << 6; /* Always 2 bit */
	if (mux_header_in->mac_ext == DECT_PHY_MAC_EXT_SHORT_IE) {
		uint8_t len_bit = (mux_header_in->payload_length) ? 1 : 0;

		*target_ptr++ |= ((len_bit << 5) |
				  (mux_header_in->ie_type & DECT_COMMON_UTILS_BIT_MASK_5BIT));
	} else {
		if (mux_header_in->mac_ext == DECT_PHY_MAC_EXT_NO_LENGTH) {
			return target_ptr;
		}
		*target_ptr++ |= (mux_header_in->ie_type & DECT_COMMON_UTILS_BIT_MASK_6BIT);
		if (mux_header_in->mac_ext == DECT_PHY_MAC_EXT_8BIT_LEN) {
			*target_ptr++ =
				mux_header_in->payload_length & DECT_COMMON_UTILS_BIT_MASK_8BIT;
		} else {
			__ASSERT_NO_MSG(mux_header_in->mac_ext == DECT_PHY_MAC_EXT_16BIT_LEN);

			target_ptr = dect_common_utils_16bit_be_write(
				target_ptr,
				mux_header_in->payload_length);
			if (mux_header_in->ie_type == DECT_PHY_MAC_IE_TYPE_EXTENSION) {
				*target_ptr++ = mux_header_in->ie_ext;
			}
		}
	}

	return target_ptr;
}

/* MAC spec: Figure 6.3.4-1: MAC multiplexing PDU with different header options */
uint8_t dect_phy_mac_pdu_mux_header_length_get(dect_phy_mac_mux_header_t *header_ptr)
{
	uint8_t length = 0;

	if (header_ptr->mac_ext == DECT_PHY_MAC_EXT_SHORT_IE ||
	    header_ptr->mac_ext == DECT_PHY_MAC_EXT_NO_LENGTH) {
		length = 1;
	} else {
		length = 2;
		if (header_ptr->mac_ext == DECT_PHY_MAC_EXT_16BIT_LEN) {
			length++;
		}
		if (header_ptr->ie_type == DECT_PHY_MAC_IE_TYPE_EXTENSION) {
			length++;
		}
	}
	return length;
}

static uint16_t dect_phy_mac_pdu_sdu_cluster_beacon_length_get(
	dect_phy_mac_cluster_beacon_t *beacon_msg)
{
	uint16_t length = DECT_PHY_MAC_CLUSTER_BEACON_MIN_LEN;

	if (beacon_msg->tx_pwr_bit) {
		length++;
	}
	if (beacon_msg->frame_offset_bit) {
		length++;
	}
	if (beacon_msg->next_channel_bit) {
		length += 2;
	}
	if (beacon_msg->time_to_next_next) {
		length += 4;
	}

	return length;
}

bool dect_phy_mac_pdu_sdu_cluster_beacon_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						dect_phy_mac_cluster_beacon_t *cluster_beacon_out)
{
	/* Decode the cluster beacon fields from the payload
	 * and populate the cluster_beacon_out structure
	 */
	if (payload_len < DECT_PHY_MAC_CLUSTER_BEACON_MIN_LEN) {
		return false;
	}
	uint8_t msg_len;

	cluster_beacon_out->system_frame_number = *payload_ptr++;

	cluster_beacon_out->tx_pwr_bit = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	cluster_beacon_out->pwr_const_bit = (*payload_ptr >> 3) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	cluster_beacon_out->frame_offset_bit =
		(*payload_ptr >> 2) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	cluster_beacon_out->next_channel_bit =
		(*payload_ptr >> 1) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	cluster_beacon_out->time_to_next_next = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	cluster_beacon_out->nw_beacon_period =
		(dect_phy_mac_nw_beacon_period_t)((*payload_ptr >> 4) &
						  DECT_COMMON_UTILS_BIT_MASK_4BIT);
	cluster_beacon_out->cluster_beacon_period =
		(dect_phy_mac_cluster_beacon_period_t)(*payload_ptr++ &
						       DECT_COMMON_UTILS_BIT_MASK_4BIT);

	cluster_beacon_out->count_to_trigger =
		(*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	cluster_beacon_out->relative_quality =
		(*payload_ptr >> 2) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	cluster_beacon_out->min_quality = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_2BIT;

	msg_len = dect_phy_mac_pdu_sdu_cluster_beacon_length_get(cluster_beacon_out);
	if (msg_len > payload_len) {
		return false;
	}

	if (cluster_beacon_out->tx_pwr_bit) {
		cluster_beacon_out->max_phy_tx_power =
			*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	}
	if (cluster_beacon_out->frame_offset_bit) {
		cluster_beacon_out->frame_offset = *payload_ptr++;
	}
	if (cluster_beacon_out->next_channel_bit) {
		cluster_beacon_out->next_cluster_channel =
			((payload_ptr[0] & DECT_COMMON_UTILS_BIT_MASK_5BIT) << 8) | payload_ptr[1];
		payload_ptr += 2;
	}
	if (cluster_beacon_out->time_to_next_next) {
		cluster_beacon_out->time_to_next = dect_common_utils_32bit_be_read(&payload_ptr);
	}

	return true;
}

uint8_t *
dect_phy_mac_pdu_sdu_cluster_beacon_encode(const dect_phy_mac_cluster_beacon_t *cluster_beacon_in,
					   uint8_t *target_ptr)
{
	*target_ptr++ = cluster_beacon_in->system_frame_number;
	*target_ptr++ =
		((cluster_beacon_in->tx_pwr_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 4) +
		((cluster_beacon_in->pwr_const_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 3) +
		((cluster_beacon_in->frame_offset_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 2) +
		((cluster_beacon_in->next_channel_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 1) +
		(cluster_beacon_in->time_to_next_next & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	*target_ptr++ =
		((cluster_beacon_in->nw_beacon_period & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
		(cluster_beacon_in->cluster_beacon_period & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	*target_ptr++ =
		((cluster_beacon_in->count_to_trigger & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
		((cluster_beacon_in->relative_quality & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 2) +
		(cluster_beacon_in->min_quality & DECT_COMMON_UTILS_BIT_MASK_2BIT);

	if (cluster_beacon_in->tx_pwr_bit) {
		*target_ptr++ =
			(cluster_beacon_in->max_phy_tx_power & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	}
	if (cluster_beacon_in->frame_offset_bit) {
		*target_ptr++ = cluster_beacon_in->frame_offset;
	}
	if (cluster_beacon_in->next_channel_bit) {
		/* TS 103 636-4 V2.2.1 Table 6.4.2.3-1: 13-bit field in two octets. */
		*target_ptr++ = (cluster_beacon_in->next_cluster_channel >> 8) &
				DECT_COMMON_UTILS_BIT_MASK_5BIT;
		*target_ptr++ = cluster_beacon_in->next_cluster_channel & 0xFF;
	}
	if (cluster_beacon_in->time_to_next_next) {
		target_ptr = dect_common_utils_32bit_be_write(target_ptr,
							      cluster_beacon_in->time_to_next);
	}
	return target_ptr;
}

/**************************************************************************************************/

static uint16_t dect_phy_mac_ra_resource_ie_length_get(
	const dect_phy_mac_random_access_resource_ie_t *rach_ie_in)
{
	uint16_t length = DECT_PHY_MAC_RANDOM_ACCESS_RES_IE_MIN_LEN;

	if (rach_ie_in->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE) {
		length += 2;
	}
	if (rach_ie_in->sfn_included) {
		length++;
	}
	if (rach_ie_in->channel_included) {
		length += 2;
	}
	if (rach_ie_in->channel2_included) {
		length += 2;
	}
	return length;
}

static bool dect_phy_mac_sdu_random_access_resource_decode(
	const uint8_t *payload_ptr, uint32_t payload_len,
	dect_phy_mac_random_access_resource_ie_t *rach_ie_out)
{
	if (payload_len < DECT_PHY_MAC_RANDOM_ACCESS_RES_IE_MIN_LEN) {
		return false;
	}

	/* Note: no validity check for reserved */
	rach_ie_out->repeat =
		(dect_phy_mac_rach_repeat_type_t)((*payload_ptr >> 3) &
						  DECT_COMMON_UTILS_BIT_MASK_2BIT);

	rach_ie_out->sfn_included = (*payload_ptr >> 2) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	rach_ie_out->channel_included = (*payload_ptr >> 1) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	rach_ie_out->channel2_included = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	uint16_t ie_len = dect_phy_mac_ra_resource_ie_length_get(rach_ie_out);

	if (ie_len > payload_len) {
		return false;
	}

	rach_ie_out->start_subslot = *payload_ptr++;

	rach_ie_out->length_type = (enum dect_phy_packet_length_type)(
		(*payload_ptr >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	rach_ie_out->length = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_7BIT;

	rach_ie_out->max_rach_length_type = (enum dect_phy_packet_length_type)(
		(*payload_ptr >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	rach_ie_out->max_rach_length = (*payload_ptr >> 3) & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	rach_ie_out->cw_min_sig = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_3BIT;

	rach_ie_out->dect_delay = (*payload_ptr >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	rach_ie_out->response_win = (*payload_ptr >> 3) & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	rach_ie_out->cw_max_sig = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_3BIT;

	if (rach_ie_out->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE) {
		rach_ie_out->repetition = *payload_ptr++;
		rach_ie_out->validity = *payload_ptr++;
	}
	if (rach_ie_out->sfn_included) {
		rach_ie_out->system_frame_number = *payload_ptr++;
	}
	if (rach_ie_out->channel_included) {
		rach_ie_out->channel1 =
			((payload_ptr[0] & DECT_COMMON_UTILS_BIT_MASK_5BIT) << 8) | payload_ptr[1];
		payload_ptr += 2;
	}
	if (rach_ie_out->channel2_included) {
		rach_ie_out->channel2 =
			((payload_ptr[0] & DECT_COMMON_UTILS_BIT_MASK_5BIT) << 8) | payload_ptr[1];
	}
	return true;
}

static uint8_t *dect_phy_mac_pdu_sdu_random_access_resource_encode(
	const dect_phy_mac_random_access_resource_ie_t *rach_ie_in, uint8_t *target_ptr)
{
	*target_ptr++ = ((rach_ie_in->repeat & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 3) +
			((rach_ie_in->sfn_included & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 2) +
			((rach_ie_in->channel_included & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 1) +
			(rach_ie_in->channel2_included & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	*target_ptr++ = rach_ie_in->start_subslot;
	*target_ptr++ = ((rach_ie_in->length_type & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 7) +
			(rach_ie_in->length & DECT_COMMON_UTILS_BIT_MASK_7BIT);
	*target_ptr++ =
		((rach_ie_in->max_rach_length_type & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 7) +
		((rach_ie_in->max_rach_length & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 3) +
		(rach_ie_in->cw_min_sig & DECT_COMMON_UTILS_BIT_MASK_3BIT);
	*target_ptr++ = ((rach_ie_in->dect_delay & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 7) +
			((rach_ie_in->response_win & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 3) +
			(rach_ie_in->cw_max_sig & DECT_COMMON_UTILS_BIT_MASK_3BIT);
	if (rach_ie_in->repeat != DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE) {
		*target_ptr++ = rach_ie_in->repetition;
		*target_ptr++ = rach_ie_in->validity;
	}
	if (rach_ie_in->sfn_included) {
		*target_ptr++ = rach_ie_in->system_frame_number;
	}
	if (rach_ie_in->channel_included) {
		target_ptr = dect_common_utils_16bit_be_write(target_ptr, rach_ie_in->channel1);
	}
	if (rach_ie_in->channel2_included) {
		target_ptr = dect_common_utils_16bit_be_write(target_ptr, rach_ie_in->channel2);
	}

	return target_ptr;
}

/**************************************************************************************************/

uint8_t *dect_phy_mac_pdu_sdu_association_req_encode(const dect_phy_mac_association_req_t *req_in,
						     uint8_t *target_ptr)
{
	*target_ptr++ = ((req_in->setup_cause & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 5) +
			((req_in->flow_count & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 2) +
			((req_in->pwr_const_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 1) +
			(req_in->ft_mode_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	*target_ptr++ = (req_in->current_cluster_channel_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT)
			<< 7;
	*target_ptr++ =
		((req_in->harq_tx_process_count & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 5) +
		(req_in->max_harq_tx_retransmission_delay & DECT_COMMON_UTILS_BIT_MASK_5BIT);
	*target_ptr++ =
		((req_in->harq_rx_process_count & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 5) +
		(req_in->max_harq_rx_retransmission_delay & DECT_COMMON_UTILS_BIT_MASK_5BIT);

	if (req_in->flow_count) {
		*target_ptr++ = (req_in->flow_id & DECT_COMMON_UTILS_BIT_MASK_6BIT);
	}
	if (req_in->ft_mode_bit) {
		*target_ptr++ =
			((req_in->nw_beacon_period & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
			(req_in->cluster_beacon_period & DECT_COMMON_UTILS_BIT_MASK_4BIT);
		target_ptr =
			dect_common_utils_16bit_be_write(target_ptr, req_in->next_cluster_channel);
		target_ptr = dect_common_utils_32bit_be_write(target_ptr, req_in->time_to_next);
	}
	if (req_in->current_cluster_channel_bit) {
		target_ptr = dect_common_utils_16bit_be_write(target_ptr,
							      req_in->current_cluster_channel);
	}
	return target_ptr;
}

uint16_t dect_phy_mac_pdu_sdu_association_req_length_get(
	const dect_phy_mac_association_req_t *req_in)
{
	uint16_t length = DECT_PHY_MAC_ASSOCIATION_REQ_MIN_LEN + req_in->flow_count;

	if (req_in->ft_mode_bit) {
		length += 7;
	}
	if (req_in->current_cluster_channel_bit) {
		length += 2;
	}
	return length;
}

bool dect_phy_mac_pdu_sdu_association_req_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						 dect_phy_mac_association_req_t *req_out)
{
	if (payload_len < DECT_PHY_MAC_ASSOCIATION_REQ_MIN_LEN) {
		return false;
	}
	uint8_t msg_len;

	req_out->setup_cause = (*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	req_out->flow_count = (*payload_ptr >> 2) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	req_out->pwr_const_bit = (*payload_ptr >> 1) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	req_out->ft_mode_bit = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	req_out->current_cluster_channel_bit =
		(*payload_ptr++ >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	req_out->harq_tx_process_count = (*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	req_out->max_harq_tx_retransmission_delay =
		*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_5BIT;

	req_out->harq_rx_process_count = (*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	req_out->max_harq_rx_retransmission_delay =
		*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_5BIT;

	/* This shell supports one data flow; mode updates do not request new flows. */
	if (req_out->flow_count > 1) {
		return false;
	}
	msg_len =  dect_phy_mac_pdu_sdu_association_req_length_get(req_out);
	if (msg_len > payload_len) {
		return false;
	}
	req_out->flow_id = req_out->flow_count ?
		(*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_6BIT) : 0;

	if (req_out->ft_mode_bit) {
		req_out->nw_beacon_period = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_4BIT;
		req_out->cluster_beacon_period = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_4BIT;
		req_out->next_cluster_channel = dect_common_utils_16bit_be_read(&payload_ptr);
		req_out->time_to_next = dect_common_utils_32bit_be_read(&payload_ptr);
	}
	if (req_out->current_cluster_channel_bit) {
		req_out->current_cluster_channel = dect_common_utils_16bit_be_read(&payload_ptr);
	}
	return true;
}

uint8_t *
dect_phy_mac_pdu_sdu_association_resp_encode(const dect_phy_mac_association_resp_t *resp_in,
					     uint8_t *target_ptr)
{
	*target_ptr++ = ((resp_in->ack_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 7) +
			((resp_in->harq_conf_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 5) +
			((resp_in->flow_count & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 2) +
			((resp_in->group_bit & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 1);
	if (!resp_in->ack_bit) {
		*target_ptr++ = ((resp_in->reject_cause & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
				(resp_in->reject_time & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	} else {
		if (resp_in->harq_conf_bit) {
			*target_ptr++ =
				((resp_in->harq_rx_process_count & DECT_COMMON_UTILS_BIT_MASK_3BIT)
				 << 5) +
				(resp_in->max_harq_rx_retransmission_delay &
				 DECT_COMMON_UTILS_BIT_MASK_5BIT);
			*target_ptr++ =
				((resp_in->harq_tx_process_count & DECT_COMMON_UTILS_BIT_MASK_3BIT)
				 << 5) +
				(resp_in->max_harq_tx_retransmission_delay &
				 DECT_COMMON_UTILS_BIT_MASK_5BIT);
		}
		/* Only one flow supported */
		if (resp_in->flow_count == 1) {
			*target_ptr++ = resp_in->flow_id[0];
		}
		if (resp_in->group_bit) {
			*target_ptr++ = resp_in->group_id & DECT_COMMON_UTILS_BIT_MASK_7BIT;
			*target_ptr++ = resp_in->resource_tag & DECT_COMMON_UTILS_BIT_MASK_7BIT;
		}
	}
	return target_ptr;
}

static uint16_t dect_phy_mac_pdu_sdu_association_resp_length_get(
	const dect_phy_mac_association_resp_t *resp)
{
	uint16_t length = DECT_PHY_MAC_ASSOCIATION_RESP_MIN_LEN;

	if (!resp->ack_bit) {
		return length + 1;
	}
	if (resp->harq_conf_bit) {
		length += 2;
	}
	/* 0b111: all flows accepted as in the request, no flow IDs */
	if (resp->flow_count != 7) {
		length += resp->flow_count;
	}
	if (resp->group_bit) {
		length += 2;
	}

	return length;
}

bool dect_phy_mac_pdu_sdu_association_resp_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						  dect_phy_mac_association_resp_t *resp_out)
{
	if (payload_len < DECT_PHY_MAC_ASSOCIATION_RESP_MIN_LEN) {
		return false;
	}
	uint8_t msg_len;

	resp_out->ack_bit = (*payload_ptr >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	if (!resp_out->ack_bit) {
		if (payload_len < dect_phy_mac_pdu_sdu_association_resp_length_get(resp_out)) {
			return false;
		}
		payload_ptr++;
		resp_out->reject_cause = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_4BIT;
		resp_out->reject_time = *payload_ptr & DECT_COMMON_UTILS_BIT_MASK_4BIT;

		return true;
	}
	resp_out->harq_conf_bit = (*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	resp_out->flow_count = (*payload_ptr >> 2) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	resp_out->group_bit = (*payload_ptr++ >> 1) & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	msg_len = dect_phy_mac_pdu_sdu_association_resp_length_get(resp_out);
	if (msg_len > payload_len) {
		return false;
	}

	if (resp_out->harq_conf_bit) {
		resp_out->harq_rx_process_count =
			(*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
		resp_out->max_harq_rx_retransmission_delay =
			*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_5BIT;
		resp_out->harq_tx_process_count =
			(*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
		resp_out->max_harq_tx_retransmission_delay =
			*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_5BIT;
	}
	if (resp_out->flow_count != 7) {
		/* Only the first flow is stored */
		if (resp_out->flow_count > 0) {
			resp_out->flow_id[0] = *payload_ptr & DECT_COMMON_UTILS_BIT_MASK_6BIT;
		}
		payload_ptr += resp_out->flow_count;
	}
	if (resp_out->group_bit) {
		resp_out->group_id = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_7BIT;
		resp_out->resource_tag = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_7BIT;
	}
	return true;
}

uint8_t *dect_phy_mac_pdu_association_control_ie_encode(
	const dect_phy_mac_association_control_ie_t *ie_in, uint8_t *target_ptr)
{
	*target_ptr++ = ((ie_in->cb_m ? 1 : 0) << 7) +
			((ie_in->dl_data_reception & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 4) +
			(ie_in->ul_period & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	return target_ptr;
}

bool dect_phy_mac_pdu_association_control_ie_decode(const uint8_t *payload_ptr,
						    uint32_t payload_len,
						    dect_phy_mac_association_control_ie_t *ie_out)
{
	if (payload_len < DECT_PHY_MAC_ASSOCIATION_CONTROL_IE_LEN) {
		return false;
	}
	ie_out->cb_m = (*payload_ptr >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->dl_data_reception = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	ie_out->ul_period = *payload_ptr & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	/* Reserved: DLdataReception above 80 ms (coded 5) and ULPeriod above 48 hours */
	return ie_out->dl_data_reception <= 5 &&
	       ie_out->ul_period <= DECT_PHY_MAC_ASSOCIATION_CONTROL_UL_PERIOD_MAX;
}

static const uint16_t radio_device_status_durations_ms[] = {
	50, 100, 200, 400, 600, 800, 1000, 1500, 2000, 3000, 4000,
};

uint8_t dect_phy_mac_pdu_radio_device_status_duration_code(uint32_t ms)
{
	for (uint8_t i = 0; i < ARRAY_SIZE(radio_device_status_durations_ms); i++) {
		if (ms <= radio_device_status_durations_ms[i]) {
			return i;
		}
	}
	return ARRAY_SIZE(radio_device_status_durations_ms) - 1;
}

uint32_t dect_phy_mac_pdu_radio_device_status_duration_ms(uint8_t code)
{
	return code < ARRAY_SIZE(radio_device_status_durations_ms) ?
		       radio_device_status_durations_ms[code] : 0;
}

uint8_t *dect_phy_mac_pdu_radio_device_status_ie_encode(
	const dect_phy_mac_radio_device_status_ie_t *ie_in, uint8_t *target_ptr)
{
	*target_ptr++ = ((ie_in->status & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 4) +
			(ie_in->duration & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	return target_ptr;
}

bool dect_phy_mac_pdu_radio_device_status_ie_decode(const uint8_t *payload_ptr,
						    uint32_t payload_len,
						    dect_phy_mac_radio_device_status_ie_t *ie_out)
{
	if (payload_len < DECT_PHY_MAC_RADIO_DEVICE_STATUS_IE_LEN) {
		return false;
	}
	ie_out->status = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	ie_out->duration = *payload_ptr & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	/* Reserved: status flags 0 and 3, and duration codes above 11 */
	return (ie_out->status == DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL ||
		ie_out->status == DECT_PHY_MAC_RADIO_DEVICE_STATUS_NORMAL) &&
	       ie_out->duration <= DECT_PHY_MAC_RADIO_DEVICE_STATUS_DURATION_UNKNOWN;
}

/* Table 6.4.3.3-2: dectScheduledResourceFailure timer, codes 0, 1 and 12 to 15 are reserved */
static const uint16_t resource_alloc_failure_timer_ms[] = {
	0, 0, 20, 50, 100, 200, 500, 1000, 1500, 3000, 4000, 5000,
};

uint32_t dect_phy_mac_pdu_resource_alloc_failure_timer_ms(uint8_t code)
{
	return code < ARRAY_SIZE(resource_alloc_failure_timer_ms) ?
		       resource_alloc_failure_timer_ms[code] : 0;
}

static bool resource_alloc_has_dl(dect_phy_mac_resource_alloc_type_t type)
{
	return type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL ||
	       type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL;
}

static bool resource_alloc_has_ul(dect_phy_mac_resource_alloc_type_t type)
{
	return type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL ||
	       type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL;
}

static bool resource_alloc_repeats(dect_phy_mac_resource_alloc_repeat_t repeat)
{
	return repeat != DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_NONE;
}

static uint16_t resource_alloc_res_len(bool subslot_9bit)
{
	/* Start subslot (8 bits, or 9 bits with an extra octet) and the length type and length */
	return subslot_9bit ? 3 : 2;
}

uint16_t dect_phy_mac_pdu_resource_alloc_ie_length_get(const dect_phy_mac_resource_alloc_ie_t *ie,
						       bool subslot_9bit)
{
	uint16_t len = DECT_PHY_MAC_RESOURCE_ALLOC_RELEASE_IE_LEN;

	if (ie->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE) {
		return len;
	}
	len++; /* Second bitmap octet */
	len += resource_alloc_has_dl(ie->alloc_type) ? resource_alloc_res_len(subslot_9bit) : 0;
	len += resource_alloc_has_ul(ie->alloc_type) ? resource_alloc_res_len(subslot_9bit) : 0;
	len += ie->short_rd_id_present ? 2 : 0;
	len += resource_alloc_repeats(ie->repeat) ? 2 : 0;
	len += ie->sfn_present ? 1 : 0;
	len += ie->channel_present ? 2 : 0;
	len += ie->failure_timer_present ? 1 : 0;

	return len;
}

static uint8_t *resource_alloc_res_encode(const dect_phy_mac_resource_alloc_res_t *res,
					  bool subslot_9bit, uint8_t *target_ptr)
{
	if (subslot_9bit) {
		*target_ptr++ = (res->start_subslot >> 8) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	}
	*target_ptr++ = res->start_subslot & DECT_COMMON_UTILS_BIT_MASK_8BIT;
	*target_ptr++ = ((res->length_in_slots ? 1 : 0) << 7) |
			(res->length & DECT_COMMON_UTILS_BIT_MASK_7BIT);

	return target_ptr;
}

static bool resource_alloc_res_valid(const dect_phy_mac_resource_alloc_res_t *res,
				     bool subslot_9bit)
{
	return res->start_subslot <= (subslot_9bit ? 511 : 255) && res->length > 0 &&
	       res->length <= DECT_PHY_MAC_RESOURCE_ALLOC_MAX_LENGTH;
}

uint8_t *dect_phy_mac_pdu_resource_alloc_ie_encode(const dect_phy_mac_resource_alloc_ie_t *ie_in,
						   bool subslot_9bit, uint8_t *target_ptr)
{
	/* Octets: bits are numbered from the most significant one (Figure 6.4.3.3-1) */
	if (ie_in->alloc_type > DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL) {
		return NULL;
	}
	if (ie_in->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE) {
		*target_ptr++ = 0;
		return target_ptr;
	}
	if (ie_in->repeat > DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_GROUP_SUBSLOTS ||
	    (resource_alloc_repeats(ie_in->repeat) && ie_in->repetition == 0) ||
	    (resource_alloc_has_dl(ie_in->alloc_type) &&
	     !resource_alloc_res_valid(&ie_in->dl, subslot_9bit)) ||
	    (resource_alloc_has_ul(ie_in->alloc_type) &&
	     !resource_alloc_res_valid(&ie_in->ul, subslot_9bit)) ||
	    (ie_in->channel_present && ie_in->channel > 0x1fff) ||
	    (ie_in->failure_timer_present &&
	     dect_phy_mac_pdu_resource_alloc_failure_timer_ms(ie_in->failure_timer) == 0)) {
		return NULL;
	}

	*target_ptr++ = (ie_in->alloc_type << 6) | ((ie_in->add ? 1 : 0) << 5) |
			((ie_in->short_rd_id_present ? 1 : 0) << 4) | (ie_in->repeat << 1) |
			(ie_in->sfn_present ? 1 : 0);
	*target_ptr++ = ((ie_in->channel_present ? 1 : 0) << 7) |
			((ie_in->failure_timer_present ? 1 : 0) << 6);
	if (resource_alloc_has_dl(ie_in->alloc_type)) {
		target_ptr = resource_alloc_res_encode(&ie_in->dl, subslot_9bit, target_ptr);
	}
	if (resource_alloc_has_ul(ie_in->alloc_type)) {
		target_ptr = resource_alloc_res_encode(&ie_in->ul, subslot_9bit, target_ptr);
	}
	if (ie_in->short_rd_id_present) {
		sys_put_be16(ie_in->short_rd_id, target_ptr);
		target_ptr += 2;
	}
	if (resource_alloc_repeats(ie_in->repeat)) {
		*target_ptr++ = ie_in->repetition;
		*target_ptr++ = ie_in->validity;
	}
	if (ie_in->sfn_present) {
		*target_ptr++ = ie_in->sfn_value;
	}
	if (ie_in->channel_present) {
		sys_put_be16(ie_in->channel, target_ptr);
		target_ptr += 2;
	}
	if (ie_in->failure_timer_present) {
		*target_ptr++ = ie_in->failure_timer & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	}

	return target_ptr;
}

bool dect_phy_mac_pdu_resource_alloc_ie_decode(const uint8_t *payload_ptr, uint32_t payload_len,
					       bool subslot_9bit,
					       dect_phy_mac_resource_alloc_ie_t *ie_out)
{
	const uint8_t *end = payload_ptr + payload_len;
	dect_phy_mac_resource_alloc_res_t *res[2] = {NULL, NULL};
	uint8_t res_count = 0;

	memset(ie_out, 0, sizeof(*ie_out));
	if (payload_len < DECT_PHY_MAC_RESOURCE_ALLOC_RELEASE_IE_LEN) {
		return false;
	}
	ie_out->alloc_type = (payload_ptr[0] >> 6) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	if (ie_out->alloc_type == DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE) {
		/* No other fields are present, the other bits are ignored */
		return true;
	}
	if (payload_len < DECT_PHY_MAC_RESOURCE_ALLOC_MIN_IE_LEN) {
		return false;
	}
	ie_out->add = (payload_ptr[0] >> 5) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->short_rd_id_present = (payload_ptr[0] >> 4) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->repeat = (payload_ptr[0] >> 1) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	ie_out->sfn_present = payload_ptr[0] & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->channel_present = (payload_ptr[1] >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->failure_timer_present = (payload_ptr[1] >> 6) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	if (ie_out->repeat > DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_GROUP_SUBSLOTS) {
		return false;
	}
	if (resource_alloc_has_dl(ie_out->alloc_type)) {
		res[res_count++] = &ie_out->dl;
	}
	if (resource_alloc_has_ul(ie_out->alloc_type)) {
		res[res_count++] = &ie_out->ul;
	}
	if (payload_len < dect_phy_mac_pdu_resource_alloc_ie_length_get(ie_out, subslot_9bit)) {
		return false;
	}

	payload_ptr += 2;
	for (uint8_t i = 0; i < res_count; i++) {
		res[i]->start_subslot = 0;
		if (subslot_9bit) {
			res[i]->start_subslot = (*payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_1BIT)
						<< 8;
		}
		res[i]->start_subslot |= *payload_ptr++;
		res[i]->length_in_slots = (*payload_ptr >> 7) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
		res[i]->length = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_7BIT;
	}
	if (ie_out->short_rd_id_present) {
		ie_out->short_rd_id = sys_get_be16(payload_ptr);
		payload_ptr += 2;
	}
	if (resource_alloc_repeats(ie_out->repeat)) {
		ie_out->repetition = *payload_ptr++;
		ie_out->validity = *payload_ptr++;
		if (ie_out->repetition == 0) {
			/* The value 0 is not defined */
			return false;
		}
	}
	if (ie_out->sfn_present) {
		ie_out->sfn_value = *payload_ptr++;
	}
	if (ie_out->channel_present) {
		ie_out->channel = sys_get_be16(payload_ptr) & 0x1fff;
		payload_ptr += 2;
	}
	if (ie_out->failure_timer_present) {
		ie_out->failure_timer = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_4BIT;
		if (dect_phy_mac_pdu_resource_alloc_failure_timer_ms(ie_out->failure_timer) == 0) {
			return false;
		}
	}

	return payload_ptr <= end;
}

#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
dect_phy_mac_sdu_t *dect_phy_mac_pdu_resource_alloc_sdu_alloc(
	const dect_phy_mac_resource_alloc_ie_t *ie)
{
	uint8_t payload[DECT_PHY_MAC_RESOURCE_ALLOC_MAX_IE_LEN];
	dect_phy_mac_sdu_t *sdu;

	if (!dect_phy_mac_pdu_resource_alloc_ie_encode(ie, false, payload)) {
		return NULL;
	}
	sdu = dect_phy_mac_sdu_alloc(0);
	if (!sdu) {
		return NULL;
	}
	sdu->mux_header = (dect_phy_mac_mux_header_t){
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_RESOURCE_ALLOCATION_IE,
		.payload_length = dect_phy_mac_pdu_resource_alloc_ie_length_get(ie, false),
	};
	sdu->message_type = DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE;
	sdu->message.resource_alloc = *ie;

	return sdu;
}

#endif

uint8_t *dect_phy_mac_pdu_sdu_association_rel_encode(const dect_phy_mac_association_rel_t *req_in,
						     uint8_t *target_ptr)
{
	*target_ptr++ = (req_in->rel_cause & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4;

	return target_ptr;
}

bool dect_phy_mac_pdu_sdu_association_rel_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						 dect_phy_mac_association_rel_t *req_out)
{
	if (payload_len < DECT_PHY_MAC_ASSOCIATION_REL_LEN) {
		return false;
	}
	req_out->rel_cause = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_4BIT;

	return true;
}

/**************************************************************************************************/

uint16_t dect_phy_mac_pdu_broadcast_ind_ie_length_get(const dect_phy_mac_broadcast_ind_ie_t *ie)
{
	uint16_t length = DECT_PHY_MAC_BROADCAST_IND_IE_MIN_LEN;

	if (ie->long_id) {
		length += 2;
	}
	if (ie->feedback != DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_NONE) {
		length++;
	}
	return length;
}

bool dect_phy_mac_pdu_broadcast_ind_ie_decode(const uint8_t *payload_ptr, uint32_t payload_len,
					      dect_phy_mac_broadcast_ind_ie_t *ie_out)
{
	if (payload_len < DECT_PHY_MAC_BROADCAST_IND_IE_MIN_LEN) {
		return false;
	}

	ie_out->indication_type = (*payload_ptr >> 5) & DECT_COMMON_UTILS_BIT_MASK_3BIT;
	if (ie_out->indication_type > DECT_PHY_MAC_BROADCAST_IND_TYPE_RA_RESP) {
		return false;
	}
	ie_out->long_id = (*payload_ptr >> 4) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->ack_status = (*payload_ptr >> 3) & DECT_COMMON_UTILS_BIT_MASK_1BIT;
	ie_out->feedback = (*payload_ptr >> 1) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	ie_out->resource_allocation_ie_follows = *payload_ptr++ & DECT_COMMON_UTILS_BIT_MASK_1BIT;

	if (dect_phy_mac_pdu_broadcast_ind_ie_length_get(ie_out) > payload_len) {
		return false;
	}

	if (ie_out->long_id) {
		ie_out->rd_id = dect_common_utils_32bit_be_read(&payload_ptr);
	} else {
		ie_out->rd_id = dect_common_utils_16bit_be_read(&payload_ptr);
	}
	if (ie_out->feedback != DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_NONE) {
		ie_out->mcs_mimo_feedback = *payload_ptr;
	}
	return true;
}

uint8_t *dect_phy_mac_pdu_broadcast_ind_ie_encode(const dect_phy_mac_broadcast_ind_ie_t *ie_in,
						  uint8_t *target_ptr)
{
	*target_ptr++ = ((ie_in->indication_type & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 5) +
			((ie_in->long_id & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 4) +
			((ie_in->ack_status & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 3) +
			((ie_in->feedback & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 1) +
			(ie_in->resource_allocation_ie_follows & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	if (ie_in->long_id) {
		target_ptr = dect_common_utils_32bit_be_write(target_ptr, ie_in->rd_id);
	} else {
		target_ptr = dect_common_utils_16bit_be_write(target_ptr, (uint16_t)ie_in->rd_id);
	}
	if (ie_in->feedback != DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_NONE) {
		*target_ptr++ = ie_in->mcs_mimo_feedback;
	}
	return target_ptr;
}

/**************************************************************************************************/

static bool rd_capability_phy_fields_valid(const uint8_t *phy)
{
	return (phy[1] >> 4) <= 8 && (phy[1] & 0xf) <= 11 &&
	       (phy[2] >> 4) <= 8 && (phy[3] >> 4) <= 6;
}

bool dect_phy_mac_pdu_rd_capability_ie_decode(const uint8_t *payload, uint32_t length,
					    dect_phy_mac_rd_capability_ie_t *ie)
{
	/* TS 103 636-4 V2.2.1, Figure 6.4.3.5-1 and Table 6.4.3.5-1. */
	if (!payload || !ie || length < DECT_PHY_MAC_RD_CAPABILITY_IE_LEN) {
		return false;
	}
	uint8_t additional = payload[0] >> 5;

	if (length < DECT_PHY_MAC_RD_CAPABILITY_IE_LEN + 5U * additional ||
	    !(payload[0] & 0x1f) || (payload[0] & 0x1f) > 4 ||
	    ((payload[1] >> 2) & 3) == 3 || (payload[2] >> 5) > 1 ||
	    ((payload[2] >> 2) & 7) > 4 || !rd_capability_phy_fields_valid(payload + 3)) {
		return false;
	}
	for (uint8_t i = 0; i < additional; i++) {
		const uint8_t *phy = payload + DECT_PHY_MAC_RD_CAPABILITY_IE_LEN + 5U * i;

		if (((phy[0] >> 4) & 7) > 3 || (phy[0] & 0xf) > 5 ||
		    !rd_capability_phy_fields_valid(phy + 1)) {
			return false;
		}
	}
	*ie = (dect_phy_mac_rd_capability_ie_t){
		.release = payload[0] & 0x1f,
		.group_assignment = (payload[1] & BIT(5)) != 0,
		.paging = (payload[1] & BIT(4)) != 0,
		.operating_mode = (payload[1] >> 2) & 3,
		.mesh = (payload[1] & BIT(1)) != 0,
		.scheduled_access = (payload[1] & BIT(0)) != 0,
		.mac_security = payload[2] >> 5,
		.dlc_service_type = (payload[2] >> 2) & 7,
		.power_class = (payload[3] >> 4) & 7,
		.max_nss_for_rx = (payload[3] >> 2) & 3,
		.rx_for_tx_diversity = payload[3] & 3,
		.rx_gain = payload[4] >> 4,
		.max_mcs = payload[4] & 0xf,
		.soft_buffer_size = payload[5] >> 4,
		.harq_process_count = (payload[5] >> 2) & 3,
		.harq_feedback_delay = payload[6] >> 4,
		.dect_delay = (payload[6] & BIT(3)) != 0,
		.half_duplex = (payload[6] & BIT(2)) != 0,
	};
	return true;
}

uint8_t *dect_phy_mac_pdu_rd_capability_ie_encode(const dect_phy_mac_rd_capability_ie_t *ie_in,
						  uint8_t *target_ptr)
{
	/* Number of additional PHY capabilities: 0 */
	*target_ptr++ = ie_in->release & DECT_COMMON_UTILS_BIT_MASK_5BIT;
	*target_ptr++ = ((ie_in->group_assignment & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 5) +
			((ie_in->paging & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 4) +
			((ie_in->operating_mode & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 2) +
			((ie_in->mesh & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 1) +
			(ie_in->scheduled_access & DECT_COMMON_UTILS_BIT_MASK_1BIT);
	*target_ptr++ = ((ie_in->mac_security & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 5) +
			((ie_in->dlc_service_type & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 2);
	*target_ptr++ = ((ie_in->power_class & DECT_COMMON_UTILS_BIT_MASK_3BIT) << 4) +
			((ie_in->max_nss_for_rx & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 2) +
			(ie_in->rx_for_tx_diversity & DECT_COMMON_UTILS_BIT_MASK_2BIT);
	*target_ptr++ = ((ie_in->rx_gain & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
			(ie_in->max_mcs & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	*target_ptr++ = ((ie_in->soft_buffer_size & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
			((ie_in->harq_process_count & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 2);
	*target_ptr++ = ((ie_in->harq_feedback_delay & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) +
			((ie_in->dect_delay & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 3) +
			((ie_in->half_duplex & DECT_COMMON_UTILS_BIT_MASK_1BIT) << 2);
	return target_ptr;
}

uint8_t dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(uint32_t soft_buf_bits)
{
	/* MAC spec: Table 6.4.3.5-1, soft-buffer size */
	static const uint32_t soft_buf_sizes[] = {16000,  25344,  32000,   64000,  128000,
						  256000, 512000, 1024000, 2048000};
	uint8_t field = 0;

	for (uint8_t i = 1; i < ARRAY_SIZE(soft_buf_sizes); i++) {
		if (soft_buf_sizes[i] > soft_buf_bits) {
			break;
		}
		field = i;
	}
	return field;
}

/**************************************************************************************************/

bool dect_phy_mac_pdu_source_routing_decode(const uint8_t *data, uint16_t length,
					   dect_phy_mac_source_routing_t *info)
{
	if (!data || !info || length != DECT_PHY_MAC_SOURCE_ROUTING_LEN ||
	    (data[4] & 0x0f) || data[6] > 19 ||
	    !sys_get_be32(data) || sys_get_be32(data) >= 0xfffffffeU) {
		return false;
	}
	*info = (dect_phy_mac_source_routing_t) {
		.id = sys_get_be32(data), .hop_limit = data[4] >> 4,
		.hop_count = data[5], .validity = data[6],
	};
	return true;
}

bool dect_phy_mac_pdu_access_token_decode(const uint8_t *data, uint16_t length,
					  dect_phy_mac_access_token_t *info)
{
	if (!data || !info || length != DECT_PHY_MAC_ACCESS_TOKEN_LEN) {
		return false;
	}
	info->nonce = sys_get_be32(data);
	return true;
}

bool dect_phy_mac_pdu_route_info_decode(const uint8_t *data, uint16_t length,
				       dect_phy_mac_route_info_t *info)
{
	if (!data || !info || length != DECT_PHY_MAC_ROUTE_INFO_LEN) {
		return false;
	}
	*info = (dect_phy_mac_route_info_t) {
		.sink = sys_get_be32(data),
		.cost = data[4],
		.application_sequence = data[5],
	};
	return true;
}

bool dect_phy_mac_pdu_network_beacon_decode(const uint8_t *data, uint16_t length,
					   dect_phy_mac_network_beacon_t *beacon)
{
	if (!data || !beacon || length < 8 || (data[0] & 0xe0) ||
	    (data[1] >> 4) > DECT_PHY_MAC_NW_BEACON_PERIOD_4000MS ||
	    (data[1] & 0xf) > DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_32000MS ||
	    (data[2] & 0xe0)) {
		return false;
	}
	dect_phy_mac_network_beacon_t value = {
		.max_power_present = (data[0] & BIT(4)) != 0,
		.power_constraint = (data[0] & BIT(3)) != 0,
		.current_channel_present = (data[0] & BIT(2)) != 0,
		.channel_count = data[0] & 3,
		.network_period = data[1] >> 4,
		.cluster_period = data[1] & 0xf,
		.next_channel = sys_get_be16(data + 2),
		.time_to_next = sys_get_be32(data + 4),
	};
	uint16_t needed = 8 + value.max_power_present +
		2 * value.current_channel_present + 2 * value.channel_count;

	if (length != needed || !value.next_channel) {
		return false;
	}
	uint16_t offset = 8;

	if (value.max_power_present) {
		value.max_power = data[offset++];
		if ((value.max_power & 0xf0) || value.max_power <= 3) {
			return false;
		}
	}
	if (value.current_channel_present) {
		value.current_channel = sys_get_be16(data + offset);
		offset += 2;
		if (!value.current_channel || value.current_channel > 0x1fff) {
			return false;
		}
	}
	for (int i = 0; i < value.channel_count; i++, offset += 2) {
		value.channels[i] = sys_get_be16(data + offset);
		if (!value.channels[i] || value.channels[i] > 0x1fff) {
			return false;
		}
	}
	*beacon = value;
	return true;
}

uint16_t dect_phy_mac_pdu_network_beacon_length_get(const dect_phy_mac_network_beacon_t *beacon)
{
	return DECT_PHY_MAC_NETWORK_BEACON_MIN_LEN + beacon->max_power_present +
	       2 * beacon->current_channel_present + 2 * beacon->channel_count;
}

uint8_t *dect_phy_mac_pdu_network_beacon_encode(const dect_phy_mac_network_beacon_t *beacon,
						uint8_t *target_ptr)
{
	/* TS 103 636-4 V2.2.1, Figure 6.4.2.2-1 and Table 6.4.2.2-1 */
	*target_ptr++ = (beacon->max_power_present << 4) | (beacon->power_constraint << 3) |
			(beacon->current_channel_present << 2) | (beacon->channel_count & 3);
	*target_ptr++ = ((beacon->network_period & DECT_COMMON_UTILS_BIT_MASK_4BIT) << 4) |
			(beacon->cluster_period & DECT_COMMON_UTILS_BIT_MASK_4BIT);
	sys_put_be16(beacon->next_channel & 0x1fff, target_ptr);
	target_ptr += 2;
	sys_put_be32(beacon->time_to_next, target_ptr);
	target_ptr += 4;
	if (beacon->max_power_present) {
		*target_ptr++ = beacon->max_power & DECT_COMMON_UTILS_BIT_MASK_4BIT;
	}
	if (beacon->current_channel_present) {
		sys_put_be16(beacon->current_channel & 0x1fff, target_ptr);
		target_ptr += 2;
	}
	for (int i = 0; i < beacon->channel_count; i++) {
		sys_put_be16(beacon->channels[i] & 0x1fff, target_ptr);
		target_ptr += 2;
	}
	return target_ptr;
}

dect_phy_mac_sdu_t *dect_phy_mac_sdu_alloc(uint16_t data_length)
{
	size_t message_size;

	if (data_length > DECT_DATA_MAX_LEN) {
		return NULL;
	}
	message_size = MAX(sizeof(dect_phy_mac_fixed_message_t),
			   offsetof(dect_phy_mac_data_sdu_t, data) + data_length);
	message_size = MAX(message_size, offsetof(dect_phy_mac_common_sdu_t, data) + data_length);

	return dect_phy_mac_mem_calloc(1, offsetof(dect_phy_mac_sdu_t, message) + message_size);
}

uint8_t *dect_phy_mac_pdu_data_sdu_fields_encode(uint8_t *target_ptr, uint8_t dlc_ie_type,
						 uint8_t seg_info, uint16_t seq_nbr,
						 uint16_t seg_offset, const uint8_t *payload,
						 uint16_t payload_length)
{
	bool segmented = dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING ||
			 dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING ||
			 dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION;

	*target_ptr = dlc_ie_type << 4;
	if (segmented) {
		*target_ptr++ |= (seg_info << 2) | ((seq_nbr >> 8) & 3);
		*target_ptr++ = seq_nbr;
		if (seg_info == DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT ||
		    seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT) {
			sys_put_be16(seg_offset, target_ptr);
			target_ptr += 2;
		}
	} else {
		target_ptr++;
	}
	memcpy(target_ptr, payload, payload_length);
	return target_ptr + payload_length;
}

uint8_t *dect_phy_mac_pdu_data_sdu_encode(uint8_t *target_ptr,
					  const dect_phy_mac_mux_header_t *mux_header,
					  const dect_phy_mac_data_sdu_t *data_sdu,
					  const uint8_t *payload)
{
	ARG_UNUSED(mux_header);
	return dect_phy_mac_pdu_data_sdu_fields_encode(target_ptr, data_sdu->dlc_ie_type,
						       data_sdu->seg_info, data_sdu->seq_nbr,
						       data_sdu->seg_offset,
						       payload != NULL ? payload : data_sdu->data,
						       data_sdu->data_length);
}

uint8_t *dect_phy_mac_pdu_padding_encode(uint8_t *target_ptr, uint16_t padding_len)
{
	dect_phy_mac_mux_header_t mux_header;
	dect_phy_mac_sdu_t padding = {
		.message_type = DECT_PHY_MAC_MESSAGE_PADDING,
	};

	if (padding_len == 0) {
		return target_ptr;
	}
	if (padding_len > 2) {
		mux_header.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN;
		mux_header.ie_type = DECT_PHY_MAC_IE_TYPE_PADDING;
		mux_header.payload_length = padding_len - 2;
	} else {
		mux_header.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE;
		mux_header.ie_type = DECT_PHY_MAC_IE_TYPE_PADDING;
		mux_header.payload_length = padding_len - 1;
	}
	padding.mux_header = mux_header;
	padding.message.common_msg.data_length = mux_header.payload_length;
	target_ptr = dect_phy_mac_mux_header_header_encode(&mux_header, target_ptr);
	memset(target_ptr, 0, padding.message.common_msg.data_length);
	return target_ptr + padding.message.common_msg.data_length;
}

uint8_t *dect_phy_mac_pdu_sdus_encode(uint8_t *target_ptr, sys_dlist_t *sdu_input_list)
{
	/* This is expecting that MAC type and common header are written outside of this function */
	dect_phy_mac_sdu_t *sdu_list_item;

	while (!sys_dlist_is_empty(sdu_input_list)) {
		/* Remove 1st item from the list and get the node */
		sys_dnode_t *node = sys_dlist_get(sdu_input_list);

		if (node != NULL) {
			sdu_list_item = CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode);

			/* Encode the MUX header */
			target_ptr = dect_phy_mac_mux_header_header_encode(
				&sdu_list_item->mux_header, target_ptr);
			switch (sdu_list_item->message_type) {
			case DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING: {
				const dect_phy_mac_source_routing_t *info =
					&sdu_list_item->message.source_routing;

				sys_put_be32(info->id, target_ptr);
				target_ptr[4] = info->hop_limit << 4;
				target_ptr[5] = info->hop_count;
				target_ptr[6] = info->validity;
				target_ptr += DECT_PHY_MAC_SOURCE_ROUTING_LEN;
				break;
			}
			case DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN:
				sys_put_be32(sdu_list_item->message.access_token.nonce, target_ptr);
				target_ptr += DECT_PHY_MAC_ACCESS_TOKEN_LEN;
				break;
			case DECT_PHY_MAC_MESSAGE_ROUTE_INFO: {
				const dect_phy_mac_route_info_t *info =
					&sdu_list_item->message.route_info;

				sys_put_be32(info->sink, target_ptr);
				target_ptr[4] = info->cost;
				target_ptr[5] = info->application_sequence;
				target_ptr += DECT_PHY_MAC_ROUTE_INFO_LEN;
				break;
			}
			case DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU: {
				target_ptr = dect_phy_mac_pdu_data_sdu_encode(
					target_ptr, &sdu_list_item->mux_header,
					&sdu_list_item->message.data_sdu, NULL);
				break;
			}
			case DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON:
				/* Encode the Cluster Beacon */
				target_ptr = dect_phy_mac_pdu_sdu_cluster_beacon_encode(
					&sdu_list_item->message.cluster_beacon, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_NETWORK_BEACON:
				target_ptr = dect_phy_mac_pdu_network_beacon_encode(
					&sdu_list_item->message.network_beacon, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ:
				target_ptr = dect_phy_mac_pdu_sdu_association_req_encode(
					&sdu_list_item->message.association_req, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP:
				target_ptr = dect_phy_mac_pdu_sdu_association_resp_encode(
					&sdu_list_item->message.association_resp, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL:
				target_ptr = dect_phy_mac_pdu_sdu_association_rel_encode(
					&sdu_list_item->message.association_rel, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE:
				/* Encode the RACH IE */
				target_ptr = dect_phy_mac_pdu_sdu_random_access_resource_encode(
					&sdu_list_item->message.rach_ie, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE:
				target_ptr = dect_phy_mac_pdu_broadcast_ind_ie_encode(
					&sdu_list_item->message.broadcast_ind, target_ptr);
				break;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
			case DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE: {
				uint8_t *end = dect_phy_mac_pdu_resource_alloc_ie_encode(
					&sdu_list_item->message.resource_alloc, false, target_ptr);

				/* The creator has checked the IE */
				if (end) {
					target_ptr = end;
				}
				break;
			}
#endif
			case DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE:
				/* No payload: the MUX header carries the whole IE */
				break;
			case DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE:
				target_ptr = dect_phy_mac_pdu_rd_capability_ie_encode(
					&sdu_list_item->message.rd_capability, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_ASSOCIATION_CONTROL_IE:
				target_ptr = dect_phy_mac_pdu_association_control_ie_encode(
					&sdu_list_item->message.association_control, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE:
				target_ptr = dect_phy_mac_pdu_radio_device_status_ie_encode(
					&sdu_list_item->message.radio_status, target_ptr);
				break;
			case DECT_PHY_MAC_MESSAGE_PADDING:
				/* Encode the padding,
				 * shall be encoded when needed to end separately
				 */
				memcpy(target_ptr, sdu_list_item->message.common_msg.data,
				       sdu_list_item->message.common_msg.data_length);
				target_ptr += sdu_list_item->message.common_msg.data_length;
				break;
			case DECT_PHY_MAC_MESSAGE_ESCAPE:
				/* Encode the escape */
				memcpy(target_ptr, sdu_list_item->message.common_msg.data,
				       sdu_list_item->message.common_msg.data_length);
				target_ptr += sdu_list_item->message.common_msg.data_length;
				break;
			default:
				/* Encode the unknown */
				memcpy(target_ptr, sdu_list_item->message.common_msg.data,
				       sdu_list_item->message.common_msg.data_length);
				target_ptr += sdu_list_item->message.common_msg.data_length;
				break;
			}

			dect_phy_mac_mem_free(sdu_list_item);
		}
	}
	return target_ptr;
}

/* DLC spec: ch. 5.3.3: DLC service type 1/2/3 header without a routing header: segmentation
 * indication, sequence number and, for the last and middle segments, segmentation offset.
 * Returns the header length, or -EINVAL if the SDU is too short.
 */
static int dect_phy_mac_pdu_dlc_serv_1_header_decode(const uint8_t *sdu_ptr, uint16_t sdu_len,
						     dect_phy_mac_data_sdu_t *data_sdu)
{
	int header_len = DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING_LEN;

	if (sdu_len < header_len) {
		return -EINVAL;
	}
	data_sdu->seg_info = (sdu_ptr[0] >> 2) & DECT_COMMON_UTILS_BIT_MASK_2BIT;
	data_sdu->seq_nbr = ((sdu_ptr[0] & DECT_COMMON_UTILS_BIT_MASK_2BIT) << 8) | sdu_ptr[1];
	if (data_sdu->seg_info == DECT_PHY_MAC_DLC_SI_LAST_SEGMENT ||
	    data_sdu->seg_info == DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT) {
		header_len += DECT_PHY_MAC_DLC_SEGMENTATION_OFFSET_LEN;
		if (sdu_len < header_len) {
			return -EINVAL;
		}
		data_sdu->seg_offset = (sdu_ptr[2] << 8) | sdu_ptr[3];
	}
	return header_len;
}

bool dect_phy_mac_pdu_sdus_decode(uint8_t *payload_ptr, uint32_t payload_len, sys_dlist_t *sdu_list)
{
	uint8_t *sdu_ptr = payload_ptr;
	uint8_t *pdu_end_ptr = payload_ptr + payload_len;
	uint32_t remaining_len = payload_len;
	uint32_t sdu_count = 0;
	bool handled = false;

	while (sdu_ptr < pdu_end_ptr) {
		dect_phy_mac_mux_header_t mux_header;

		if (!dect_phy_mac_pdu_mux_header_decode(sdu_ptr, remaining_len, &mux_header)) {
			printk("Failed to decode MAC MUX header\n");
			return false;
		}
		if (++sdu_count > DECT_PHY_MAC_PDU_MAX_SDUS) {
			printk("Over %d SDUs in a MAC PDU\n", DECT_PHY_MAC_PDU_MAX_SDUS);
			return false;
		}

		/* Add SDU to list */
		dect_phy_mac_sdu_t *sdu_list_item =
			dect_phy_mac_sdu_alloc(mux_header.payload_length);

		if (sdu_list_item == NULL) {
			printk("No memory to decode SDUs!\n");
			return false;
		}

		sdu_list_item->mux_header = mux_header;

		if (mux_header.mac_ext == DECT_PHY_MAC_EXT_SHORT_IE) {
			/* Short IE types are 5-bit values of their own (MAC spec: Tables 6.3.4-3
			 * and 6.3.4-4) and overlap with the 6-bit IE types.
			 */
			if (mux_header.payload_length == 1 &&
			    mux_header.ie_type ==
				    DECT_PHY_MAC_IE_TYPE_1BYTE_ASSOCIATION_CONTROL_IE) {
				if (!dect_phy_mac_pdu_association_control_ie_decode(
					    mux_header.payload_ptr, mux_header.payload_length,
					    &sdu_list_item->message.association_control)) {
					printk("Failed to decode Association Control IE\n");
					dect_phy_mac_mem_free(sdu_list_item);
					return false;
				}
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_ASSOCIATION_CONTROL_IE;
				goto sdu_decoded;
			}
			if (mux_header.payload_length == 1 &&
			    mux_header.ie_type == DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE) {
				if (!dect_phy_mac_pdu_radio_device_status_ie_decode(
					    mux_header.payload_ptr, mux_header.payload_length,
					    &sdu_list_item->message.radio_status)) {
					printk("Failed to decode Radio Device Status IE\n");
					dect_phy_mac_mem_free(sdu_list_item);
					return false;
				}
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE;
				goto sdu_decoded;
			}
			if (mux_header.payload_length == 0 &&
			    mux_header.ie_type == DECT_PHY_MAC_IE_TYPE_0BYTE_KEEP_ALIVE_IE) {
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE;
			} else if (mux_header.ie_type == DECT_PHY_MAC_IE_TYPE_0BYTE_PADDING) {
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_PADDING;
			} else {
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
			}
			sdu_list_item->message.common_msg.data_length = mux_header.payload_length;
			if (mux_header.payload_length > 0) {
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			}
			goto sdu_decoded;
		}

		switch (sdu_list_item->mux_header.ie_type) {
		/* Only supported types */
		case DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE:
			if (!dect_phy_mac_pdu_rd_capability_ie_decode(
				    mux_header.payload_ptr, mux_header.payload_length,
				    &sdu_list_item->message.rd_capability)) {
				printk("Failed to decode RD Capability IE\n");
				dect_phy_mac_mem_free(sdu_list_item);
				return false;
			}
			sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE;
			break;
		case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1:
		case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW2:
		case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW3:
		case DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4:
		case DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1:
		case DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW2: {
			uint16_t data_length;
			uint8_t *sdu_ptr = (uint8_t *)mux_header.payload_ptr;
			dect_phy_mac_data_sdu_t *data_sdu;
			uint8_t dlc_ie_type;

			/* Require room for DLC header, cap SDU size,
			 * and stay within the MAC PDU.
			 */
			if (mux_header.payload_length <
			    DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING_LEN) {
				printk("Invalid data SDU payload length\n");
				dect_phy_mac_mem_free(sdu_list_item);
				return false;
			}

			data_length = mux_header.payload_length -
				      DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING_LEN;
			if (data_length > DECT_DATA_MAX_LEN) {
				printk("Data SDU payload too long\n");
				dect_phy_mac_mem_free(sdu_list_item);
				return false;
			}

			if (sdu_ptr + data_length > pdu_end_ptr) {
				printk("Data SDU payload exceeds PDU length\n");
				dect_phy_mac_mem_free(sdu_list_item);
				return false;
			}

			dlc_ie_type = sdu_ptr[0] >> 4; /* DLC spec: ch. 5.3.2 */

			data_sdu = &sdu_list_item->message.data_sdu;
			data_sdu->seg_info = DECT_PHY_MAC_DLC_SI_COMPLETE;
			data_sdu->seq_nbr = 0;
			data_sdu->seg_offset = 0;
			if (dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING ||
			    dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING ||
			    dlc_ie_type == DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION) {
				int header_len = dect_phy_mac_pdu_dlc_serv_1_header_decode(
					sdu_ptr, mux_header.payload_length, data_sdu);

				if (header_len < 0) {
					printk("Invalid segmented DLC SDU length\n");
					dect_phy_mac_mem_free(sdu_list_item);
					return false;
				}
				data_length = mux_header.payload_length - header_len;
				sdu_ptr += header_len;
			} else {
				sdu_ptr += DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING_LEN;
			}

			data_sdu->dlc_ie_type = dlc_ie_type;
			sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU;
			data_sdu->data_length = data_length;
			memcpy(data_sdu->data, sdu_ptr, data_length);
			break;
		}

		case DECT_PHY_MAC_IE_TYPE_SOURCE_ROUTING:
			handled = dect_phy_mac_pdu_source_routing_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.source_routing);
			sdu_list_item->message_type = handled ?
				DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING :
				DECT_PHY_MAC_MESSAGE_TYPE_NONE;
			if (!handled) {
				printk("Failed to decode Source Routing IE\n");
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE:
			handled = dect_phy_mac_pdu_access_token_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.access_token);
			sdu_list_item->message_type = handled ? DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN :
				DECT_PHY_MAC_MESSAGE_TYPE_NONE;
			if (!handled) {
				printk("Failed to decode Access Token IE\n");
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE:
			handled = dect_phy_mac_pdu_route_info_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.route_info);
			sdu_list_item->message_type = handled ? DECT_PHY_MAC_MESSAGE_ROUTE_INFO :
				DECT_PHY_MAC_MESSAGE_TYPE_NONE;
			if (!handled) {
				printk("Failed to decode Route Info IE\n");
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_NETWORK_BEACON:
			handled = dect_phy_mac_pdu_network_beacon_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.network_beacon);
			sdu_list_item->message_type =
				handled ? DECT_PHY_MAC_MESSAGE_NETWORK_BEACON :
					  DECT_PHY_MAC_MESSAGE_TYPE_NONE;
			if (!handled) {
				printk("Failed to decode Network Beacon\n");
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON:
			handled = dect_phy_mac_pdu_sdu_cluster_beacon_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.cluster_beacon);
			if (!handled) {
				printk("Failed to decode Cluster Beacon\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON;
			}

			break;
		case DECT_PHY_MAC_IE_TYPE_RANDOM_ACCESS_RESOURCE_IE:
			handled = dect_phy_mac_sdu_random_access_resource_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.rach_ie);

			if (!handled) {
				printk("Failed to decode RACH IE\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE;
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_BROADCAST_IND_IE:
			handled = dect_phy_mac_pdu_broadcast_ind_ie_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.broadcast_ind);
			if (!handled) {
				printk("Failed to decode Broadcast Indication IE\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE;
			}
			break;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
		case DECT_PHY_MAC_IE_TYPE_RESOURCE_ALLOCATION_IE:
			handled = dect_phy_mac_pdu_resource_alloc_ie_decode(
				mux_header.payload_ptr, mux_header.payload_length, false,
				&sdu_list_item->message.resource_alloc);
			if (!handled) {
				printk("Failed to decode Resource Allocation IE\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE;
			}
			break;
#endif
		case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REQ:
			handled = dect_phy_mac_pdu_sdu_association_req_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.association_req);
			if (!handled) {
				printk("Failed to decode Association Request message\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ;
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_RESP:
			handled = dect_phy_mac_pdu_sdu_association_resp_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.association_resp);
			if (!handled) {
				printk("Failed to decode Association Response message\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP;
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL:
			handled = dect_phy_mac_pdu_sdu_association_rel_decode(
				mux_header.payload_ptr, mux_header.payload_length,
				&sdu_list_item->message.association_rel);
			if (!handled) {
				printk("Failed to decode Association Release message\n");
				sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
				sdu_list_item->message.common_msg.data_length =
					mux_header.payload_length;
				memcpy(sdu_list_item->message.common_msg.data,
				       mux_header.payload_ptr, mux_header.payload_length);
			} else {
				sdu_list_item->message_type =
					DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL;
			}
			break;
		case DECT_PHY_MAC_IE_TYPE_PADDING:
			sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_PADDING;
			sdu_list_item->message.common_msg.data_length = mux_header.payload_length;
			memcpy(sdu_list_item->message.common_msg.data, mux_header.payload_ptr,
			       mux_header.payload_length);
			break;
		case DECT_PHY_MAC_IE_TYPE_ESCAPE:
			sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_ESCAPE;
			sdu_list_item->message.common_msg.data_length = mux_header.payload_length;
			memcpy(sdu_list_item->message.common_msg.data, mux_header.payload_ptr,
			       mux_header.payload_length);
			break;
		default:
			sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_TYPE_NONE;
			sdu_list_item->message.common_msg.data_length = mux_header.payload_length;
			memcpy(sdu_list_item->message.common_msg.data, mux_header.payload_ptr,
			       mux_header.payload_length);
			break;
		}

sdu_decoded:
		sys_dlist_append(sdu_list, &sdu_list_item->dnode);

		sdu_ptr += dect_phy_mac_pdu_mux_header_length_get(&mux_header);
		sdu_ptr += mux_header.payload_length;
		remaining_len = pdu_end_ptr - sdu_ptr;
	}

	return true;
}

/**************************************************************************************************/

int dect_phy_mac_pdu_nw_beacon_period_in_ms(dect_phy_mac_nw_beacon_period_t period)
{
	switch (period) {
	case DECT_PHY_MAC_NW_BEACON_PERIOD_50MS:
		return 50;
	case DECT_PHY_MAC_NW_BEACON_PERIOD_100MS:
		return 100;
	case DECT_PHY_MAC_NW_BEACON_PERIOD_500MS:
		return 500;
	case DECT_PHY_MAC_NW_BEACON_PERIOD_1000MS:
		return 1000;
	case DECT_PHY_MAC_NW_BEACON_PERIOD_1500MS:
		return 1500;
	case DECT_PHY_MAC_NW_BEACON_PERIOD_2000MS:
		return 2000;
	case DECT_PHY_MAC_NW_BEACON_PERIOD_4000MS:
		return 4000;
	default:
		return -1;
	}
}

int dect_phy_mac_pdu_cluster_beacon_period_in_ms(dect_phy_mac_cluster_beacon_period_t period)
{
	switch (period) {
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_10MS:
		return 10;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_50MS:
		return 50;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_100MS:
		return 100;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_500MS:
		return 500;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS:
		return 1000;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1500MS:
		return 1500;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS:
		return 2000;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_4000MS:
		return 4000;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_8000MS:
		return 8000;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_16000MS:
		return 16000;
	case DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_32000MS:
		return 32000;
	default:
		return -1;
	}
}

/**************************************************************************************************/

const char *
dect_phy_mac_pdu_cluster_beacon_repeat_string_get(dect_phy_mac_rach_repeat_type_t repeat)
{
	switch (repeat) {
	case DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE:
		return "Single allocation - no repetition and validity fields";
	case DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES:
		return "Repeated in the following frames as in repetition and validity fields";
	case DECT_PHY_MAC_RA_REPEAT_TYPE_SUBSLOTS:
		return "Repeated in the following subslots as in repetition and validity fields";
	case DECT_PHY_MAC_RA_REPEAT_TYPE_RESERVED:
		return "Reserved.";
	default:
		return "Unknown";
	}
}

/**************************************************************************************************/

const char *dect_phy_mac_pdu_association_req_setup_cause_string_get(
	dect_phy_mac_association_setup_cause_ie_t setup_cause)
{
	switch (setup_cause) {
	case DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT:
		return "Initial association.";
	case DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_NEW_SET_OF_FLOWS:
		return "Association to request new set of flows.";
	case DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_MOBILITY:
		return "Association due to mobility.";
	case DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_AFTER_ERROR:
		return "Re-association after error.";
	case DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_CHANNEL:
		return "Change of own operating channel.";
	case DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE:
		return "Change operating mode.";
	case DECT_PHY_MAC_ASSOCIATIONP_CAUSE_PAGING_RESP:
		return "Paging response.";

	default:
		return "Unknown";
	}
}

const char *dect_phy_mac_dlc_pdu_ie_type_string_get(int type)
{
	switch (type) {
	case DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITH_ROUTING:
		return "Data: DLC Service type 0 with a routing header";
	case DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING:
		return "Data: DLC Service type 0 without a routing header";
	case DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING:
		return "Data: DLC Service type 1 or 2 or 3 with a routing header";
	case DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING:
		return "Data: DLC Service type 1 or 2 or 3 without a routing header";
	case DECT_PHY_MAC_DLC_IE_TYPE_TIMERS_CONF:
		return "DLC Timers configuration control IE";
	case DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_EXTENSION:
		return "Data: DLC Service type 0 with extension header";
	case DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION:
		return "Data: DLC Service type 1 with extension header";
	case DECT_PHY_MAC_DLC_IE_TYPE_ESCAPE:
		return "DLC escape";
	default:
		return "Unknown DLC IE type";
	}
}

const char *dect_phy_mac_dlc_seg_info_string_get(int seg_info)
{
	switch (seg_info) {
	case DECT_PHY_MAC_DLC_SI_COMPLETE:
		return "complete SDU";
	case DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT:
		return "first segment";
	case DECT_PHY_MAC_DLC_SI_LAST_SEGMENT:
		return "last segment";
	case DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT:
		return "middle segment";
	default:
		return "Unknown";
	}
}

const char *
dect_phy_mac_pdu_association_rel_cause_string_get(dect_phy_mac_association_rel_cause_t rel_cause)
{
	switch (rel_cause) {
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION:
		return "Connection termination.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_MOBILITY:
		return "Mobility.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY:
		return "Long Inactivity.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_INCOMPATIBLE_CONFIG:
		return "Incompatible Configuration.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NO_HW_RESOURCES:
		return "No sufficient HW/memory resource.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NO_RADIO_RESOURCES:
		return "No sufficient radio resources.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_BAD_RADIO_QUALITY:
		return "Bad radio quality.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_SECURITY_ERROR:
		return "Security error.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_PT_SIDE_SHORT_RD_ID_CONFLICT:
		return "Short RD ID Conflict detected in PT side.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_FT_SIDE_SHORT_RD_ID_CONFLICT:
		return "Short RD ID Conflict detected in FT side.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_ASOCIATED_PT:
		return "Not associated PT.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_ASOCIATED_FT:
		return "Not associated FT.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_IN_FT_MODE:
		return "Not operating in FT mode.";
	case DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_OTHER_ERROR:
		return "Other error.";

	default:
		return "Unknown";
	}
}

int dect_phy_mac_pdu_sdu_list_add_padding(
	uint8_t **pdu_ptr, sys_dlist_t *sdu_list, uint8_t padding_len)
{
	if (sdu_list == NULL) {
		return -EINVAL;
	}

	if (padding_len == 0) {
		/* Nothing to do here */
		return 0;
	}

	dect_phy_mac_mux_header_t mux_header = {
		.mac_ext = DECT_PHY_MAC_EXT_8BIT_LEN,
		.ie_type = DECT_PHY_MAC_IE_TYPE_PADDING,
		.payload_length = padding_len - 2,
	};

	if (padding_len > 2) {
		mux_header.payload_length = padding_len - 2;

	} else {
		mux_header.mac_ext = DECT_PHY_MAC_EXT_SHORT_IE;
		mux_header.payload_length = padding_len - 1;
	}

	dect_phy_mac_sdu_t *padding_sdu_list_item =
		dect_phy_mac_sdu_alloc(mux_header.payload_length);

	if (padding_sdu_list_item == NULL) {
		return -ENOMEM;
	}
	padding_sdu_list_item->mux_header = mux_header;
	padding_sdu_list_item->message_type = DECT_PHY_MAC_MESSAGE_PADDING;
	padding_sdu_list_item->message.common_msg.data_length = mux_header.payload_length;

	sys_dlist_append(sdu_list, &padding_sdu_list_item->dnode);
	*pdu_ptr = dect_phy_mac_pdu_sdus_encode(*pdu_ptr, sdu_list);

	return 0;
}

void dect_phy_mac_pdu_sdu_list_free(sys_dlist_t *sdus)
{
	sys_dnode_t *node;

	while ((node = sys_dlist_get(sdus)) != NULL) {
		dect_phy_mac_mem_free(CONTAINER_OF(node, dect_phy_mac_sdu_t, dnode));
	}
}
