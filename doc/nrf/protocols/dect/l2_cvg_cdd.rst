.. _dect_l2_cvg_cdd:

DECT NR+ L2 CVG and CDD (host)
##############################

.. warning::
   :kconfig:option:`CONFIG_NET_L2_DECT_CVG` is **experimental**. APIs and wire behavior may
   change. Do not rely on it for production deployments until interop and on-target validation
   are complete (see :ref:`dect_l2_cvg_cdd_release_gaps`).

The host-side Convergence Layer (CVG) and Configuration Data Distribution (CDD) live in
``subsys/net/dect/l2/`` when :kconfig:option:`CONFIG_NET_L2_DECT_CVG` is enabled.
The modem adds MAC/DLC framing; the application supplies the **DLC SDU** body as an
**ETSI TS 103 636-5 CVG PDU** (Data EP IE) with **874-3** End Points (0x8002–0x8005).
:c:func:`dect_net_l2_recv` and ``dect_net_l2_send`` encode/decode that CVG PDU on the
host (L2 adds no DLC routing header). A CDD Response contains the
Part 5 Annex C Content PDU and its data items inside the outer **636-5 Data EP IE**.
The IPv6 profile data item uses the IPv6 Control and IPv6 Address elements of
ETSI TS 103 874-3 V1.2.1 Annex A.

Specification editions and implementation scope
===============================================

The CDD Request and Content PDU envelope follow ETSI TS 103 636-5 **V2.2.1 (2026-01)**
Annex C: a complete-content request is the one-octet value ``0x00``; a response has a
7-octet Content header followed by 3-octet data-item headers.
The separately versioned IPv6 profile is ETSI TS 103 874-3 **V1.2.1 (2026-01)**;
its Annex A defines IPv6 configuration data, which the profile data item follows.
The only proprietary part of a CDD Response is the optional Nordic data item with the sink
Long RD ID (EP ``0xA010``).

End Points
==========

* **0x8002** — full IPv6 user datagram
* **0x8003** — RFC 6282 header-compressed datagram (after CDD contexts on PT)
* **0x8004** — CDD Request
* **0x8005** — CDD Response (Annex C Content PDU with an IPv6 profile data item at EP
  **0x8003**)

Company-specific and other non-public EPs are listed in the
`ETSI PNNS DECT-2020 NR Endpoint Multiplexing Addresses
<https://portal.etsi.org/PNNS/Protocol-Specification-Allocation/DECT-2020-NR-Endpoint-Multiplexing-Addresses>`_.
The stack does not assign semantics to opaque application EPs; applications define the payload
format. Nordic allocations ``0xA00C``–``0xA00F`` are one example (``0xA010`` is used by the stack).

.. _dect_l2_cvg_opaque_raw:

Opaque application data (AF_PACKET)
===================================

When :kconfig:option:`CONFIG_NET_L2_DECT_CVG` is enabled, applications send and receive opaque
bytes on the DECT interface with **Zephyr packet sockets** (``AF_PACKET``, ``SOCK_DGRAM``), the
same mechanism used by the ``dect tx`` / ``dect rx`` shell commands.
IPv6 and CDD traffic continues to use the normal IPv6 socket path; the L2 wraps those as EP
**0x8002** / **0x8003** / **0x8004** / **0x8005** automatically.

**Transmission:** Set ``sockaddr_ll.sll_addr`` to the peer's 4-byte long RD ID (network byte
order), ``sll_ifindex`` to the DECT interface, and ``sll_protocol`` to ``htons(ep)`` where
``ep`` is an **application opaque** End Point (see :c:func:`dect_cvg_ep_is_opaque_application`
in :file:`include/net/dect/dect_cvg_ep.h`). Typical values are **company-specific** allocations
(for example ``0xA00C`` for Nordic, ``0xA011`` for another vendor). Values in the
**public-specification** range ``0x8000``–``0x8FFF`` and the L2-managed IPv6/CDD EPs
``0x8002``–``0x8005`` must not be used on this path.
The L2 prepends the 636-5 Data EP IE and sends the DLC SDU.
Leave ``sll_protocol`` zero to send a **legacy unframed** DLC SDU (no CVG header).

**Reception:** The L2 decodes CVG SDUs with opaque application EPs, strips the CVG header, and
delivers the payload to bound packet sockets.
The source long RD ID is available from the packet socket address, as with legacy raw RX.

