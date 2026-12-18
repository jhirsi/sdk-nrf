DECT NR+ RPC Ethernet Sink / Border Router Design
#################################################

Overview and scope
******************

Previously, DECT NR+ RPC (:file:`subsys/net/dect/rpc` and :file:`samples/dect/dect_rpc`)
was used only in the **PT / leaf role**: the RPC server ran a DECT PT (either
``dect_mdm`` or ``dect_phy_mac_sample``), and the RPC client acted as an IPv6
end-host on its mirrored ``dect0`` interface.

This document specifies the design for running DECT NR+ RPC in the
**FT / Sink / Border Router (BR)** role, where the upstream Ethernet connection
to the LAN/Internet lives on the **RPC client** (host) MCU and the DECT NR+
radio/MAC stack lives on the **RPC server** MCU.

Initial hardware scope
======================

For the initial implementation, this role is scoped exclusively to **two nRF9151 DKs**:

* **RPC client (BR / Ethernet host)**: nRF9151 DK with the **Seeed Studio W5500**
  Ethernet shield (``-DSHIELD=seeed_w5500``), running with ``CONFIG_NRF_MODEM_LIB=n``
  (no modem IPC shared memory, no DECT MAC).
* **RPC server (DECT FT radio)**: nRF9151 DK running the application-core PHY MAC
  (``drivers/dect/dect_phy_mac_sample``, RA or SA mode, with SSR) as an FT root
  (``CONFIG_DECT_DEFAULT_DEV_TYPE_FT=y``, default long RD ID ``1``).

Why this split
==============

On a single nRF9151 DK, combining ``dect_phy_mac_sample`` (FT cluster, SA/SSR,
Mode 1 crypto, CVG/CDD) with ``eth0`` (W5500 driver, IPv6 routing, ND proxy,
large RX/TX packet pools) is tight in non-secure SRAM. Splitting the roles
across two nRF9151 DKs gives each side dedicated SRAM:

* The **RPC server** keeps its SRAM for ``dect_phy_mac_sample`` (MAC heap,
  HARQ, DLC reassembly, SA/SSR tables) and CVG/CDD serving.
* The **RPC client** (no modem, no MAC) has ample SRAM for ``eth0``, IPv6
  forwarding, ``SINK_ROUTE96``, ND proxy tables, and large Ethernet/RPC packet
  pools.

System architecture
*******************

.. code-block:: text

   LAN / Internet Router
            |
          eth0 (Seeed W5500 on SPI3)
   +---------------------------------------------+
   | RPC Client — nRF9151 DK (no modem)          |
   |  - eth0: RA / RDNSS / upstream /64 route    |
   |  - IPv6 forwarding (eth0 <-> dect0)         |
   |  - SINK_ROUTE96 (/96 route on client dect0) |
   |  - ND proxy for DECT PTs/descendants        |
   |  - Mirrored dect0 (DECT_RPC_L2)             |
   +---------------------------------------------+
            |
     UART1 RPC (1 Mbps, RTS/CTS, remapped pins on client)
            |
   +---------------------------------------------+
   | RPC Server — nRF9151 DK (DECT modem)        |
   |  - dect_phy_mac_sample FT (backend/root)    |
   |  - NET_L2_DECT + CVG/CDD server             |
   |  - Local dect0 (no eth0 on server)          |
   +---------------------------------------------+
            |
       DECT NR+ OTA (RA or SA, SSR)
            |
      Relays / Leaf PTs

Hardware and pinmux (nRF9151 DK + Seeed W5500)
**********************************************

Pin conflict on the RPC client
==============================

On the nRF9151 DK, the Arduino SPI bus (``spi3``, used by ``seeed_w5500``) uses
the same pins as the default RPC ``uart1`` overlay
(:file:`samples/dect/dect_rpc/boards/nrf9151dk_nrf9151_ns.overlay`):

* ``P0.10``: Arduino D10 / ``spi3`` CS vs default ``uart1`` RX
* ``P0.11``: Arduino D11 / ``spi3`` MOSI vs default ``uart1`` TX
* ``P0.12``: Arduino D12 / ``spi3`` MISO vs default ``uart1`` CTS
* ``P0.13``: Arduino D13 / ``spi3`` SCK vs default ``uart1`` RTS

