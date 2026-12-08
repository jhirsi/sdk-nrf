/*
 * Copyright (c) 2024 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#ifndef DECT_PHY_MAC_PDU_H
#define DECT_PHY_MAC_PDU_H

#include <zephyr/kernel.h>
#include "dect_common.h"

/******************************************************************************/

/* MAC spec: ETSI TS 103 636-4 v1.5.1 */

/* MAC spec: Table 6.3.2-1: MAC Security */
typedef enum {
	DECT_PHY_MAC_SECURITY_NOT_USED = 0,	/* 0b00 */
	DECT_PHY_MAC_SECURITY_USED = 1,		/* 0b01 */
	DECT_PHY_MAC_SECURITY_USED_WITH_IE = 2, /* 0b10 */
	DECT_PHY_MAC_SECURITY_RESERVED = 3,	/* 0b11 */
} dect_phy_mac_security_t;

/* MAC spec: Table 6.3.2-2: MAC header Type field */
typedef enum {
	DECT_PHY_MAC_HEADER_TYPE_PDU = 0,	/* 0b0000 */
	DECT_PHY_MAC_HEADER_TYPE_BEACON = 1,	/* 0b0001 */
	DECT_PHY_MAC_HEADER_TYPE_UNICAST = 2,	/* 0b0010 */
	DECT_PHY_MAC_HEADER_TYPE_BROADCAST = 3, /* 0b0011 */
	DECT_PHY_MAC_HEADER_ESCAPE = 15,	/* 0b1111 */
} dect_phy_mac_header_type_t;

/* MAC spec: 6.3.2, MAC Header type */
typedef struct {
	uint8_t version;
	uint8_t security;
	dect_phy_mac_header_type_t type;
} dect_phy_mac_type_header_t;

/* MAC spec: 6.3.3, MAC Common header */
typedef struct {
	dect_phy_mac_header_type_t type;
	uint16_t reset;
	uint16_t seq_nbr;

	uint32_t transmitter_id;
	uint32_t receiver_id;
	uint32_t nw_id;
} dect_phy_mac_common_header_t;

/* Defines for header sizes (type+common headers) */
#define DECT_PHY_MAC_PDU_HEADER_SIZE	   3
#define DECT_PHY_MAC_BEACON_HEADER_SIZE	   8
#define DECT_PHY_MAC_UNICAST_HEADER_SIZE   11
#define DECT_PHY_MAC_BROADCAST_HEADER_SIZE 7

/******************************************************************************/

/* MAC spec: Table 6.3.4-1: MAC extension field encoding */
typedef enum {
	DECT_PHY_MAC_EXT_NO_LENGTH = 0, /* 0b00 */
	DECT_PHY_MAC_EXT_8BIT_LEN = 1,	/* 0b01 */
	DECT_PHY_MAC_EXT_16BIT_LEN = 2, /* 0b10 */
	DECT_PHY_MAC_EXT_SHORT_IE = 3,	/* 0b11 */
} dect_phy_mac_ext_field_t;

typedef enum {
	/* MAC spec, Table 6.3.4-2: IE type field encoding
	 * for MAC Extension field encoding 00, 01, 10
	 */
	DECT_PHY_MAC_IE_TYPE_PADDING = 0,		       /* 0b000000 */
	DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW1 = 1, /* 0b000001 */
	DECT_PHY_MAC_IE_TYPE_HIGHER_LAYER_SIGNALING_FLOW2 = 2, /* 0b000010 */
	DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW1 = 3,	       /* 0b000011 */
	DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW2 = 4,	       /* 0b000100 */
	DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW3 = 5,	       /* 0b000101 */
	DECT_PHY_MAC_IE_TYPE_USER_PLANE_DATA_FLOW4 = 6,	       /* 0b000110 */
	/* Reserved */
	DECT_PHY_MAC_IE_TYPE_NETWORK_BEACON = 8,	     /* 0b001000 */
	DECT_PHY_MAC_IE_TYPE_CLUSTER_BEACON = 9,	     /* 0b001001 */
	DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REQ = 10,	     /* 0b001010 */
	DECT_PHY_MAC_IE_TYPE_ASSOCIATION_RESP = 11,	     /* 0b001011 */
	DECT_PHY_MAC_IE_TYPE_ASSOCIATION_REL = 12,	     /* 0b001100 */
	DECT_PHY_MAC_IE_TYPE_RECONFIG_REQ = 13,		     /* 0b001101 */
	DECT_PHY_MAC_IE_TYPE_RECONFIG_RESP = 14,	     /* 0b001110 */
	DECT_PHY_MAC_IE_TYPE_ADDITIONAL_MAC_MESSAGES = 15,   /* 0b001111 */
	DECT_PHY_MAC_IE_TYPE_SECURITY_INFO_IE = 16,	     /* 0b010000 */
	DECT_PHY_MAC_IE_TYPE_ROUTE_INFO_IE = 17,	     /* 0b010001 */
	DECT_PHY_MAC_IE_TYPE_RESOURCE_ALLOCATION_IE = 18,    /* 0b010010 */
	DECT_PHY_MAC_IE_TYPE_RANDOM_ACCESS_RESOURCE_IE = 19, /* 0b010011 */
	DECT_PHY_MAC_IE_TYPE_RD_CAPABILITY_IE = 20,	     /* 0b010100 */
	DECT_PHY_MAC_IE_TYPE_NEIGHBOURING_IE = 21,	     /* 0b010101 */
	DECT_PHY_MAC_IE_TYPE_BROADCAST_IND_IE = 22,	     /* 0b010110 */
	DECT_PHY_MAC_IE_TYPE_GROUP_ASSIGNMENT_IE = 23,	     /* 0b010111 */
	DECT_PHY_MAC_IE_TYPE_LOAD_INFO_IE = 24,		     /* 0b011000 */
	DECT_PHY_MAC_IE_TYPE_MEASUREMENT_REPORT = 25,	     /* 0b011001 */
	DECT_PHY_MAC_IE_TYPE_SOURCE_ROUTING = 26,
	/* 27 Joining Beacon message and 28 Joining Information IE are not supported */
	DECT_PHY_MAC_IE_TYPE_ACCESS_TOKEN_IE = 29,	     /* 0b011101 */
	/* Reserved */
	DECT_PHY_MAC_IE_TYPE_ESCAPE = 62,    /* 0b111110 */
	DECT_PHY_MAC_IE_TYPE_EXTENSION = 63, /* 0b111111 */

	/* MAC spec, Table 6.3.4-3: IE type field encoding
	 * for MAC extension field encoding 11 and payload length 0 byte
	 */
	DECT_PHY_MAC_IE_TYPE_0BYTE_PADDING = 0,	      /* 0b00000 */
	DECT_PHY_MAC_IE_TYPE_0BYTE_CONFIG_REQ_IE = 1, /* 0b00001 */
	DECT_PHY_MAC_IE_TYPE_0BYTE_KEEP_ALIVE_IE = 2, /* 0b00010 */
	/* Reserved */
	DECT_PHY_MAC_IE_TYPE_0BYTE_SECURITY_INFO_IE = 16, /* 0b10000 */
	DECT_PHY_MAC_IE_TYPE_0BYTE_ESCAPE = 30,		  /* 0b11110 */

	/* MAC spec, Table 6.3.4-4: IE type field encoding
	 * for MAC extension field encoding 11 and payload length 1 byte
	 */
	DECT_PHY_MAC_IE_TYPE_1BYTE_PADDING = 0,		    /* 0b00000 */
	DECT_PHY_MAC_IE_TYPE_1BYTE_RADIO_DEV_STATUS_IE = 1, /* 0b00001 */
	DECT_PHY_MAC_IE_TYPE_1BYTE_ASSOCIATION_CONTROL_IE = 3, /* 0b00011 */
	/* Reserved */
	DECT_PHY_MAC_IE_TYPE_1BYTE_ESCAPE = 30, /* 0b11110 */
} dect_phy_mac_ie_type_t;