Without :kconfig:option:`CONFIG_NET_L2_DECT_CVG`, opaque sends are always unframed and this section
does not apply (for example modem-MAC builds that do not enable CVG).

The ``dect tx`` command is a thin wrapper around this API: when CVG is enabled it sets
``sll_protocol`` from :kconfig:option:`CONFIG_DECT_L2_SHELL_CVG_RAW_EP` (default ``0xA00C``,
restricted to Nordic ``0xA00C``–``0xA00F``).
Other applications may use **any** opaque EP allowed by :c:func:`dect_cvg_ep_is_opaque_application`
and do not need the shell Kconfig option.

Example (PT to FT, long RD ID ``1``, EP ``0xA00C``):

.. code-block:: c

   #include <net/dect/dect_cvg_ep.h>
   #include <zephyr/net/socket.h>

   struct sockaddr_ll dst = {
       .sll_family = AF_PACKET,
       .sll_ifindex = dect_ifindex,
       .sll_protocol = htons(DECT_CVG_EP_NORDIC_OPAQUE_DEFAULT),
       .sll_halen = sizeof(uint32_t),
   };
   uint32_t peer = htonl(1U);
   memcpy(dst.sll_addr, &peer, sizeof(peer));

   zsock_sendto(fd, payload, payload_len, 0, (struct sockaddr *)&dst, sizeof(dst));

.. _dect_l2_cvg_ep_handlers:

CVG End Point handlers (exclusive)
==================================

When :kconfig:option:`CONFIG_NET_L2_DECT_CVG_EP_HANDLERS` is enabled, a module can register a
callback for a specific End Point with :c:func:`dect_cvg_ep_handler_register`.
The L2 invokes the handler on RX **after** IPv6 and CDD processing and **before** the generic
packet-socket path.
Registration is **exclusive**: that EP is not delivered to ``AF_PACKET`` listeners.

Stack-managed EPs ``0x8002``–``0x8005`` cannot be registered.
By default, only application opaque EPs (see :c:func:`dect_cvg_ep_is_opaque_application`) may be
registered.
Enable :kconfig:option:`CONFIG_NET_L2_DECT_CVG_EP_HANDLER_ALLOW_PUBLIC` to register handlers in
the public-spec range (for example ``0x8006``) when you own that specification binding.

Transmit without packet sockets: :c:func:`dect_cvg_ep_send` encodes a CVG SDU and passes it to
the DECT driver on the given interface.

Example:

.. code-block:: c

   #include <net/dect/dect_cvg_ep_handler.h>

   static enum dect_cvg_ep_rx_result my_ep_rx(struct net_if *iface,
       uint32_t peer_long_rd_id, uint16_t ep, const uint8_t *payload,
       size_t payload_len, void *user_data)
   {
       /* Non-blocking work only. */
       return DECT_CVG_EP_RX_HANDLED;
   }

   const struct dect_cvg_ep_handler h = { .ep = 0xA00DU, .rx = my_ep_rx };
   dect_cvg_ep_handler_register(&h);

   dect_cvg_ep_send(dect_iface, dst_long_rd_id, 0xA00DU, buf, len);

CDD Content PDU
===============

The Annex C CDD Request PDU is one octet; ``0x00`` requests the complete configuration
content. A CDD Response carries a Content PDU with a fixed 7-octet header: Type/Reserved,
Sink Long RD ID, Application Sequence Number, and data-item count. Each data item has a
16-bit EP address, an 8-bit length, and that many content octets. The current client
rejects malformed or truncated items, trailing bytes, a missing IPv6 profile item, and
duplicate IPv6 profile items.

IPv6 profile data is carried as End Point ``0x8003`` in the elements of TS 103 874-3
V1.2.1 Annex A. The fields of each element are packed from the most significant bit in the
order of the Annex A tables:

* The IPv6 Control element is one octet: element type 0, element version 0, RFU, and the
  Re-register bit. The FT sends the Re-register bit as 0. The element is mandatory and the
  PT rejects a profile without it.
* An IPv6 Address element starts with one octet of element type 1, element version 0, RFU,
  prefix type, and context usage. The second octet holds the context ID (0 when the
  context usage is 0) and the service ID. A prefix element (prefix type 0) then has an
  8-byte prefix, an address element (prefix type 1) a 16-byte address. The FT sends the GUA,
  ULA and link-local prefixes and the DNS servers (service ID 1). The PT uses prefixes and
  DNS addresses and skips other services.

