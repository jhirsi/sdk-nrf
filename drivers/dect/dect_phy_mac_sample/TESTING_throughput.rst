Throughput testing with iperf3 and zperf
########################################

This guide describes the test bed and the steps used to measure the throughput of the
application-core DECT PHY MAC sample (``CONFIG_DECT_PHY_MAC_SAMPLE``) with ``iperf3`` against a
server on a PC, and with ``zperf`` between DeSh devices (needed for relay tests).
The measured results are in `Results`_.
They are the PERF-01 baseline of `DESIGN_mac.rst <DESIGN_mac.rst>`_.

.. contents::
   :local:
   :depth: 2

Test bed
********

All devices are nRF9151 DKs on one desk, a few centimeters apart (RSSI -25 to -60 dBm, SNR 23 to 25 dB).

.. list-table::
   :header-rows: 1
   :widths: 10 12 14 64

   * - Name
     - Port
     - Role
     - Image
   * - FT
     - COM8
     - FT, Ethernet sink (W5500) with the Internet or the lab network
     - ``build_phy_mac_sink_ssr_harq_pipeline_pcap`` (iperf3 tests),
       ``build_phy_mac_sink_ssr_zperf_harq_pipeline`` (zperf tests)
   * - PT-A
     - COM5
     - PT (the zperf relay tests use it as a leaf behind the relay)
     - ``build_phy_mac_pt_ssr_iperf3_tx_harq_pipeline`` or ``build_phy_mac_pt_ssr_zperf_harq_pipeline``
   * - PT-B
     - COM42
     - PT, or PT-FT as the relay
     - same images as PT-A

The settings used for the baseline tests: band 1, ``dect sett --profile throughput`` (RACH start subslot 12,
RACH length 14 slots, maximum RACH packet length 8 slots, RACH repetition 1 frame, 500 ms cluster
beacon interval), MCS 4, security off, two HARQ processes (``HARQ processes: TX 2, RX 2`` in
``dect mac status`` of both ends), SSR, CVG/CDD with header compression.
These baseline tables were measured with the profile values of a PT for all devices.
The throughput profile has its own values for an FT and for a PT-FT relay, see `Throughput profile by device type`_.
The ``dect_mdm`` modem-MAC device was not part of the tests.

Use the serial ports with any terminal at 115200 baud (the DeSh prompt is ``desh:~$``).
Settings changes need ``dect disconnect`` first, and they persist across reflashing.

Build the images
================

Build from :file:`nrf/samples/dect/dect_shell`.
Never flash with ``--recover``: it can erase the modem firmware.

FT, Ethernet sink with zperf (:file:`zperf-ft-ram-trim.conf` trims buffers and MAC heap to fit
in RAM while keeping 4 concurrent zperf server sessions for multi-leaf tests):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_sink_ssr_zperf_harq_pipeline -- \
     -DSHIELD=seeed_w5500 \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-mdm-compat.conf;zperf.conf;zperf-ft-ram-trim.conf" \
     -DEXTRA_DTC_OVERLAY_FILE=w5500-seeed.overlay

FT, Ethernet sink without zperf (iperf3 tests against the PC):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_sink_ssr_harq_pipeline_pcap -- \
     -DSHIELD=seeed_w5500 \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-mdm-compat.conf" \
     -DEXTRA_DTC_OVERLAY_FILE=w5500-seeed.overlay

PT with iperf3 (:file:`iperf3-pt-ram-trim.conf` is required: without it the image overflows RAM):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_pt_ssr_iperf3_tx_harq_pipeline -- \
     -DEXTRA_CONF_FILE="iperf3-mesh-uplink.conf;iperf3-tx.conf;cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-pt-mesh-iperf-trial.conf;iperf3-pt-ram-trim.conf"

PT with zperf (:file:`zperf-pt-ram-trim.conf` is required, see the comments in that file):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_pt_ssr_zperf_harq_pipeline -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-harq-pipeline-pt.conf;zperf.conf;zperf-pt-ram-trim.conf"

PT-FT relay without zperf (:file:`overlay-phy-mac-relay.conf` gives the MAC more heap and deeper DLC queues, see the comments in that file):

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_pt_ssr_relay_harq_pipeline -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-harq-pipeline-pt.conf;overlay-phy-mac-relay.conf"

Flash, each board with its own serial number:

.. code-block:: console

   west flash -d <build dir> --dev-id <serial number>

Start the network
=================

FT:

.. code-block:: console

   desh:~$ dect sett --dev_type FT -b 1 --profile throughput
   desh:~$ dect connect

PT (and the leaf PT behind a relay):

.. code-block:: console

   desh:~$ dect sett --dev_type PT -b 1 --profile throughput --nw_join_target 0
   desh:~$ dect connect

Relay (PT-FT) on the same parent, then the leaf pinned to the relay.
The long RD ID of a device is in the output of ``dect mac status``.
Start the FT first, then the relay, then the leaf.

.. code-block:: console

   desh:~$ dect sett --dev_type PT-FT --nw_join_target <long RD ID of the FT>
   desh:~$ dect connect

.. code-block:: console

   desh:~$ dect sett --dev_type PT --nw_join_target <long RD ID of the relay>
   desh:~$ dect connect

A relay test uses a cluster beacon period of 1000 ms on the FT and on the relay.
Set it on each device before ``dect connect`` (the FT needs ``dect disconnect`` first):

.. code-block:: console

   desh:~$ dect sett --cluster_beacon_period 1000

Check that ``dect mac status`` shows ``HARQ processes: TX 2, RX 2`` and
``net ping -c 3 -i 3000 <address>`` replies.
Use a ping interval above the round trip time: ``net ping`` counts a reply after the interval as lost.
The expected round trip times are 50 ms for one hop and about 0.8 to 1.1 s for two hops.
Addresses are listed by ``net iface``.
Without a router on the Ethernet side the devices use the ULA prefix ``fdde:ad00::``.

Step by step: iperf3 against a server on the PC
***********************************************

The PT runs the iperf3 client, and the server runs on a PC behind the FT Ethernet interface.
The steps are for WSL2 on Windows in the mirrored networking mode (``networkingMode=Mirrored`` in
:file:`.wslconfig`), where WSL has the LAN address of the PC.

1. **Open the Windows firewall for WSL.**
   In mirrored mode the Hyper-V firewall blocks inbound connections to WSL by default.
   ICMP still passes, so the PT can ping the PC while a TCP connection times out
   (``timeout_connect() ETIMEDOUT``).
   Open an **Administrator** PowerShell on Windows and run, once:

   .. code-block:: powershell

      Set-NetFirewallHyperVVMSetting -Name '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' -DefaultInboundAction Allow

   Check the setting without administrator rights:

   .. code-block:: powershell

      Get-NetFirewallHyperVVMSetting -PolicyStore ActiveStore -Name '{40E0AC32-46A5-438A-A0B2-2B479E8F2E90}' | Format-List Name,DefaultInboundAction

2. **Find the PC address.**
   In WSL:

   .. code-block:: console

      ip -6 addr | grep "scope global" | grep -v deprecated

   Use the global address with the ``/128`` prefix, for example ``2001:99a:20ba:1b00:e1d2:ffb6:152f:307b``.

3. **Check the path.**
   The FT must have an Ethernet link and a global address (``net iface`` on the FT).
   From the PT:

   .. code-block:: console

      desh:~$ net ping -c 3 -i 3000 <PC address>

4. **Start the server in WSL** and keep its log.
   The iperf3 client of the PT cannot exchange the final results (see `Known limits of the setup`_),
   so the receiver report in this log is the result.
   Use another port if 5201 is taken.

   .. code-block:: console

      iperf3 -s -6 -p 5203 | tee /tmp/iperf_srv.log

5. **Run the test from the PT.**
   TCP uplink, 10 s:

   .. code-block:: console

      desh:~$ iperf3 -c <PC address> -p 5203 -V -6 -t 10 -l 1220

   UDP uplink at a given offered rate (repeat with 300k, 600k, 1M, 2M, 4M):

   .. code-block:: console

      desh:~$ iperf3 -c <PC address> -p 5203 -V -6 -u -b 300k -l 1220 -t 10

   UDP downlink (the server sends, add ``-R``):

   .. code-block:: console

      desh:~$ iperf3 -c <PC address> -p 5203 -V -6 -u -R -b 300k -l 1220 -t 10

6. **Read the result.**
   Uplink: the ``receiver`` line in the server log (bitrate, jitter, lost/total datagrams).
   Downlink: the per-interval lines on the PT (bitrate, jitter, lost/total).
   The PT prints ``iperf3: error - unable to package results: Not enough space`` at the end of a test.
   This is expected with the trimmed net buffers.

7. **Collect the MAC counters** on the PT and on the FT after each run:

   .. code-block:: console

      desh:~$ dect mac status
      desh:~$ dect mac stats

   Reset them before a run with ``dect mac stats reset``.

Step by step: zperf between DeSh devices (relay tests)
******************************************************

zperf is part of Zephyr and uses UDP without a TCP control connection, so it works at the high
round trip times of a relay.
The zperf of Zephyr speaks the iperf2 wire format: a PC needs ``iperf`` 2.x as the peer, ``iperf3`` does not work.
The peers here are two DeSh devices.
The FT is the server for the uplink, and a PT is the server for the downlink.

1. Start the server on the receiving device (give it a few seconds to start):

   .. code-block:: console

      desh:~$ zperf udp download stop
      desh:~$ zperf udp download 5001

2. Start the client on the sending device.
   The arguments are address, port, duration in seconds, UDP payload and rate:

   .. code-block:: console

      desh:~$ zperf udp upload <server address> 5001 10 1220 150K

3. The client prints the server statistics at the end (packets, lost, jitter, rate).
   The client stops with ``UDP upload failed (-1)`` when a send returns an error.
   This happens when the offered rate is above the capacity for a longer time and the MAC queue
   rejects data (``-105`` in the log).
   Then restart the server on the receiver before the next run, and wait about 30 s so the queues drain.

Known limits of the setup
*************************

- **iperf3 results exchange.**
  The PT iperf3 image does not fit in RAM with the normal net buffer pools.
  With the trimmed pools the final TCP results exchange fails.
  The measured rates are valid.
- **iperf3 over a relay.**
  The iperf3 TCP control connection does not work reliably at the relay round trip time.
  Use zperf for relay tests.
- **zperf ping.**
  The zperf client sends one ping before the test and prints ``ping ... timeout`` when the reply
  needs more than one second.
  Two hops answer in about 0.8 to 1.1 s, so this message is normal in a relay test and harmless.
- **Single session.**
  The PT zperf images allow one session, the FT image of the tests allowed three
  (``CONFIG_NET_ZPERF_MAX_SESSIONS``), which is needed when two PTs send at the same time.
- **Offered rate above the capacity.**
  The sender stops on the first send error, so a sweep must start below the capacity.
