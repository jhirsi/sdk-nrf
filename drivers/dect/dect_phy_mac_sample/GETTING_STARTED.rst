Getting Started with ``dect_phy_mac_sample``
############################################

What is ``dect_phy_mac_sample``?
********************************

``dect_phy_mac_sample`` (:kconfig:option:`CONFIG_DECT_PHY_MAC_SAMPLE`) is an
experimental **application-core DECT NR+ MAC, DLC, and Mesh networking stack**
for nRF91x1 devices, developed as a continuation of NCS's ``dect_shell`` MAC
sample (:file:`nrf/samples/dect/dect_phy/dect_shell/src/mac`). Unlike the default
``dect_mdm`` architecture (where MAC and DLC run inside the modem firmware),
this driver runs MAC, DLC, per-peer HARQ, Mode 1 AES-128 CTR/CMAC security,
Random Access (RA) and Scheduled Access (SA) scheduling, and automatic
multi-hop Mesh routing (with Selective Source Routing, SSR) on the application
core directly on top of the modem's DECT PHY API (``nrf_modem_dect_phy``).

It implements the same ``struct dect_nr_hal_api`` interface for Zephyr's
DECT NR+ L2 (``NET_L2_DECT``), reusing the host IPv6, CVG/CDD, and Ethernet
border-router stack as well as the standard ``dect`` shell commands (plus
``dect mac`` diagnostics).

.. image:: doc/dect_phy_mac_sample_arch.svg
   :alt: DECT NR+ stack architecture with dect_phy_mac_sample
   :align: center

.. note::
   This stack is experimental (not production or regulatory qualified).
   MAC security Mode 1 is for development and testing only: integrity and cipher
   keys are stored in plaintext in non-secure NVS settings (and printed by
   ``dect sett -r``), handled in non-secure RAM without isolated key storage,
   and preconfigured with default trial keys. Monotonic TX HPC ceilings
   (``dect_phy_mac_sample_sec/hpc``) are also stored in non-secure NVS without
   hardware rollback or tamper protection: normal ``west flash`` preserves HPC
   across reflashes, whereas erasing flash (``--recover``) resets HPC to zero
   (causing AES-CTR nonce reuse if the same key is reused, and replay drops on
   already-running peers until they reboot or re-associate).

This guide walks through building, flashing, and running a 5-device DECT NR+
mesh network using :file:`nrf/samples/dect/dect_shell` on **nRF9151 DK** boards
with compatible DECT PHY modem firmware:

.. code-block:: text

   LAN / Internet
        |
      eth0 (Seeed Studio W5500)
   [ FT1 (RD 1) ] ---> [ Relay1 (RD 2) ] ---> [ Relay2 (RD 3) ] ---> [ Leaf1 (PT) ]
                                                                \--> [ Leaf2 (PT) ]

For full driver internals, settings, and throughput benchmarks, see
`README.rst <README.rst>`_, `DESIGN_mac.rst <DESIGN_mac.rst>`_, and
`TESTING_throughput.rst <TESTING_throughput.rst>`_.

Building with ``dect_shell``
****************************

Run all build commands from the ``dect_shell`` sample directory:

.. code-block:: console

   export NCS_ROOT="$(west topdir)"
   cd "$NCS_ROOT/nrf/samples/dect/dect_shell"

All builds below enable Selective Source Routing (SSR) with
:file:`overlay-phy-mac-ssr.conf`; build every node in a network with the same
SSR choice. Fresh flashes default to **band 2**, **network ID ``0x12345678``**,
**``throughput`` profile**, and **Mode 1 security** (plus burst mode
``--harq off`` in SA builds). Do **not** pass ``eth-rx.overlay`` on the FT sink
(it is for modem-MAC ``dect_mdm`` builds only).

Scheduled Access (SA, default)
==============================

**FT (Seeed W5500 Ethernet sink):**

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_ft_sink -- \
     -DSHIELD=seeed_w5500 \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-scheduled-access.conf" \
     -DEXTRA_DTC_OVERLAY_FILE=w5500-seeed.overlay