``uart1`` (``0x40009000``) and ``spi3`` (``0x4000b000``) are independent
peripherals, so no peripheral ID conflict exists. A dedicated client-sink
devicetree overlay remaps ``uart1`` (``nordic,rpc-uart``) on the client
nRF9151 DK to four free GPIOs on the exposed side header next to GND
(``P0.22``–``P0.25``; ``P0.21`` is external flash CS and ``P0.26``–``P0.27``
are ``uart0`` VCOM0):

.. table:: UART1 RPC wiring (client nRF9151 DK + Seeed W5500 to server nRF9151 DK).

   +----------------------------------------+----------------------------------------+
   | RPC client (nRF9151 DK side header)    | RPC server (nRF9151 DK, default pins)  |
   +========================================+========================================+
   | P0.23 (TX)                             | P0.10 (RX)                             |
   +----------------------------------------+----------------------------------------+
   | P0.22 (RX)                             | P0.11 (TX)                             |
   +----------------------------------------+----------------------------------------+
   | P0.25 (RTS)                            | P0.12 (CTS)                            |
   +----------------------------------------+----------------------------------------+
   | P0.24 (CTS)                            | P0.13 (RTS)                            |
   +----------------------------------------+----------------------------------------+
   | GND                                    | GND                                    |
   +----------------------------------------+----------------------------------------+

Seeed W5500 INTn polling
========================

Match :file:`samples/dect/dect_shell/w5500-seeed.overlay`: Rev 1.01 Seeed W5500
shields ship without R25 populated (INTn does not reach D2), so the client
overlay removes ``int-gpios`` from ``&eth_w5500`` and uses W5500 polling mode
(with a short poll period as in :file:`eth_w5500_seeed.conf`). Disable
``CONFIG_DK_LIBRARY`` on the client to avoid button/LED GPIO conflicts with the
Arduino header.

Control plane
*************

Today, :file:`subsys/net/dect/l2/dect_net_l2_sink.c` and
:file:`subsys/net/dect/l2/dect_net_l2_cdd.c` assume ``eth0`` and ``dect0`` live
on the same MCU. With ``eth0`` on the RPC client, the control plane splits as
follows.

New RPC command: ``DECT_RPC_CMD_SINK_UPDATE`` (client to server)
================================================================

Add a new command ID to ``enum dect_rpc_cmd_server`` in
:file:`subsys/net/dect/rpc/common/dect_rpc_ids.h`:

* **Direction**: RPC client to RPC server (synchronous ``cmd_rsp`` returning
  ``int32_t`` status).
* **CBOR payload**:

  1. ``bool up``: ``true`` when the client's ``eth0`` uplink has a usable
     delegated global ``/64`` prefix; ``false`` when the uplink or prefix is
     lost.
  2. ``bstr[16] gua_prefix``: global ``/64`` prefix learned on client ``eth0``
     (zeroed when ``up == false``).
  3. ``uint8_t dns_count`` (0..``CONFIG_NET_L2_DECT_CDD_MAX_DNS_SERVERS``)
     followed by ``dns_count`` entries of ``bstr[16]`` IPv6 DNS server
     addresses learned on client ``eth0`` (RA RDNSS or configured upstream DNS).

Server-side handling
====================

When the RPC server receives ``DECT_RPC_CMD_SINK_UPDATE``:

1. **Sink prefix state**:
   * Store the remote sink state in :file:`dect_net_l2_sink.c` (under a new
     remote-sink mode, e.g. ``CONFIG_NET_L2_DECT_BR_REMOTE_SINK`` so the server
     does not require ``CONFIG_NET_L2_ETHERNET``).
   * When ``up == true``, rebuild the on-DECT ``/96`` sink prefix
     (``gua_prefix[0..7] || htonl(transmitter_long_rd_id)``) and invoke
     ``dect_net_l2_sink_ipv6_config_changed()`` on server ``dect0``.
   * When ``up == false``, clear the sink prefix and notify L2.
2. **CDD server profile**:
   * ``dect_net_l2_cdd_server_collect_profile()`` reads the pushed GUA ``/64``
     prefix from the remote sink state and uses the pushed DNS list instead of
     querying a local ``eth0`` DNS resolver.
   * Bump the CDD server profile ASN, update local 6Lo HC contexts, and
     schedule an immediate CDD broadcast / serve updated CDD Responses to
     associating PTs and relays.