The CDD Content header carries the sink Long RD ID and the Application Sequence Number;
neither is part of the profile elements. With
:kconfig:option:`CONFIG_NET_L2_DECT_CDD_INCLUDE_PROPRIETARY_SINK_LONG_RD`, the FT adds a
second CDC data item with EP ``0xA010`` (Nordic company-specific) and the 4-octet sink Long
RD ID in big endian. A receiver that does not know the EP skips the item.

TS 103 874-3 V1.2.1 Annex A.2 states element lengths of 9 and 18 octets, but its field
table has a 2-octet header, so the stack uses 10 octets for a prefix element and 18 octets
for an address element. Confirm this reading with an independent implementation before
claiming conformance. The profile tests use hand-built Annex A element bytes; agreement
between this client and server alone is no proof.

Fixed Terminal / sink builds the profile with :c:func:`dect_net_l2_cdd_server_collect_profile`
and installs the same 6Lo contexts locally when a child associates and when building a CDD
Response so EP **0x8003** traffic from PTs can be decompressed on the FT.

With **CONFIG_NET_L2_DECT_CDD_INCLUDE_LL_CONTEXT** (FT/sink only, default when CDD server + HC),
the profile includes **fe80::/64** as a 6Lo context (CID :kconfig:option:`CONFIG_NET_L2_DECT_CDD_CTX_LL`).
The PT applies that IE whenever HC is enabled; it does not need ``INCLUDE_LL_CONTEXT`` in its build.
Optional **CONFIG_NET_L2_DECT_CVG_TX_FULL_IPV6_LL_ICMP** and
**CONFIG_NET_L2_DECT_CVG_TX_FULL_IPV6_UDP** force EP **0x8002** for link-local and UDP (debug /
interop only; default is **0x8003** on both PT and FT after CDD).

**6Lo contexts vs ``hc_ready``:** ``hc_ready=1`` means the received CDD profile advertised at
least one prefix with Context Usage = 1 (ETSI TS 103 874-3 V1.2.1, Annex A.2 Table A-2) and
those prefixes were installed using :c:func:`dect_net_l2_cdd_apply_hc_contexts`
(``net_6lo_set_context`` with CIDs from Kconfig: GUA, ULA, optional link-local /64). When the
FT disables :kconfig:option:`CONFIG_NET_L2_DECT_CVG_HC`, it publishes all prefix elements with
Context Usage = 0 (CID 0), so HC-capable PTs and relays keep user TX on EP **0x8002** (full
IPv6) while still applying prefixes, DNS, and CDC caching without falling back to legacy raw
IPv6. That does **not** mean every packet uses a context when ``hc_ready=1``.
Zephyr IPHC (:c:func:`net_6lo_compress`) picks per packet:

* **Link-local** ``fe80::/64`` with zeroes in bytes 2–7 (DECT ``fe80::<rd>:…`` style) uses
  stateless LL SAC/DAM compression and does not require the LL context IE.
* **GUA/ULA** addresses whose first /64 matches an installed context use **CID** compression;
  **both** PT and FT must have the **same** prefix and CID (CDD profile GUA from eth sink,
  ULA from Kconfig). If the sender sets CID and the peer lacks that context, RX logs
  ``6Lo uncompress failed`` and drops the SDU.
* **Off-prefix** destinations (for example ``2001:4860:4860::8888``) use inline IPHC or GUA
  context for the source address only; the default router on ``dect0`` is still required.

**CONFIG_NET_L2_DECT_CDD_CLIENT_PARENT_DEFAULT_ROUTER** (PT, default y with CDD client) installs the
parent as the IPv6 default router on ``dect0`` so DNS and off-prefix Internet traffic match
pre-CVG routing behavior through the FT border router.
DNS addresses are taken from the Zephyr resolver **RA (RDNSS) entries first**; if none exist,
other configured IPv6 DNS servers are used (multicast/mDNS/LLMNR skipped).

Portable Terminal parses the response, logs the profile (:c:func:`dect_net_l2_cdd_profile_log`),
installs 6Lo contexts from prefix IEs, and applies DNS Address IEs to the resolver when
:kconfig:option:`CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS` is enabled (default in
:file:`cvg_cdd_pt.conf` for ``dect_shell``). Use :kconfig:option:`CONFIG_DNS_SERVER_IP_ADDRESSES=n`
on the PT so Kconfig does not seed static resolvers; enable
:kconfig:option:`CONFIG_DNS_RECONFIGURE_CLEANUP` so CDD refresh replaces prior entries.
GUA/ULA are not installed as interface addresses.

