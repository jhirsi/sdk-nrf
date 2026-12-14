/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include <errno.h>
#include <string.h>

#include <zephyr/sys/byteorder.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/net_ip.h>

#include <net/dect/dect_net_l2.h>
#include <net/dect/dect_utils.h>

#if defined(CONFIG_NET_6LO)
#include <6lo.h>
#endif

#include "dect_net_l2_cdd.h"
#include "dect_net_l2_cvg.h"
#include "dect_net_l2_cvg_path.h"

#if defined(CONFIG_DECT_PHY_MAC_SAMPLE)
void dect_phy_mac_sample_cdd_request_queued(uint32_t parent_long_rd_id);
#else
static inline void dect_phy_mac_sample_cdd_request_queued(uint32_t parent_long_rd_id)
{
	ARG_UNUSED(parent_long_rd_id);
}
#endif
#include "dect_net_l2_cvg_ep_handler.h"
#include "dect_net_l2_internal.h"
#include "packet_socket.h"

#if !defined(CONFIG_NET_L2_DECT_CVG)
#error "dect_net_l2_cvg_path.c requires CONFIG_NET_L2_DECT_CVG"
#endif

LOG_MODULE_REGISTER(net_l2_dect_cvg, CONFIG_NET_L2_DECT_CVG_LOG_LEVEL);

BUILD_ASSERT(DECT_MTU >= 500 && DECT_MTU <= 1500);
BUILD_ASSERT(DECT_L2_SDU_MAX >= DECT_MTU + DECT_CVG_PDU_DATA_EP_HDR_LEN);

static bool cvg_payload_is_ipv6(const uint8_t *data, size_t len)
{
	return data != NULL && len >= 1U && (data[0] >> 4) == 0x6U;
}

/** True if SDU looks like CVG (636-5 Data EP IE or legacy EP mux). */
static bool cvg_sdu_looks_framed(const uint8_t *sdu, size_t sdu_len)
{
	if (sdu == NULL || sdu_len < 2U) {
		return false;
	}

	if (dect_net_l2_cvg_wire_hdr_len(sdu, sdu_len) > 0U) {
		return true;
	}

	return false;
}

static bool cdd_control_peer_allowed(struct net_if *iface, uint16_t ep, uint32_t peer_long_rd_id)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	if (ep == DECT_CVG_EP_CDD_RESP) {
		uint32_t parent_long_rd_id = 0;

		/* A sink omits its own address from routed data it originates. */
		if (DECT_NET_L2_MAC_ROUTING &&
		    peer_long_rd_id == DECT_NET_L2_LONG_RD_ID_BACKEND &&
		    dect_net_l2_association_parent_long_rd_id(iface, &parent_long_rd_id)) {
			return true;
		}
		if (peer_long_rd_id == 0U ||
		    !dect_net_l2_association_parent_long_rd_id(iface, &parent_long_rd_id) ||
		    peer_long_rd_id != parent_long_rd_id) {
			LOG_WRN("CDD Response from unexpected peer 0x%08x", peer_long_rd_id);
			return false;
		}
	}
#endif
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER) || defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	if (ep == DECT_CVG_EP_CDD_REQ) {
		uint32_t parent;

		/* A root accepts any routed requester: routed DLC RX already validated the
		 * ingress association, and older firmware addresses the backend from several
		 * hops away. A relay answers only its own children, which address it as the
		 * RD they are associated with (ETSI TS 103 636-5 V2.2.1, Annex C.2.2.1).
		 */
		if (DECT_NET_L2_MAC_ROUTING &&
		    !dect_net_l2_association_parent_long_rd_id(iface, &parent)) {
			struct dect_net_l2_context *ctx = net_if_l2_data(iface);

			if ((ctx->device_type & DECT_DEVICE_TYPE_FT) &&
			    peer_long_rd_id > 0 &&
			    peer_long_rd_id < DECT_NET_L2_LONG_RD_ID_BACKEND) {
				return true;
			}
			LOG_WRN("CDD Request from unexpected routed peer 0x%08x", peer_long_rd_id);
			return false;
		}
		if (peer_long_rd_id == 0U ||
		    !dect_net_l2_association_child_known(peer_long_rd_id)) {
			LOG_WRN("CDD Request from unexpected peer 0x%08x", peer_long_rd_id);
			return false;
		}
	}
#endif
	ARG_UNUSED(iface);
	ARG_UNUSED(ep);
	ARG_UNUSED(peer_long_rd_id);
	return true;
}

void dect_net_l2_cvg_hc_ready_set(struct net_if *iface, bool ready)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	ctx->cvg_hc_ready = ready;
}

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
static bool hc_ready_get(struct net_if *iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	return ctx->cvg_hc_ready;
}

/**
 * Replace @p dst payload with the (uncompressed) buffer chain from @p src.
 * DECT modem RX packets are sized to the compressed SDU; in-place expansion
 * often returns -ENOBUFS from net_pkt_write().
 */