3. **MAC backend mode**:
   * ``dect_phy_mac_sample`` defaults to ``DECT_PHY_MAC_BACKEND_AUTO``, which
     already treats an FT-only node (``DECT_DEVICE_TYPE_FT`` without PT) as a
     backend sink advertising ``route_cost = 0`` (Mesh root).
   * Optionally, gate or keep backend advertisement aligned with sink readiness
     if needed during bring-up; initially, FT-only auto-backend starts the
     cluster immediately on ``dect connect`` (or ``AUTO_CONNECT=y``) and starts
     serving ULA immediately, then upgrades to GUA + DNS once
     ``DECT_RPC_CMD_SINK_UPDATE(up=true)`` arrives.
4. **Address mirror back to client**:
   * Updating server ``dect0``'s GUA address and ``/96`` prefix fires
     ``NET_EVENT_IPV6_ADDR_ADD`` / ``NET_EVENT_IPV6_PREFIX_ADD``, which already
     triggers ``DECT_RPC_CMD_IF_ADDRS_CHANGED`` toward the client.
   * The client runs ``DECT_RPC_CMD_IF_GET_ADDRS`` and mirrors the ``/96``
     prefix and addresses onto client ``dect0``.

Client-side handling
====================

A new client BR module (enabled by e.g. ``CONFIG_DECT_NR_RPC_CLIENT_ETH_BR``):

1. Monitors client ``eth0`` for IPv6 global address/prefix add/delete, RA
   RDNSS / DNS resolver changes, and default router availability.
2. Installs the upstream ``/64`` prefix route on ``eth0`` through the LAN
   default router (same logic as ``CONFIG_NET_L2_DECT_BR_IPV6_ETH_UPSTREAM_PREFIX_ROUTE``
   in :file:`dect_net_l2_sink.c`, including re-adding the router neighbor if NUD
   evicts it).
3. Sends ``DECT_RPC_CMD_SINK_UPDATE`` to the server:
   * Immediately when ``eth0`` learns or loses its ``/64`` prefix or DNS
     servers (once RPC is bound).
   * Again right after RPC group bind completes (covers the case where ``eth0``
     finished SLAAC before the server finished booting).
4. Installs and removes the ``/96`` connected route on client ``dect0``
   (``SINK_ROUTE96``: single neighbor + ``/96`` route pointing to client
   ``dect0``) whenever client ``dect0`` receives the mirrored ``/96`` prefix.

Data plane
**********

Uplink (DECT PT/relay to Internet)
==================================

1. DECT packet arrives on server ``dect0`` (decompressed by CVG/6Lo in
   ``dect_net_l2_recv``).
2. Because an RPC client session is active, ``dect_net_l2_recv`` invokes
   ``dect_rpc_server_forward_recv()`` instead of local delivery and forwards
   the raw IPv6 packet over UART RPC (``DECT_RPC_CMD_IF_RECEIVE``).
   * Note: On a sink server, ensure ``dect_rpc_server_note_client_activity()``
     is called on ``DECT_RPC_CMD_SINK_UPDATE`` and ``IF_GET_ADDRS`` so the
     client session is marked connected as soon as the BR client binds, and set
     ``CONFIG_DECT_NR_RPC_SERVER_CLIENT_IDLE_TIMEOUT_SEC=0`` on sink server
     builds so an idle DECT network never drops back to local server RX.