/* DLC spec: Table 5.3.1-1: DLC IE Type coding */
typedef enum {
	DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITH_ROUTING = 0,    /* 0b0000 */
	DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING = 1, /* 0b0001 */
	DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITH_ROUTING = 2,    /* 0b0010 */
	DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING = 3, /* 0b0011 */
	DECT_PHY_MAC_DLC_IE_TYPE_TIMERS_CONF = 4,	     /* 0b0100 */
	DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_EXTENSION = 5,
	DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_EXTENSION = 6,
	DECT_PHY_MAC_DLC_IE_TYPE_ESCAPE = 14,		     /* 0b1110 */
} dect_phy_dlc_ie_type_t;
#define DECT_PHY_MAC_DLC_IE_TYPE_SERV_0_WITHOUT_ROUTING_LEN (1)
#define DECT_PHY_MAC_DLC_IE_TYPE_SERV_1_WITHOUT_ROUTING_LEN (2)
#define DECT_PHY_MAC_DLC_SEGMENTATION_OFFSET_LEN	    (2)

/* DLC spec: Table 5.3.3-1: Segmentation indication */
typedef enum {
	DECT_PHY_MAC_DLC_SI_COMPLETE = 0,	/* 0b00: complete higher layer SDU */
	DECT_PHY_MAC_DLC_SI_FIRST_SEGMENT = 1,	/* 0b01 */
	DECT_PHY_MAC_DLC_SI_LAST_SEGMENT = 2,	/* 0b10 */
	DECT_PHY_MAC_DLC_SI_MIDDLE_SEGMENT = 3, /* 0b11: neither first nor last */
} dect_phy_dlc_seg_info_t;

/* MAC spec: ch. 6.3.4: MAC multiplexing header */
typedef struct {
	dect_phy_mac_ext_field_t mac_ext;
	dect_phy_mac_ie_type_t ie_type;
	uint8_t ie_ext; /* Used only when mac_ext = b10 (option 'f') */
	uint16_t payload_length;

	const uint8_t *payload_ptr;
} dect_phy_mac_mux_header_t;

/******************************************************************************/

/* MAC spec: ch 6.4.2: MAC messages (set according to mux_header.ie_type )
 * Only supported MAC messages and IEs.
 */
typedef enum {
	DECT_PHY_MAC_MESSAGE_TYPE_DATA_SDU,
	DECT_PHY_MAC_MESSAGE_TYPE_CLUSTER_BEACON,
	DECT_PHY_MAC_MESSAGE_ROUTE_INFO,
	DECT_PHY_MAC_MESSAGE_SOURCE_ROUTING,
	DECT_PHY_MAC_MESSAGE_ACCESS_TOKEN,
	DECT_PHY_MAC_MESSAGE_NETWORK_BEACON,
	DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REQ,
	DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_RESP,
	DECT_PHY_MAC_MESSAGE_TYPE_ASSOCIATION_REL,

	DECT_PHY_MAC_MESSAGE_RANDOM_ACCESS_RESOURCE_IE,
	DECT_PHY_MAC_MESSAGE_BROADCAST_IND_IE,
	DECT_PHY_MAC_MESSAGE_KEEP_ALIVE_IE,
	DECT_PHY_MAC_MESSAGE_RD_CAPABILITY_IE,
	DECT_PHY_MAC_MESSAGE_ASSOCIATION_CONTROL_IE,
	DECT_PHY_MAC_MESSAGE_RADIO_DEVICE_STATUS_IE,
	DECT_PHY_MAC_MESSAGE_RESOURCE_ALLOCATION_IE,
	DECT_PHY_MAC_MESSAGE_ESCAPE,

	DECT_PHY_MAC_MESSAGE_PADDING,

	DECT_PHY_MAC_MESSAGE_TYPE_NONE,
} dect_phy_mac_message_type_t;