Network management
==================

CVG/CDD state is exposed on the existing DECT status query (no separate CVG-only command):

* **Request:** :c:ref:`NET_REQUEST_DECT_STATUS_INFO_GET` on the DECT ``net_if`` (same as
  ``dect status`` in :ref:`dect_shell_application`).
* **Response:** :c:struct:`dect_status_info` includes :c:struct:`dect_cvg_status` when
  :kconfig:option:`CONFIG_NET_L2_DECT_CVG` is enabled:

  * ``hc_enabled`` — build includes EP 0x8003 compression
  * ``hc_ready`` — PT: CDD contexts applied; HC TX allowed
  * ``cdd_fallback`` — PT: using legacy raw IPv6 on DLC after CDD timeout
  * ``cdd_dns_count`` — PT: DNS servers applied from the last CDD profile
  * ``cdd_profile_asn`` — ASN (CDC Application Sequence Number) from the last CDD profile applied locally
  * ``cdd_6lo_gua`` / ``cdd_6lo_ula`` / ``cdd_6lo_ll`` — last applied /64 prefixes and CIDs
    (``dect status`` prints these under **CDD 6Lo (last applied)**)

Optional future work: a dedicated ``NET_EVENT_DECT_CVG_*`` when CDD completes (today, poll
status or watch logs).

**PT client:** After parent association the stack sends one CDD Request (EP 0x8004). It waits
:kconfig:option:`CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT` seconds for a Response
(unicast answer or server broadcast). If none arrives, TX falls back to legacy raw IPv6 on DLC
(same as pre-CV G behavior); RX still accepts legacy raw SDUs when enabled.

**FT server:** Answers Requests as before. When
:kconfig:option:`CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL` is greater than zero, the FT
also sends an unsolicited CDD Response to each associated child on that interval.

Kconfig profile
===============

.. code-block:: kconfig

   CONFIG_NET_L2_DECT_CVG=y
   CONFIG_NET_L2_DECT_CDD=y
   CONFIG_NET_L2_DECT_CVG_HC=y
   CONFIG_NET_L2_DECT_CVG_HC_REQUIRE_CDD=y
   CONFIG_NET_L2_DECT_CVG_LEGACY_RAW_IPV6=y

SDU size and :kconfig:option:`CONFIG_NET_L2_DECT_MTU`
=====================================================

The DECT ``net_if`` MTU is :kconfig:option:`CONFIG_NET_L2_DECT_MTU` (default **1280**, IPv6
minimum). It is the largest IPv6 packet the interface carries.

The TX size check in ``dect_net_l2_cvg_frame_tx_pkt`` (IPv6 send wrapping in ``dect_net_l2_send``,
framed in place in the outgoing ``net_pkt``) limits the IPv6 packet to **``DECT_MTU``**.
The CVG Data EP header comes on top, so a DLC SDU can be up to **``DECT_L2_SDU_MAX``**
(``DECT_MTU`` + 5 bytes) when the packet is not header compressed.
The CVG RX scratch buffer (``dect_net_l2_cvg_recv``) and the driver TX and RX buffers are sized
to ``DECT_L2_SDU_MAX``.
If you raise ``CONFIG_NET_L2_DECT_MTU`` (for example 1500 on Ethernet sink builds), both values
follow.

Security and untrusted DLC peers
================================

DECT association only proves the modem completed a link procedure; **any implementation** may
send arbitrary DLC SDU bytes. CVG/CDD does not sign or encrypt profile contents.

When :kconfig:option:`CONFIG_NET_L2_DECT_CVG` is enabled, the L2 path **always**:

* Drops SDUs longer than ``DECT_L2_SDU_MAX`` on the CVG path (interface MTU plus the CVG header).
* Drops SDUs that look like CVG (EP 0x8000–0x8fff) but fail header decode; non-CVG legacy
  payloads (for example raw AF_PACKET lab traffic) are unchanged. Each drop is logged at
  **WRN** on module ``net_l2_dect_cvg`` (unknown EP, 0x8003 with HC disabled, decode fail,
  0x8002/0x8003 payload errors, CDD role mismatch). TX **HC fallback to 0x8002** (compress/
  encode failure) is also **WRN**; missing dst long RD ID / SDU build failure is **WRN** on
  ``net_l2_dect``.
* Requires IPv6 version 6 after EP 0x8002 / 0x8003 unwrap before passing to the stack.
* Handles **CDD Request** only from an **associated child** (FT) and **CDD Response** only
  from the **current parent** (PT).