static int cvg_hc_rx_install_uncompressed(struct net_pkt *dst, struct net_pkt *src)
{
	struct net_buf *old_frags;

	if (net_pkt_get_len(src) == 0U) {
		return -EINVAL;
	}

	old_frags = dst->frags;
	dst->frags = src->frags;
	dst->buffer = src->frags;
	src->frags = NULL;
	src->buffer = NULL;

	if (old_frags != NULL) {
		net_pkt_frag_unref(old_frags);
	}

	net_pkt_cursor_init(dst);
	return 0;
}

/**
 * Uncompress EP 0x8003 HC bytes into @p pkt (full IPv6), same path as integration tests.
 *
 * @p hc must not point into @p pkt fragments: they are released before the work packet
 * is allocated so a full-MTU SDU does not hold two copies of RX buffers at the same time.
 * The work packet comes from the RX pool because net_6lo_uncompress() takes extra
 * fragments from the packet's own pool, and a received packet must not drain the TX
 * buffers needed for the reply or for forwarding.
 */
static int cvg_hc_rx_to_ipv6(struct net_if *iface, struct net_pkt *pkt,
			   const uint8_t *hc, size_t hc_len)
{
	struct net_pkt *wrk;
	size_t ip_len;
	int ret;

	if (pkt->frags != NULL) {
		net_pkt_frag_unref(pkt->frags);
		pkt->frags = NULL;
		pkt->buffer = NULL;
	}

	/* SDUs that the MAC delivers one after the other can take all the RX buffers until the
	 * stack has passed the first ones on, so wait for a short while for the buffers.
	 */
	wrk = net_pkt_rx_alloc_with_buffer(iface, hc_len, AF_INET6, 0,
					   k_is_in_isr() ? K_NO_WAIT : K_MSEC(30));
	if (wrk == NULL) {
		return -ENOMEM;
	}

	net_pkt_cursor_init(wrk);
	ret = net_pkt_write(wrk, hc, hc_len);
	if (ret < 0) {
		net_pkt_unref(wrk);
		return ret;
	}

	if (!net_6lo_uncompress(wrk)) {
		net_pkt_unref(wrk);
		return -EINVAL;
	}

	ip_len = net_pkt_get_len(wrk);
	if (ip_len < sizeof(struct net_ipv6_hdr) || ip_len > DECT_MTU) {
		net_pkt_unref(wrk);
		return -EINVAL;
	}

	if ((NET_IPV6_HDR(wrk)->vtc & 0xf0) != 0x60) {
		net_pkt_unref(wrk);
		return -EINVAL;
	}

	ret = cvg_hc_rx_install_uncompressed(pkt, wrk);
	net_pkt_unref(wrk);
	return ret;
}
#endif /* CONFIG_NET_6LO && CONFIG_NET_L2_DECT_CVG_HC */

int dect_net_l2_cvg_dlc_send(struct net_if *iface, uint32_t dst_long_rd_id,
			     const uint8_t *sdu, size_t sdu_len)
{
	const struct device *dev;
	const struct dect_nr_hal_api *api;
	struct net_pkt *pkt;
	uint32_t rd_be;
	int ret;

	if (iface == NULL || sdu == NULL || sdu_len == 0U) {
		return -EINVAL;
	}

	dev = net_if_get_device(iface);
	api = dev->api;
	if (api == NULL || api->send == NULL) {
		LOG_WRN("CVG DLC send to 0x%08x failed: no driver send", dst_long_rd_id);
		return -ENODEV;
	}

	pkt = net_pkt_alloc_with_buffer(iface, sdu_len, AF_PACKET, 0, K_NO_WAIT);
	if (pkt == NULL) {
		LOG_WRN("CVG DLC send to 0x%08x failed: no packet buffer", dst_long_rd_id);
		return -ENOMEM;
	}

	ret = net_pkt_write(pkt, sdu, sdu_len);
	if (ret < 0) {
		LOG_WRN("CVG DLC send to 0x%08x failed: pkt write (%d)", dst_long_rd_id, ret);
		net_pkt_unref(pkt);
		return ret;
	}

	rd_be = htonl(dst_long_rd_id);
	net_pkt_lladdr_dst(pkt)->len = sizeof(rd_be);
	memcpy(net_pkt_lladdr_dst(pkt)->addr, &rd_be, sizeof(rd_be));

	ret = net_l2_send(api->send, dev, iface, pkt);
	net_pkt_unref(pkt);
	if (ret < 0) {
		LOG_WRN("CVG DLC send to 0x%08x failed: modem TX (%d)", dst_long_rd_id, ret);
	}

	return ret;
}

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
#define CDD_CLIENT_REQUEST_TX_RETRY_DELAY_MS 250
#define CDD_CLIENT_REQUEST_TX_MAX_ATTEMPTS 5
/* A request or its response can be lost, for example when the parent has not registered this
 * device yet, so repeat the request while no response has arrived. The attempts end before the
 * response timeout of the legacy fallback.
 */
#define CDD_CLIENT_RESPONSE_RETRY_MS \
	MAX(500, CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT * 1000 / 6)
#define CDD_CLIENT_REQUEST_MAX_ATTEMPTS 5