**Relay (PT-FT):**

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_relay -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-relay.conf;overlay-phy-mac-scheduled-access.conf"

**Leaf (PT):**

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_leaf -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-scheduled-access.conf"

Scheduled Access (SA) limitations
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

* **Maximum 3 direct SA children per FT or relay by default**
  (:kconfig:option:`CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PTS`, default ``3``,
  configurable range ``1``–``8``). The allocated SA places are shared equally
  among up to this many direct children; additional children still associate
  but fall back to the sparse Random Access window (default 6 slots every
  100 frames / 1000 ms).
* **Throughput profile only**: SA allocations are active in the ``throughput``
  profile (default).
* **No MAC HARQ on user data in burst mode** (``--harq off``, default in SA
  builds): lost user-data fragments are not retransmitted at MAC/DLC (control
  traffic such as association, CDD, and Keep Alives still uses HARQ). Switch
  to ``dect sett --harq on`` if MAC-level user-data retransmissions are needed.
* **Uplink-biased slot split**: each 24-slot burst place reserves
  :kconfig:option:`CONFIG_DECT_PHY_MAC_SAMPLE_SA_BURST_DL_SLOTS` (default ``3``,
  range ``1``–``6``) slots for downlink and the rest for uplink, so single-hop
  downlink throughput is lower than uplink.
* **Switching between SA and RA**: a persisted ``harq off`` setting is not
  valid in RA builds; use ``west flash --recover`` or ``dect sett --reset``
  when changing between SA and RA images.

Random Access (RA)
==================

RA builds omit :file:`overlay-phy-mac-scheduled-access.conf` and include
two-process HARQ pipelining.

**FT (Seeed W5500 Ethernet sink):**

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_ra_ft_sink -- \
     -DSHIELD=seeed_w5500 \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf" \
     -DEXTRA_DTC_OVERLAY_FILE=w5500-seeed.overlay

**Relay (PT-FT):**

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_ra_relay -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-harq-pipeline-pt.conf;overlay-phy-mac-relay.conf"

**Leaf (PT):**

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_ra_leaf -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-harq-pipeline-pt.conf"

Optional overlays
=================

Append to ``EXTRA_CONF_FILE`` when needed:

* :file:`overlay-phy-mac-sa-perf.conf` -- disable CVG HC and network debug,
  enable ``CONFIG_SPEED_OPTIMIZATIONS`` for peak SA burst throughput.
* :file:`overlay-phy-mac-mdm-compat.conf` -- allow Release 1 modem-MAC
  (``dect_mdm``) peers to associate with an FT.
* :file:`zperf.conf` (plus :file:`zperf-ft-ram-trim.conf` on FT or
  :file:`zperf-pt-ram-trim.conf` on PT) -- enable ``zperf`` UDP throughput tests.

Flashing
********

Flash all 5 kits from ``$NCS_ROOT/nrf/samples/dect/dect_shell`` (substitute
``build_ra_*`` for RA builds). Settings persist in NVS flash, so use
``--recover`` when switching a board between SA and RA builds:

.. code-block:: console

   # FT1 (Seeed W5500 Ethernet sink)
   west flash -d build_sa_ft_sink --dev-id <FT1_PROBE_SERIAL> --recover

   # Relay1 and Relay2 (PT-FT)
   west flash -d build_sa_relay --dev-id <RELAY1_PROBE_SERIAL> --recover
   west flash -d build_sa_relay --dev-id <RELAY2_PROBE_SERIAL> --recover

   # Leaf1 and Leaf2 (PT)
   west flash -d build_sa_leaf --dev-id <LEAF1_PROBE_SERIAL> --recover
   west flash -d build_sa_leaf --dev-id <LEAF2_PROBE_SERIAL> --recover

Prebuilt firmware images
========================