* Caps inner CDD profile size using
  :kconfig:option:`CONFIG_NET_L2_DECT_CDD_PROFILE_MAX_LEN`.

Release 1 vs Release 2 (MAC / CVG)
==================================

NCS host CVG/CDD targets **ETSI TS 103 874-3** (IPv6 access profile) on **Release 1-style
DLC SDUs**: **DLC service type 0 without a routing header**, then the CVG EP header
(0x8002–0x8005) and payload. That matches how **nRF91 libmodem / ``dect_mdm``** exposes DLC
data today: opaque SDU bytes with source/destination long RD IDs from the MAC, not a parsed
routing header on the application MCU.

**Release 2** (ETSI TS 103 636-5 v2.x) extends the same DLC/CVG family with optional **routing
headers** (bitmap, src/dst long RD ID, hop/limit/delay/sequence fields) and additional **CVG
service types** (for example segmentation, flow control). Multi-hop **packet routing** to a
backend and some downlink flooding paths rely on those features. The IPv6 profile (874-3) still
uses the same EP multiplexing; the difference is often *how* the SDU is wrapped below CVG on
multi-hop networks.

**Recommendation for nRF91 1.x MAC products:** stay on the **Release 1 / no routing header**
host implementation until the modem API delivers routing-header SDUs (or strips them
consistently) and you need Release 2 routing or CVG service types. Adding Release 2 in host
L2 alone, without MAC support, would not interoperate on the air. When the modem gains Release
2 DLC/CVG, NCS would need explicit RX/TX routing-header handling before switching default
profile.

Remaining trust (no cryptographic fix in Release 1):

* **CDD profile** — A parent can still publish 6Lo contexts (and DNS when
  :kconfig:option:`CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS` is enabled) that the PT applies.
  ``dect_shell`` PT overlays enable DNS apply with no static :kconfig:option:`CONFIG_DNS_SERVER*`
  only when the FT parent is trusted.
* **Legacy raw IPv6** — With :kconfig:option:`CONFIG_NET_L2_DECT_CVG_LEGACY_RAW_IPV6`, peers
  can skip CVG framing. For strictest RX, disable legacy and rely on CVG EPs only (and PT
  fallback timing only where you accept raw TX/RX).

DeSh (``dect_shell``) overlays
==============================

From ``nrf/samples/dect/dect_shell/``:

**Portable Terminal** (CVG/CDD client only; merge after default ``prj.conf``):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf"

**Fixed Terminal / Ethernet sink** (CDD server; DNS prefers RA RDNSS on ``eth0``):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -- \
     -DSHIELD=seeed_w5500 \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf" \
     -DEXTRA_DTC_OVERLAY_FILE="eth-rx.overlay;w5500-seeed-static-mac.overlay"

Use the same CVG/CDD overlays on **both** kits. After ``dect associate`` on the PT, watch PT logs for
``CDD IPv6 profile`` (GUA/ULA/DNS). User IPv6 traffic uses EP 0x8003 once contexts are applied.

Tests
=====

Integration tests (Unity + mock libmodem, full L2/driver path):
``nrf/tests/drivers/dect/dect_mdm/integration/``.

* ``unity.dect_integration_test.cvg_cdd`` — PT (CDD client, PPP uplink):
  ``cvg_cdd_integration.conf`` + ``cvg_cdd_pt.conf``.
* ``unity.dect_integration_test.eth_sink.cvg_cdd`` — FT CDD server + eth sink GUA/DNS:
  ``eth_sink.conf`` + ``cvg_cdd_integration.conf``.

Integration tests assert the current experimental profile bytes and **636-5 Data EP**
CVG PDUs (CDD Request on EP ``0x8004`` and Response ``0x8005`` with an Annex C Content
PDU and IPv6 profile data item at EP ``0x8003``). These profile-byte checks are not
Annex A conformance vectors. HC coverage
installs 6Lo contexts from CDD, verifies EP **0x8003** TX is smaller than full IPv6,
round-trips decompress, and checks ``dect_net_l2_cvg_recv`` unwraps HC to the original
IPv6/UDP payload.

**Security (built-in CVG path):** ``test_dect_cvg_rx_security_defaults`` (MTU oversize,
malformed CVG, non-IPv6 0x8002, profile max length), ``test_dect_cvg_ft_cdd_wrong_child_peer``,
``test_dect_cvg_pt_cdd_wrong_parent_peer``, plus negative decode cases in
``test_dect_cvg_cdd_negative_and_dns_apply``.