/* MAC spec: Table 6.4.2.2-1: Network Beacon period */
typedef enum {
	DECT_PHY_MAC_NW_BEACON_PERIOD_50MS = 0,
	DECT_PHY_MAC_NW_BEACON_PERIOD_100MS = 1,
	DECT_PHY_MAC_NW_BEACON_PERIOD_500MS = 2,
	DECT_PHY_MAC_NW_BEACON_PERIOD_1000MS = 3,
	DECT_PHY_MAC_NW_BEACON_PERIOD_1500MS = 4,
	DECT_PHY_MAC_NW_BEACON_PERIOD_2000MS = 5,
	DECT_PHY_MAC_NW_BEACON_PERIOD_4000MS = 6,
	/* rest are reserved */
} dect_phy_mac_nw_beacon_period_t;

/* MAC spec: Table 6.4.2.2-1: Cluster Beacon period */
typedef enum {
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_10MS = 0,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_50MS = 1,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_100MS = 2,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_500MS = 3,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1000MS = 4,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_1500MS = 5,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_2000MS = 6,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_4000MS = 7,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_8000MS = 8,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_16000MS = 9,
	DECT_PHY_MAC_CLUSTER_BEACON_PERIOD_32000MS = 10,
	/* rest are reserved */
} dect_phy_mac_cluster_beacon_period_t;

#define DECT_PHY_MAC_CLUSTER_BEACON_MIN_LEN (4)
/* TS 103 636-4 V2.2.1, Table 6.2.1-3b: Clusters Max TX Power codes 0000 to 0011 are
 * reserved, so -12 dBm (0100) is the lowest value; the higher codes match Table 6.2.1-3a.
 */
#define DECT_PHY_MAC_CLUSTER_MAX_TX_POWER_MIN_DBM (-12)
#define DECT_PHY_MAC_CLUSTER_MAX_TX_POWER_MIN_CODE (4)
typedef struct {
	uint8_t system_frame_number;
	uint8_t tx_pwr_bit;
	uint8_t pwr_const_bit;
	uint8_t frame_offset_bit;
	uint8_t next_channel_bit;
	uint8_t time_to_next_next;

	dect_phy_mac_nw_beacon_period_t nw_beacon_period;
	dect_phy_mac_cluster_beacon_period_t cluster_beacon_period;
	uint8_t count_to_trigger : 4, /* coded value */
		relative_quality : 2, /* coded value */
		min_quality : 2	     /* coded value */
		;

	uint8_t max_phy_tx_power; /* MAC spec: Table 6.2.1-3b */
	uint16_t frame_offset;
	uint16_t next_cluster_channel;
	uint32_t time_to_next;
	/* The Beacon Nonce of an Access Token IE that follows a plain-text beacon (clause 5.8.2) */
	bool token_present;
	uint32_t token_nonce;
} dect_phy_mac_cluster_beacon_t;

#define DECT_PHY_MAC_ROUTE_INFO_LEN 6
/* TS 103 636-4, clause 6.4.3.16. */
#define DECT_PHY_MAC_SOURCE_ROUTING_LEN 7
typedef struct {
	uint32_t id;
	uint8_t hop_limit;
	uint8_t hop_count;
	uint8_t validity;
} dect_phy_mac_source_routing_t;
typedef struct {
	uint32_t sink;
	uint8_t cost;
	uint8_t application_sequence;
} dect_phy_mac_route_info_t;

/* TS 103 636-4 V2.2.1, clause 6.4.3.19: Beacon, Association or Data Nonce. */
#define DECT_PHY_MAC_ACCESS_TOKEN_LEN 4
typedef struct {
	uint32_t nonce;
} dect_phy_mac_access_token_t;

typedef struct {
	bool max_power_present;
	bool power_constraint;
	bool current_channel_present;
	uint8_t channel_count;
	dect_phy_mac_nw_beacon_period_t network_period;
	dect_phy_mac_cluster_beacon_period_t cluster_period;
	uint16_t next_channel;
	uint32_t time_to_next;
	uint8_t max_power;
	uint16_t current_channel;
	uint16_t channels[3];
} dect_phy_mac_network_beacon_t;

bool dect_phy_mac_pdu_route_info_decode(const uint8_t *data, uint16_t length,
				       dect_phy_mac_route_info_t *info);
bool dect_phy_mac_pdu_source_routing_decode(const uint8_t *data, uint16_t length,
					   dect_phy_mac_source_routing_t *info);
bool dect_phy_mac_pdu_access_token_decode(const uint8_t *data, uint16_t length,
					  dect_phy_mac_access_token_t *info);
bool dect_phy_mac_pdu_network_beacon_decode(const uint8_t *data, uint16_t length,
					   dect_phy_mac_network_beacon_t *beacon);

/* TS 103 636-4 V2.2.1, Figure 6.4.2.2-1: octets of the Network Beacon IE without the optional
 * Clusters Max TX Power, Current cluster channel and Additional Network Beacon Channels fields.
 */
#define DECT_PHY_MAC_NETWORK_BEACON_MIN_LEN 8

/* Length of the encoded Network Beacon IE without the MUX header */
uint16_t dect_phy_mac_pdu_network_beacon_length_get(const dect_phy_mac_network_beacon_t *beacon);