Prebuilt ``tfm_merged.hex`` images for ``nrf9151dk/nrf9151/ns`` are stored per
release under :file:`releases/dect_shell/<version>/`:

* SA: ``dect_shell_nrf9151dk_sa_ft_sink.hex``,
  ``dect_shell_nrf9151dk_sa_ft_sink_capt.hex`` (FT sink + pcap),
  ``dect_shell_nrf9151dk_sa_relay.hex``, ``dect_shell_nrf9151dk_sa_leaf.hex``
* RA: ``dect_shell_nrf9151dk_ra_ft_sink.hex``,
  ``dect_shell_nrf9151dk_ra_relay.hex``, ``dect_shell_nrf9151dk_ra_leaf.hex``

Flash a prebuilt hex directly (add ``--options chip_erase_mode=ERASE_ALL``
when switching between SA and RA):

.. code-block:: console

   nrfutil device program --serial-number <PROBE_SERIAL> \
     --firmware releases/dect_shell/<version>/dect_shell_nrf9151dk_sa_ft_sink.hex \
     --options chip_erase_mode=ERASE_ALL --core Application

Setup and running
*****************

Open a serial terminal (115200 8N1) on each board's **``vcom: 0``** port
(``uart0``). Each nRF9151 DK exposes two virtual COM ports and Windows may
assign them in any numerical order; run ``nrfutil device list`` to see which
COM port is ``vcom: 0`` (shell) and which is ``vcom: 1`` (``uart1``, used by
MAC pcap capture).

.. note::
   ``dect sett`` writes are rejected while Mesh or radio activity is running.
   Always run ``dect disconnect`` first before changing settings, then
   ``dect connect`` to start again.

1. Start FT1 (Ethernet sink)
============================

With :file:`overlay-phy-mac-sink.conf`, FT1 boots as ``FT`` with long RD ID
``1`` and starts its cluster automatically (``auto_connect`` enabled).

Verify on the **FT1 terminal**:

.. code-block:: console

   dect status
   net iface

Expect ``Cluster running: yes``, ``Upstream: root``, ``eth0`` with a global
IPv6 ``/64`` prefix, and ``dect0`` with the promoted ``/96`` global address
(``<prefix64>:0:1:0:1``).

2. Configure and join Relay1 and Relay2 (PT-FT)
===============================================

The relay image defaults to ``PT``; switch both relays to ``PT-FT`` (persisted
in flash) and chain them below FT1:

**Relay1 terminal** (long RD ID ``2``, joins FT1):

.. code-block:: console

   dect disconnect
   dect sett --dev_type PT-FT -t 2 --nw_join_target 1
   dect connect

Wait for ``NET_EVENT_L4_CONNECTED`` and ``Cluster running: yes`` in
``dect status`` on Relay1, then start Relay2.

**Relay2 terminal** (long RD ID ``3``, joins Relay1):

.. code-block:: console

   dect disconnect
   dect sett --dev_type PT-FT -t 3 --nw_join_target 2
   dect connect

Wait for ``NET_EVENT_L4_CONNECTED`` and ``Cluster running: yes`` in
``dect status`` on Relay2.

*(Omit ``--nw_join_target`` on either relay to let Mesh pick any eligible
parent automatically.)*

3. Connect Leaf1 and Leaf2 (PT)
===============================

On both **Leaf1** and **Leaf2** terminals (set ``--nw_join_target 3`` to force
a 3-hop path through Relay2, or omit it to let Mesh choose):

.. code-block:: console

   dect disconnect
   dect sett --nw_join_target 3
   dect connect

Verify association, CDD profile (GUA, ULA, DNS), and IPv6 addresses on each
leaf:

.. code-block:: console

   dect status
   net iface

4. Verify connectivity and diagnostics
======================================

From **Leaf1** or **Leaf2**, test local DECT and Internet reachability:

.. code-block:: console

   # Ping FT1 sink link-local (3 hops)
   ping -d fe80::1:0:1

   # Ping Internet host (uses DNS learned from FT1 CDD profile)
   ping -d google.com