3. Client ``dect_rpc_l2_recv`` receives the IPv6 packet on client ``dect0``.
4. Client ND-proxy descendant learner inspects the IPv6 source address (if it
   matches the delegated ``/96`` sink prefix and is not the sink's own address)
   and registers/refreshes it in the client's ND-proxy table on ``eth0``.
5. Zephyr IPv6 forwarding (``CONFIG_NET_ROUTING=y``) routes the packet out
   client ``eth0`` to the LAN default router.

Downlink (Internet to DECT PT/relay)
====================================

1. Upstream LAN router resolves the PT/descendant GUA on client ``eth0`` using
   the client's ND proxy:
   * Solicited-node multicast MLD join on ``eth0`` per learned PT/descendant.
   * ICMPv6 Neighbor Solicitation handler + unicast NS NPF intercept on
     ``eth0`` replying with Neighbor Advertisements carrying ``eth0``'s MAC
     address (RFC 4861 clauses 7.2.3, 7.2.4, 7.2.6).
   * Optional paced NS prime / unsolicited NA on first learning a descendant.
2. Router delivers the IPv6 packet to client ``eth0``.
3. Zephyr IPv6 forwarding matches the ``/96`` route on client ``dect0`` and
   calls ``dect_rpc_l2_send()`` -> ``DECT_RPC_CMD_IF_SEND`` over UART RPC.
4. **Required server fix in** ``dect_rpc_cmd_if_send()``
   (:file:`subsys/net/dect/rpc/server/dect_rpc_if.c`):
   * In :file:`drivers/dect/dect_phy_mac_sample/dect_phy_mac_sample.c`, a
     backend sink selects ``dect_phy_mac_route_downlink_tx_in_place()`` (and
     SSR source routing) only when
     ``dect_common_settings_mac_backend_get() && net_pkt_forwarding(pkt)`` is
     true.
   * Currently, ``dect_rpc_cmd_if_send()`` creates a fresh ``net_pkt`` with
     ``net_pkt_forwarding(pkt) == false``.
   * Fix: on a sink server, inspect the IPv6 source address (bytes 8..23 of the
     IPv6 header) in ``dect_rpc_cmd_if_send()``; if the source address is not
     assigned to ``server_dect_if``, call ``net_pkt_set_forwarding(pkt, true)``
     before ``net_if_send_data(server_dect_if, pkt)``.

Bring-up, reconnect, and failure handling
*****************************************

* **Boot order**: unchanged — start the RPC client (nRF9151 + W5500) first,
  then start the RPC server (nRF9151 FT).
* **Auto-start FT cluster**: the server uses
  ``CONFIG_DECT_DEFAULT_DEV_TYPE_FT=y``,
  ``CONFIG_DECT_DEFAULT_LONG_RD_ID_TYPE_HARD_CODED=y``,
  ``CONFIG_DECT_DEFAULT_LONG_RD_ID=1``, and
  ``CONFIG_NET_L2_DECT_CONN_MGR_AUTO_CONNECT=y`` so it starts its FT cluster
  automatically after boot.
* **Client-side ``eth0`` comes up before RPC bind**: client caches the learned
  ``/64`` prefix and DNS servers and pushes ``DECT_RPC_CMD_SINK_UPDATE`` as
  soon as RPC group bind completes.
* **Server reboot**: when the server re-sends group init and the client
  re-binds, the client re-sends ``DECT_RPC_CMD_SINK_UPDATE`` so the server
  immediately restores its ``/96`` prefix and CDD profile.
* **Ethernet cable unplug / prefix expiry**: client sends
  ``DECT_RPC_CMD_SINK_UPDATE(up=false)``; server clears the GUA prefix, bumps
  CDD ASN, and drops global DNS from the CDD profile.
* **Idle timeout**: set ``CONFIG_DECT_NR_RPC_SERVER_CLIENT_IDLE_TIMEOUT_SEC=0``
  on the sink server so uplink forwarding stays attached to the BR client
  indefinitely.

Planned files and Kconfig
*************************

Subsystem changes
=================

* :file:`subsys/net/dect/rpc/Kconfig`:
  * ``CONFIG_DECT_NR_RPC_CLIENT_ETH_BR`` (client-side Ethernet BR + ND proxy +
    ``DECT_RPC_CMD_SINK_UPDATE`` sender; depends on ``DECT_NR_RPC_CLIENT &&
    NET_L2_ETHERNET && NET_ROUTING``).
  * ``CONFIG_DECT_NR_RPC_SERVER_REMOTE_SINK`` (server-side
    ``DECT_RPC_CMD_SINK_UPDATE`` decoder + remote sink hook into
    ``dect_net_l2_sink`` / ``dect_net_l2_cdd``).
* :file:`subsys/net/dect/rpc/common/dect_rpc_ids.h`: add
  ``DECT_RPC_CMD_SINK_UPDATE``.
* :file:`subsys/net/dect/rpc/server/dect_rpc_if.c`:
  * Decode ``DECT_RPC_CMD_SINK_UPDATE`` and call into remote sink API.
  * Set ``net_pkt_set_forwarding(pkt, true)`` in ``dect_rpc_cmd_if_send()`` for
    external-source downlink packets on a sink server.
* :file:`subsys/net/dect/l2/dect_net_l2_sink.c` and
  :file:`subsys/net/dect/l2/dect_net_l2_cdd.c`:
  * Allow ``NET_L2_DECT_BR`` remote-sink mode without a local ``eth0``
    interface; feed remote-pushed GUA ``/64`` and DNS list into CDD server
    profile collection.
* :file:`subsys/net/dect/rpc/client/dect_rpc_eth_br.c` (new):
  * ``eth0`` prefix/router/RDNSS monitor, ``SINK_ROUTE96`` on client ``dect0``,
    ``DECT_RPC_CMD_SINK_UPDATE`` sender, and ``eth0`` ND proxy (reusing or
    sharing the ND-proxy helpers from :file:`dect_net_l2_ipv6.c` /
    :file:`dect_net_l2_sink.c`).

Sample files (:file:`samples/dect/dect_rpc`)
============================================

* :file:`client-eth-sink.conf`: client nRF9151 BR config (``NET_L2_ETHERNET``,
  ``ETH_DRIVER``, ``SPI``, ``NET_ROUTING``, ``DECT_NR_RPC_CLIENT_ETH_BR``,
  W5500 polling tuning, larger RX/TX packet pools, ``DK_LIBRARY=n``).
* :file:`nrf9151-client-seeed-w5500.overlay`: ``&eth_w5500`` (random MAC,
  delete ``int-gpios``) and remapped ``&uart1`` on ``P0.22``–``P0.25``.
* :file:`server-phy-mac-ft-sink.conf`: server nRF9151 FT sink config on top of
  ``server.conf;server-phy-mac.conf`` (``DECT_DEFAULT_DEV_TYPE_FT=y``,
  ``DECT_DEFAULT_LONG_RD_ID_TYPE_HARD_CODED=y``, ``DECT_DEFAULT_LONG_RD_ID=1``,
  ``NET_L2_DECT_CDD_SERVER=y``, ``NET_L2_DECT_CDD_CLIENT=n``,
  ``DECT_NR_RPC_SERVER_REMOTE_SINK=y``,
  ``DECT_NR_RPC_SERVER_CLIENT_IDLE_TIMEOUT_SEC=0``).

Alternative transport study: PPP and Serial Modem (CMUX + PPP)
**************************************************************

As an alternative to UART nRF RPC, the link between the host MCU and the
nRF9151 DECT device can use **Zephyr PPP** (``CONFIG_NET_L2_PPP``) either
directly or inside **3GPP 27.010 CMUX** following the **Serial Modem** pattern
(``modem_cellular`` / ``cellular_nordic_nrf91_slm`` on the external host).

Why evaluate PPP / CMUX
=======================

* **Throughput**: PPP streams IPv6 frames asynchronously over UART with HDLC
  framing instead of waiting on a blocking per-packet ``DECT_RPC_CMD_IF_SEND``
  RPC round-trip, allowing 1 Mbps UART UDP throughput to approach line rate
  (~750–850 kbit/s instead of ~500 kbit/s).
* **Native FT / Sink / BR fit**: on the DECT nRF9151, ``ppp0`` is a standard
  Zephyr IPv6 ``net_if``. Enabling ``CONFIG_NET_ROUTING=y`` between ``ppp0``
  and ``dect0`` lets ``dect_net_l2_sink.c`` learn the ``/64`` GUA prefix and
  DNS servers from standard ICMPv6 Router Advertisements (RA + RDNSS) sent by
  the host over ``ppp0`` — reusing the existing Serial Modem sink path
  (:file:`samples/dect/dect_shell/boards/nrf9151dk_nrf9151_ns_sm.conf`) without
  a custom ``DECT_RPC_CMD_SINK_UPDATE`` RPC command. Downlink packets arrive
  through normal Zephyr IPv6 forwarding with ``net_pkt_forwarding(pkt)``
  already set for ``dect_phy_mac_sample`` SSR downlink.
* **PT / leaf role trade-off**: PPP IPv6CP negotiates link-local ``fe80::``
  addresses only. To expose the DECT PT's ULA/GUA ``/128`` addresses on the
  host without NAT, the DECT side would run the ``dect_tether_ipv6`` split-tether
  model (RA + DHCPv6 ``/128`` lease) over ``ppp0`` instead of ``eth0``.

RAM and Flash comparison (nRF9151 DECT server side)
===================================================

Measured against the ``server_phy_mac_sa`` build (``arm-zephyr-eabi-size`` and
linker map) versus Zephyr's ``NET_L2_PPP`` / ``subsys/modem`` components:

.. list-table:: Estimated server-side footprint comparison on nRF9151
   :header-rows: 1
   :widths: 26 24 24 26

   * - Aspect
     - UART nRF RPC (measured)
     - Raw PPP (``NET_PPP``)
     - Serial Modem (CMUX + ``modem_ppp``)
   * - Flash
     - ~49 KB (``nrf_rpc``, ``dect_rpc``, ``zcbor``, ``.data`` init)
     - ~16–22 KB (+3–6 KB if adding IPv6 control socket)
     - ~25–35 KB (``modem_cmux``, ``modem_ppp``, ``modem_backend_uart_async``, DLCI 1 handler)
   * - RAM
     - ~50 KB (3x4 KB RPC threads, 10 KB UART inst, 12 KB RX slab, 12.5 KB shell queue, 2 KB argv)
     - ~6–10 KB (+2–4 KB if adding IPv6 control socket)
     - ~18–25 KB (tunable CMUX work buffer, async UART RX/TX buffers, PPP TX stack, ``NET_ROUTING``)
   * - Server RAM saved vs RPC
     - Baseline (96.9% SRAM used)
     - ~35–42 KB saved
     - ~25–30 KB saved
   * - Control plane
     - Built-in (``status``, ``connect``, ``run sett``)
     - None (needs UDP/CoAP/shell-over-IPv6 on ``fe80::``)
     - Dedicated CMUX DLCI 1 (AT or DECT shell commands + URCs)

Serial Modem (CMUX + PPP) architecture on the DECT side
=======================================================

Zephyr's :file:`subsys/modem` already implements both sides of CMUX and PPP:

* :file:`zephyr/subsys/modem/modem_cmux.c` supports the **DCE / responder**
  role (sets ``initiator = false`` on incoming ``SABM`` frames on DLCI 0 and
  data DLCIs).
* :file:`zephyr/subsys/modem/modem_ppp.c` attaches any ``modem_pipe`` (a CMUX
  DLCI) to a Zephyr ``NET_L2_PPP`` interface using ``modem_ppp_attach()``.
* On the external host, ``CONFIG_MODEM_CELLULAR`` (following
  :file:`zephyr/drivers/modem/vendor_modem_cellular/cellular_nordic_nrf91_slm.c`)
  or a slim DECT-specific host driver drives CMUX on ``uart1`` with DLCI 1 for
  commands and DLCI 2 for PPP.

What is net-new on the DECT nRF9151 side (~300–500 LOC):

#. **CMUX DCE transport glue**: attach ``modem_backend_uart_async`` (1 Mbps,
   HWFC) to ``modem_cmux`` in passive/responder mode (optionally accepting a
   pre-CMUX ``AT`` / ``AT#XCMUX=1`` bootstrap before attaching the UART pipe to
   CMUX), and open two DLCIs:

   * **DLCI 1 (control)**: line-oriented command pipe.
   * **DLCI 2 (data)**: attached to ``modem_ppp`` (``ppp0`` ``net_if``).