/* Writes the Network Beacon IE, Table 6.4.2.2-1, and returns the end of it */
uint8_t *dect_phy_mac_pdu_network_beacon_encode(const dect_phy_mac_network_beacon_t *beacon,
						uint8_t *target_ptr);

/**************************************************************************************************/

/* MAC spec: Table 6.4.2.4-2: Association Setup Cause IE */

typedef enum {
	DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_INIT = 0,		    /* 000 */
	DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_NEW_SET_OF_FLOWS = 1,  /* 001 */
	DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_MOBILITY = 2,	    /* 010 */
	DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_AFTER_ERROR = 3,	    /* 011 */
	DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_CHANNEL = 4, /* 100 */
	DECT_PHY_MAC_ASSOCIATION_SETUP_CAUSE_CHANGE_OP_MODE = 5,    /* 101 */
	DECT_PHY_MAC_ASSOCIATIONP_CAUSE_PAGING_RESP = 6,	    /* 110 */
								    /* the rest are reserved */
} dect_phy_mac_association_setup_cause_ie_t;

/* ETSI TS 103 636-4 V2.2.1, clause 6.4.3.18: Association Control IE, one byte with CB_M in bit 0
 * (the most significant bit), DLdataReception in bits 1 to 3 and ULPeriod in bits 4 to 7.
 */
#define DECT_PHY_MAC_ASSOCIATION_CONTROL_IE_LEN 1
#define DECT_PHY_MAC_ASSOCIATION_CONTROL_UL_PERIOD_MAX 11
typedef struct {
	bool cb_m;
	uint8_t dl_data_reception;
	uint8_t ul_period;
} dect_phy_mac_association_control_ie_t;

/* ETSI TS 103 636-4 V2.2.1, clause 6.4.3.13: Radio Device Status IE. An RD in FT mode reports
 * memory full or the return to normal operation. One byte, Figure 6.4.3.13-1: bit 0 (the most
 * significant bit) reserved, bit 1 Association, bits 2 and 3 Status flag, bits 4 to 7 Duration.
 * As byte values the Status flag is in bits 5 and 4 and the Duration in bits 3 to 0, as the modem
 * MAC encodes it. The Association bit (0x40, a PT shall initiate (re-)association, clause 5.8.3)
 * is not supported here: it is written as 0 and ignored on reception.
 */
#define DECT_PHY_MAC_RADIO_DEVICE_STATUS_IE_LEN 1
#define DECT_PHY_MAC_RADIO_DEVICE_STATUS_MEMORY_FULL 1
#define DECT_PHY_MAC_RADIO_DEVICE_STATUS_NORMAL 2
/* Duration code 11 is "unknown", the rest is reserved */
#define DECT_PHY_MAC_RADIO_DEVICE_STATUS_DURATION_UNKNOWN 11
typedef struct {
	uint8_t status;
	uint8_t duration;
} dect_phy_mac_radio_device_status_ie_t;

/* Resource Allocation IE, ETSI TS 103 636-4 V2.2.1 clause 6.4.3.3, Figure 6.4.3.3-1 and
 * Tables 6.4.3.3-1 and 6.4.3.3-2. The IE has the same layout in V2.1.1.
 */
#define DECT_PHY_MAC_RESOURCE_ALLOC_RELEASE_IE_LEN 1
/* Type 00 is the release IE, the others have the two bitmap octets, the first resource and the
 * optional parts.
 */
#define DECT_PHY_MAC_RESOURCE_ALLOC_MIN_IE_LEN 4
/* Both resources and all the optional parts (the 8-bit start subslots) */
#define DECT_PHY_MAC_RESOURCE_ALLOC_MAX_IE_LEN 14
/* Validity 0xFF: permanent until explicitly removed */
#define DECT_PHY_MAC_RESOURCE_ALLOC_VALIDITY_PERMANENT 0xFF
/* Length field (7 bits) */
#define DECT_PHY_MAC_RESOURCE_ALLOC_MAX_LENGTH 127

/* Allocation Type, Table 6.4.3.3-1 */
typedef enum {
	DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE = 0, /* 0b00, no other fields */
	DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL = 1,      /* 0b01 */
	DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_UL = 2,      /* 0b10 */
	DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_DL_UL = 3,   /* 0b11, the first resource is the DL */
} dect_phy_mac_resource_alloc_type_t;

/* Repeat, Table 6.4.3.3-1 */
typedef enum {
	DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_NONE = 0,	       /* 0b000 */
	DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_FRAMES = 1,	       /* 0b001 */
	DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_SUBSLOTS = 2,       /* 0b010 */
	DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_GROUP_FRAMES = 3,   /* 0b011, with Group Assignment IE */
	DECT_PHY_MAC_RESOURCE_ALLOC_REPEAT_GROUP_SUBSLOTS = 4, /* 0b100, with Group Assignment IE */
} dect_phy_mac_resource_alloc_repeat_t;

typedef struct {
	/* 8 bits, or 9 bits when the IE is coded for mu above 4 */
	uint16_t start_subslot;
	/* Length type: false is the length in subslots, true in slots */
	bool length_in_slots;
	/* 7 bits */
	uint8_t length;
} dect_phy_mac_resource_alloc_res_t;