- **Do not judge the link by Internet pings.**
  Pings to a public server through the FT lose replies on the Ethernet side of the FT.
  Use the address of the FT.

Results
*******

Date: 2026-12-02.
Firmware: the workspace with the uncommitted changes of that day (guard channels, error statistics).
PC: WSL2 (mirrored), iperf3 3.16.
UDP payload 1220 bytes unless stated. All values are application goodput.

Single hop (one PT and the FT)
==============================

.. list-table::
   :header-rows: 1
   :widths: 40 25 35

   * - Test
     - Goodput
     - Loss, remark
   * - iperf3 TCP uplink to the PC, 10 s
     - 335 kbit/s steady
     -
   * - iperf3 UDP uplink, offered 300k
     - 298 kbit/s
     - 0 of 308
   * - iperf3 UDP uplink, offered 600k, 1M, 2M, 4M
     - 423 to 427 kbit/s
     - 0 lost at the receiver, the excess is held back in the PT
   * - zperf UDP uplink, offered 1M, 2M
     - 429 to 439 kbit/s
     - 0 of 462 and 0 of 903
   * - iperf3 UDP downlink, offered 300k
     - 300 kbit/s
     - 0 of 317
   * - iperf3 UDP downlink, offered 1M
     - about 300 kbit/s
     - 69%
   * - zperf UDP downlink, offered 300k
     - 282 kbit/s
     - 14 of 316 (4.6%)
   * - zperf UDP downlink, offered 1M
     - 310 kbit/s
     - FT MAC queue full (``-105``)

Uplink goodput against the UDP payload size (zperf, offered 2M, 10 s):

.. list-table::
   :header-rows: 1
   :widths: 25 25 25 25

   * - Payload
     - Datagrams in 10 s
     - Goodput
     - PDUs per second
   * - 500 bytes
     - 909
     - 351 kbit/s
     - 91
   * - 600 bytes
     - 909
     - 421 kbit/s
     - 91
   * - 650 bytes
     - 442 (67 lost)
     - 212 kbit/s
     - 88 (two PDUs each)
   * - 1220 bytes
     - 463
     - 430 kbit/s
     - 92 (two PDUs each)

The uplink saturates at about 91 PDUs per second, independent of the payload size.
A frame is 10 ms and the RACH window is 14 slots with at most 8 slots per PDU, so one exchange fits per frame
(100 per second at best).
A PDU carries at most 700 bytes at MCS 4, so a 1220-byte datagram uses two PDUs of unequal size
(about 87% of the capacity).
The link adaptation stayed at MCS 4 (SNR 24 dB), the late-start and CRC error counters stayed at zero on the PT, and
``dect mac status`` showed no refill gaps (``late: 0``, ``Exchange plan: 0 queued``).
The uplink is therefore limited by the one RACH exchange per frame, not by idle windows or radio errors.

With the PT uplink packing (``CONFIG_DECT_PHY_MAC_SAMPLE_PT_DLC_PACKING``) the PDU that carries the tail
of a 1220-byte datagram also carries the start of the next datagram, so the PDUs are full:

.. list-table::
   :header-rows: 1
   :widths: 40 25 35

   * - Test (zperf, 1220 bytes, 10 s)
     - Goodput
     - Loss, remark
   * - uplink, offered 2M
     - 497 kbit/s
     - 0 of 533 (430 kbit/s before), 1001 packed PDUs
   * - downlink, offered 400K
     - 328 kbit/s
     - 0 of 356 at the receiver (310 kbit/s before), the FT stack waited 322 times for queue room, 9 gave up

The downlink saturates at about 310 kbit/s, about 32 datagrams per second.
The FT transmits to a PT in the response windows of the PT random access transmissions,
so this is a different limit than the uplink one.
It has not been analyzed further.

Two hops (PT-A behind the PT-FT relay PT-B, zperf)
===================================================

.. list-table::
   :header-rows: 1
   :widths: 35 25 40

   * - Test
     - Result
     - Remark
   * - round trip time PT-A to FT
     - 0.82 to 1.07 s
     - single hop: 48 ms
   * - uplink, offered 100K and 150K
     - 102 and 145 kbit/s, 0 loss
     -
   * - uplink, offered 180K
     - 147 kbit/s, 78% loss
     - the relay MAC heap (36864 bytes) was exhausted, 641 allocation failures, queue to the FT full
   * - uplink, offered 200K, 250K, 300K, 1M
     - the sender stops with a send error
     - queue to the relay full (``-105``)
   * - downlink, offered 100K
     - 98 kbit/s, 0 loss
     -
   * - downlink, offered 150K
     - 105 kbit/s, 21% loss
     - FT queue to the relay full
   * - downlink, offered 250K
     - 108 kbit/s, 52% loss
     -

A PT-FT that sends its own data to the FT, with no child, reaches 146 to 148 kbit/s
(offered 300 kbit/s and 1 Mbit/s), so the upstream hop of the relay is the limit.
``--rach_repetition 2`` on the relay lowered the two-hop uplink to 117 to 130 kbit/s.
Enabling the PT RACH refill for the PT-FT did not change the result (experiment, reverted).

The relay carries about 150 kbit/s uplink and about 105 kbit/s downlink,
which is about 35% and 35% of the single hop values.
After an overload the relay needs some tens of seconds before it answers pings again.

Two hops after PT uplink packing, with the relay overlay and a beacon period of 1000 ms
-----------------------------------------------------------------------------------------

The same setup, with the PT zperf image on the leaf, the relay image of
:file:`overlay-phy-mac-relay.conf` and the FT zperf image, all with the DLC packing and the L2 TX wait.
Each value is one run of 10 s with 1220-byte datagrams.

.. list-table::
   :header-rows: 1
   :widths: 35 25 40

   * - Test
     - Result
     - Remark
   * - round trip time PT-A to FT
     - about 2.1 s
     - 0.82 to 1.07 s with a beacon period of 500 ms
   * - uplink, offered 180K
     - 180 kbit/s, 0 loss
     - 150 kbit/s with 500 ms and the default relay
   * - uplink, offered 200K
     - 197 kbit/s, 0 loss
     - the sender stops with ``-105`` at 220K
   * - downlink, offered 120K
     - 109 kbit/s, 0 loss
     -
   * - downlink, offered 150K
     - 143 kbit/s, 3% loss
     - 105 kbit/s with 21% loss before
   * - downlink, offered 200K
     - the sender stops with a send error
     -

With the flow control of the relay (Radio Device Status IE) and the Mesh route refresh of the relay,
the uplink had 0 loss at 180K, 200K, 220K (two runs) and 300K offered, and 0 SDUs were dropped
in the relay after the acknowledgment.
The received rate is 161 to 168 kbit/s, because the PT holds its data while the relay reports memory full.
The downlink at 150K offered lost 3% (7 of 222), the SDUs that the relay dropped because its queue
to the leaf was full.

Downlink hold of the relay (``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_DL_HOLD_MS``, relay overlay,
leaf behind the relay, 1220-byte datagrams, 10 s runs), received rate and lost datagrams at
120K, 150K and 200K offered:

.. list-table::
   :header-rows: 1

   * - Hold
     - 120K
     - 150K
     - 200K
   * - 0 ms (default)
     - 121 kbit/s, 0 lost
     - 143 kbit/s, 6 lost
     - 145 kbit/s, 12 lost
   * - 40 ms
     - 98 kbit/s, 1 lost
     - 110 kbit/s, 12 lost
     - 106 kbit/s, 17 lost
   * - 100 ms
     - 86 kbit/s, 3 lost
     - 94 kbit/s, 12 lost
     - 88 kbit/s, 18 lost

The hold removes the drops in the relay (7 SDUs without the hold, 0 with it), but the FT then
drops the datagrams in its own queue and the rate falls by about 25%, so the hold is off by default.

Variations at a beacon period of 1000 ms (default relay image): cluster share 40%: uplink
183 kbit/s at 180K, downlink 126 kbit/s at 150K; cluster share 65%: uplink and downlink failed at 200K and 150K.
A beacon period of 2000 ms failed at 200K uplink and at 150K downlink.
The default share of 50% stays.

A relay whose own cluster advertised ``--rach_start_subslot 0 --rach_length_slots 8 --rach_max_length_slots 8``
made the leaf PT (PT-A, zperf image) stop responding on the shell at the start of a test, three times.
No fault message was printed.
Restoring the profile defaults removed the problem.
The cause is not identified.

Two PTs sending at the same time to the FT (zperf, offered per PT)
==================================================================

.. list-table::
   :header-rows: 1
   :widths: 30 35 35

   * - Offered per PT
     - Goodput per PT
     - Remark
   * - 60K
     - 61 kbit/s
     - 1 of 96 lost on each
   * - 100K
     - 102 kbit/s
     - 1 and 7 of 159 lost, FT data CRC errors 49 (collisions on the shared RA resource)
   * - 150K, 220K, 1M
     - both senders stop with a send error
     - aggregate capacity between 200 and 300 kbit/s, against 430 kbit/s for one PT

Throughput profile by device type
*********************************

``dect sett --profile throughput`` sets values for the device type that is set at that time.
The values are applied again when the device type changes while a profile is selected, so set the
device type first or in the same command (``dect sett --dev_type PT-FT --profile throughput``).

.. list-table::
   :header-rows: 1
   :widths: 30 20 20 30

   * - Setting
     - FT
     - PT-FT (relay)
     - PT
   * - Cluster beacon period
     - 1000 ms
     - 500 ms
     - 500 ms (not used)
   * - RACH response window length
     - 8
     - 8
     - 15
   * - RACH start subslot, length
     - 2, 22 slots
     - 2, 22 slots
     - 12, 14 slots
   * - RACH contention window (``cw_min``)
     - 0
     - 0
     - 1
   * - Maximum RACH packet length
     - 8 slots
     - 8 slots
     - 8 slots

The FT values are for an FT that is the sink of the uplink data.
The window of 22 slots lets a PT send two HARQ exchanges in one RA window of a frame.
The values of the PT stay as they were: a PT sends in the windows that its parent advertises.

Single link, leaf PT to the FT (zperf UDP, 1220 bytes, 10 s, offered 1 Mbit/s, FT with a response window of 2, the former default):

.. list-table::
   :header-rows: 1
   :widths: 50 25 25

   * - FT setting
     - Received
     - Remark
   * - ``cw_min`` 1 (the default of the profile before)
     - 577 kbit/s
     -
   * - ``cw_min`` 0, beacon period 1000 ms
     - 948 to 981 kbit/s
     - 4 runs
   * - ``cw_min`` 0, beacon period 500 ms
     - 914 to 921 kbit/s
     -

The response window moves the capacity between the two directions (FT with ``cw_min`` 0, uplink at 1 Mbit/s
and downlink at 500 kbit/s offered, one run each):