struct cdd_client_req_work {
	struct k_work_delayable dwork;
	struct k_work_delayable fallback_dwork;
	struct net_if *iface;
	uint32_t parent_long_rd_id;
	/* Sink and ASN last advertised in the parent's Route Info IE. */
	uint32_t route_sink_long_rd_id;
	uint8_t route_application_sequence;
	uint8_t request_tx_attempts;
	uint8_t refresh_attempts;
	bool refresh;
};

static struct cdd_client_req_work cdd_client_work;

static void cdd_client_clear_state(struct net_if *iface)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	if (ctx != NULL) {
		ctx->cvg_hc_ready = false;
		ctx->cvg_cdd_received = false;
		ctx->cvg_cdd_fallback = false;
		ctx->cvg_cdd_dns_count = 0;
		ctx->cvg_cdd_profile_asn = 0;
	}
	dect_net_l2_cdd_6lo_context_cache_clear(iface);
	dect_net_l2_cdd_cdc_clear();
}

static void cdd_client_route_state_clear(struct cdd_client_req_work *cw)
{
	cw->route_sink_long_rd_id = 0;
	cw->route_application_sequence = 0;
	cw->request_tx_attempts = 0;
	cw->refresh_attempts = 0;
	cw->refresh = false;
}

static void cdd_client_fallback_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct cdd_client_req_work *cw = CONTAINER_OF(dwork, struct cdd_client_req_work,
						      fallback_dwork);
	struct dect_net_l2_context *ctx;

	if (cw->iface == NULL) {
		return;
	}

	ctx = net_if_l2_data(cw->iface);
	if (ctx == NULL || ctx->cvg_cdd_received || ctx->cvg_hc_ready) {
		return;
	}

	ctx->cvg_cdd_fallback = true;
	LOG_WRN("CDD Response not received within %d s; using legacy IPv6 on DLC",
		CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT);
}

static void cdd_client_work_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct cdd_client_req_work *cw = CONTAINER_OF(dwork, struct cdd_client_req_work, dwork);
	struct dect_net_l2_context *ctx;
	uint8_t req[16];
	int len;
	int ret;

	if (cw->iface == NULL) {
		return;
	}

	ctx = net_if_l2_data(cw->iface);
	if (ctx == NULL || (!cw->refresh &&
			    (ctx->cvg_cdd_received || ctx->cvg_hc_ready ||
			     ctx->cvg_cdd_fallback))) {
		return;
	}

	len = dect_net_l2_cdd_build_request_sdu(req, sizeof(req));
	if (len <= 0) {
		LOG_WRN("CDD request build failed (%d)", len);
		return;
	}

	/* The request goes to the RD this device is associated with, which answers from its
	 * own CDC (ETSI TS 103 636-5 V2.2.1, Annex C.2.2.1 and C.2.2.2).
	 */
	cw->request_tx_attempts++;
	ret = dect_net_l2_cvg_dlc_send(cw->iface, cw->parent_long_rd_id, req, (size_t)len);
	if (ret == 0) {
		dect_phy_mac_sample_cdd_request_queued(cw->parent_long_rd_id);
	}
	if (ret != 0 && cw->request_tx_attempts < CDD_CLIENT_REQUEST_TX_MAX_ATTEMPTS) {
		LOG_WRN("CDD request TX failed (%d); retrying (%u/%u)", ret,
			cw->request_tx_attempts, CDD_CLIENT_REQUEST_TX_MAX_ATTEMPTS);
		(void)k_work_reschedule(&cw->dwork, K_MSEC(CDD_CLIENT_REQUEST_TX_RETRY_DELAY_MS));
		return;
	}
	if (ret != 0) {
		LOG_WRN("CDD request TX failed (%d); retry limit reached", ret);
	}
	cw->request_tx_attempts = 0;

	cw->refresh_attempts++;
	if (cw->refresh_attempts < CDD_CLIENT_REQUEST_MAX_ATTEMPTS) {
		(void)k_work_reschedule(&cw->dwork, K_MSEC(CDD_CLIENT_RESPONSE_RETRY_MS));
	} else {
		cw->refresh = false;
	}
}

void dect_net_l2_cdd_client_on_parent_associated(struct net_if *iface,
						 uint32_t parent_long_rd_id)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);

	if (ctx != NULL) {
		ctx->cvg_hc_ready = false;
		ctx->cvg_cdd_received = false;
		ctx->cvg_cdd_fallback = false;
		ctx->cvg_cdd_dns_count = 0;
		ctx->cvg_cdd_profile_asn = 0;
	}
	dect_net_l2_cdd_6lo_context_cache_clear(iface);
	dect_net_l2_cdd_cdc_clear();

	(void)k_work_cancel_delayable(&cdd_client_work.dwork);
	(void)k_work_cancel_delayable(&cdd_client_work.fallback_dwork);

	cdd_client_work.iface = iface;
	cdd_client_work.parent_long_rd_id = parent_long_rd_id;
	cdd_client_route_state_clear(&cdd_client_work);

	k_work_schedule(&cdd_client_work.dwork, K_MSEC(100));
	k_work_schedule(&cdd_client_work.fallback_dwork,
			K_SECONDS(CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT));
}