typedef struct {
	dect_phy_mac_resource_alloc_type_t alloc_type;
	/* Add: the allocation is an addition to the existing allocation */
	bool add;
	/* ID: Short RD ID is present, the IE is sent in a beacon */
	bool short_rd_id_present;
	uint16_t short_rd_id;
	dect_phy_mac_resource_alloc_repeat_t repeat;
	/* Repetition, 1 is the next frame or subslot. Present when repeat is not NONE */
	uint8_t repetition;
	/* Validity in frames, 0xFF permanent. Present when repeat is not NONE */
	uint8_t validity;
	/* SFN: the allocation is valid from the frame sfn_value onwards */
	bool sfn_present;
	uint8_t sfn_value;
	/* Channel: carrier of the allocation (13 bits), the receiving channel when not present */
	bool channel_present;
	uint16_t channel;
	/* RLF: dectScheduledResourceFailure timer, code of Table 6.4.3.3-2 */
	bool failure_timer_present;
	uint8_t failure_timer;
	/* Used by the types DL and DL_UL */
	dect_phy_mac_resource_alloc_res_t dl;
	/* Used by the types UL and DL_UL */
	dect_phy_mac_resource_alloc_res_t ul;
} dect_phy_mac_resource_alloc_ie_t;

#define DECT_PHY_MAC_ASSOCIATION_REQ_MIN_LEN (4)
typedef struct {
	uint8_t pwr_const_bit;
	uint8_t ft_mode_bit;
	uint8_t current_cluster_channel_bit;

	dect_phy_mac_association_setup_cause_ie_t setup_cause;
	uint8_t flow_count;

	uint8_t harq_tx_process_count;
	uint8_t max_harq_tx_retransmission_delay;
	uint8_t harq_rx_process_count;
	uint8_t max_harq_rx_retransmission_delay;

	uint8_t flow_id; /* Only one flow supported */

	dect_phy_mac_nw_beacon_period_t nw_beacon_period;
	dect_phy_mac_cluster_beacon_period_t cluster_beacon_period;

	uint16_t next_cluster_channel;
	uint32_t time_to_next;
	uint16_t current_cluster_channel;

	/* The Association Control IE of the same PDU, set by the receiver after decoding */
	bool control_present;
	dect_phy_mac_association_control_ie_t control;

	/* The Access Token IE of the same PDU (Beacon Nonce), set by the receiver after decoding */
	bool token_present;
	uint32_t token_nonce;
} dect_phy_mac_association_req_t;

/* MAC spec: Table 6.4.2.5-2: Reject Cause and Reject Timer */
typedef enum {
	DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_NO_RADIO_CAPACITY = 0,
	DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_NO_HW_CAPACITY = 1,
	DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_CONFLICTED_SHORT_ID = 2,
	DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_SECURITY_NEEDED = 3,
	DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_OTHER = 4,
	DECT_PHY_MAC_ASSOCIATION_REJ_CAUSE_SECURITY_ERROR = 5,
	/* the rest are reserved */
} dect_phy_mac_association_rej_cause_t;

/* MAC spec: Table 6.4.2.6-1: Association Release Cause */
typedef enum {
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_CONN_TERMINATION = 0,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_MOBILITY,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_LONG_INACTIVITY,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_INCOMPATIBLE_CONFIG,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NO_HW_RESOURCES,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NO_RADIO_RESOURCES,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_BAD_RADIO_QUALITY,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_SECURITY_ERROR,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_PT_SIDE_SHORT_RD_ID_CONFLICT,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_FT_SIDE_SHORT_RD_ID_CONFLICT,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_ASOCIATED_PT,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_ASOCIATED_FT,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_NOT_IN_FT_MODE,
	DECT_PHY_MAC_ASSOCIATION_REL_CAUSE_OTHER_ERROR,
	/* the rest are reserved */
} dect_phy_mac_association_rel_cause_t;

typedef enum {
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_0s = 0,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_5s = 1,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_10s = 2,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_30s = 3,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_60s = 4,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_120s = 5,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_180s = 6,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_300s = 7,
	DECT_PHY_MAC_ASSOCIATION_REJ_TIME_600s = 8,
	/* the rest are reserved */
} dect_phy_mac_association_reject_time_t;

#define DECT_PHY_MAC_ASSOCIATION_RESP_MIN_LEN (1)

typedef struct {
	uint8_t ack_bit;
	uint8_t harq_conf_bit;
	uint8_t group_bit;

	uint8_t flow_count; /* 111, All flows accepted as configured in association request */
	dect_phy_mac_association_rej_cause_t reject_cause;
	dect_phy_mac_association_reject_time_t reject_time;

	uint8_t harq_rx_process_count;
	uint8_t max_harq_rx_retransmission_delay;
	uint8_t harq_tx_process_count;
	uint8_t max_harq_tx_retransmission_delay;

	uint8_t flow_id[1];

	uint8_t group_id;
	uint8_t resource_tag;

	/* The Association Control IE of the same PDU, set by the receiver after decoding */
	bool control_present;
	dect_phy_mac_association_control_ie_t control;

	/* The Access Token IE of the same PDU (Association Nonce), set by the receiver */
	bool token_present;
	uint32_t token_nonce;
} dect_phy_mac_association_resp_t;

#define DECT_PHY_MAC_ASSOCIATION_REL_LEN (1)
typedef struct {
	dect_phy_mac_association_rel_cause_t rel_cause;
} dect_phy_mac_association_rel_t;

/**************************************************************************************************/
typedef struct {
	uint8_t dlc_ie_type; /* DLC spec: Table 5.3.1-1 */

	/* Received DLC service type 1/2/3 header */
	uint8_t seg_info; /* dect_phy_dlc_seg_info_t */
	uint16_t seq_nbr;
	uint16_t seg_offset;

	uint16_t data_length;
	uint8_t data[DECT_DATA_MAX_LEN];
} dect_phy_mac_data_sdu_t;

typedef enum {
	DECT_PHY_MAC_RA_REPEAT_TYPE_SINGLE = 0,
	DECT_PHY_MAC_RA_REPEAT_TYPE_FRAMES = 1,
	DECT_PHY_MAC_RA_REPEAT_TYPE_SUBSLOTS = 2,
	DECT_PHY_MAC_RA_REPEAT_TYPE_RESERVED
} dect_phy_mac_rach_repeat_type_t;