.. list-table::
   :header-rows: 1
   :widths: 30 35 35

   * - Response window
     - Uplink received
     - Downlink received
   * - 2
     - 948 kbit/s
     - 49 kbit/s
   * - 5
     - 524 kbit/s
     - 103 kbit/s
   * - 8
     - 475 kbit/s
     - 275 kbit/s
   * - 15
     -
     - 311 kbit/s

Single link, band 2, one run for each rate with ``dect_chain_test.py --relays 0 compare``
(highest received rate of the sweep, 200K to 900K offered uplink and 50K to 400K offered downlink;
a run passes with at most 1% loss and at least 90% of the offered rate):

.. list-table::
   :header-rows: 1
   :widths: 20 40 40

   * - Response window
     - Uplink
     - Downlink
   * - 2
     - 917 kbit/s (900K offered)
     - 49 kbit/s, fails at 100K (5% loss)
   * - 4
     - 509 kbit/s, 536 at 900K offered
     - 102 kbit/s, 133 at 250K offered (3% loss)
   * - 6
     - 508 kbit/s, 542 at 900K offered
     - 100 kbit/s, 222 at 250K offered
   * - 8
     - 497 kbit/s, 500 at 900K offered
     - 251 kbit/s, 325 at 400K offered
   * - 15
     - 496 kbit/s, 500 at 900K offered
     - 251 kbit/s, 328 at 400K offered

The uplink falls from 917 to about 500 kbit/s between the windows 2 and 4 and does not change after that,
and the downlink grows up to the window 8.
Windows 8 and 15 give the same result.

The FT of the throughput profile uses the response window 8: about 500 kbit/s uplink and 325 kbit/s downlink on one link.
``--cluster_rach_resp_win 2`` after ``--profile throughput`` gives 917 kbit/s uplink and 49 kbit/s downlink, for an uplink-only use.
The relay (PT-FT) uses the window 8 as well.
Chain of FT, two relays and leaf (band 2, FT window 8, short feedback RX of the PT): relays with the window 8 give 203 kbit/s uplink and 50 kbit/s downlink without loss (100 kbit/s offered: 64 kbit/s), the window 4 gives 187 kbit/s uplink and a failing downlink at 50 kbit/s, and the window 2 fails the downlink at 50 kbit/s.
With one relay (window 8) the uplink carries 304 kbit/s at 300 kbit/s offered and the downlink 130 kbit/s at 150 kbit/s offered.

One relay between the FT and the leaf (FT, relay with the relay image, leaf, 10 s runs, 500 to 700 kbit/s offered):

.. list-table::
   :header-rows: 1
   :widths: 60 40

   * - Relay
     - Uplink received
   * - Refill and packing of the PT-FT off (before)
     - 193 kbit/s
   * - Refill and packing of the PT-FT on
     - about 290 kbit/s
   * - and the parent occasion check for a refill exchange
     - about 315 kbit/s
   * - and a queue of 32 SDUs and 36864 bytes in a heap of 49152 bytes, flow control level 70%
     - 302, 369, 376 kbit/s (300K, 500K, 700K offered)

Flow control level 80% gave 378 kbit/s with 11 lost datagrams, 90% lost datagrams in the relay (queue full).

Automated tests of a chain of four devices
==========================================

:file:`tools/dect_chain_test.py` runs on the PC that has the serial ports (PowerShell or any shell, pyserial is needed).
The chain is the FT (Ethernet sink), two relays and the leaf PT, all flashed with the images above.
The script sets the device types, the profile and the join targets, starts the devices from the FT outwards,
and writes the results to a new directory (summary, CSV files, statistics snapshots and the serial log of each device):

.. code-block:: console

   python dect_chain_test.py --ft COM8 --relay1 COM42 --relay2 COM47 --leaf COM5 --profile throughput sweep
   python dect_chain_test.py --ft COM8 --relay1 COM42 --relay2 COM47 --leaf COM5 suite --profiles throughput,balanced,power
   python dect_chain_test.py --profile throughput --minutes 180 --rate 200K longrun

Commands: ``bringup``, ``ping`` (all pairs), ``sweep`` (uplink and downlink rates), ``longrun`` (constant uplink load,
pings between the devices and a statistics snapshot every 5 minutes) and ``suite`` (all of them for each profile).
The lost count that ``zperf`` prints includes the datagrams that arrive out of order, so the script reports the difference of the
datagram counts of the client and the server as the loss, and the out-of-order count separately.

``--relays 0`` tests the single link of the FT and a leaf PT (only ``--ft`` and ``--leaf`` are used), ``--relays 1`` has one relay.
The profile is given with ``--profile`` (or ``--profiles`` for the suite).
The ping interval, the join timeout and the rates of the sweep default by the profile and can be overridden with
``--ping-interval``, ``--join-timeout``, ``--rates`` and ``--dl-rates``.
Each sweep direction starts at the lowest rate and stops at the first failed run, and the chain drains
(``--settle`` seconds, longer after a failure, and until a ping is answered in both directions) before the next run.

Each test ends with a verdict, PASS or FAIL, and the reasons of a failure, and the summary starts with all verdicts and an overall verdict.
The exit code is 0 only when all tests passed.
The limits are in the ``LIMITS`` dictionary at the top of the script, each has an option of the same name,
and ``--no-limits`` turns all of them off.
A stopped run, a failed bring-up and a device restart fail the test also without the limits.
A traffic run fails when the sender stops on a send error (``-105``, the transmit queue is full),
when the loss is above ``--loss-max`` (1%) or when the received rate is below ``--min-delivery`` (90%) of the offered rate.
For a stopped run the datagram count and rate of the receiver are reported.
The ping test fails above ``--ping-loss-max`` (0%) loss for any pair.
The long run fails on stopped runs, loss, ping loss above ``--run-ping-loss-max`` (5%),
a restart of a device, or a growth of the relay drop counters or the heap allocation failures above ``--drops-max`` (0).

Three hour run, FT - relay - relay - leaf (2026-12-03 23:20 to 02:20)
----------------------------------------------------------------------

Throughput profile, a cluster beacon period of 1000 ms on the FT and 500 ms on the relays, 200 kbit/s uplink from the leaf in runs of 120 s,
a ping series (two pings, 6 s interval) between two random devices every 20 s, FT with 32 RX net buffers.
The FT image of this run was built without the ``seeed_w5500`` shield and the W5500 devicetree overlay,
so the Ethernet interface was not in use and the results are for the DECT chain only.

.. list-table::
   :header-rows: 1
   :widths: 50 50

   * - Result
     - Value
   * - Uplink runs
     - 71, 200 to 204 kbit/s received each (one run of 120 s per entry)
   * - Datagrams sent, received
     - 177317, 177110 (0.12% lost, all at the FT: ``net_pkt: Data buffer allocation failed``, 202 times)
   * - Datagrams out of order
     - 3185 (1.8%), from the retransmissions of the two HARQ processes
   * - Devices that restarted
     - none (the uptimes of all four devices ran through the whole test)
   * - Datagrams dropped in the relays after the acknowledgment
     - 0 in both relays (179756 and 178488 SDUs forwarded)
   * - MAC heap peak
     - relay 1 38552 and relay 2 35976 of 49152 bytes, the allocated bytes follow the queue, no growth
   * - Ping round trip time, average
     - FT to relay 1 0.4 s, to relay 2 1.2 s, to the leaf 1.5 s; leaf to the FT 1.6 s
   * - Ping loss
     - 0% for the pairs among the relays and relay to the leaf, 1.9% FT to relay 2, 9.5% FT to leaf

The pings from the leaf to the FT and to relay 1 lost replies (second ping of a series, 29 of 70 series replied) only while the leaf
sent the 200 kbit/s load.
The zperf upload blocks the shell of the leaf, so a ping typed during a run starts only after the run and falls outside the window of the script.
This is most likely a test script artifact and not a link loss:
an idle leaf answered all pings (6 of 6 to the FT at 2.0 s round trip time, 6 of 6 to relay 1 at 1.1 s),
a ping after a 30 s upload answered 4 of 4, and a ping from relay 1 to the FT during the leaf upload answered 4 of 4 at 0.27 s.
The ping loss during the load of the leaf itself is not verified.

With 48 RX net buffers at the FT (:file:`overlay-phy-mac-sink.conf`), a 40 minute run with the same settings (16 runs) lost 18 of 38877
datagrams (0.05%, most of them in the first run), with no restarts.

``--leaf2`` and ``--leaf3`` add more leaves, ``--perf-leaves leaf`` limits the traffic runs to the first leaf
(the pings use all the devices), ``--sec none|mode_1`` sets the security mode of all devices at the bring-up,
``--harq off`` is the burst mode of scheduled access and ``--ping-count`` sets the number of pings of each pair.

.. note::

   The settings are stored in the flash.
   A stored ``harq off`` is not valid in an image without scheduled access.
   Flash all devices with ``--chiperase`` (or ``west flash --recover``) when changing between images with and without scheduled access,
   and when changing the settings structure.

RA only build against the build before scheduled access (2026-12-09)
---------------------------------------------------------------------

Check that the scheduled access work did not change the legacy random access (RA) operation.
Both builds are without scheduled access (large RA windows), throughput profile, band 2, the same device settings.
Five devices: the FT, two relays and two leaves (both leaves are behind relay 2, so the leaf is three hops from the FT).
Each device was flashed with erased flash (``--chiperase`` or ``west flash --recover``).
Current is the tree of this change, baseline is the tag ``dect_phy_mac_sample-0.0.4``.
The traffic of the sweeps uses the first leaf only (``--perf-leaves leaf``), runs of 10 s, one run for each entry.

.. list-table::
   :header-rows: 1
   :widths: 30 17 17 17 19

   * - Received kbit/s (offered)
     - Current, security off
     - Current, mode_1
     - Baseline, security off
     - Baseline, mode_1
   * - Uplink 50K
     - 50
     - 52
     - 50
     - 51 (1 lost, 1.85%)
   * - Uplink 100K
     - 103
     - 103
     - 98
     - not run (the 50K run failed)
   * - Downlink 25K
     - 24
     - 26
     - 27
     - 24
   * - Downlink 50K
     - 54
     - 47
     - 49
     - 47
   * - Downlink 100K
     - 103
     - 108
     - 82 (4.7% lost)
     - 78

.. list-table::
   :header-rows: 1
   :widths: 30 17 17 17 19

   * - Ping average, ms (3 pings)
     - Current, security off
     - Current, mode_1
     - Baseline, security off
     - Baseline, mode_1
   * - FT to relay 1
     - 718
     - 1440
     - 1121
     - 1310
   * - Relay 1 to FT
     - 65
     - 260
     - 167
     - 151
   * - Leaf to relay 2
     - 101
     - 58
     - 38
     - 52
   * - FT to leaf
     - 2458
     - 2461
     - 2566
     - 2546
   * - Leaf to FT
     - 2016
     - 2484
     - 2029
     - 1943