void dect_net_l2_cdd_client_on_parent_removed(struct net_if *iface)
{
	(void)k_work_cancel_delayable(&cdd_client_work.dwork);
	(void)k_work_cancel_delayable(&cdd_client_work.fallback_dwork);
	cdd_client_work.iface = NULL;
	cdd_client_work.parent_long_rd_id = 0;
	cdd_client_route_state_clear(&cdd_client_work);
	cdd_client_clear_state(iface);
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER)
	dect_net_l2_cdd_client_parent_default_router_clear(iface);
#endif
}

void dect_net_l2_cdd_client_on_parent_route_info(struct net_if *iface,
						 uint32_t parent_long_rd_id,
						 uint32_t sink_long_rd_id,
						 uint8_t application_sequence)
{
	struct cdd_client_req_work *cw = &cdd_client_work;
	uint32_t cdc_sink;
	uint8_t cdc_asn;

	if (iface == NULL || cw->iface != iface || cw->parent_long_rd_id != parent_long_rd_id) {
		return;
	}
	/* ASN 0: the parent advertises no CDC; the reference MAC always sends 0. */
	if (application_sequence == 0U || sink_long_rd_id == 0U ||
	    sink_long_rd_id >= DECT_NET_L2_LONG_RD_ID_BACKEND) {
		return;
	}
	if (cw->route_sink_long_rd_id == sink_long_rd_id &&
	    cw->route_application_sequence == application_sequence) {
		return;
	}
	cw->route_sink_long_rd_id = sink_long_rd_id;
	cw->route_application_sequence = application_sequence;

	/* Request the CDC when none is valid or its sink or ASN differs from the one in
	 * the parent's Route Info IE, ETSI TS 103 636-5 V2.2.1, Annex C.2.1.2.
	 */
	if (dect_net_l2_cdd_cdc_metadata_get(&cdc_sink, &cdc_asn) &&
	    cdc_sink == sink_long_rd_id && cdc_asn == application_sequence) {
		return;
	}

	LOG_INF("Parent 0x%08x advertises CDC sink 0x%08x ASN %u; requesting CDD",
		parent_long_rd_id, sink_long_rd_id, application_sequence);
	cw->refresh = true;
	cw->request_tx_attempts = 0;
	cw->refresh_attempts = 0;
	(void)k_work_reschedule(&cw->dwork, K_NO_WAIT);
}
#else
void dect_net_l2_cdd_client_on_parent_associated(struct net_if *iface,
						 uint32_t parent_long_rd_id)
{
	ARG_UNUSED(iface);
	ARG_UNUSED(parent_long_rd_id);
}

void dect_net_l2_cdd_client_on_parent_removed(struct net_if *iface)
{
	ARG_UNUSED(iface);
}

void dect_net_l2_cdd_client_on_parent_route_info(struct net_if *iface,
						 uint32_t parent_long_rd_id,
						 uint32_t sink_long_rd_id,
						 uint8_t application_sequence)
{
	ARG_UNUSED(iface);
	ARG_UNUSED(parent_long_rd_id);
	ARG_UNUSED(sink_long_rd_id);
	ARG_UNUSED(application_sequence);
}
#endif

#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
struct cdd_server_bcast_work {
	struct k_work_delayable dwork;
	struct net_if *iface;
};

static struct cdd_server_bcast_work cdd_server_bcast;

struct cdd_server_bcast_send_ctx {
	struct net_if *iface;
	const uint8_t *resp;
	size_t resp_len;
};

static void cdd_server_bcast_send_one(uint32_t child_long_rd_id, void *user_data)
{
	struct cdd_server_bcast_send_ctx *ctx = user_data;
	int ret;

	ret = dect_net_l2_cvg_dlc_send(ctx->iface, child_long_rd_id, ctx->resp, ctx->resp_len);
	if (ret < 0) {
		LOG_WRN("CDD broadcast TX to 0x%08x failed (%d)", child_long_rd_id, ret);
	}
}

static void cdd_server_bcast_handler(struct k_work *work)
{
	struct k_work_delayable *dwork = k_work_delayable_from_work(work);
	struct cdd_server_bcast_work *sw = CONTAINER_OF(dwork, struct cdd_server_bcast_work, dwork);
	uint8_t resp[256];
	struct cdd_server_bcast_send_ctx send_ctx;
	int resp_len;

	if (sw->iface == NULL ||
	    dect_net_l2_child_association_count() == 0U) {
		return;
	}

	resp_len = dect_net_l2_cdd_build_response_sdu(sw->iface, resp, sizeof(resp));
	if (resp_len <= 0) {
		LOG_WRN("CDD broadcast build failed (%d)", resp_len);
		goto reschedule;
	}

	send_ctx.iface = sw->iface;
	send_ctx.resp = resp;
	send_ctx.resp_len = (size_t)resp_len;
	if (DECT_NET_L2_MAC_ROUTING) {
		uint32_t parent;

		if (!dect_net_l2_association_parent_long_rd_id(sw->iface, &parent)) {
			cdd_server_bcast_send_one(DECT_NET_L2_LONG_RD_ID_BROADCAST, &send_ctx);
		}
	} else {
		dect_net_l2_foreach_child(cdd_server_bcast_send_one, &send_ctx);
	}

reschedule:
	if (CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL > 0 &&
	    dect_net_l2_child_association_count() > 0U) {
		k_work_schedule(&sw->dwork,
				K_SECONDS(CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL));
	}
}