#define DECT_PHY_MAC_RANDOM_ACCESS_RES_IE_MIN_LEN 5

/* MAC spec: 6.4.3.4, Random Access Resource IE */
typedef struct {
	dect_phy_mac_rach_repeat_type_t repeat;
	bool sfn_included;
	bool channel_included;
	bool channel2_included;

	uint8_t start_subslot;

	enum dect_phy_packet_length_type length_type;
	uint8_t length;

	enum dect_phy_packet_length_type max_rach_length_type;
	uint8_t max_rach_length;
	uint8_t cw_min_sig;

	uint8_t dect_delay;
	uint8_t response_win;
	uint8_t cw_max_sig;

	uint8_t repetition;
	uint8_t validity;
	uint8_t system_frame_number;
	uint16_t channel1;
	uint16_t channel2;
} dect_phy_mac_random_access_resource_ie_t;

/* MAC spec: 6.4.3.7, Broadcast Indication IE */
typedef enum {
	DECT_PHY_MAC_BROADCAST_IND_TYPE_PAGING = 0,
	DECT_PHY_MAC_BROADCAST_IND_TYPE_RA_RESP = 1,
	/* rest are reserved */
} dect_phy_mac_broadcast_ind_type_t;

typedef enum {
	DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_NONE = 0,
	DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_MCS = 1,
	DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_MIMO_2 = 2,
	DECT_PHY_MAC_BROADCAST_IND_FEEDBACK_MIMO_4 = 3,
} dect_phy_mac_broadcast_ind_feedback_t;

#define DECT_PHY_MAC_BROADCAST_IND_IE_MIN_LEN 3
#define DECT_PHY_MAC_BROADCAST_IND_IE_MAX_LEN 6

typedef struct {
	dect_phy_mac_broadcast_ind_type_t indication_type;
	bool long_id;
	uint8_t ack_status;
	dect_phy_mac_broadcast_ind_feedback_t feedback;
	bool resource_allocation_ie_follows;

	uint32_t rd_id; /* Short or long RD ID, based on long_id */
	uint8_t mcs_mimo_feedback;
} dect_phy_mac_broadcast_ind_ie_t;

/* MAC spec: 6.4.3.5, RD Capability IE without additional PHY capabilities */
#define DECT_PHY_MAC_RD_CAPABILITY_IE_LEN 7

typedef enum {
	DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_ONLY = 0,
	DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_FT_ONLY = 1,
	DECT_PHY_MAC_RD_CAPA_OPERATING_MODE_PT_AND_FT = 2,
} dect_phy_mac_rd_capa_operating_mode_t;

typedef struct {
	uint8_t release;
	bool group_assignment;
	bool paging;
	dect_phy_mac_rd_capa_operating_mode_t operating_mode;
	bool mesh;
	bool scheduled_access;
	uint8_t mac_security;
	uint8_t dlc_service_type;

	uint8_t power_class;
	uint8_t max_nss_for_rx;
	uint8_t rx_for_tx_diversity;
	uint8_t rx_gain;
	uint8_t max_mcs;
	uint8_t soft_buffer_size;
	uint8_t harq_process_count;
	uint8_t harq_feedback_delay;
	bool dect_delay;
	bool half_duplex;
} dect_phy_mac_rd_capability_ie_t;

typedef struct {
	uint16_t data_length;
	uint8_t data[DECT_DATA_MAX_LEN];
} dect_phy_mac_common_sdu_t;

typedef union {
	/* Only supported MAC messages and IEs. Add fixed-size members also to
	 * dect_phy_mac_fixed_message_t, which sizes the SDU nodes.
	 */
	dect_phy_mac_data_sdu_t data_sdu;
	dect_phy_mac_cluster_beacon_t cluster_beacon;
	dect_phy_mac_route_info_t route_info;
	dect_phy_mac_source_routing_t source_routing;
	dect_phy_mac_access_token_t access_token;
	dect_phy_mac_network_beacon_t network_beacon;
	dect_phy_mac_random_access_resource_ie_t rach_ie;
	dect_phy_mac_broadcast_ind_ie_t broadcast_ind;
	dect_phy_mac_rd_capability_ie_t rd_capability;
	dect_phy_mac_association_control_ie_t association_control;
	dect_phy_mac_radio_device_status_ie_t radio_status;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_resource_alloc_ie_t resource_alloc;
#endif
	dect_phy_mac_association_req_t association_req;
	dect_phy_mac_association_resp_t association_resp;
	dect_phy_mac_association_rel_t association_rel;

	/* A container for others */
	dect_phy_mac_common_sdu_t common_msg;
} dect_phy_mac_message_t;

typedef struct {
	sys_dnode_t dnode;

	dect_phy_mac_mux_header_t mux_header;

	dect_phy_mac_message_type_t message_type;
	dect_phy_mac_message_t message;
} dect_phy_mac_sdu_t;

/* Fixed-size members of dect_phy_mac_message_t */
typedef union {
	dect_phy_mac_cluster_beacon_t cluster_beacon;
	dect_phy_mac_route_info_t route_info;
	dect_phy_mac_source_routing_t source_routing;
	dect_phy_mac_access_token_t access_token;
	dect_phy_mac_network_beacon_t network_beacon;
	dect_phy_mac_random_access_resource_ie_t rach_ie;
	dect_phy_mac_broadcast_ind_ie_t broadcast_ind;
	dect_phy_mac_rd_capability_ie_t rd_capability;
	dect_phy_mac_association_control_ie_t association_control;
	dect_phy_mac_radio_device_status_ie_t radio_status;
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
	dect_phy_mac_resource_alloc_ie_t resource_alloc;
#endif
	dect_phy_mac_association_req_t association_req;
	dect_phy_mac_association_resp_t association_resp;
	dect_phy_mac_association_rel_t association_rel;
} dect_phy_mac_fixed_message_t;

