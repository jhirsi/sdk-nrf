/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/**
 * @file dect_cvg_ep.h
 * @brief DECT NR+ CVG Endpoint multiplexing values for applications.
 *
 * Public specification EPs are listed in the ETSI PNNS registry:
 * https://portal.etsi.org/PNNS/Protocol-Specification-Allocation/DECT-2020-NR-Endpoint-Multiplexing-Addresses
 *
 * Nordic Semiconductor ASA company-specific allocations: 0xA00C–0xA010
 * (same registry, organizations/companies table). The L2 uses 0xA010 for the sink Long RD ID
 * CDC data item; 0xA00C–0xA00F remain available to applications.
 *
 * ## Opaque data over CVG (application API)
 *
 * When @kconfig{CONFIG_NET_L2_DECT_CVG} is enabled, use Zephyr packet sockets
 * (@c AF_PACKET, @c SOCK_DGRAM) on the DECT network interface:
 *
 * - TX: set @c sockaddr_ll.sll_addr to the peer long RD ID (4 bytes, network order),
 *   @c sll_ifindex to the DECT interface, and @c sll_protocol to @c htons(ep) with any
 *   application opaque EP (@ref dect_cvg_ep_is_opaque_application).
 *   The L2 prepends the CVG Data EP IE. Set @c sll_protocol to zero for legacy unframed
 *   DLC SDUs (unchanged when CVG is disabled).
 * - RX: the L2 unwraps opaque application EPs and delivers the payload to packet sockets.
 *
 * IPv6 user traffic does not use this path; the L2 selects EP 0x8002/0x8003/0x8004/0x8005
 * automatically.
 *
 * The L2 shell @c dect tx command uses @kconfig{CONFIG_DECT_L2_SHELL_CVG_RAW_EP} as its
 * default @c sll_protocol only; custom applications set the EP per send.
 *
 * For non-socket modules, see @c dect_cvg_ep_handler_register() and @c dect_cvg_ep_send() in
 * dect_cvg_ep_handler.h (exclusive handler per EP).
 *
 * See doc/nrf/protocols/dect/l2_cvg_cdd.rst (opaque raw and EP handlers).
 */

#ifndef DECT_CVG_EP_H_
#define DECT_CVG_EP_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** ETSI TS 103 874-3 / PNNS public specification (IPv6 profile). */
#define DECT_CVG_EP_IPV6_FULL     0x8002U
#define DECT_CVG_EP_IPV6_HC       0x8003U
#define DECT_CVG_EP_CDD_REQ       0x8004U
#define DECT_CVG_EP_CDD_RESP      0x8005U

/** First and last Nordic company-specific EP from the PNNS registry. */
#define DECT_CVG_EP_NORDIC_FIRST  0xA00CU
#define DECT_CVG_EP_NORDIC_LAST   0xA010U

/** Nordic CDC data item with the sink Long RD ID (4 octets, big endian), owned by the L2. */
#define DECT_CVG_EP_NORDIC_CDD_SINK DECT_CVG_EP_NORDIC_LAST

/** Suggested default opaque EP (first Nordic allocation). */
#define DECT_CVG_EP_NORDIC_OPAQUE_DEFAULT DECT_CVG_EP_NORDIC_FIRST

/**
 * ETSI TS 103 636-5 public-specification EP multiplexing range (PNNS allocations
 * 0x8000–0x8FFF). Raw packet sockets must not use these; the L2 owns 0x8002–0x8005 and
 * @ref DECT_CVG_EP_NORDIC_CDD_SINK.
 */
#define DECT_CVG_EP_PUBLIC_SPEC_SPACE_MIN 0x8000U
#define DECT_CVG_EP_PUBLIC_SPEC_SPACE_MAX 0x8FFFU

static inline bool dect_cvg_ep_is_nordic_company(uint16_t ep)
{
	return ep >= DECT_CVG_EP_NORDIC_FIRST && ep <= DECT_CVG_EP_NORDIC_LAST;
}

static inline bool dect_cvg_ep_is_stack_l2_managed(uint16_t ep)
{
	switch (ep) {
	case DECT_CVG_EP_IPV6_FULL:
	case DECT_CVG_EP_IPV6_HC:
	case DECT_CVG_EP_CDD_REQ:
	case DECT_CVG_EP_CDD_RESP:
	case DECT_CVG_EP_NORDIC_CDD_SINK:
		return true;
	default:
		return false;
	}
}

/**
 * True if @p ep may be used on AF_PACKET opaque TX/RX (CVG wrap/unwrap to packet sockets).
 * Excludes zero (unframed legacy), L2-managed IPv6/CDD EPs, the L2-owned Nordic CDC data item
 * EP, and the public-specification multiplexing range (other registered specs such as
 * 0x8006/0x8007).
 */
static inline bool dect_cvg_ep_is_opaque_application(uint16_t ep)
{
	if (ep == 0U || dect_cvg_ep_is_stack_l2_managed(ep)) {
		return false;
	}

	if (ep >= DECT_CVG_EP_PUBLIC_SPEC_SPACE_MIN &&
	    ep <= DECT_CVG_EP_PUBLIC_SPEC_SPACE_MAX) {
		return false;
	}

	return true;
}

#ifdef __cplusplus
}
#endif

#endif /* DECT_CVG_EP_H_ */