All 20 pairs answered all pings (0% loss) in every run.
The latencies of the other pairs are in the same range in the four runs.
The path from the FT to the leaf is slow (2 to 3 s) in the two builds, so this is not caused by scheduled access.

Findings:

- The current build is not slower than the baseline in any run, and it passes the 100K downlink that the baseline missed in both of its runs.
  Each entry is one 10 s run, so differences of some kbit/s are noise.
- One more run of the current build with security off failed the sweep (43 kbit/s at 50K uplink, 23 kbit/s at 50K downlink):
  the leaf lost its parent beacons during the downlink run (``Parent tracking ... scanning a full beacon period after two misses``)
  and relay 2 skipped cluster beacons (``channel busy at LMS``, 95 times).
  The repeat of the same run passed.
  The cause is the radio environment (band 1 is noisy, so band 2 is used) and not the build.
- A run with two leaves sending 100K at the same time overloads the chain (31 and 77 kbit/s received, 108 kbit/s in total,
  the known limit of the relay chain), and relay 2 ran out of MAC heap (49152 bytes, 66 allocation failures, 9 SDUs dropped).
  Use ``--perf-leaves leaf`` in the chain tests.

Security baseline (RA, the same five devices, one leaf): mode 1 and no security give the same results
within the run to run variation (uplink 103 and 103 kbit/s at 100K, downlink 108 and 103 kbit/s at 100K, ping times in the same range).
The limit of this path is the relay chain and the RA windows, not the security.
The single link without relays was not measured with security in this check.

Scheduled access, burst mode (2026-12-09)
-----------------------------------------

Builds with scheduled access, ``dect sett --harq off`` (burst mode), security off, throughput profile, band 2, no relays.
Each device was flashed with ``--chiperase``.

.. list-table::
   :header-rows: 1
   :widths: 40 30 30

   * - Run
     - Result
     - Remark
   * - One leaf, uplink 200K and 400K
     - 204 and 408 kbit/s, 0 lost
     - the leaf holds all 10 places
   * - One leaf, downlink 100K
     - 102 kbit/s, 0 lost
     -
   * - One leaf, downlink 200K
     - 198 kbit/s, 3% lost
     - no HARQ in the burst mode
   * - One leaf, downlink 300K
     - 239 kbit/s (the sender 268), 6% lost
     - the downlink capacity is about 240 kbit/s
   * - Three leaves, uplink 100K and 200K, all at the same time
     - 101 to 102 and 202 to 205 kbit/s each, 0 lost
     - the leaves held 2, 2 and 6 places, 670 to 680 PDUs in the places, 90 to 150 in the RA resource
   * - Three leaves, downlink 25K and 50K, one leaf at a time
     - all passed
     -
   * - Three leaves, downlink 100K, one leaf at a time
     - 70, 69 and 73 kbit/s, 5 to 6% lost
     - open: see below
   * - Three leaves, pings
     - 27 to 320 ms, 11 of 12 pairs without loss
     - leaf 3 to leaf 1 lost 1 of 3 replies (the pings in RA take 1 to 3 s)

The downlink of one leaf in the case of three leaves is about 70 kbit/s at 100K offered, also for the leaf with 6 places.
The FT sent and the PT received almost the same number of PDUs (264 and 275), so the data are limited by the downlink slots offered to the PT, not lost on the radio.
With one leaf the downlink reaches 240 kbit/s.
Cause not found yet, see TODO SA-01d in `DESIGN_mac.rst <DESIGN_mac.rst>`_.

Regression test set
*******************

This section defines the repeatable regression test set for verifying both legacy random access (RA) operation and scheduled access (SA) baselines on band 2 with ``--profile throughput`` using :file:`tools/dect_chain_run.sh`.
All devices are flashed with erased settings (``west flash --recover``) whenever switching between RA-only images and SA images.
Any unused devices on the bench are kept quiet with ``--park``.

Build variants used for the regression set (nRF9151 DK, ``nrf9151dk/nrf9151/ns``):

- **RA-only images** (no scheduled access): FT (``overlay-phy-mac-sink.conf``), relay (``overlay-phy-mac-relay.conf``), leaf (``overlay-phy-mac-client.conf``).
- **SA images** (scheduled access enabled): FT, relay, and leaf built with scheduled access overlays on top of the role overlays above.

Legacy RA regression: 2-relay chain (2026-12-10)
================================================

Five devices with RA-only images: FT, relay 1, relay 2, leaf 1, and leaf 2 (both leaves behind relay 2, three hops from the FT).
Traffic sweeps target leaf 1 (``--perf-leaves leaf``), while pings exercise all 20 directed device pairs (3 pings per pair, 6 s interval).
Use ``--duration 15`` so downlink 25K is not clipped by initial three-hop paging latency (about 1 s on a 10 s window).

.. code-block:: console

   # Security off (pings + sweep; repeat with --duration 15 for full DL sweep)
   RELAYS=2 FT=COM42 RELAY1=COM26 RELAY2=COM5 LEAF=COM47 LEAF2=COM8 \
     ./dect_chain_run.sh ra_reg_2r_none \
     --sec none --profile throughput --perf-leaves leaf --duration 15 --ping-count 3 \
     --rates 50K,100K --dl-rates 25K,50K,100K suite

   # Security mode_1 (pings + sweep)
   RELAYS=2 FT=COM42 RELAY1=COM26 RELAY2=COM5 LEAF=COM47 LEAF2=COM8 \
     ./dect_chain_run.sh ra_reg_2r_mode1 \
     --sec mode_1 --profile throughput --perf-leaves leaf --duration 15 --ping-count 3 \
     --rates 50K,100K --dl-rates 25K,50K,100K suite

Throughput results (15 s runs, received kbit/s and packet loss) compared against the 2026-12-09 RA baseline:

.. list-table::
   :header-rows: 1
   :widths: 24 24 24 28

   * - Direction / offered
     - 2026-12-10, sec none
     - 2026-12-10, sec mode_1
     - 2026-12-09 RA baseline
   * - Uplink 50K
     - 52.0 (0.00% loss, PASS)
     - 52.0 (0.00% loss, PASS)
     - 50 to 52
   * - Uplink 100K
     - 103.0 (0.00% loss, PASS)
     - 102.0 (0.63% loss, PASS)
     - 103
   * - Downlink 25K
     - 27.0 (0.00% loss, PASS)
     - 27.0 (0.00% loss, PASS)
     - 24 to 26
   * - Downlink 50K
     - 51.0 (0.00% loss, PASS)
     - 51.0 (0.00% loss, PASS)
     - 47 to 54
   * - Downlink 100K
     - 107.0 (0.00% loss, PASS)
     - 97.0 (0.00% loss, PASS)
     - 103 to 108

Ping latency averages (ms, 3 pings per pair, 20 directed pairs):

.. list-table::
   :header-rows: 1
   :widths: 28 24 24 24

   * - Pair
     - 2026-12-10, sec none
     - 2026-12-10, sec mode_1
     - 2026-12-09 RA baseline
   * - FT to relay 1
     - 1255
     - 749
     - 718 to 1440
   * - Relay 1 to FT
     - 247
     - 45
     - 65 to 260
   * - Leaf to relay 2
     - 38 (2/3 replied)
     - 39
     - 38 to 101
   * - FT to leaf
     - 2584
     - 2510
     - 2458 to 2566
   * - Leaf to FT
     - 2042
     - 1940
     - 1943 to 2484
   * - Pairs at 0% loss
     - 19 of 20
     - 20 of 20
     - 20 of 20

Health counters across both 15 s runs: 0 device restarts, 0 relay drops (relay 1 forwarded 859 and 1498 SDUs; relay 2 forwarded 898 and 1574 SDUs), and 0 MAC heap allocation failures (peak 16368 B on relay 1, 24740 B on relay 2 out of 53248 B).
No throughput or latency regression against the 2026-12-09 RA baseline.

Legacy RA regression: 3-leaf star (2026-12-11)
==============================================

Four devices with RA-only images: FT and three leaves directly associated to the FT (``RELAYS=0``), with the unused relay board parked (``--park COM26``).
All 12 directed device pairs are pinged (3 pings per pair).
Three runs cover shared-RACH multi-leaf load (``sec none``), single-leaf active ceiling (``--perf-leaves leaf``, ``sec none``), and single-leaf active security ``mode_1`` (previously unmeasured on a single hop).

.. code-block:: console

   # 3 leaves active simultaneously on UL, per-leaf DL (sec none)
   RELAYS=0 FT=COM42 LEAF=COM47 LEAF2=COM8 LEAF3=COM5 \
     ./dect_chain_run.sh ra_reg_star_none \
     --park COM26 --sec none --profile throughput --duration 15 --ping-count 3 \
     --rates 100K,200K --dl-rates 100K,200K,250K suite

   # Single active leaf ceiling in the 3-leaf star (sec none)
   RELAYS=0 FT=COM42 LEAF=COM47 LEAF2=COM8 LEAF3=COM5 \
     ./dect_chain_run.sh ra_reg_star_1perf \
     --park COM26 --sec none --profile throughput --perf-leaves leaf --duration 15 \
     --rates 200K,400K,500K --dl-rates 100K,200K,250K sweep

   # Single active leaf in the 3-leaf star with security mode_1
   RELAYS=0 FT=COM42 LEAF=COM47 LEAF2=COM8 LEAF3=COM5 \
     ./dect_chain_run.sh ra_reg_star_mode1 \
     --park COM26 --sec mode_1 --profile throughput --perf-leaves leaf --duration 15 \
     --ping-count 3 --rates 200K,400K,500K --dl-rates 100K,200K,250K suite

Results compared against the single-link RA window-8 baseline (497 kbit/s UL, 251 kbit/s DL):

.. list-table::
   :header-rows: 1
   :widths: 34 33 33

   * - Case
     - Uplink (received kbit/s)
     - Downlink (received kbit/s)
   * - Single active leaf, sec none (``ra_reg_star_1perf``)
     - 200K: 204.0 (0%), 400K: 409.0 (0%), 500K: 510.0 (0.13%, PASS)
     - 100K: 101.0 (0%), 200K: 204.0 (0%), 250K: 252.0 (0%, PASS)
   * - Single active leaf, sec mode_1 (``ra_reg_star_mode1``)
     - 200K: 204.0 (0.32%, PASS), 400K: 326.0 (0.38%, ceiling)
     - 100K: 101.0 (0%), 200K: 190.0 (0.33%), 250K: 239.0 (0.53%, PASS)
   * - 3 leaves simultaneous UL / per-leaf DL, sec none (``ra_reg_star_none``)
     - 100K each (300K offered): 37.0 / 46.0 / 74.0 (157 kbit/s total, RACH contention, 31 FT flow holds)
     - 100K: 99 / 101 / 103 (PASS), 200K: 197 / 199 / 199 (0%, PASS), 250K: 252 (0%) / 233 (0%) / 239 (2.45%)
   * - Prior single-link RA baseline (window 8)
     - 497 (500 at 900K offered)
     - 251 (325 at 400K offered)