/* Allocates a zeroed SDU node from the MAC heap. The node holds any fixed-size message, or
 * data_length bytes of data_sdu or common_msg payload, but not a whole dect_phy_mac_sdu_t:
 * never copy a node by value. Free it with dect_phy_mac_mem_free().
 * Returns NULL if data_length exceeds DECT_DATA_MAX_LEN or the heap is full.
 */
dect_phy_mac_sdu_t *dect_phy_mac_sdu_alloc(uint16_t data_length);

/**************************************************************************************************/

const char *dect_phy_mac_pdu_header_type_to_string(int type, char *out_str_buff);
const char *dect_phy_mac_pdu_security_to_string(int type, char *out_str_buff);

bool dect_phy_mac_pdu_header_type_value_valid(uint8_t type_value);
bool dect_phy_mac_pdu_type_header_decode(uint8_t *header_ptr, uint32_t data_len,
					 dect_phy_mac_type_header_t *type_header);
uint8_t *dect_phy_mac_pdu_type_header_encode(dect_phy_mac_type_header_t *type_header_in,
					     uint8_t *target_ptr);

bool dect_phy_mac_pdu_ie_type_value_0byte_len_valid(uint8_t type_value);
bool dect_phy_mac_pdu_ie_type_value_1byte_len_valid(uint8_t type_value);
const char *dect_phy_mac_pdu_ie_type_to_string(dect_phy_mac_ext_field_t mac_ext, int len, int type,
					       char *out_str_buff);
const char *dect_phy_mac_dlc_pdu_ie_type_string_get(int type);
const char *dect_phy_mac_dlc_seg_info_string_get(int seg_info);

bool dect_phy_mac_pdu_common_header_decode(const uint8_t *header_ptr, uint32_t data_len,
					   dect_phy_mac_type_header_t *type_header_in,
					   dect_phy_mac_common_header_t *common_header_out);
uint8_t *dect_phy_mac_pdu_common_header_encode(dect_phy_mac_common_header_t *common_header_in,
					       uint8_t *target_ptr);

uint8_t dect_phy_mac_pdy_type_n_common_header_len_get(dect_phy_mac_header_type_t type);

bool dect_phy_mac_pdu_mux_header_decode(uint8_t *header_ptr, uint32_t data_len,
					dect_phy_mac_mux_header_t *mux_header_out);
uint8_t *dect_phy_mac_mux_header_header_encode(dect_phy_mac_mux_header_t *mux_header_in,
					       uint8_t *target_ptr);
uint8_t dect_phy_mac_pdu_mux_header_length_get(dect_phy_mac_mux_header_t *header_ptr);

bool dect_phy_mac_pdu_sdu_cluster_beacon_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						dect_phy_mac_cluster_beacon_t *cluster_beacon_out);
uint8_t *
dect_phy_mac_pdu_sdu_cluster_beacon_encode(const dect_phy_mac_cluster_beacon_t *cluster_beacon_in,
					   uint8_t *target_ptr);

bool dect_phy_mac_pdu_sdu_association_req_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						 dect_phy_mac_association_req_t *req_out);
uint16_t dect_phy_mac_pdu_sdu_association_req_length_get(
	const dect_phy_mac_association_req_t *req_in);
uint8_t *dect_phy_mac_pdu_sdu_association_req_encode(const dect_phy_mac_association_req_t *req_in,
						     uint8_t *target_ptr);
uint8_t *dect_phy_mac_pdu_sdu_association_rel_encode(const dect_phy_mac_association_rel_t *req_in,
						     uint8_t *target_ptr);
bool dect_phy_mac_pdu_sdu_association_rel_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						 dect_phy_mac_association_rel_t *req_out);

bool dect_phy_mac_pdu_sdu_association_resp_decode(const uint8_t *payload_ptr, uint32_t payload_len,
						  dect_phy_mac_association_resp_t *resp_out);
uint8_t *
dect_phy_mac_pdu_sdu_association_resp_encode(const dect_phy_mac_association_resp_t *resp_in,
					     uint8_t *target_ptr);

/* Encodes the payload byte of the Association Control IE. The MUX header is encoded separately,
 * with the short IE option and a payload length of one byte.
 */
uint8_t *dect_phy_mac_pdu_association_control_ie_encode(
	const dect_phy_mac_association_control_ie_t *ie_in, uint8_t *target_ptr);
uint8_t *dect_phy_mac_pdu_radio_device_status_ie_encode(
	const dect_phy_mac_radio_device_status_ie_t *ie_in, uint8_t *target_ptr);
/* Returns false for a reserved status flag or duration code */
bool dect_phy_mac_pdu_radio_device_status_ie_decode(const uint8_t *payload_ptr,
						    uint32_t payload_len,
						    dect_phy_mac_radio_device_status_ie_t *ie_out);
/* Duration code of Table 6.4.3.13-1 for at least the given time in milliseconds (the code for
 * the largest duration when it is longer), and the duration of a code in milliseconds
 * (0 for unknown).
 */
uint8_t dect_phy_mac_pdu_radio_device_status_duration_code(uint32_t ms);
uint32_t dect_phy_mac_pdu_radio_device_status_duration_ms(uint8_t code);

/* Payload length of the Resource Allocation IE. subslot_9bit is true when the start subslots are
 * coded with 9 bits, which is the case for mu above 4 (clause 6.4.3.3).
 */