.. _dect_l2_cvg_cdd_release_gaps:

Experimental status — gaps before a stable release
====================================================

The implementation is suitable for lab and early interop trials. The following items remain
before treating CVG/CDD as production-ready:

Scope and architecture
----------------------

* **Host L2, DLC SDU interop** — CVG PDU encode/decode and CDD run in ``subsys/net/dect/l2/``
  on the application MCU. The modem does not interpret 874-3 End Points; **interop is on the
  DLC SDU bytes** (636-5 Data EP IE + payload). All peers must use the same layout.
  Legacy raw IPv6 (no CVG header): :kconfig:option:`CONFIG_NET_L2_DECT_CVG_LEGACY_RAW_IPV6`.
* **Release 1 profile** — No DLC routing header; 874-3 EPs 0x8002–0x8005 inside Data EP IE.
  Full CVG service types (segmentation ARQ on CVG) are out of scope until added.
* **Stack-internal** — No public application API for CDD profile fields. PT installs **6Lo
  contexts** from CDD prefix IEs and may **apply DNS** from Address IEs when
  :kconfig:option:`CONFIG_NET_L2_DECT_CDD_CLIENT_APPLY_DNS` is enabled. GUA/ULA are **not**
  applied to ``net_if`` addressing (prefixes are for HC contexts only).
* **DECT NR+ RPC** — CVG/CDD is not validated on the split-host RPC path; assume local L2
  + ``dect_mdm`` only unless tested on your topology.

Interop and behavior
----------------------

* **Legacy raw IPv6** — Optional RX/TX fallback (:kconfig:option:`CONFIG_NET_L2_DECT_CVG_LEGACY_RAW_IPV6`)
  exists for migration; mixed CVG/non-CVG peers need explicit network planning.
* **Context IDs** — GUA/ULA 6Lo context IDs (:kconfig:option:`CONFIG_NET_L2_DECT_CDD_CTX_GUA`,
  :kconfig:option:`CONFIG_NET_L2_DECT_CDD_CTX_ULA`) must match between FT and PT builds.
* **CDD timing** — PT fallback after
  :kconfig:option:`CONFIG_NET_L2_DECT_CDD_CLIENT_RESPONSE_TIMEOUT` and optional FT
  :kconfig:option:`CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL` need validation on real
  links (latency, association churn, many children).
* **Cellular sink FT** — Integration tests emphasize **Ethernet sink** GUA/DNS for the CDD
  server; cellular/PPP sink profiles have less automated coverage.

Validation and quality
----------------------

* **On-target testing** — Automated tests are **native_sim** Unity integration with mocked
  libmodem (Twister ``unity.dect_integration_test.cvg_cdd`` /
  ``unity.dect_integration_test.eth_sink.cvg_cdd``). There is no standard CI Twister run on
  nRF91 hardware with two-kit CVG interop yet.
* **Samples** — ``dect_shell`` CVG overlays are manual (build + associate + traffic); no
  sample-level Twister scenario for CVG on boards.
* **Coverage** — Line coverage target (~75%) applies to CVG/CDD L2 sources through integration
  ``-C`` runs; not all error paths or ``dect_net_l2.c`` hook branches are gated in CI.

Documentation and operations
----------------------------

* **Field checklist** — Before enabling in the field: matching overlays on FT and PT, confirm
  CDD Response in logs, confirm user traffic uses EP 0x8003 after CDD, and plan fallback
  window for PTs that miss CDD.
* **Monitoring** — Poll :c:struct:`dect_cvg_status` using
  :ref:`NET_REQUEST_DECT_STATUS_INFO_GET` (``dect status`` in shell); after CDD apply, the shell
  prints **CDD 6Lo (last applied)** lines (GUA/ULA/LL cid and /64 prefix) from the cached profile,
  not a live read of the Zephyr 6Lo table. Set :kconfig:option:`CONFIG_NET_L2_DECT_CVG_LOG_LEVEL_WRN`
  or **DBG** during trials. ICMP ping
  timeouts with **no** ``net_l2_dect_cvg`` lines usually mean loss outside CVG (routing, BR,
  modem TX, or echo replies never received), not a malformed EP unwrap on that node.
* **Threat model** — Document CDD/DNS trust for deployments where peers are not under your
  control (see *Security and untrusted DLC peers* above).