Ping latencies across all 12 directed pairs in the 3-leaf star (0.0% loss, 12 of 12 pairs in both ``sec none`` and ``sec mode_1``):

- ``leaf -> ft``: 37 to 46 ms (``sec none``), 40 to 44 ms (``sec mode_1``).
- ``ft -> leaf``: 565 to 1382 ms (``sec none``), 592 to 1477 ms (``sec mode_1``).
- ``leaf <-> leaf``: 1506 to 1925 ms (``sec none``), 1571 to 2068 ms (``sec mode_1``).

Findings:

- Single-leaf RA throughput in the 3-leaf star matches or exceeds the prior single-link window-8 baseline (510 kbit/s UL vs 497, 252 kbit/s DL vs 251).
- Security ``mode_1`` on a single hop sustains 204 kbit/s UL (0.32% loss) and 239 kbit/s DL (0.53% loss); uplink hits its cipher/MIC ceiling around 326 kbit/s (0.38% loss) at 400K offered.
- Simultaneous 3-leaf uplink on shared RACH yields 157 kbit/s aggregate with zero restarts; this contrasts with scheduled access where three leaves split the 10 places without RACH contention.

Scheduled access 2-device baseline: PT and FT (2026-12-11)
==========================================================

Two devices with SA images: FT and one leaf PT (``RELAYS=0``), both running matching modem firmware with the fix for DECT-1417 (park any unused boards with ``--park``).
The leaf holds all 10 scheduled access places in every run (verified by ``scheduled access places`` and ``scheduled access use`` verdicts).

.. code-block:: console

   # Burst mode (--harq off, sec none, default 1% loss limit)
   RELAYS=0 FT=COM42 LEAF=COM47 \
     ./dect_chain_run.sh sa_base_2dev_burst_mfw \
     --harq off --sec none --profile throughput \
     --duration 15 --ping-count 3 \
     --rates 100K,200K,400K,600K --dl-rates 100K,200K,250K,300K,350K suite

   # Burst mode (--harq off, sec mode_1, SA-03)
   RELAYS=0 FT=COM42 LEAF=COM47 \
     ./dect_chain_run.sh sa_base_2dev_burst_mode1 \
     --harq off --sec mode_1 --profile throughput \
     --duration 15 --ping-count 3 \
     --rates 100K,200K,400K,500K,600K,700K --dl-rates 100K,200K,250K,300K,350K suite

   # HARQ mode (--harq on, sec none)
   RELAYS=0 FT=COM42 LEAF=COM47 \
     ./dect_chain_run.sh sa_base_2dev_harq_none \
     --harq on --sec none --profile throughput \
     --duration 15 --ping-count 3 \
     --rates 100K,200K,300K,400K,500K --dl-rates 100K,200K,250K,300K suite

   # HARQ mode (--harq on, sec mode_1)
   RELAYS=0 FT=COM42 LEAF=COM47 \
     ./dect_chain_run.sh sa_base_2dev_harq_mode1 \
     --harq on --sec mode_1 --profile throughput \
     --duration 15 --ping-count 3 \
     --rates 100K,150K,200K --dl-rates 100K,200K,250K,300K suite

Results (15 s runs, band 2, ``--profile throughput``, 10 SA places held by the leaf):

.. list-table::
   :header-rows: 1
   :widths: 22 18 30 30

   * - Mode / security
     - Ping avg (ms)
     - Uplink (received kbit/s, loss)
     - Downlink (received kbit/s, loss)
   * - Burst (``--harq off``), sec none
     - FT->leaf 17.6, leaf->FT 24.5 (0%)
     - 100K: 102.0 (0%), 200K: 204.0 (0%), 400K: 408.0 (0.16%), 600K: 614.0 (0.00%, PASS)
     - 100K: 102.0 (0%), 200K: 204.0 (0%), 250K: 256.0 (0%), 300K: 305.0 (0.00%, PASS), 350K: 314.0 (0.00%, ceiling)
   * - Burst (``--harq off``), sec mode_1
     - FT->leaf 42.8, leaf->FT 38.0 (0%)
     - 100K: 102.0 (0%), 200K: 202.0 (0%), 400K: 405.0 (0.16%), 500K: 490.0 (0.53%), 600K: 573.0 (0.67%), 700K: 649.0 (0.50%, PASS)
     - 100K: 102.0 (0%), 200K: 204.0 (0%), 250K: 254.0 (0%), 300K: 305.0 (0.00%, PASS), 350K: 306.0 (0.00%, ceiling)
   * - HARQ (``--harq on``), sec none
     - FT->leaf 569.0, leaf->FT 42.6 (0%)
     - 100K: 101.0 (0.00%, PASS), 200K: 118.0 (0.00%, ceiling)
     - 100K: 102.0 (0%), 200K: 199.0 (0%), 250K: 249.0 (0%), 300K: 289.0 (0.00%, PASS)
   * - HARQ (``--harq on``), sec mode_1
     - FT->leaf 808.5, leaf->FT 48.7 (0%)
     - 100K: 78.0 (0.00%, 5 out of order, ceiling)
     - 100K: 102.0 (0%), 200K: 199.0 (0%), 250K: 236.0 (0.00%, PASS), 300K: 215.0 (0.29%, send error)
   * - Prior 2026-12-09 SA burst (sec none)
     - not measured (2-dev)
     - 200K: 204 (0%), 400K: 408 (0%)
     - 100K: 102 (0%), 200K: 198 (3%), 300K: 239 (6%, capacity ~240)

Findings:

- **Burst uplink** reaches **614.0 kbit/s** at 600K offered with 0.00% loss (1 datagram lost across 2051 sent from 100K to 600K) with ``sec none``, and **649.0 kbit/s** at 700K offered (0.50% loss; all six rates 100K to 700K PASS) with ``mode_1``, exceeding legacy RA single-link uplink (510 kbit/s ``sec none``, 204 kbit/s passing / 326 kbit/s ceiling ``mode_1``).
- **Burst downlink** improves from 239 kbit/s (6% loss at 300K on 2026-12-09) to **305.0 kbit/s** at 300K offered and **314.0 kbit/s** at 350K offered with **0.00% loss** across all five rates (100K to 350K, 1847 datagrams received, 0 lost) after the SA downlink cycle-blackout fix and immediate downlink wake.
  With ``mode_1``, burst downlink reaches **305.0 kbit/s** at 300K offered (PASS) and **306.0 kbit/s** at 350K offered (97.5% of unencrypted DL ceiling) with **0.00% loss** across all 1835 datagrams (5234 encrypted DL PDUs).
- **Burst security counters (SA-03)**: across the full 9-minute ``mode_1`` burst suite (7564 UL PDUs and 5234 DL PDUs, crossing two 4096-PDU HPC wraps from ``0xef5e24a8`` to ``0xef5e24aa``), both FT and leaf recorded **0 MIC failures**, **0 replay drops**, **0 CRC errors**, **0 overlaps**, and **0 HARQ discards**; the security TX counter gate fired once on the leaf for an in-flight HARQ control PDU during an HPC transition and resumed cleanly.
  Adding a Mode 1 crypto scheduling lead (10 ms UL, 8 ms DL) and cooperative work-queue yielding between encrypted burst PDUs eliminated scheduler starvation from software AES-128 CTR/CMAC on the 64 MHz Cortex-M33.
- **Burst downlink latency** is **17.6 ms** (FT to leaf) and **24.5 ms** (leaf to FT) with ``sec none``, and **42.8 ms** / **38.0 ms** with ``mode_1``, roughly 14 to 78 times faster than RA (565 to 1477 ms) and 13 to 32 times faster than SA HARQ (569 to 809 ms).
- **Modem firmware requirement**: running ``mfwRD-nr+_nrf91x1_2.0.0-239.main`` on either FT or PT produces periodic ``ERR_OP_TIMEOUT`` completions every 2.5 to 4 s (reported at ``start_time - ~225 us`` even when idle), which creates a 1.3 to 3.5% burst loss floor.
  Reflashing the board with modem firmware that includes the DECT-1417 fix eliminated all ``ERR_OP_TIMEOUT`` errors (0 occurrences across the full 8-minute burst suite).
- **HARQ downlink** achieves **289.0 kbit/s** at 300K offered with 0.00% loss (``sec none``) and **236.0 kbit/s** at 250K with 0.00% loss (``mode_1``), exceeding RA single-link downlink (252 kbit/s).
  During DL 200K to 300K, the FT hits MAC TX heap backpressure (peak 30.5 to 31.0 KB) and retries cleanly with 0% loss up to 300K (``sec none``) and 250K (``mode_1``).
- **HARQ uplink** is currently capped at **118.0 kbit/s** (``sec none``) and **78.0 kbit/s** (``mode_1``) with 0.00% loss, limited by per-place HARQ pacing (one exchange per place occurrence) and FT flow-control holds.

Scheduled access security qualification: 1-relay chain and 3-leaf star (SA-05e, 2026-12-11)
-------------------------------------------------------------------------------------------

Measured on nRF9151 DKs running modem firmware with the fix for DECT-1417 on band 2
(``--profile throughput``, 15 s runs, ``--ping-count 3``, unused boards parked).
Note: board ``COM26`` was running ``mfwRD-nr+-phy_nrf91x1_2.0.0-496.rc``, which exhibited the same
periodic ``ERR_OP_TIMEOUT`` behavior as ``239.main`` (68 timeouts in 3 minutes) and was parked so
all measured devices ran the fixed firmware (0 ``ERR_OP_TIMEOUT`` completions).

**1-relay chain (FT + relay1 + leaf):**

.. code-block:: console

   # Burst mode (--harq off, sec none / mode_1)
   BAND=2 RELAYS=1 FT=COM42 RELAY1=COM5 LEAF=COM47 \
     ./dect_chain_run.sh sa05e_1r_burst_none \
     --park COM26,COM8 --harq off --sec none --profile throughput \
     --duration 15 --ping-count 3 --rates 50K,100K,150K --dl-rates 50K,100K,150K suite

   BAND=2 RELAYS=1 FT=COM42 RELAY1=COM5 LEAF=COM47 \
     ./dect_chain_run.sh sa05e_1r_burst_mode1 \
     --park COM26,COM8 --harq off --sec mode_1 --profile throughput \
     --duration 15 --ping-count 3 --rates 50K,100K,150K --dl-rates 50K,100K,150K suite

   # HARQ mode (--harq on, sec mode_1)
   BAND=2 RELAYS=1 FT=COM42 RELAY1=COM5 LEAF=COM47 \
     ./dect_chain_run.sh sa05e_1r_harq_mode1 \
     --park COM26,COM8 --harq on --sec mode_1 --profile throughput \
     --duration 15 --ping-count 3 --rates 50K,100K --dl-rates 50K,100K suite