void dect_net_l2_cdd_server_schedule_broadcast_immediate(struct net_if *iface)
{
	if (!IS_ENABLED(CONFIG_NET_L2_DECT_CDD_SERVER) ||
	    CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL <= 0) {
		return;
	}

	if (iface == NULL || dect_net_l2_child_association_count() == 0U) {
		return;
	}

	cdd_server_bcast.iface = iface;
	(void)k_work_cancel_delayable(&cdd_server_bcast.dwork);
	k_work_schedule(&cdd_server_bcast.dwork, K_NO_WAIT);
}

void dect_net_l2_cdd_server_on_association_changed(struct net_if *iface)
{
	if (!IS_ENABLED(CONFIG_NET_L2_DECT_CDD_SERVER) ||
	    CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL <= 0) {
		return;
	}

	if (dect_net_l2_child_association_count() == 0U) {
		(void)k_work_cancel_delayable(&cdd_server_bcast.dwork);
		cdd_server_bcast.iface = NULL;
		return;
	}

	cdd_server_bcast.iface = iface;
	(void)k_work_cancel_delayable(&cdd_server_bcast.dwork);
	k_work_schedule(&cdd_server_bcast.dwork,
			K_SECONDS(CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL));
}
#endif /* CONFIG_NET_L2_DECT_CDD_SERVER */

#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
struct cdd_child_snapshot {
	uint32_t ids[CONFIG_DECT_CLUSTER_MAX_CHILD_ASSOCIATION_COUNT];
	size_t count;
};

static void cdd_child_collect(uint32_t child_long_rd_id, void *user_data)
{
	struct cdd_child_snapshot *snapshot = user_data;

	if (snapshot->count < ARRAY_SIZE(snapshot->ids)) {
		snapshot->ids[snapshot->count++] = child_long_rd_id;
	}
}

/* Send an updated CDC to every associated RD except the parent it came from,
 * ETSI TS 103 636-5 V2.2.1, Annex C.2.3.1 and C.2.3.2.
 */
static void cdd_client_cdc_push_children(struct net_if *iface, uint8_t *resp, size_t resp_max)
{
	struct cdd_child_snapshot children = {0};
	int resp_len;
	int ret;

	/* Snapshot first: TX must not run under the association lock. */
	dect_net_l2_foreach_child(cdd_child_collect, &children);
	if (children.count == 0U) {
		return;
	}

	resp_len = dect_net_l2_cdd_cdc_response_build(resp, resp_max);
	if (resp_len <= 0) {
		LOG_WRN("CDC update for children not built (%d)", resp_len);
		return;
	}

	for (size_t i = 0; i < children.count; i++) {
		ret = dect_net_l2_cvg_dlc_send(iface, children.ids[i], resp, (size_t)resp_len);
		if (ret < 0) {
			LOG_WRN("CDC update TX to 0x%08x failed (%d)", children.ids[i], ret);
		}
	}
	LOG_INF("CDC update sent to %zu children", children.count);
}
#endif

static int cdd_request_response_build(struct net_if *iface, const uint8_t *sdu, size_t sdu_len,
				      uint8_t *resp, size_t resp_max)
{
	uint32_t parent;

	/* A relay serves the CDC it received from its parent (ETSI TS 103 636-5 V2.2.1,
	 * Annex C.2.2.2); a root serves its own profile.
	 */
	if (dect_net_l2_association_parent_long_rd_id(iface, &parent)) {
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
		return dect_net_l2_cdd_relay_handle_request(sdu, sdu_len, resp, resp_max);
#else
		return -ENOTSUP;
#endif
	}

	return dect_net_l2_cdd_server_handle_request(iface, sdu, sdu_len, resp, resp_max);
}