#. **DLCI 1 command dispatcher**:

   * *Host reusing ``modem_cellular`` directly*: minimal AT responder mapping
     ``AT``, ``AT#XCMUX=1``, ``AT#XPPP=1``, ``AT+CFUN=1/0`` (to
     ``conn_mgr_if_connect()`` / ``disconnect()``), ``AT+CEREG?`` (to DECT
     association state), and ``AT#XDECT=...`` passthrough to
     ``dect_shell_exec_by_name()``.
   * *DECT-specific host driver*: skip cellular AT emulation (``+CEREG``,
     ``%XSIM``, ``ICCID``) and dispatch DECT shell commands and structured
     status/event URCs directly over DLCI 1.

#. **IPv6 sink / tether hookup on ``ppp0``**:

   * **FT / Sink / BR**: enable ``CONFIG_NET_L2_DECT_BR=y`` with ``ppp0`` as
     the sink uplink interface (already supported by the Serial Modem sink path
     in :file:`dect_net_l2_sink.c`).
   * **PT / leaf**: optionally attach ``dect_tether_ipv6`` RA + DHCPv6
     ``/128`` leasing to ``ppp0`` so the host receives the PT's ULA/GUA
     addresses.

Commanding (``dect status``, ``dect sett``, ``dect mac``) over PPP
==================================================================