.. list-table::
   :header-rows: 1
   :widths: 22 22 28 28

   * - Mode / security
     - End-to-end ping avg (ms)
     - Uplink (received kbit/s, loss)
     - Downlink (received kbit/s, loss)
   * - Burst (``--harq off``), sec none
     - FT->leaf 94.7, leaf->FT 77.9 (6/6 pairs 0%)
     - 50K: 50.0 (1.25%, 1/80 lost)
     - 50K: 51.0 (0%), 100K: 102.0 (0%), 150K: 141.0 (0.00%, PASS, 0/476 lost)
   * - Burst (``--harq off``), sec mode_1
     - FT->leaf 109.5, leaf->FT 114.7 (6/6 pairs 0%)
     - 100K: 100.0 (1.26%, 2/159 lost; relay admission ``-16``)
     - 50K: 51.0 (0%), 100K: 102.0 (0%), 150K: 138.0 (0.00%, PASS, 0/478 lost, 97.9% of none)
   * - HARQ (``--harq on``), sec mode_1
     - FT->leaf 2201.4, leaf->FT 1095.7 (6/6 pairs 0%)
     - 50K: 50.0 (2.50%, 2/80 lost, 13 reordered)
     - 50K: 49.0 (0.00%, PASS), 100K: 50.0 (17.54%, ceiling)

**3-leaf star (FT + leaf + leaf2 + leaf3, simultaneous 3-leaf UL, per-leaf DL):**

.. code-block:: console

   # Burst mode (--harq off, sec none / mode_1)
   BAND=2 RELAYS=0 FT=COM42 LEAF=COM47 LEAF2=COM5 \
     ./dect_chain_run.sh sa05e_star3_burst_none \
     --leaf3 COM8 --park COM26 --harq off --sec none --profile throughput \
     --duration 15 --ping-count 3 --rates 100K,200K,300K --dl-rates 50K,100K,150K suite

   BAND=2 RELAYS=0 FT=COM42 LEAF=COM47 LEAF2=COM5 \
     ./dect_chain_run.sh sa05e_star3_burst_mode1 \
     --leaf3 COM8 --park COM26 --harq off --sec mode_1 --profile throughput \
     --duration 15 --ping-count 3 --rates 100K,200K,300K --dl-rates 50K,100K,150K suite

.. list-table::
   :header-rows: 1
   :widths: 20 18 32 30

   * - Mode / security
     - Ping (12 pairs)
     - Simultaneous 3-leaf UL (aggregate, per-leaf)
     - Per-leaf DL (leaf / leaf2 / leaf3)
   * - Burst (``--harq off``), sec none
     - 12/12 PASS (0.0% loss)
     - 100K x 3: **305.0** (101/102/102, 0 lost, PASS); 200K x 3: **610.0** (204/204/202, 1/948 lost, PASS); 300K x 3: **641.0** ceiling (239/182/220, 0 lost)
     - 50K: 51/51/50 (0%, all PASS); 100K: 100/102/93 (0%, all PASS); 150K: 97/113/88 (3.4 to 4.9%, ceiling)
   * - Burst (``--harq off``), sec mode_1
     - 12/12 PASS (0.0% loss)
     - 100K x 3: **306.0** (102/102/102, 0 lost, PASS); 200K x 3: **583.0** (203/177/203, 1/926 lost, 95.6% of none)
     - 50K: 51/50/51 (0%, all PASS); 100K: 97 (0%, PASS) / 72 (4.35%) / 91 (0%, PASS)

Findings (SA-05e):