static enum dect_net_l2_cvg_rx_verdict cvg_rx_cdd(struct net_if *iface, uint16_t ep,
						  const uint8_t *sdu, size_t sdu_len,
						  uint32_t peer_long_rd_id)
{
	uint8_t resp[256];
	int resp_len;
	int ret;

	if (ep == DECT_CVG_EP_CDD_REQ && (IS_ENABLED(CONFIG_NET_L2_DECT_CDD_SERVER) ||
					  IS_ENABLED(CONFIG_NET_L2_DECT_CDD_CLIENT))) {
		if (!cdd_control_peer_allowed(iface, ep, peer_long_rd_id)) {
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		resp_len = cdd_request_response_build(iface, sdu, sdu_len, resp, sizeof(resp));
		if (resp_len > 0) {
			ret = dect_net_l2_cvg_dlc_send(iface, peer_long_rd_id, resp,
						       (size_t)resp_len);
			if (ret < 0) {
				LOG_WRN("CDD response TX failed (%d)", ret);
			}
		} else if (resp_len == -ENOENT) {
			LOG_DBG("CDD Request from 0x%08x dropped: no CDC from parent yet",
				peer_long_rd_id);
		} else {
			LOG_WRN("CDD Request from 0x%08x dropped: response build failed (%d)",
				peer_long_rd_id, resp_len);
		}
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	if (ep == DECT_CVG_EP_CDD_RESP && IS_ENABLED(CONFIG_NET_L2_DECT_CDD_CLIENT)) {
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
		uint32_t old_sink;
		uint32_t new_sink;
		uint8_t old_asn;
		uint8_t new_asn;
		bool old_valid;
#endif

		if (!cdd_control_peer_allowed(iface, ep, peer_long_rd_id)) {
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
		old_valid = dect_net_l2_cdd_cdc_metadata_get(&old_sink, &old_asn);
#endif
		ret = dect_net_l2_cdd_client_handle_response(iface, sdu, sdu_len);
		if (ret != 0) {
			LOG_WRN("CDD Response from 0x%08x dropped: handle failed (%d)",
				peer_long_rd_id, ret);
		}
		if (ret == 0) {
			struct dect_net_l2_context *ctx = net_if_l2_data(iface);

			if (ctx != NULL) {
				ctx->cvg_cdd_received = true;
				ctx->cvg_cdd_fallback = false;
			}
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
			cdd_client_work.refresh = false;
			(void)k_work_cancel_delayable(&cdd_client_work.dwork);
			(void)k_work_cancel_delayable(&cdd_client_work.fallback_dwork);
#endif
		}
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
		if (dect_net_l2_cdd_cdc_metadata_get(&new_sink, &new_asn) &&
		    (!old_valid || old_sink != new_sink || old_asn != new_asn)) {
			cdd_client_cdc_push_children(iface, resp, sizeof(resp));
		}
#endif
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	return DECT_NET_L2_CVG_RX_CONTINUE;
}

enum dect_net_l2_cvg_rx_verdict dect_net_l2_cvg_recv(struct net_if *iface,
						     struct net_pkt *pkt,
						     uint32_t peer_long_rd_id)
{
	struct dect_net_l2_context *ctx = net_if_l2_data(iface);
	uint8_t *scratch = ctx->cvg_rx_scratch;
	size_t sdu_len;
	uint16_t ep;
	const uint8_t *payload;
	size_t plen;
	enum dect_net_l2_cvg_rx_verdict cdd_verdict;
	int ret;

	if (iface == NULL || pkt == NULL) {
		return DECT_NET_L2_CVG_RX_CONTINUE;
	}

	sdu_len = net_pkt_get_len(pkt);
	if (sdu_len == 0U) {
		return DECT_NET_L2_CVG_RX_CONTINUE;
	}

	if (sdu_len > DECT_L2_SDU_MAX) {
		LOG_WRN("CVG RX SDU too large (%zu > %u)", sdu_len, (unsigned int)DECT_L2_SDU_MAX);
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	net_pkt_cursor_init(pkt);
	ret = net_pkt_read(pkt, scratch, sdu_len);
	if (ret < 0) {
		LOG_WRN("CVG RX drop: SDU read failed (%d, %zu bytes) from peer 0x%08x", ret,
			sdu_len, peer_long_rd_id);
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	if (dect_net_l2_cvg_sdu_is_raw_ipv6(scratch, sdu_len)) {
		net_pkt_cursor_init(pkt);
		return DECT_NET_L2_CVG_RX_CONTINUE;
	}

	size_t wire_hdr_len;

	if (dect_net_l2_cvg_decode_sdu(scratch, sdu_len, &ep, &payload, &plen) < 0) {
		LOG_DBG("CVG decode failed (%zu bytes) peer 0x%08x", sdu_len, peer_long_rd_id);
		net_pkt_cursor_init(pkt);
		if (cvg_sdu_looks_framed(scratch, sdu_len)) {
			LOG_WRN("CVG decode failed, drop framed SDU (%zu bytes) from peer 0x%08x",
				sdu_len, peer_long_rd_id);
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		return DECT_NET_L2_CVG_RX_CONTINUE;
	}

	wire_hdr_len = dect_net_l2_cvg_wire_hdr_len(scratch, sdu_len);
	if (wire_hdr_len == 0U) {
		LOG_WRN("CVG RX drop: unknown header (%zu bytes) from peer 0x%08x", sdu_len,
			peer_long_rd_id);
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	cdd_verdict = cvg_rx_cdd(iface, ep, scratch, sdu_len, peer_long_rd_id);
	if (cdd_verdict == DECT_NET_L2_CVG_RX_HANDLED) {
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	if (ep == DECT_CVG_EP_CDD_REQ || ep == DECT_CVG_EP_CDD_RESP) {
		LOG_WRN("CVG EP 0x%04x from peer 0x%08x dropped (CDD role/Kconfig)", ep,
			peer_long_rd_id);
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	if (ep == DECT_CVG_EP_IPV6_FULL) {
		if (!cvg_payload_is_ipv6(payload, plen)) {
#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
			/* Project-specific interop: a peer that labels a 6LoWPAN IPHC payload
			 * as 0x8002 is decoded as 0x8003 instead of being dropped.
			 */
			ret = cvg_hc_rx_to_ipv6(iface, pkt, payload, plen);
			if (ret == 0) {
				net_pkt_set_family(pkt, AF_INET6);
				net_pkt_cursor_init(pkt);
				return DECT_NET_L2_CVG_RX_CONTINUE;
			}
#endif
			LOG_WRN("CVG EP 0x8002 from peer 0x%08x: payload is not IPv6",
				peer_long_rd_id);
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		if (wire_hdr_len + plen != sdu_len) {
			LOG_WRN("CVG EP 0x8002 from peer 0x%08x: length mismatch (%zu + %zu != "
				"%zu)",
				peer_long_rd_id, wire_hdr_len, plen, sdu_len);
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		net_pkt_cursor_init(pkt);
		ret = net_pkt_pull(pkt, wire_hdr_len);
		if (ret < 0) {
			LOG_WRN("CVG EP 0x8002 from peer 0x%08x: header pull failed (%d)",
				peer_long_rd_id, ret);
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		if (net_pkt_get_len(pkt) != plen ||
		    !cvg_payload_is_ipv6(net_pkt_data(pkt), net_pkt_get_len(pkt))) {
			LOG_WRN("CVG EP 0x8002 from peer 0x%08x: after pull is not IPv6",
				peer_long_rd_id);
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		net_pkt_set_family(pkt, AF_INET6);
		net_pkt_cursor_init(pkt);
		return DECT_NET_L2_CVG_RX_CONTINUE;
	}

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
	if (ep == DECT_CVG_EP_IPV6_HC) {
		ret = cvg_hc_rx_to_ipv6(iface, pkt, payload, plen);
		if (ret < 0) {
			if (ret == -EINVAL) {
				LOG_WRN("CVG EP 0x8003 from peer 0x%08x: 6Lo uncompress failed",
					peer_long_rd_id);
			} else if (ret == -ENOBUFS) {
				LOG_WRN("CVG EP 0x8003 from peer 0x%08x: RX buffer too small for "
					"uncompressed IPv6",
					peer_long_rd_id);
			} else {
				LOG_WRN("CVG EP 0x8003 from peer 0x%08x: HC RX failed (%d)",
					peer_long_rd_id, ret);
			}
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		net_pkt_set_family(pkt, AF_INET6);
		net_pkt_cursor_init(pkt);
		return DECT_NET_L2_CVG_RX_CONTINUE;
	}
#else
	if (ep == DECT_CVG_EP_IPV6_HC) {
		LOG_WRN("CVG EP 0x8003 from peer 0x%08x dropped (HC disabled)",
			peer_long_rd_id);
		return DECT_NET_L2_CVG_RX_HANDLED;
	}
#endif

	if (wire_hdr_len + plen != sdu_len) {
		LOG_WRN("CVG EP 0x%04x from peer 0x%08x: length mismatch (%zu + %zu != %zu)", ep,
			peer_long_rd_id, wire_hdr_len, plen, sdu_len);
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	if (dect_net_l2_cvg_ep_handler_deliver(iface, peer_long_rd_id, ep, payload, plen)) {
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	if (dect_net_l2_cvg_ep_is_opaque_application(ep)) {
		net_pkt_cursor_init(pkt);
		ret = net_pkt_pull(pkt, wire_hdr_len);
		if (ret < 0) {
			LOG_WRN("CVG EP 0x%04x from peer 0x%08x: header pull failed (%d)", ep,
				peer_long_rd_id, ret);
			return DECT_NET_L2_CVG_RX_HANDLED;
		}
		net_pkt_set_ll_proto_type(pkt, ep);
		net_pkt_set_l2_processed(pkt, true);
		net_pkt_cursor_init(pkt);
		if (IS_ENABLED(CONFIG_NET_SOCKETS_PACKET) &&
		    IS_ENABLED(CONFIG_NET_SOCKETS_PACKET_DGRAM)) {
			net_packet_socket_input(pkt, ep, NET_SOCK_DGRAM);
		}
		return DECT_NET_L2_CVG_RX_HANDLED;
	}

	LOG_WRN("CVG EP 0x%04x from peer 0x%08x not handled, drop", ep, peer_long_rd_id);
	return DECT_NET_L2_CVG_RX_HANDLED;
}

/* Prepend the CVG header into the headroom of the first fragment, or in a new fragment. */
static int cvg_tx_prepend_hdr(struct net_pkt *pkt, uint16_t ep_id)
{
	struct net_buf *frag = pkt->buffer;
	uint8_t *hdr;

	if (frag != NULL && net_buf_headroom(frag) >= DECT_CVG_PDU_DATA_EP_HDR_LEN) {
		hdr = net_buf_push(frag, DECT_CVG_PDU_DATA_EP_HDR_LEN);
	} else {
		frag = net_pkt_get_frag(pkt, DECT_CVG_PDU_DATA_EP_HDR_LEN, K_NO_WAIT);
		if (frag == NULL) {
			return -ENOMEM;
		}
		hdr = net_buf_add(frag, DECT_CVG_PDU_DATA_EP_HDR_LEN);
		net_pkt_frag_insert(pkt, frag);
	}

	dect_net_l2_cvg_encode_hdr(ep_id, hdr);
	return 0;
}

int dect_net_l2_cvg_frame_tx_opaque_pkt(struct net_pkt *pkt, uint16_t ep_id)
{
	size_t plen;
	int ret;

	if (pkt == NULL || pkt->buffer == NULL) {
		return -EINVAL;
	}

	if (net_pkt_family(pkt) != AF_PACKET) {
		return -EINVAL;
	}

	if (!dect_net_l2_cvg_ep_is_opaque_application(ep_id)) {
		return -EINVAL;
	}

	plen = net_pkt_get_len(pkt);
	if (plen > DECT_MTU) {
		LOG_WRN("CVG opaque TX drop: length %zu > MTU %u", plen, (unsigned int)DECT_MTU);
		return -ENOMEM;
	}

	ret = cvg_tx_prepend_hdr(pkt, ep_id);
	if (ret < 0) {
		LOG_WRN("CVG opaque TX drop: no buffer for CVG header (EP 0x%04x)", ep_id);
		return ret;
	}

	net_pkt_cursor_init(pkt);

	return (int)net_pkt_get_len(pkt);
}

int dect_net_l2_cvg_frame_tx_pkt(struct net_if *iface, struct net_pkt *pkt)
{
	uint16_t ep_id = DECT_CVG_EP_IPV6_FULL;
	bool full_ipv6 = false;
	size_t ip_len;
	int ret;

	if (iface == NULL || pkt == NULL || pkt->buffer == NULL) {
		return -EINVAL;
	}

	if (net_pkt_family(pkt) != AF_INET6) {
		return -EINVAL;
	}

	ip_len = net_pkt_get_len(pkt);
	if (ip_len > DECT_MTU) {
		LOG_WRN("CVG TX drop: IPv6 length %zu > MTU %u", ip_len, (unsigned int)DECT_MTU);
		return -ENOMEM;
	}

#if defined(CONFIG_NET_L2_DECT_CVG_TX_FULL_IPV6_LL_ICMP) || \
	defined(CONFIG_NET_L2_DECT_CVG_TX_FULL_IPV6_UDP)
	/* Optional: full IPv6 for link-local/UDP (interop); default is HC with CDD contexts. */
	if (pkt->buffer->len >= sizeof(struct net_ipv6_hdr)) {
		struct net_ipv6_hdr *iph = NET_IPV6_HDR(pkt);

		if (IS_ENABLED(CONFIG_NET_L2_DECT_CVG_TX_FULL_IPV6_LL_ICMP) &&
		    (net_ipv6_is_ll_addr((struct in6_addr *)iph->dst) ||
		     net_ipv6_is_ll_addr((struct in6_addr *)iph->src))) {
			full_ipv6 = true;
		}

		if (IS_ENABLED(CONFIG_NET_L2_DECT_CVG_TX_FULL_IPV6_UDP) &&
		    iph->nexthdr == IPPROTO_UDP) {
			full_ipv6 = true;
		}
	}
#endif

#if defined(CONFIG_NET_6LO) && defined(CONFIG_NET_L2_DECT_CVG_HC)
	if (!full_ipv6 && (hc_ready_get(iface) ||
			   !IS_ENABLED(CONFIG_NET_L2_DECT_CVG_HC_REQUIRE_CDD))) {
		/* Fails only in its length checks, before the packet is modified. */
		ret = net_6lo_compress(pkt, true);
		if (ret < 0) {
			LOG_WRN("CVG TX HC fallback to 0x8002: 6Lo compress failed (%d)", ret);
		} else {
			ep_id = DECT_CVG_EP_IPV6_HC;
		}
	} else if (!full_ipv6) {
		LOG_DBG("CVG TX using 0x8002 (HC not ready, waiting for CDD)");
	}
#else
	ARG_UNUSED(full_ipv6);
#endif

	ret = cvg_tx_prepend_hdr(pkt, ep_id);
	if (ret < 0) {
		LOG_WRN("CVG TX drop: no buffer for CVG header (EP 0x%04x)", ep_id);
		return ret;
	}

	/* The driver must take the destination from the link address, not the IPv6 header. */
	net_pkt_set_family(pkt, AF_PACKET);
	net_pkt_cursor_init(pkt);

	return (int)net_pkt_get_len(pkt);
}

static int cdd_path_init(void)
{
#if defined(CONFIG_NET_L2_DECT_CDD_CLIENT)
	k_work_init_delayable(&cdd_client_work.dwork, cdd_client_work_handler);
	k_work_init_delayable(&cdd_client_work.fallback_dwork, cdd_client_fallback_handler);
#endif
#if defined(CONFIG_NET_L2_DECT_CDD_SERVER)
	k_work_init_delayable(&cdd_server_bcast.dwork, cdd_server_bcast_handler);
#endif
	return 0;
}

SYS_INIT(cdd_path_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