* **CMUX + PPP (DLCI 1)**: ``DLCI 1`` provides a dedicated byte stream
  independent of IPv6/PPP state. The DECT side hooks
  ``dect_net_l2_shell_init()`` (or a Zephyr shell transport) onto ``DLCI 1`` to
  run ``dect_shell_exec_by_name()`` / ``shell_execute_cmd()`` and emit link
  URCs, or maps a minimal AT subset (``AT+CFUN``, ``AT+CEREG?``,
  ``AT#XDECT=...``) when reusing ``modem_cellular`` on the host.
* **Raw PPP (no CMUX — over ``ppp0`` IPv6 link-local ``fe80::``)**:
  * *Lightweight UDP control server* (~200 LOC, ~3–6 KB Flash, ~2–4 KB RAM,
    UDP-only): listens on ``fe80::%ppp0``, handles ``connect`` / ``disconnect``
    and ``status``, and dispatches ``dect`` / ``dect mac`` commands through
    ``shell_execute_cmd()``. Avoids CMUX 127-byte frame fragmentation and
    cellular AT emulation.
  * *Zephyr Telnet shell* (``CONFIG_SHELL_BACKEND_TELNET=y``, requires TCP):
    exposes the full DECT shell on ``ppp0`` with almost zero custom code.

Pros, cons, and complexity trade-offs
=====================================

.. list-table:: UART nRF RPC vs Serial Modem (CMUX + PPP)
   :header-rows: 1
   :widths: 18 41 41

   * - Dimension
     - Extend UART nRF RPC
     - Serial Modem (CMUX + PPP)
   * - Pros
     - * Incremental on existing, unit-tested PT/leaf RPC stack.
       * Single unified stack for both PT/leaf and FT/Sink/BR.
       * Transparent PT ``dect0`` address mirroring, ``conn_mgr``, ``dect status``,
         and ``dect run`` work out of the box.
       * Fastest path to a working split FT/Sink/BR prototype.
     - * Saves ~25–30 KB RAM and ~15–25 KB Flash on the tight nRF9151 DECT server
         (even more with raw PPP).
       * Asynchronous HDLC streaming reaches ~750–850 kbit/s UDP over 1 Mbps UART
         (no per-packet blocking RPC round-trip).
       * Native ``ppp0`` fit for FT/Sink/BR: reuses ``dect_net_l2_sink`` RA/RDNSS
         and standard Zephyr IPv6 forwarding with no custom ``SINK_UPDATE`` RPC
         or remote-sink L2 mode.
       * Reuses Zephyr ``modem_cmux`` / ``modem_ppp`` / ``modem_cellular``
         ecosystem patterns on the host.
   * - Cons
     - * High server RAM cost (~50 KB for ``nrf_rpc`` + ``dect_rpc`` + ``zcbor``),
         leaving little SRAM headroom on nRF9151 SA builds.
       * Lower UDP throughput (~500 kbit/s on 1 Mbps UART) due to blocking
         per-packet ``DECT_RPC_CMD_IF_SEND`` round-trips.
       * Requires custom ``DECT_RPC_CMD_SINK_UPDATE``, remote-sink hooks in
         ``dect_net_l2_sink`` / ``dect_net_l2_cdd``, and ``net_pkt_forwarding``
         handling in ``dect_rpc_cmd_if_send()``.
     - * Higher upfront complexity across both MCUs (CMUX DCE responder glue,
         DLCI 1 AT/command dispatcher, host driver, and CMUX reconnect/flow-control
         edge cases).
       * PT/leaf role needs RA + DHCPv6 ``/128`` tethering over ``ppp0``
         instead of simple address mirroring.
       * Host ``modem_cellular`` carries cellular AT baggage (``+CEREG``,
         ``%XSIM``, ``ICCID``) unless a dedicated DECT host driver is written.
   * - Complexity summary
     - Lower overall complexity (reuses existing PT/leaf stack; FT/BR is an
       incremental add-on).
     - Lower DECT-L2 complexity for FT/Sink/BR alone, but higher overall
       transport and multi-role bring-up complexity.

Decision
========

* **Selected for now (prototype): UART nRF RPC.** Build the split FT/Sink/BR
  prototype by extending the existing UART nRF RPC stack as specified in this
  document. This keeps one shared stack across PT/leaf and FT/Sink/BR, reuses
  existing unit tests and tooling, and gives the fastest low-risk path to
  hardware validation on two nRF9151 DKs (client + Seeed W5500, server FT).
* **Recommended future migration path (if SRAM or UART throughput becomes a
  bottleneck): Raw PPP + lightweight UDP control on ``fe80::%ppp0``.** Reclaims
  ~35–40 KB of nRF9151 server SRAM, raises 1 Mbps UART throughput to
  ~750–850 kbit/s, and uses native ``ppp0`` RA/RDNSS + IPv6 forwarding without
  CMUX fragmentation or cellular AT overhead. Consider **CMUX + PPP** only if
  drop-in compatibility with Zephyr's ``CONFIG_MODEM_CELLULAR`` host driver is
  explicitly required.

Implementation and verification TODO
************************************

Completed (prototype):

* [x] Add ``DECT_RPC_CMD_SINK_UPDATE`` and remote-sink support in
  ``dect_net_l2_sink`` / ``dect_net_l2_cdd`` (server side), plus the
  ``net_pkt_set_forwarding()`` downlink fix in ``dect_rpc_cmd_if_send()``.
* [x] Add unit tests in :file:`tests/subsys/net/dect/rpc/server`
  (:file:`sink_update_suite.c`) for ``DECT_RPC_CMD_SINK_UPDATE``.
* [x] Implement client-side ``dect_rpc_eth_br.c`` (``eth0`` prefix/DNS monitor,
  ``SINK_ROUTE96``, ND proxy with unicast NS intercept, descendant flush on
  prefix change/removal, and RPC bind sync).
* [x] Add :file:`client-eth-sink.conf`, :file:`nrf9151-client-seeed-w5500.overlay`
  (``P0.22``–``P0.25`` UART1 + full 224 KB NS SRAM),
  :file:`server-phy-mac-ft-sink.conf`, README build/wiring/usage sections, and
  ``tests.yaml`` build targets for ``nrf9151dk/nrf9151/ns``.

Remaining / backlog:

* [ ] **Per-peer CVG HC fallback (FT ``HC=y`` + PT/relay ``HC=n``)**: in
  :file:`subsys/net/dect/l2/dect_net_l2_cvg_path.c`, track the last observed
  uplink CVG EP (``0x8002`` uncompressed vs ``0x8003`` 6Lo-compressed) per
  ``peer_long_rd_id`` on RX and match it on TX so an ``HC=y`` FT/sink can
  serve mixed ``HC=n`` and ``HC=y`` direct and multi-hop peers without
  modifying CDD.
* [ ] **PT/leaf RPC client CDD DNS & default router sync**: extend
  ``DECT_RPC_CMD_IF_GET_ADDRS`` so a PT-role RPC client mirrors CDD-learned
  DNS servers and the DECT default IPv6 router automatically.
* [ ] Add unit tests in :file:`tests/subsys/net/dect/rpc/client` for
  ``DECT_RPC_CMD_SINK_UPDATE`` and ``SINK_ROUTE96`` updates.
* [ ] Hardware verification with two nRF9151 DKs (client + Seeed W5500 wired to
  server FT) and one or more DECT leaf/relay nodes:
  * [x] Automatic FT cluster start, ``eth0`` SLAAC + RDNSS,
    ``DECT_RPC_CMD_SINK_UPDATE``, and CDD profile delivery (GUA + ULA + DNS)
    to leaf PT.
  * [x] 1-hop leaf Internet ping + DNS resolution through the split RPC BR
    (verified: ~56–62 ms leaf-to-client, ~152 ms leaf-to-Internet, 0% loss).
  * [ ] Multi-hop (SSR) leaf Internet ping/DNS and ``zperf`` UDP UL/DL through
    the split RPC BR.
  * [ ] Ethernet unplug/replug, prefix change, and server reboot recovery.