uint16_t dect_phy_mac_pdu_resource_alloc_ie_length_get(const dect_phy_mac_resource_alloc_ie_t *ie,
						       bool subslot_9bit);
/* Encodes the payload, the MUX header is encoded separately. The reserved bits are written as 0.
 * Returns NULL for a field that does not fit in its bits, a zero length or repetition, or the
 * reserved Repeat and timer values.
 */
uint8_t *dect_phy_mac_pdu_resource_alloc_ie_encode(const dect_phy_mac_resource_alloc_ie_t *ie_in,
						   bool subslot_9bit, uint8_t *target_ptr);
/* Returns false for a short payload and for the reserved Repeat and timer values */
bool dect_phy_mac_pdu_resource_alloc_ie_decode(const uint8_t *payload_ptr, uint32_t payload_len,
					       bool subslot_9bit,
					       dect_phy_mac_resource_alloc_ie_t *ie_out);
/* Allocates an SDU with the Resource Allocation IE, with the MUX header for the payload length
 * of the IE (mu 1, the 8-bit start subslots). Returns NULL for an IE that the encoder rejects,
 * or when the heap is full. The caller frees the SDU with dect_phy_mac_mem_free() or gives it to
 * dect_phy_mac_pdu_sdus_encode().
 */
#ifdef CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS
dect_phy_mac_sdu_t *dect_phy_mac_pdu_resource_alloc_sdu_alloc(
	const dect_phy_mac_resource_alloc_ie_t *ie);
#endif
/* Milliseconds of a dectScheduledResourceFailure code of Table 6.4.3.3-2, 0 for a reserved code */
uint32_t dect_phy_mac_pdu_resource_alloc_failure_timer_ms(uint8_t code);
/* Returns false for a reserved ULPeriod or DLdataReception value */
bool dect_phy_mac_pdu_association_control_ie_decode(const uint8_t *payload_ptr,
						    uint32_t payload_len,
						    dect_phy_mac_association_control_ie_t *ie_out);

uint16_t dect_phy_mac_pdu_broadcast_ind_ie_length_get(const dect_phy_mac_broadcast_ind_ie_t *ie);
bool dect_phy_mac_pdu_broadcast_ind_ie_decode(const uint8_t *payload_ptr, uint32_t payload_len,
					      dect_phy_mac_broadcast_ind_ie_t *ie_out);
uint8_t *dect_phy_mac_pdu_broadcast_ind_ie_encode(const dect_phy_mac_broadcast_ind_ie_t *ie_in,
						  uint8_t *target_ptr);

uint8_t *dect_phy_mac_pdu_rd_capability_ie_encode(const dect_phy_mac_rd_capability_ie_t *ie_in,
						  uint8_t *target_ptr);
/* Decode the capabilities for the current numerology; validate additional PHY blocks. */
bool dect_phy_mac_pdu_rd_capability_ie_decode(const uint8_t *payload, uint32_t length,
					    dect_phy_mac_rd_capability_ie_t *ie);

/* RD Capability IE soft buffer size field for a soft buffer of given bits: the largest size
 * that is not more than the given one. Below the smallest size, or 0 when not known, the
 * smallest size.
 */
uint8_t dect_phy_mac_pdu_rd_capa_soft_buffer_size_from_bits(uint32_t soft_buf_bits);

/* Each decoded SDU is a heap allocation of a dect_phy_mac_sdu_t: a received PDU with more SDUs
 * fails to decode.
 */
#define DECT_PHY_MAC_PDU_MAX_SDUS 16

bool dect_phy_mac_pdu_sdus_decode(uint8_t *payload_ptr, uint32_t payload_len,
				  sys_dlist_t *sdu_list);
uint8_t *dect_phy_mac_pdu_sdus_encode(uint8_t *target_ptr, sys_dlist_t *sdu_input_list);
uint8_t *dect_phy_mac_pdu_data_sdu_encode(uint8_t *target_ptr,
					  const dect_phy_mac_mux_header_t *mux_header,
					  const dect_phy_mac_data_sdu_t *data_sdu,
					  const uint8_t *payload);
/* Encodes a DLC data SDU from its header fields, without the data buffer of
 * dect_phy_mac_data_sdu_t, which is too big for a small stack.
 */
uint8_t *dect_phy_mac_pdu_data_sdu_fields_encode(uint8_t *target_ptr, uint8_t dlc_ie_type,
						 uint8_t seg_info, uint16_t seq_nbr,
						 uint16_t seg_offset, const uint8_t *payload,
						 uint16_t payload_length);
uint8_t *dect_phy_mac_pdu_padding_encode(uint8_t *target_ptr, uint16_t padding_len);
/* Frees every SDU of a list that was not encoded */
void dect_phy_mac_pdu_sdu_list_free(sys_dlist_t *sdus);

int dect_phy_mac_pdu_nw_beacon_period_in_ms(dect_phy_mac_nw_beacon_period_t period);
int dect_phy_mac_pdu_cluster_beacon_period_in_ms(dect_phy_mac_cluster_beacon_period_t period);
const char *
dect_phy_mac_pdu_cluster_beacon_repeat_string_get(dect_phy_mac_rach_repeat_type_t repeat);
const char *dect_phy_mac_pdu_association_req_setup_cause_string_get(
	dect_phy_mac_association_setup_cause_ie_t setup_cause);
const char *
dect_phy_mac_pdu_association_rel_cause_string_get(dect_phy_mac_association_rel_cause_t rel_cause);

int dect_phy_mac_pdu_sdu_list_add_padding(
	uint8_t **pdu_ptr, sys_dlist_t *sdu_list, uint8_t padding_len);

#endif /* DECT_PHY_MAC_PDU_H */