Useful application-core MAC diagnostic commands (any node):

.. code-block:: console

   dect mac status
   dect mac stats
   dect mac sa status   # SA builds only

MAC packet capture (pcap)
*************************

Any ``dect_phy_mac_sample`` node can stream TX/RX PHY headers and MAC PDUs over
the DK's second virtual COM port (``uart1`` at 1 Mbaud with hardware flow
control; cannot be combined with ``nrf91-modem-trace-uart``).

Build with capture enabled
==========================

Add ``-Ddect_shell_SNIPPET=nrf91-dect-mac-capture-uart`` to any build above.
For example, SA FT sink with capture (using compact capture buffers to fit the
FT sink SRAM budget):

.. code-block:: console

   export NCS_ROOT="$(west topdir)"
   cd "$NCS_ROOT/nrf/samples/dect/dect_shell"
   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_ft_sink_capt -- \
     -DSHIELD=seeed_w5500 \
     -Ddect_shell_SNIPPET=nrf91-dect-mac-capture-uart \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-scheduled-access.conf" \
     -DEXTRA_DTC_OVERLAY_FILE=w5500-seeed.overlay \
     -Ddect_shell_CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_BUFFER_SIZE=2048 \
     -Ddect_shell_CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_QUEUE_LEN=16

Capture and view from Windows PowerShell
========================================

Install Python ``pyserial`` once (``pip install pyserial``), find the DK's
**second** COM port (VCOM1, e.g. ``COM48``), and run from PowerShell:

**Save to a pcap file** (press ``Ctrl+C`` to stop):

.. code-block:: powershell

   python C:\path\to\ncs\nrf\scripts\dect_mac_capture\dect_mac_capture.py COM48 -o capture.pcap

**Open in Wireshark (4.6 or later)** with CDD/SSR Lua decoding and Mode 1
decryption (replace the cipher key if changed from the default trial key):

.. code-block:: powershell

   & "C:\Program Files\Wireshark\Wireshark.exe" `
     -X lua_script:C:\path\to\ncs\nrf\scripts\dect_mac_capture\dect_nr_cdd.lua `
     -o dect_nr.cipher_key_0:4a7573744164656661756c7421212121 `
     capture.pcap

**Live stream to Wireshark from PowerShell** (wrap the pipe in ``cmd /c``
because PowerShell alters binary data in pipes):

.. code-block:: powershell

   cmd /c 'python C:\path\to\ncs\nrf\scripts\dect_mac_capture\dect_mac_capture.py COM48 -o - | "C:\Program Files\Wireshark\Wireshark.exe" -X lua_script:C:\path\to\ncs\nrf\scripts\dect_mac_capture\dect_nr_cdd.lua -o dect_nr.cipher_key_0:4a7573744164656661756c7421212121 -k -i -'

See `scripts/dect_mac_capture/README.rst <../../../scripts/dect_mac_capture/README.rst>`_
for capture layouts (``tap`` vs ``nr``) and troubleshooting.

Related samples
***************

* **More room for user applications -- DECT NR+ RPC**
  (`samples/dect/dect_rpc/README.rst <../../../samples/dect/dect_rpc/README.rst>`_):
  offloads the DECT NR+ application-core MAC (RA or SA) onto an nRF9151 DK
  over UART RPC so an external host MCU (such as an nRF54L15 DK for a leaf, or
  a second nRF9151 DK with a Seeed W5500 shield for an Ethernet BR/sink) gets
  full SRAM and Flash headroom for the user application.
* **IPv6 Ethernet tethering**
  (`samples/dect/dect_tether_ipv6/doc/description.rst <../../../samples/dect/dect_tether_ipv6/doc/description.rst>`_):
  turns a DECT NR+ leaf into an IPv6 gateway (RA + DHCPv6 ``/128`` leasing)
  for a tethered PC or host over Ethernet.