- **Security counters**: across all 1-relay and 3-leaf ``mode_1`` runs, every FT, relay, and leaf recorded **0 MIC failures**, **0 replay drops**, **0 TX late starts**, **0 missed beacons**, and **0 relay drops** (relay heap peak 37952 / 53248 B).
- **1-relay burst parity**: after resolving ``SA-05g`` (marking the parent's sparse RA resource plus HARQ response tail in ``dect_phy_mac_client_sa_map_busy_parents()``), ``mode_1`` burst on the 1-relay chain passes all rates from 50K to 150K in both directions with **0 relay admission ``-16`` warnings**, **0 relay ``RA RX: DECT_SCHEDULER_DELAYED_ERROR``**, **0 relay queue drops**, and **0 MIC failures**: UL 50K **50.0 kbit/s** (0.00%), 100K **95.0 kbit/s** (0.00%), 150K **140.0 kbit/s** (0.00%, 0/237 lost); DL 50K **51.0 kbit/s** (0.00%), 100K **102.0 kbit/s** (0.00%), 150K **153.0 kbit/s** (0.42%, 1/238 lost).
- **3-leaf star burst parity**: ``mode_1`` matches ``sec none`` at 100K x 3 simultaneous UL (**306.0** vs **305.0 kbit/s**, 0 lost) and reaches **583.0 kbit/s** aggregate UL at 200K x 3 (**95.6%** of the 610.0 kbit/s ``sec none`` aggregate, 1/926 datagrams lost).
- **Reliable multi-PT place delivery**: keeping paging and HARQ active while Resource Allocation IEs are pending, paging at most 1 PT per cluster beacon in burst mode (matching the single 6-slot RA window), and automatically re-queuing Resource Allocation IEs after a paging timeout or HARQ failure resolved both relay >4-place delivery and 3-leaf place convergence (2 + 3 + 5 places converged in 6 s in both ``sec none`` and ``mode_1``).

Scheduled access 2-relay chain with upstream cap (2026-12-11, SA-05f)
---------------------------------------------------------------------

Setup: 4 nRF9151 DKs on modem firmware with the fix for DECT-1417 (``COM42`` FT, ``COM5`` relay1, ``COM8`` relay2, ``COM47`` leaf; ``COM26`` parked), band 2, ``--harq off --sec mode_1 --profile throughput --duration 15``.

.. code-block:: bash

   RELAYS=2 FT=COM42 RELAY1=COM5 RELAY2=COM8 LEAF=COM47 BAND=2 \
     nrf/drivers/dect/dect_phy_mac_sample/tools/dect_chain_run.sh sa05f_2r_mode1_v3 \
     --harq off --sec mode_1 --rates 25K,50K,100K --dl-rates 25K,50K,100K \
     --duration 15 --profile throughput --park COM26 sweep

.. list-table:: 2-relay SA burst chain (band 2, ``mode_1``, 15 s)
   :header-rows: 1

   * - Variant
     - Relay SA allocation (upstream cap -> child grant)
     - Uplink (kbit/s, loss %)
     - Downlink (kbit/s, loss %)
   * - Burst (``--harq off``), sec mode_1 (``sa05f_2r_mode1_v3``)
     - relay1: cap 925 (UL 775, DL 150) -> relay2: 4 places, 415 (UL 355, DL 60); relay2: cap 415 -> leaf: 2 places, 415 (out of 1390 free)
     - 25K: **25.0** (0.00%); 50K: **51.0** (0.00%); 100K: **98.0** (0.00%, PASS)
     - 25K: **26.0** (0.00%); 50K: **50.0** (0.00%, PASS); 100K: 61.0 (13.12%, hop-2 60 DL slots/s ceiling)

Findings (SA-05f):

- **Upstream cap enforcement**: ``relay2`` held 415 slots/cycle from ``relay1`` (UL 355, DL 60) while its own free map had 1390 slots/cycle (57 %); ``SA-05f`` capped ``leaf`` to exactly 2 places / 415 slots/cycle (UL 355, DL 60) with **0** ``relay2`` queue drops and **0** MIC/replay/CRC errors across all 4 devices.
- **Relay Network Beacon placement**: avoiding parent SA places and RA windows in ``cluster_nw_beacon_reserve()`` eliminated the periodic 2.000 s ``Adapter radio admission failed: -16`` on ``relay2`` (0 errors / 0 warnings across 94 NW Beacon TX and 4117 PT burst windows at idle) and cut ``relay1`` ``in a place with the cluster busy`` from 48 to **0** across 27,744 PT windows.
- **Hop-2 DL ceiling**: ``relay1 -> relay2`` received 4 places x 5 occurrences/s x 3 DL slots = 60 DL slots/s (~61 kbit/s encrypted UDP ceiling), so 25K and 50K DL passed with **0.00 %** loss (0/122 lost) and 100K DL saturated ``relay1``'s queue (21/160 lost on ``relay1``, 0 lost on ``relay2``).
- **Residual note**: during active UL bursts on the 2-relay chain, ``relay2`` still logged periodic (200 ms) PT burst DL RX admission ``-16`` warnings while its own UL burst TX ran (0 UL datagrams lost across 25K to 100K, 0/280).

Scheduled access performance-overlay max-sweep baselines (2026-12-11)
---------------------------------------------------------------------

Setup: all nodes built with ``overlay-phy-mac-sa-perf.conf`` (``CONFIG_SPEED_OPTIMIZATIONS=y``, ``CONFIG_NET_L2_DECT_CVG_HC=n``, network debug/stats disabled) and relays additionally built with ``-Ddect_shell_CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_REPETITION_FRAMES=100``.
Hardware: 4 nRF9151 DKs on modem firmware with the fix for DECT-1417 (``COM42`` FT, ``COM5`` relay1, ``COM8`` relay2, ``COM47`` leaf; ``COM26`` parked), band 2, ``--harq off --profile throughput --duration 15 --ping-count 3``, run using ``nrf/drivers/dect/dect_phy_mac_sample/tools/sa_perf_baseline.py``.

.. list-table:: SA burst max-sweep baselines with ``overlay-phy-mac-sa-perf.conf`` on all nodes (band 2, 15 s)
   :header-rows: 1
   :widths: 22 18 30 30

   * - Topology / security
     - Ping avg (ms)
     - Uplink (received kbit/s, loss %)
     - Downlink (received kbit/s, loss %)
   * - 1-leaf star, sec none (``sa_perf_star_none``)
     - FT->leaf 27.4, leaf->FT 19.2 (2/2 PASS, 0%)
     - 200K: 204 (0%), 400K: 409 (0%), 600K: 611 (0.32%), 800K: 817 (0.16%), 900K: 916 (0.21%), 1000K: **1010** (0.13%), 1100K: **1040** (0.18%, PASS); 1200K: **1050** ceiling (0.06%)
     - 100K: 102 (0%), 200K: 204 (0%), 250K: 256 (0%), 300K: **305** (0.00%, PASS); 350K: **313** ceiling (0.00%, 0/1846 lost)
   * - 1-leaf star, sec mode_1 (``sa_perf_star_mode1``)
     - FT->leaf 43.5, leaf->FT 39.3 (2/2 PASS, 0%)
     - 200K: 204 (0%), 400K: 406 (0.16%), 600K: 581 (0.55%), 800K: 747 (0.26%), 900K: **813** (0.79%, PASS); 1000K: **872** ceiling (0.88%)
     - 100K: 102 (0%), 200K: 205 (0%), 250K: 253 (0%), 300K: **304** (0.00%, PASS); 350K: **305** ceiling (0.00%, 0/1835 lost)
   * - 2-relay chain, sec none (``sa_perf_2r_none`` + ``sa_perf_2r_none_ul``)
     - FT->leaf 179.7, leaf->FT 121.8 (12/12 PASS, 0%)
     - 50K: 52 (0%), 100K: **102** (0.00%, PASS); 150K: **117** ceiling (0.49%, 1/206 lost)
     - 25K: 26 (0%), 50K: **51** (0.00%, PASS); 75K: **63** ceiling (0.00%, 0/241 lost)
   * - 2-relay chain, sec mode_1 (``sa_perf_2r_mode1``)
     - FT->leaf 274.5, leaf->FT 338.3 (12/12 PASS, 0%)
     - 25K: 25 (0%), 50K: **51** (0.00%, PASS); 100K: **88** ceiling (1.26%, 2/159 lost; 98.0 PASS in ``sa05f_2r_mode1_v3``)
     - 25K: 25 (0%), 50K: **50** (0.00%, PASS); 75K: **61** ceiling (0.00%, 0/241 lost)

Findings (SA perf-overlay baselines):

- **Single-leaf star exceeds 1 Mbit/s UL**: with ``overlay-phy-mac-sa-perf.conf`` on both FT and leaf, 1-leaf UL passes up to 1100K (**1040 kbit/s**, 0.18 % loss) and reaches a **1050 kbit/s** ceiling at 1200K (0.06 % loss) with ``sec none``; with ``sec mode_1``, UL passes up to 900K (**813 kbit/s**, 0.79 % loss) and reaches an **872 kbit/s** ceiling at 1000K (0.88 % loss, **83 %** of unencrypted ceiling).
- **Single-leaf DL is slot-bound**: both ``sec none`` (**305** PASS / **313** ceiling) and ``sec mode_1`` (**304** PASS / **305** ceiling) achieve **0.00 %** loss across all rates with the default ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_BURST_DL_SLOTS=3`` (21 UL / 3 DL slots per frame).
- **2-relay chain ceiling**: with ``relay1`` cap 925 (UL 775, DL 150) and ``relay2`` cap 415 (UL 355, DL 60), UL passes **102 kbit/s** (ceiling **117 kbit/s**, 0.49 % loss) in ``sec none`` and **51–98 kbit/s** in ``sec mode_1``; DL passes **50–51 kbit/s** (0.00 % loss) and reaches its 60 DL slots/s hop-2 ceiling at **63 kbit/s** (``sec none``) / **61 kbit/s** (``mode_1``) with **0.00 %** loss and **0** relay queue drops on both relays.
- **Security and stability**: across all ``mode_1`` runs (star and 2-relay chain), every node recorded **0 MIC failures**, **0 replay drops**, **0 missed beacons**, and **0 relay queue drops**.
- **Relay RA repetition requirement**: building a relay with the old default ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_REPETITION_FRAMES=10`` caused ``relay2`` cluster start to fail with ``No admitted radio phase: -16``; the Kconfig default is now ``100`` (once per 1000 ms beacon period, matching ``SA_RA_REPETITION_FRAMES``).

Scheduled access N-relay throughput fixes (2026-12-11, SA-05j)
--------------------------------------------------------------

Setup: same 4 nRF9151 DKs on modem firmware with the fix for DECT-1417 (``COM42`` FT, ``COM5`` relay1, ``COM8`` relay2, ``COM47`` leaf; ``COM26`` parked), band 2, ``--harq off --sec mode_1 --profile throughput``, after applying ``SA-05j`` (SA burst TX radio margin ``before = 0, after = min_margin_between_ops``; 40 % full-cycle relay share with up to 8 places; skip <5/6-slot burst UL leftovers; preserve full >4-place allocation across ``CHANGE_OP_MODE`` and clear ``announced`` on truncated Association Responses).

.. list-table:: 2-relay SA burst ``mode_1`` before vs. after ``SA-05j`` (band 2)
   :header-rows: 1
   :widths: 24 26 25 25

   * - Run / state
     - Relay SA allocation
     - Uplink (kbit/s, loss %)
     - Downlink (kbit/s, loss %)
   * - Before (``sa_perf_2r_mode1``)
     - relay1: 925 (UL 775, DL 150); relay2: 4 places / 415 (UL 355, DL 60); leaf: 2 places / 415
     - 50K: 51 (0%), 100K: **88** ceiling (1.26%; 98.0 in ``sa05f_2r_mode1_v3``)
     - 50K: **50** (0.00%, PASS); 75K: **61** ceiling (0.00%)
   * - After ``SA-05j`` (``sa_2r_fix2_m1``, ``sa_2r_fix3_m1``, ``sa_2r_fix3_m1_b``)
     - relay1: 2 places / 925 (UL 775, DL 150); relay2: **8 places / 845** (UL 725, **DL 120**); leaf: 4 places / 845
     - 100K: **101–102** (0–0.62%), 150K: **152–153** (0–0.62%), 200K: **201–202** (0.32–0.47%, PASS), 250K: **245–251** (0.38–1.52%), 300K: **272** (0.33%, PASS), 350K: **276** ceiling (0.98%)
     - 50K: **51** (0.00%), 75K: **77** (0.00%), 100K: **102** (0.00%, 0/360 lost across 50K–100K, PASS); 125K: **121** ceiling (5.53%, 120 DL slots/s hop-2 limit)

Findings (SA-05j):

- **2-relay ``mode_1`` UL tripled and DL doubled**: UL rose from 88 to 98 kbit/s to **202 to 272 kbit/s PASS** (**276 kbit/s** ceiling), and DL rose from 50 to 61 kbit/s to **102 kbit/s PASS** (**0.00 %** loss, **121 kbit/s** ceiling), with **12/12** all-pairs ping PASS (0.0 % loss), **0** relay queue drops, **0** heap allocation failures, and **0** traffic-phase ``Adapter radio admission failed: -16`` warnings (down from 168 admission errors and 2228/1667 scheduler ``-EBUSY`` rejects).
- **Bench channel separation note**: in ``sa_2r_fix3_m1``, ``relay2`` picked channel 1683 (one carrier away from FT on 1681), causing adjacent-channel LBT busy during UL; runs with wider separation (for example 1681 / 1686 / 1695 or 1681 / 1684 / 1689) passed UL up to 202 to 272 kbit/s (tracked in ``TODO SA-05l``).

Full 6-scenario SA regression baseline after ``SA-05j`` (``sa_perf_baseline.py --only all``, 15 s steps, 3 pings/pair, band 2):

.. list-table:: Post-``SA-05j`` 6-scenario SA regression baseline (band 2, 15 s)
   :header-rows: 1
   :widths: 22 16 31 31

   * - Topology / security
     - Pings (0 % loss)
     - Uplink PASS / ceiling (prior)
     - Downlink PASS / ceiling (prior)
   * - 1-leaf star, ``none`` (``sa_perf_star_none``)
     - 2/2 (22.6 / 23.4 ms)
     - **1040** / **1050** kbit/s (prior 1040 / 1050)
     - **305** / **314** kbit/s (prior 305 / 313)
   * - 1-leaf star, ``mode_1`` (``sa_perf_star_mode1``)
     - 2/2 (41.5 / 110.0 ms)
     - **850** / **864** kbit/s (prior 813 / 872)
     - **304** / **307** kbit/s (prior 304 / 305)
   * - 1-relay chain, ``none`` (``sa_perf_1r_none``)
     - 6/6 (41.9–154.7 ms)
     - **476** / **476** kbit/s (500K PASS, 0.13 %)
     - **142** / **142** kbit/s (150K PASS, 0.00 %)
   * - 1-relay chain, ``mode_1`` (``sa_perf_1r_mode1``)
     - 6/6 (45.7–291.8 ms)
     - **304** / **312** kbit/s (300K PASS, 0.42 %)
     - **139** / **139** kbit/s (150K PASS, 0.42 %)
   * - 2-relay chain, ``none`` (``sa_perf_2r_none``)
     - 12/12 (27.4–150.4 ms)
     - **249** / **269** kbit/s (prior 102 / 117, **2.4x**)
     - **102** / **128** kbit/s (prior 51 / 63, **2.0x**)
   * - 2-relay chain, ``mode_1`` (``sa_perf_2r_mode1``)
     - 12/12 (62.1–380.2 ms)
     - Stopped early at 50K: 1/81 lost (1.23 %) from 1x ``leaf`` ``ERR_OP_START_TIME_LATE`` (same build reached **272** / **276** in ``sa_2r_fix3_m1_b``)
     - Stopped early at 75K: 4/119 lost (3.36 %) from 4x 1-s-spaced ``relay2`` DLC RX timeouts (same build reached **102** / **121** in ``sa_2r_fix3_m1_b``)

- **No star regression**: 1-leaf star ``none`` (1040/1050 UL, 305/314 DL) and ``mode_1`` (850/864 UL, 304/307 DL) match or slightly beat the pre-``SA-05j`` baselines.
- **1-relay and 2-relay gains**: 1-relay reaches **476 / 142 kbit/s** (``none``) and **304 / 139 kbit/s** (``mode_1``); 2-relay ``none`` more than doubles to **249 / 269 kbit/s UL** and **102 / 128 kbit/s DL** with **0** relay queue drops, **0** heap allocation failures, and **0** FT errors.
- **2-relay ``mode_1`` transient note**: ``sa_perf_2r_mode1`` brought up cleanly with ``relay2`` holding 8 places / 845 slots, 12/12 pings PASS (0 % loss), and 0 relay drops, but the UL sweep stopped at 50K on a single ``leaf`` ``ERR_OP_START_TIME_LATE`` (1/81 = 1.23 % > 1.0 %) and the DL sweep stopped at 75K on 4 ``relay2`` DLC RX timeouts 1.00 s apart (``09:04..09:07``) alongside ``relay2`` ``RA RX: scheduler delayed 10`` (max 634 ms) and ``Network Beacon TX: LBT busy 8`` on channel 1680 (adjacent to FT on 1681).

- **2-relay ``mode_1`` follow-up fixes and verification (2026-12-11, ``20261211_222451``)**:
  Three follow-up fixes were applied on top of ``SA-05j`` and verified with ``west twister`` (3108/3108 passed, 0 warnings) and on 2-relay band 2 ``mode_1`` hardware:
  (1) added the matching ``slot / 8`` clock-drift tolerance to ``dect_phy_mac_cluster_beacon_sa_time_clear()`` (matching ``dect_phy_mac_sa_map_busy_foreign()``) so ``relay2`` ``parent_place 8`` (ending 1 slot before ``frame 0``) is no longer skipped every 1.000 s under small clock drift;
  (2) increased ``CLIENT_SA_BURST_SEC_LEAD_MS`` from 10 to 15 ms and passed ``client_harq_radio_available()`` into ``client_sa_burst_time_get()``;
  (3) made ``channel_window_reserve()`` in ``dect_phy_mac_channel.c`` avoid parent SA places and RA windows during ``PT_FT`` channel-reselection surveys (fixing 217 ``Adapter radio admission failed: -16`` hits and DL packet loss whenever an LMS-busy beacon skip started a reselection survey).
  In ``sa_perf_2r_mode1`` (``20261211_222451``), **all-pairs pings passed 12/12 (0.0 % loss)** and the **entire DL sweep passed from 25K through 150K**: 25K **26.0 kbit/s** (0.00 %), 50K **51.0 kbit/s** (0.00 %), 75K **76.0 kbit/s** (0.00 %), 100K **102.0 kbit/s** (0.00 %, 400/400 packets across 25K–100K), and **150K 137.0 kbit/s** (0.42 %, 1/237 lost), with **0** ``leaf`` errors/warnings, **0** relay drops, **0** heap allocation failures, and **0** MIC/replay errors.
  A single ``relay2`` ``PT data TX: ERR_OP_START_TIME_LATE`` during 25K UL (1/42 = 2.38 % > 1.0 %) still stopped the UL sweep early (an earlier run ``20261211_220305`` passed 25K, 50K, and 100K UL cleanly up to 131 kbit/s); this same rare (~0.1–0.3 %) ``ERR_OP_START_TIME_LATE`` occurs identically in ``sec none`` and ``mode_1`` (11x on both ``sa_perf_star_none`` and ``sa_perf_star_mode1``) and is tracked in ``SA-05l``.

13-hour 2-relay plain RA Mode 1 soak (2026-12-13)
-------------------------------------------------

Setup: 4 nRF9151 DKs with RA-only images (no scheduled access; ``COM42`` FT, ``COM5`` relay1, ``COM8`` relay2, ``COM47`` leaf; ``COM26`` parked), band 2, ``--sec mode_1 --profiles throughput --soak-topologies 2 --soak-hours 13.0 --soak-longrun 45 --rates 50K,100K --dl-rates 25K,50K,100K --rate 75K --dl-rate 75K --chunk 60 --duration 15 --ping-count 3``, run using ``nrf/drivers/dect/dect_phy_mac_sample/tools/ra_2relay_soak_13h.py`` (result directory ``20261213_183346``) after the Mode 1 cooperative-yield and RACH refill security-lead fix (see ``PERF-09`` in `DESIGN_mac.rst <DESIGN_mac.rst>`_).

.. list-table:: 13-hour 2-relay plain RA Mode 1 soak summary (14 rounds, 70/70 verdicts PASS)
   :header-rows: 1
   :widths: 30 70

   * - Metric
     - Result
   * - Verdicts
     - **70 / 70 PASS** (14 rounds x bringup, ping, uplink sweep, downlink sweep, 45 min long run)
   * - Sweep UL (50K, 100K, 14 runs each)
     - 50K: **51.3 kbit/s** (1120/1120, 0.00 % loss); 100K: **101.4 kbit/s** (2226/2226, 0.00 % loss)
   * - Sweep DL (25K, 50K, 100K, 14 runs each)
     - 25K: **25.1 kbit/s** (573/573); 50K: **51.7 kbit/s** (1119/1119); 100K: **107.6 kbit/s** (2226/2226), all **0.00 %** loss
   * - Long run UL 75K (224 x 60 s chunks)
     - **76.0 kbit/s**, **106,009 / 106,009** datagrams, **0 lost (0.00 %)**, **0 reordered**
   * - Long run DL 75K (224 x 60 s chunks)
     - **76.5 kbit/s**, **103,222 / 103,222** datagrams, **0 lost (0.00 %)**, **0 reordered**
   * - All-pairs pings (12 pairs)
     - **3,750 / 3,750** answered (**0.0 %** loss; leaf->relay2 67.7 ms, leaf->FT 1850.9 ms, FT->leaf 1977.5 ms)
   * - Relay forwarding & memory
     - ``relay1`` 223,611 SDUs, ``relay2`` 224,277 SDUs; **0** relay drops, **0** flow holds, **0** boots, **0** heap allocation failures, idle heap unchanged from start to finish on all 4 devices
   * - Scheduler, radio & security health
     - **0 ``DECT_SCHEDULER_DELAYED_ERROR``** across all 4 devices; **0** errors on ``leaf`` across 573,418 HARQ ops; **0** radio overlaps, **0** HARQ discards, **0** missed beacons, **0** MIC failures, **0** replay drops

Residual observation: ``relay2`` logged 165 PT ``ERR_OP_START_TIME_LATE`` completions out of 528,656 HARQ ops (0.031 %, ~12/h) aligned on its 2.000 s fixed-channel Network Beacon TX grid (compared to 2 on ``relay1`` and 0 on ``leaf``); all were recovered by HARQ with 0 % UDP loss and 0 reordering.

SA burst throughput and multi-relay qualification (2026-12-17)
--------------------------------------------------------------

Setup: nRF9151 DKs on modem firmware with the fix for DECT-1417 (``COM42`` FT, ``COM5`` relay1, ``COM8`` relay2, ``COM47`` leaf, ``COM26`` leaf2), band 2, ``--harq off --profile throughput``, measured after the LMS/SA runtime clearance fix, persistent Mode 1 TX HPC, SA burst ``waiting_parent_beacon`` fix, SA map foreign-reservation radio-margin guard, and ``QUAL-02`` Mesh cluster retry fix.

Build configurations (from :file:`nrf/samples/dect/dect_shell`, all using ``-b nrf9151dk/nrf9151/ns`` and ``overlay-phy-mac-ssr.conf``):

.. code-block:: console

   # FT without Ethernet or MAC capture (for single-hop max-throughput ceiling, 32 KB MAC heap):
   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_ft_noeth -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-mdm-compat.conf;zperf.conf;overlay-phy-mac-scheduled-access.conf;overlay-phy-mac-sa-perf.conf" \
     -Ddect_shell_CONFIG_DECT_DEFAULT_DEV_TYPE_FT=y \
     -Ddect_shell_CONFIG_NET_BUF_RX_COUNT=36 \
     -Ddect_shell_CONFIG_NET_SOCKETS_SERVICE_STACK_SIZE=3072

   # FT Ethernet sink + MAC capture UART + multi-leaf zperf (28 KB MAC heap, 4 zperf sessions):
   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_ft_sink_capt -- \
     -DSHIELD=seeed_w5500 \
     -Ddect_shell_SNIPPET=nrf91-dect-mac-capture-uart \
     -DEXTRA_CONF_FILE="eth_common.conf;eth_w5500.conf;eth_w5500_seeed.conf;cvg_cdd_common.conf;cvg_cdd_ft_eth_sink.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-sink.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-mdm-compat.conf;zperf.conf;zperf-ft-ram-trim.conf;overlay-phy-mac-scheduled-access.conf;overlay-phy-mac-sa-perf.conf" \
     -DEXTRA_DTC_OVERLAY_FILE=w5500-seeed-static-mac.overlay \
     -Ddect_shell_CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_BUFFER_SIZE=2048 \
     -Ddect_shell_CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE_QUEUE_LEN=16

   # Relay 1 & Relay 2 (PT-FT):
   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_relay -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-harq-pipeline-pt.conf;overlay-phy-mac-relay.conf;overlay-phy-mac-scheduled-access.conf;overlay-phy-mac-sa-perf.conf"

   # Leaf 1 & Leaf 2 (PT with zperf):
   west build -p -b nrf9151dk/nrf9151/ns -d build_sa_leaf -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf;overlay-phy-mac-harq-pipeline.conf;overlay-phy-mac-harq-pipeline-pt.conf;zperf.conf;zperf-pt-ram-trim.conf;overlay-phy-mac-scheduled-access.conf;overlay-phy-mac-sa-perf.conf"

.. list-table:: SA burst throughput summary (band 2, 15 s sweeps and sustained long runs)
   :header-rows: 1
   :widths: 28 14 28 30

   * - Topology & security
     - FT build
     - Uplink (PASS / ceiling)
     - Downlink & notes
   * - 0-relay, 1 leaf, ``sec none``
     - ``build_sa_ft_noeth``
     - **1050 kbit/s** PASS at 1100K (**0.00 %** loss, 6110/6110 datagrams across 800K–1200K)
     - 0 FT errors, 0 out of order
   * - 0-relay, 1 leaf, ``mode_1``
     - ``build_sa_ft_noeth``
     - **747 kbit/s** PASS at 800K (0.69 % loss); ~760 kbit/s ceiling at 900K
     - Software AES-128 RX + 32 KB FT MAC heap limit above 800K
   * - 0-relay, 1 leaf, ``mode_1``
     - ``build_sa_ft_sink_capt``
     - **590 kbit/s** PASS at 600K (**0.00 %** loss); ~620 kbit/s ceiling at 800K
     - MAC capture UART + 28 KB FT MAC heap (``zperf-ft-ram-trim.conf``) limits FT RX drain above 600K
   * - 1-relay, 1 leaf, ``mode_1``
     - ``build_sa_ft_sink_capt``
     - **392 kbit/s** PASS at 400K (**0.00 %** loss); **395 kbit/s** ceiling at 450K–700K (**0.00 %** loss)
     - 0 FT/leaf errors, 0 relay drops across 12,362 forwarded SDUs
   * - 2-relay, 1 leaf, ``mode_1``
     - ``build_sa_ft_sink_capt``
     - **205 kbit/s** PASS at 200K (**0.00 %** loss, 556/556 datagrams)
     - DL **101 kbit/s** PASS at 100K (**0.00 %** loss, 281/281 datagrams)
   * - 2-relay, 2 leaves simultaneous, ``mode_1``
     - ``build_sa_ft_sink_capt``
     - **102 + 96 kbit/s** PASS at 100K x 2 (**0.00 %** loss); 5 min long run 75K x 2: **76 + 74 kbit/s** (0.07 % loss)
     - DL **50 + 52 kbit/s** PASS at 50K x 2 (**0.00 %** loss); 5 min long run 40K x 2: **40 + 41 kbit/s** (**0.00 %** loss), 24/24 pings

Test and tool references
************************

- ``dect mac status`` and ``dect mac stats`` counters are described in
  `DESIGN_mac.rst <DESIGN_mac.rst>`_ (PERF-01, PERF-09, PERF-10).
- The shell options of the settings are in ``dect sett -h``.
