Experimental application-core DECT PHY MAC
#########################################

``CONFIG_DECT_PHY_MAC_SAMPLE`` selects a networking driver with an independent
application-core MAC, DLC, per-peer HARQ, automatic Mesh and PHY runtime.
It implements ``struct dect_nr_hal_api`` for DECT L2, separately from
``CONFIG_DECT_MDM`` and ``CONFIG_DECT_PHY_RAW``.
Neither DECT shell sample supplies implementation files or headers.
The original PHY shell is unchanged and remains a separate application.

The ``sample`` suffix means experimental, not production qualified.
Successful native tests and firmware linking do not establish RF interoperability,
regulatory approval or four-device timing on hardware.

See `Specification versions and local copies <doc/README.rst>`_ for the official
Release 2 editions, the implementation's mixed historical baseline, the IPv6/CDD
profile references, and the remaining IPv6 Annex A format gap. The implementation,
profile, hardware-qualification and inherited-code cleanup TODOs are tracked in
`DESIGN_mac.rst <DESIGN_mac.rst>`_.

Architecture
************

See `DESIGN_mac.rst <DESIGN_mac.rst>`_ for the design and remaining work.
See `TESTING_throughput.rst <TESTING_throughput.rst>`_ for the iperf3 and zperf throughput
test steps, the test bed and the measured results.

IPv6 Ethernet tethering
=======================
``samples/dect/dect_tether_ipv6`` can run with ``CONFIG_DECT_PHY_MAC_SAMPLE`` as
a mesh leaf gateway (CVG/CDD, SSR, optional HARQ) while using the same
IPv6 tether library on ``eth0``. See
``samples/dect/dect_tether_ipv6/doc/description.rst`` (application-core MAC section).

* ``dect_phy_mac_sample.c`` owns networking lifecycle, connection intent,
  binary packet delivery, L2 association notifications and network events.
* ``dect_phy_mac_sample_settings.c`` owns the L2 ``struct dect_settings``.
* ``mac`` owns protocol procedures, peer state, routing, DLC, HARQ and Mesh
  recovery. Association transitions enqueue L2 notifications; management
  acceptance alone does not create an association.
* ``common`` and ``phy`` own modem event processing, scheduling, scanning,
  timing, codec support and namespaced logging.
* ``shell`` adds optional ``dect mac`` diagnostics under the networking
  shell's existing root. It does not register another settings interface.
  Command replies and status use the shell output API, not the deferred log queue.
  MAC status helpers accept an output callback and do not depend on the shell.
  Asynchronous MAC activity continues to use the logging subsystem.
  All ``dect mac`` commands are available during managed connections. Existing
  radio arbitration, role checks and security restrictions still apply; raw
  PDU injection remains prohibited in Mode 1. Manual association, beacon and
  Mesh controls do not clear connection intent: automatic management can recover
  after a manual stop or release. Use ``dect disconnect`` to keep the network idle.
* ``drivers/dect/common`` remains the shared radio resource controller.

``CONFIG_DECT_PHY_MAC_SAMPLE_RUNTIME`` also supports independent runtime-only
link tests, without a networking device. It is not the application architecture
selection.

Settings
********

The driver's versioned configuration is stored at
``dect_phy_mac_sample_l2/config_v3``. Existing ``config_v1`` and ``config_v2``
settings are migrated on first boot after this update and marked ``custom`` to
preserve their existing values without implying that they match a preset.
Mesh feasibility information uses
``dect_phy_mac_sample/mac_mesh_feasible``. Neither subtree overwrites the
original PHY shell or modem-MAC settings.

Use ``dect sett`` for configuration. A scoped write merges all selected scopes,
validates the resulting configuration, persists one L2 record, then updates
the runtime and informs L2. A rejected write leaves the configuration unchanged
and returns a failure bitmap. Writes are rejected while managed Mesh or accepted
radio operations are active. An idle activated radio is deactivated and
reactivated when the band or performance profile changes. Other MAC/security-only
updates do not reactivate the modem.

Supported settings:

* Network ID, long RD ID, bands 1, 2, 4, 9 and 22, FT/PT/PT-FT capabilities.
  EU band 1 uses only odd channels. The selected band must also be supported
  by the modem.
* ``mesh.enabled`` defaults to on for compatibility. ``dect sett --mesh off``
  suppresses Route Info IEs and Mesh route selection and is supported only for
  a star network, in which every PT associates directly with the sink FT.
  An application-core PT under a modem-MAC FT also needs it; see
  `Modem-MAC FT parent`_.
  Relays, sink migration and CDD refresh on Route Info IE changes need Mesh.
  Manual Mesh starts are disabled. Change the setting only after connection
  management is stopped.
* ``network_join.target_ft_long_rd_id``: zero allows any eligible parent;
  nonzero strictly constrains discovery and recovery.
* Automatic radio activation default and parent beacon-loss threshold.
* ``association.min_sensitivity_dbm``: -128 through 0 dBm, default -100.
  Automatic parent selection requires beacon RSSI-2 to be at least this value
  plus the beacon's advertised ``MIN_QUALITY`` (TS 103 636-4 V2.2.1, clause 5.1.4).
  Unmeasured RSSI is not eligible. The comparison retains half-dBm precision.
  This applies to Mesh and star-network discovery, not forced manual association.
  Weak beacons remain visible to scans, and a dip below this threshold does not
  release an already-associated parent.
* ``dlc.sdu_lifetime`` and ``dlc.discard_timer_release_assoc_count``: the PT
  releases an association whose parent has not responded to any uplink
  transmission for ``sdu_lifetime`` times the count, then searches for a
  parent again. The boot defaults are 5 s and 4, so 20 s
  (``CONFIG_DECT_PHY_MAC_SAMPLE_DLC_SDU_LIFETIME`` and
  ``CONFIG_DECT_PHY_MAC_SAMPLE_DLC_DISCARD_RELEASE_ASSOC_COUNT``).
  Count 0 or lifetime infinity never releases. This MAC has no per-SDU discard
  timer, so the lifetime only sets the release window; see
  `Parent loss and recovery`_.
* Cluster beacon periods: 500, 1000, 1500, 2000 and 4000 ms.
* Maximum associated children: 1 through 16, configured while idle. The limit
  counts both PT and PT-FT children. At capacity, new children receive an
  Association Response rejecting them for insufficient HW capacity; existing
  children can re-associate without losing queued data. Released slots can
  accept new children.
* RSSI suitability, free/busy thresholds and dwell time, in multiples of
  10 ms. Regulatory channel-selection limits still apply.
* Maximum TX power using supported power steps from -40 through 19 dBm,
  and maximum MCS 0 through 4. Packet generation uses these limits; final
  PHY submission additionally clamps power to the channel's modem power class.
* Cluster beacon TX power and cluster max TX power, using the same power steps.
  Both are capped by the maximum TX power when used. The FT advertises the
  cluster max TX power in its cluster beacons when it is at least -12 dBm, the
  lowest value that the beacon can carry (TS 103 636-4 V2.2.1, Table 6.2.1-3b).
  Below that value, the beacon TX power is capped by the cluster limit too,
  because its PHY power field supplies the limit when the cluster field is absent.
  The FT caps its unicast TX at this value. A PT caps its TX to the parent at the
  advertised value or, without it, at the TX power of the parent's beacon
  (clause 5.1.6).
* ``dect sett --profile custom|power|balanced|throughput`` selects public
  app-core presets. ``balanced`` is the default: low-latency radio mode, MCS 4,
  a 2000 ms cluster beacon, and 50% RACH allocation (represented by a 4-frame
  repetition interval). ``power`` is the only profile that uses the
  standby-capable low-latency radio mode, with MCS 2, a 4000 ms beacon and 25%
  RACH allocation (8-frame repetition).   ``throughput`` uses low-latency radio
  mode, MCS 4, a 500 ms beacon, RACH every frame, validity over the full cluster
  period, and the longest RA slice that fits one frame from the default start
  subslot (modem FILL 100% airtime target; not ref gap scheduling).
  A manual TX, cluster-period or RACH change marks the profile ``custom``,
  which uses low-latency mode. Migrated ``custom`` configurations also use that
  mode. In standby, the modem's scheduled operation startup latency, read from
  the modem latency info for the active radio mode, does not leave an FT time
  to answer a random access request within a normal-timing response window.
  A ``power`` FT therefore announces the delayed response window (see
  `Random-access response timing`_).
  ``dect_mdm`` PTs aren't supported with a ``power`` FT.
  For app-core MAC, RACH fill percentage maps to a frame
  repetition interval; this is an approximation, not modem FILL policy.
  ``dect_mdm`` supports only ``balanced`` and rejects other profile values.
  Profile changes take effect after radio reactivation.
* App-core RACH start, resource length, maximum packet length, contention
  window and repetition/fill settings are configurable using ``dect sett``.
  ``dect_mdm`` accepts only its supported RACH parameters and fixed resource
  layout; unsupported values are rejected.

The defaults follow the ``dect_mdm`` driver for TX power 19 dBm, MCS 4, band 1,
RSSI scan time 200 ms per channel, cluster beacon TX power 10 dBm, cluster
max TX power 13 dBm and the balanced RACH response-window/CW settings. Settings
stored by an earlier build keep their values;
run ``dect sett --reset`` to take the new defaults into use. The reset restores
all settings, including device type, identities, network join target and Mesh,
so set them again.
``DESIGN_mac.rst`` lists the remaining differences from ``dect_mdm``.

Other settings are deliberately restricted rather than silently advertised:
power saving must be disabled, security Mode 1 requires HARQ and
``CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO`` (see the Mode 1 TODOs in
``DESIGN_mac.rst``), network beacons must be disabled, DLC lifetime must be infinite and
discard-triggered association release must be disabled.
Allocated child capacity is 16, and inactivity/load-triggered reselection must
be disabled.
Changing one of these unsupported values returns an error and failure scope.

An FT puts the Beacon Nonce in an Access Token IE of every plain-text beacon
(``CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN``, on by default), a PT copies it into its
Association Request, and the FT rejects a request without a nonce of a beacon that it sent
within ``CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_NONCE_AGE_MS``. With Mode 1 the HPC of the ciphered
beacon is the nonce. Turn the option off to accept a modem-MAC PT that sends no nonce.
``DESIGN_mac.rst`` describes what this protects against.

The application CPU already uses Zephyr's tickless idle and Cortex-M WFI when
no thread is runnable. These profiles do not enable system/device power
management or suspend the UART. The driver still services state every 100 ms.
Event-driven servicing and complete FT/PT duty cycling remain separate work.

Connection management
*********************

Connect activates the PHY if needed and starts ``mac_mesh_start_auto``:
FT provides root service, PT acquires a parent, and PT-FT coordinates parent
acquisition and child service. The network-created/joined notification follows
actual cluster/association state, not request acceptance.
With Mesh disabled, only a star network is supported: no Route Info is
advertised or used for parent selection, and every PT must associate directly
with the sink FT.

Disconnect cancels discovery/recovery and stops Mesh-owned parent/cluster
roles. An owned FT cluster keeps beacon service available while it sends
Association Release to associated children, then stops the cluster; if a child
does not respond, its association is removed locally after a bounded
30-second grace period. Radio operations drain asynchronously. Deactivation
returns ``-EBUSY`` until they have drained; repeat it after checking status.
Repeated connect/disconnect requests are safe.

The driver owns recovery after unexpected parent loss. Eligible child service
can continue while upstream connectivity is unavailable. Persistent connection
management does not initiate a second discovery procedure. A relay may pause its
cluster for parent discovery, including after repeated scan failures; child service
is interrupted during the pause. The discovery deadline is 30 seconds, but draining
accepted operations and restoring the cluster may take longer.
``CONFIG_DECT_PHY_MAC_SAMPLE_CONNECT_TIMEOUT_SECONDS`` bounds initial acquisition
(300 seconds by default, zero disables it); the deadline is cleared after the
first connection. Initial terminal errors require another explicit connect.

A node keeps its stored sink after losing its parent and reassociates only with
a neighbor that advertises a feasible route to the same sink. When no such
neighbor is seen for ``CONFIG_DECT_PHY_MAC_SAMPLE_MESH_SINK_HOLD_TIME`` (60 seconds
by default), the node clears the stored sink, releases its children and selects
the best advertised sink. A relay that still serves children also waits until
it has completed one bounded recovery discovery after the hold started, so it
does not release a subtree while it can still find a route to the same sink.
Released children apply the same hold time, so a tree of depth N migrates in
at least N times the hold time. ``dect mac status`` shows
the remaining hold time. After reassociation, the IPv6 addresses and the CDD
follow the new sink. This hold-down is project-specific; the DECT NR+
specifications do not define one. With a join target configured there is no hold-down
and no sink bound on the choice: the node follows the route of the target parent.
After losing that parent, automatic band discovery prioritizes its Network Beacon on
the configured common channel for 60 seconds, including during a cluster pause. It then
continues searching other channels for the same target; it does not select another parent.
A PT selects the parent with the lowest own route cost (ETSI TS 103 636-4 V2.2.1, clause 5.1.4):
the route cost that the parent advertises plus the cost of the link to it. The link costs 1
when the RSSI-2 of its Cluster Beacon is at least ``CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_GOOD_MARGIN``
dB (default 20) over the minimum quality level, and one more for each started
``CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_COST_STEP`` dB (default 6) below that, so a parent with a poor
link gives way to the next best route. With the step 0 the cost is the hop count. The highest
RSSI-2 selects among equal costs. The PT advertises its own route cost.

The DECT interface stays dormant until the first parent or child association.
A root FT with Long RD ID ``N`` already shows ``fe80::N:0:N`` and its ULA once
its cluster runs, while ``net iface`` still reports the interface dormant.
After a ``dect sett -t`` change without associations, the link-local address
follows the new ID immediately.

Manual ``dect mac`` role/traffic commands are rejected while connection
management owns Mesh. ``dect mac status`` is always available.
A feasibility binding of another network or Long RD ID is cleared at the Mesh
start with a warning. After disconnecting, ``dect mac mesh reset`` clears a
retained binding of the current network and identity before deliberately
rebuilding the topology.

Busy cluster channel
********************

The FT skips a cluster beacon when its Last Minute Scan finds the channel busy.
The first skip starts a background survey of the next 32 harmonized channels in
band order. After four consecutive skips, the FT announces the best channel with
Next Channel in its beacons and moves the cluster at the end of the first
announcing beacon, or unannounced after three beacon periods. If no channel is
usable, the cluster stays and surveys again at the next busy beacon.
``dect mac status`` reports skipped beacons and channel changes.

A child follows the Next Cluster Channel of every parent beacon. If it misses the
announcement and reaches the parent beacon-loss threshold, it searches the
following supported channels in band order before
releasing the parent. By default, ``CONFIG_DECT_PHY_MAC_SAMPLE_PT_PARENT_SEARCH_MAX_CHANNELS``
searches up to 27 channels, which covers every alternative channel outside band
32. Band 1 search uses only odd channels. A nonzero value limits the search, and
zero releases without a search. The search delays release of a parent that is
really gone. A PT keeps a full-period probe to cover a changed beacon phase;
the overlapping next occurrence is skipped, so search normally takes two
beacon periods per channel (about 4 s at the default period). See
``DESIGN_mac.rst`` for the full policy and open items.

Parent loss and recovery
************************

A PT counts every parent beacon RX window that has passed since the last parent
beacon, including windows that the scheduler skipped. The beacon-loss threshold
(``dect sett --max_beacon_rx_fails``, default
``CONFIG_DECT_PHY_MAC_SAMPLE_PT_MAX_BEACON_RX_FAILURES`` = 10) is therefore
reached after that many beacon periods, about 20 s at the default 2000 ms
period. Recovery is triggered when the next RX window completes, followed by
the parent search above; 20 s is not a bound on the total reassociation time.

The PT stores the parent's Short RD ID at association. A Short RD ID is linked to
its Long RD ID (TS 103 636-4 V2.2.1, clause 4.2.3.3). As a recovery policy, the
driver treats a parent beacon with the same Long RD ID and another Short RD ID
as a stale association, for example after a parent restart. It releases the
association locally and associates again.

With security disabled, an FT answers a Keep Alive from a PT that is not
associated with it by an Association Release with cause *not associated*
(Table 6.4.2.6-1), at most once per second across all unknown PTs.
The PT then associates again.
This is driver behavior; the specification defines the cause but no procedure
for sending it. Data with the DATA MAC PDU header carries no Long RD ID and is
dropped without an answer. Such a PT recovers by the Short RD ID check, beacon
loss or the missing responses below.

A PT also releases the association when the parent does not respond to its
uplink transmissions. Any HARQ response, an ACK or a NACK, shows that the
parent hears the PT and keeps the association. A transmission that gets no
response after its HARQ retransmissions, or a Keep Alive that gets none,
starts a failure window. A response ends the window. When the window lasts
``dlc.sdu_lifetime`` times ``dlc.discard_timer_release_assoc_count`` (20 s by
default), the PT releases the association locally and searches for a parent
again, as the ``dect_mdm`` driver does when the DLC discard timer expires
repeatedly. The release does not need new traffic: a timer evaluates it.
HARQ retransmissions are spaced
``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_INTERVAL_MS`` (default 50 ms) apart
after a missing response, so a short fade does not use all
retransmissions. A NACK retransmits at once.

An idle PT keeps the association alive as in clause 5.8.7: when the
KeepAlivePeriod (UL_PERIOD, default 10 s from
``CONFIG_DECT_PHY_MAC_SAMPLE_PT_UL_PERIOD``) passes without a response, it sends
a Keep Alive in the next random access occasion. If that gets no response, it
sends another every ``CONFIG_DECT_PHY_MAC_SAMPLE_PT_KEEP_ALIVE_RETRY_MS`` (1 s)
until the failure window ends the association. UL_PERIOD is negotiated with the Association Control IE
(``CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_CONTROL_IE``, on by default; disable it
if a modem MAC peer rejects the association). The FT releases a child that it has not heard
for the longer of ``cluster.neighbor_inactivity_disconnect_timer_ms``
(``CONFIG_DECT_PHY_MAC_SAMPLE_FT_NEIGHBOR_INACTIVITY_TIMER_MS``, 30 minutes) and the
UL_PERIOD of the child plus the DLC release window, with the long inactivity cause;
see ``R2-15`` in ``DESIGN_mac.rst``.

Public manual control
*********************

After activation, applications can use ``NET_REQUEST_DECT_ASSOCIATION``,
``NET_REQUEST_DECT_ASSOCIATION_RELEASE``, ``NET_REQUEST_DECT_CLUSTER_START``
and ``NET_REQUEST_DECT_CLUSTER_STOP`` without starting connection management.
Association uses an already discovered neighbor from the configured network.
Only one parent is supported through this adapter. Cluster start accepts an
allowed explicit carrier or ``DECT_CLUSTER_CHANNEL_ANY`` for automatic selection.
Packet sockets and IPv6 use these manually established links as well.

Manual role requests return ``-EBUSY`` while managed Mesh owns the connection.
Conversely, managed connect returns ``-EBUSY`` while manual MAC activity remains.
Stop manual clusters and release manual associations before deactivation or
switching to managed connection. Managed disconnect does not take ownership of
manual roles.

Cluster and association results are asynchronous. Cluster startup failure
produces a failed cluster-created result rather than reporting request acceptance
as success. Association notifications preserve the peer's rejection cause/timer,
local versus neighbor-initiated release and the actual release cause. Missing
association responses report ``DECT_ASSOCIATION_NO_RESPONSE`` with no additional
manual retry prohibition; managed Mesh retains its own retry/backoff policy.
Submission failures report association-request failure. Wire release causes with
no equivalent in the public enumeration map to ``DECT_RELEASE_CAUSE_OTHER_ERROR``.

``NET_REQUEST_DECT_NEIGHBOR_LIST`` returns the deduplicated union of cached
beacon neighbors and active parent/child associations, including during managed
operation. Public status remains available independently of connection ownership.
``NET_REQUEST_DECT_SCAN`` and ``NET_REQUEST_DECT_RSSI_SCAN`` support idle/manual
scanning and report results followed by completion. Connected background scans
remain restricted by radio ownership.

``NET_REQUEST_DECT_NEIGHBOR_INFO`` and ``NET_REQUEST_DECT_CLUSTER_INFO`` provide
deliberately partial diagnostics. Both event structures contain a
``valid_fields`` bitmap; applications must check it before using optional
measurements or counters. The shell prints missing values as ``unavailable``,
not zero. The modem-MAC driver marks its supported fields valid too.

Neighbor information includes identity, association/FT state, the known channel,
last-seen age and available last valid RX power/RSSI/SNR. RX MCS, beacon/data
averages, paging and traffic counters, and data inactivity time are not yet
reported by this adapter. Cluster information includes child/PT-FT counts,
Association request/failure counts and the available channel RSSI result.
RACH reception/error counters remain unavailable. Error responses carry no valid
fields. Native builds with four-byte enums need at least 228 bytes of
``CONFIG_NET_MGMT_EVENT_INFO_DEFAULT_DATA_SIZE`` for cluster-info events.

Live cluster reconfiguration and dedicated Network Beacon procedures remain
unsupported and return ``-ENOTSUP``.

Internal channel surveys and manual RSSI scans print each result line separately
so serial logging preserves alignment.

Packet path
***********

Modem-MAC FT parent
===================

An application-core PT associates with a modem-MAC ``dect_mdm`` FT using its
normal PT image. That FT advertises no Mesh support and decodes only the DLC IE
types without a routing header (ETSI TS 103 636-5 V2.2.1, Table 5.3.1-1, values
``0001`` and ``0011``). The PT takes the parent's Mesh support from the RD
Capability IE in the Association Response (ETSI TS 103 636-4 V2.2.1, clause
6.4.3.5). Toward a parent without Mesh support, it sends the data that it
originates without a routing header, including CDD requests, and forwards no data
from its own children. It accepts data from the parent with or without a routing
header. DLC service type 1, segmentation and HARQ are unchanged. SSR stays
inactive, because ``dect_mdm`` sends no Source Routing IE.

The device's own RD Capability IE always indicates Mesh support, independently
of the runtime Mesh setting. An application-core FT already serves ``dect_mdm``
PTs: it sends without a routing header to a child that advertises no Mesh support
(see `Normal routed packet path`_).

Disable the runtime Mesh setting on the application-core PT, not on the
modem-MAC FT: ``dect_mdm`` does not support that setting. With Mesh enabled,
a PT accepts only parents that advertise a Route Info IE, which ``dect_mdm`` does
not send. Both devices need the same host L2 CVG/CDD profile.

Build the application-core PT image:

.. code-block:: console

   cd "$(west topdir)/nrf/samples/dect/dect_shell"
   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_pt_ssr -- \
     -DEXTRA_CONF_FILE="cvg_cdd_common.conf;cvg_cdd_pt.conf;overlay-phy-mac-sample.conf;overlay-phy-mac-pt.conf;overlay-phy-mac-ssr.conf"

Build the modem-MAC FT application with matching host CVG/CDD. Explicitly
enable both CDD roles; the common fragment alone does not enable the server on
a non-border-router build:

.. code-block:: console

   cd "$(west topdir)/nrf/samples/dect/dect_shell"
   west build -p -b nrf9151dk/nrf9151/ns -d build_mdm_cvg -- \
     -DEXTRA_CONF_FILE=cvg_cdd_common.conf \
     -DCONFIG_NET_L2_DECT_CDD_CLIENT=y \
     -DCONFIG_NET_L2_DECT_CDD_SERVER=y \
     -DCONFIG_SAMPLE_DESH_AUTO_CONNECT=n \
     -DDEBUG_THREAD_INFO=Off -Ddect_shell_DEBUG_THREAD_INFO=Off

Each image is under its build directory at ``dect_shell/zephyr/tfm_merged.hex``.
The application-core device requires PHY modem firmware; the modem-MAC device
requires modem-MAC firmware. Flashing these applications does not replace modem
firmware.

Configure the modem-MAC FT while disconnected; saved settings survive flashing:

.. code-block:: console

   dect sett --dev_type FT -n 305419896 -t 1 -b 2 --nw_join_target 0
   dect sett --sec_mode none
   dect connect

Configure the application-core PT:

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --dev_type PT -n 305419896 -t 2 -b 2 --nw_join_target 1 --mesh off
   dect sett --sec_mode none
   dect connect
   dect status

Security stays cleartext until Mode 1 is selected on both devices with matching
keys; see `Mode 1 security (HARQ)`_.

Qualification must cover first cleartext and then Mode 1: fresh CDD after every
association, no CDD fallback, bidirectional link-local and ULA IPv6 at
64/500/1232-byte ping payloads, disconnect/reconnect, FT reboot and prolonged
parent loss followed by rejoin. The 1232-byte payload fills the 1280-byte IPv6
MTU. Mismatched keys or security modes must not admit normal traffic. Record
modem firmware versions and both devices' logs.

The native integration test ``test_pt_sends_unrouted_data_to_parent_without_mesh``
associates a PT with Mesh disabled to a parent whose Association Response
advertises no Mesh support. It checks uplink data without a routing header and,
in CVG configurations, the CDD request and response without routing headers.
The FT unit tests check that relayed data is not sent to such a parent. These
tests are not on-air interoperability proof. The shared host CVG/CDD profile
remains experimental, with the existing CDD timeout fallback and Release-2 gaps
documented in ``DESIGN_mac.rst``.

Normal routed packet path
=========================

The driver copies the complete ``net_pkt`` byte sequence into the routed DLC
queue; it never uses string lengths. L2 retains packet ownership.
The temporary packet copy uses the heap rather than an MTU-sized stack array.
It has headroom for the routing header, so routing does not copy the packet again.
Locally originated backend traffic to a usable parent without Mesh support skips
route-header construction and its headroom allocation. The driver selects this
path under its state lock and retains the parent-route eligibility check.
It still copies the packet payload; this is not a zero-copy data path.
Parent DLC TX prepares one following fragment while the single HARQ process
waits for feedback. The fragment remains unsecured and unscheduled until the
previous transaction retires and the process becomes available. Already queued
transactions and retransmissions retain priority; DLC data carries pending
feedback before sending otherwise unnecessary Keep Alives. Completion wakes
the DLC backlog immediately, with watchdog/deadline fallbacks rather than
5 ms completion polling. Resource admission failures still use short retries.
RACH selection remains just before admission, using current advertised resources
and backoff; this does not enable multiple outstanding HARQ PDUs.
Two-process client scheduling and FT downlink preparation are available for
paired hardware trials with ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE=y`` on
both ends. The default remains single-process. Check the negotiated TX and RX
counts in ``dect mac status`` after a fresh association. The throughput
measurements are in `TESTING_throughput.rst <TESTING_throughput.rst>`_. The DLC of
a PT or PT-FT packs the next SDU, or its first segment, into the space that is left in
an uplink PDU (``CONFIG_DECT_PHY_MAC_SAMPLE_PT_DLC_PACKING``, on by default). A send of
the network stack waits up to 200 ms for room in the MAC queues before it fails.
A PT-FT relay reports a full uplink queue to its child PT with the Radio Device Status IE (memory full,
``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL``, on by default), and the PT holds new PDUs for the
duration of the IE. The status of the relay in ``dect mac status`` counts the SDUs that it dropped after
the acknowledgment of a child.
The downlink hold of a relay (``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_DL_HOLD_MS``, off by default)
delays the polls and the HARQ feedback to the parent while the queues to the children are full.
It lowered the downlink rate by about 25% on the test bed and only moved the loss to the FT.
A PT-FT relay that runs no zperf or iperf3 can use :file:`overlay-phy-mac-relay.conf` of
:file:`dect_shell`, which enlarges the MAC heap and the DLC queues; use a cluster beacon
period of 1000 ms on the FT and on the relay. The :file:`dect_shell`
:file:`overlay-phy-mac-harq-pipeline.conf` also enlarges the DLC TX queue, sets
``DLC_RX_CONTEXTS`` to 6, ``HEAP_SIZE`` to 32000, and ``HARQ_REPLY_POLL_COUNT``
to zero for mesh uplink trials on nRF91.
Runtime logging packages arguments directly without a stack formatting buffer.
The networking shell sends its command argument without another MTU-sized copy.
Decoded service-1 SDUs are reassembled, validated against the associated
peer identity/network, deduplicated and copied into an RX ``net_pkt``.
Associated TX data always uses the DLC service type 1 header; complete SDUs
carry segmentation indication *complete* and a new sequence number. The modem
MAC DLC locks each flow to the segmentation mode of its first PDU and drops
PDUs of the other mode, so service types 0 and 1 are never mixed on a flow.
Both roles advertise DLC service 1 only in their RD Capability IE. DLC ARQ services
2 and 3 are not implemented; HARQ does not provide those DLC procedures.
Modem-MAC interoperability with the corrected advertisement needs on-target testing.
Association requests and responses must contain exactly one valid RD Capability
IE, in either IE order. This also applies to operating-mode changes and rejected
responses. Missing, malformed or duplicate capability IEs cause the PDU to be
discarded with a diagnostic; the existing response timeout handles ignored responses.
Older application-core MAC firmware that omits the IE can no longer associate.
Release-1 peers with valid capability IEs remain accepted, matching the inspected
reference-MAC association paths. Peer-limit negotiation remains unfinished
(``R2-01`` in ``DESIGN_mac.rst``); presence checking is not full Release-2 compliance.
Association also requires peer support for DLC service 1: capability values 1,
3 and 4 qualify. An FT rejects a request without this support; a PT receiving
an accepted but incompatible response releases the association with the
incompatible-configuration cause. Failed Release submission is logged and
local association state is still cleared. These checks do not enable DLC ARQ.
Association Responses also respect the requesting peer's Max MCS. General
FT associated-data transmission is capped by the child's advertised Max MCS
before payload sizing. A lower child limit is rejected while HARQ is active or
PDU preparation is in progress; queued data is retained, and the change is
committed only after the response TX succeeds. PT-side enforcement of the
parent's Max MCS and HARQ negotiation remain tracked in R2-01.
Routed delivery preserves the original source identity.
This is peer/network validation, not cryptographic security.

RD-to-RD routing supports nonadjacent destinations. IPv6 and AF_PACKET
SOCK_DGRAM traffic use the same driver/MAC path. PT-FT parent lookup and parent
recovery with retained children are supported by the L2 integration.

Transit unicast SDUs stay in the driver's DLC/routing path. A relay forwards the
opaque CVG payload without delivering it to Zephyr L2 or IPv6. Only a matching
destination RD, the backend at the sink, or an applicable group delivery reaches
the upper stack. Legacy L2 link-local forwarding is disabled in this routed profile.

A child without Mesh support, such as a modem-MAC ``dect_mdm`` PT, sends every
SDU to its parent without a routing header. TS 103 874-3 V1.2.1 clause 5.2
extends link-local scope over the whole DECT-2020 network, so network L2 in the
parent relays such data in the name of the child. The relay is project-specific;
the standard does not define routing for a child without a routing layer.

- A PT-FT relays unicast data with the destination mapping below. The RD-to-RD
  or uplink routing header carries the Long RD ID of the child as the source.
- A sink relays link-local unicast data as downlink data (clause 6.1.2). Other
  unicast data from such a child reaches other RDs only through IPv6
  forwarding, such as with ``CONFIG_NET_ROUTING``.
- Link-local scope multicast data goes to the broadcast address (clause 6.2.2),
  but not back to the child, and the parent also delivers it locally.
  Multicast data with a larger scope is not relayed.

The parent numbers relayed RD-to-RD data with its own sequence counter. If such
a child moves to another parent within 30 seconds, a receiver can drop one of
its packets as a duplicate.

IPv6 destinations in the same sink /96, the configured ULA /64, and link-local
destinations map to their embedded Long RD ID. Other unicast destinations map
to the backend and travel through the parent toward the sink. IPv6 multicast
maps to mesh broadcast. A PT can therefore address any RD in the network, but
its radio next hop is still its associated parent, not an arbitrary unassociated RD.
The full IPv6 destination must also be assigned at the destination RD. An address
with the local RD ID but an unassigned IID is rejected before MAC transmission,
preventing IPv6 rerouting from recursively injecting it into local MAC RX.

Selective Source Routing
========================

Append ``overlay-phy-mac-ssr.conf`` to the normal PHY MAC configuration on every
device to enable ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR``. The option is off in
Kconfig, but the routed build instructions in this README and the DeSH README
append the overlay. A child without Mesh support, such as a ``dect_mdm``
PT, gets ordinary downlink without source route extensions. A parent without
Source Routing IEs, such as a ``dect_mdm`` FT, gets no source-routing registrations.

The sink advertises source-routing coverage and validity in its cluster beacons.
Associated descendants register upstream and refresh their registrations.
Backend downlink uses type 100 with explicit next-hop extensions when a registered
path is available; local sink traffic still uses type 101. Missing paths use
ordinary type-011 downlink. Missing next hops generate Route Errors and fall back
to cached/selective downlink. Registration state is bounded, expires, and is
invalidated on network/identity/link changes.

``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_ENTRIES`` bounds registrations (default 16);
``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_HOP_LIMIT`` sets coverage (default 4).
``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR_VALIDITY`` is the ETSI timer code
(default 7, five minutes), not seconds. Sink records expire after two intervals.
Explicit paths are shortened as needed to fit the DLC SDU bound without reducing
the IPv6 MTU. Remaining hops use ordinary downlink routing.
See the DeSH README's application-core MAC Internet sink trial for matching
Seeed W5500 and PT/relay builds.

CVG, CDD and IPv6 MTU
====================

The PHY MAC overlay enables the existing network L2 CVG/CDD implementation,
including RFC 6282 header compression and both CDD client and server roles.
The same image supports FT, PT and PT-FT settings. After parent association,
each RD requests the CDD from its parent. A relay answers from the CDC it
received from its own parent, and drops requests until it has one. When a relay
receives a new or changed CDC, it sends the CDC to all its children. Each FT
advertises the sink and Application Sequence Number (ASN) of its CDC in the
Route Info IE of its cluster beacons, and a child requests the CDD again when
its parent advertises a different sink or ASN (ETSI TS 103 636-5 V2.2.1,
Annex C.2). ASN 0 means that no CDC is advertised; the reference MAC always
sends 0. With ``CONFIG_NET_L2_DECT_CDD_SERVER_BROADCAST_INTERVAL`` set, the root
also broadcasts its profile throughout the mesh. The default
overlay provides the available IPv6 profile, including the link-local compression
context; the separate sink/PT fragments enable Ethernet, global addressing and DNS.

CVG framing and compression remain in network L2. MAC routing and DLC carry
opaque SDUs and segment/reassemble them without parsing CVG at intermediate
hops. The default interface MTU is 1280 bytes of IPv6 data. The driver accepts
``DECT_L2_SDU_MAX`` bytes, including the five-byte CVG Data EP header, so a
full-size uncompressed IPv6 packet occupies a 1285-byte upper-layer SDU. The
Internet sink trial sets MTU 1500 on every RD, admitting 1505 bytes plus routing
and optional extension headers into the 1536-byte DLC SDU. Compression
reduces transmitted bytes, not the advertised IPv6 MTU.

The ``dect rx`` packet-socket listener sees decoded IPv6 after CVG processing.
Its text display can show only a backtick for IPv6; a 1280-byte receive is expected
for a 1232-byte echo payload. Printing is bounded by the received length, including
at the full MTU. Short opaque SDUs such as ``leaf_to_root_001`` are delivered
only to packet sockets, not mistaken for a truncated IPv6 header.
The concurrent-traffic procedure below stops RX listeners to remove packet-copy
and print overhead from latency measurements.

``ping -l`` specifies echo payload bytes, excluding the 40-byte IPv6 and
eight-byte ICMPv6 headers. Use ``ping -d fe80::1:0:1 -c 2 -l 1232`` to test
the full 1280-byte IPv6 MTU. A 1280-byte echo payload exceeds that MTU.
After association, ``dect status`` reports ``HC enabled=1``, ``hc_ready=1``,
``cdd_fallback=0`` and the installed CDD contexts when exchange succeeds.
Legacy raw IPv6 reception remains enabled for migration; a peer without CDD
can trigger the existing timeout fallback. Build matching CVG/CDD images on
both endpoints for compressed traffic.

Build and four-device hardware trial
***********************************

The four-device checkpoint gate is separate from one-hop reference-MAC IOP.
Use the routed CVG/CDD profile on all four application-core MAC devices.
Build Mode 1 support once, then qualify cleartext and Mode 1 separately:

.. code-block:: console

   cd "$(west topdir)/nrf/samples/dect/dect_shell"
   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_mesh_security -- \
     -DEXTRA_CONF_FILE="overlay-phy-mac-sample.conf;overlay-phy-mac-ssr.conf" \
     -DDEBUG_THREAD_INFO=Off -Ddect_shell_DEBUG_THREAD_INFO=Off

Image: ``build_phy_mac_mesh_security/dect_shell/zephyr/tfm_merged.hex``.
Use compatible DECT PHY modem firmware; capture all four serial logs.
Flash the application to each selected probe:

.. code-block:: console

   cd "$(west topdir)/nrf/samples/dect/dect_shell"
   read -r -p "FT1 probe serial: " FT1_PROBE
   read -r -p "PT-FT2 probe serial: " RELAY2_PROBE
   read -r -p "PT-FT3 probe serial: " RELAY3_PROBE
   read -r -p "PT4 probe serial: " PT4_PROBE
   west flash -d build_phy_mac_mesh_security --dev-id "$FT1_PROBE"
   west flash -d build_phy_mac_mesh_security --dev-id "$RELAY2_PROBE"
   west flash -d build_phy_mac_mesh_security --dev-id "$RELAY3_PROBE"
   west flash -d build_phy_mac_mesh_security --dev-id "$PT4_PROBE"

**Cleartext setup:** the following resets saved settings, including trial keys.
This is a lab procedure; the resulting public default keys are not production
keys. Wait for disconnect to finish before deactivation and settings writes.
If deactivation reports busy, wait and retry:

.. code-block:: console

   dect deactivate

Configure the strict-parent chain ``FT1 -> PT-FT2 -> PT-FT3 -> PT4``.
Complete each device's startup before starting its child.

Device 1 terminal (FT root):

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --reset
   dect mac mesh reset
   dect sett --dev_type FT -n 305419896 -t 1 -b 2 --max_mcs 4 --nw_join_target 0 --mesh on
   dect sett --sec_mode none
   dect connect
   dect status
   dect mac status
   net iface
   dect rx start

Device 2 terminal (first relay):

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --reset
   dect mac mesh reset
   dect sett --dev_type PT-FT -n 305419896 -t 2 -b 2 --max_mcs 4 --nw_join_target 1 --mesh on
   dect sett --sec_mode none
   dect connect
   dect status
   dect mac status
   net iface
   dect rx start

Device 3 terminal (second relay):

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --reset
   dect mac mesh reset
   dect sett --dev_type PT-FT -n 305419896 -t 3 -b 2 --max_mcs 4 --nw_join_target 2 --mesh on
   dect sett --sec_mode none
   dect connect
   dect status
   dect mac status
   net iface
   dect rx start

Device 4 terminal (PT leaf):

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --reset
   dect mac mesh reset
   dect sett --dev_type PT -n 305419896 -t 4 -b 2 --max_mcs 4 --nw_join_target 3 --mesh on
   dect sett --sec_mode none
   dect connect
   dect status
   dect mac status
   net iface
   dect rx start

Before traffic, confirm parents 1, 2, 3; route costs 0, 1, 2, 3;
root/sink ID 1; children 2, 3, 4 on the corresponding upstream devices; and
running clusters on devices 1, 2 and 3. CDD must complete on devices 2, 3 and 4
without fallback. A connected leaf alone does not prove that both relays forward.

**End-to-end traffic:** first confirm addresses in the interface output.
Following ETSI TS 103 874-3 V1.2.1 clause 5.4.2, the IPv6 IID is the sink
Long RD ID followed by the own Long RD ID, at every hop. The link address of a
PT therefore carries the sink of its route, not its parent. Every device in this
network uses ``fe80::1:0:N`` and ``fdde:ad00::1:0:N``, where ``N`` is its Long
RD ID, and all of them share the on-link prefix ``fdde:ad00::1:0:0/96``.
Addresses such as ``fe80::3:0:4`` (parent ``3``) are not assigned anywhere.
Run each ping separately, waiting for completion before starting the next.
The 20-second timeout is a diagnostic allowance, not a latency acceptance target.

Device 1 terminal:

.. code-block:: console

   dect tx -t 4 -d root_to_leaf_001
   ping -d fe80::1:0:4 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:4 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:4 -c 4 -l 500 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:4 -c 4 -l 1232 -i 2000 -t 20000

Device 4 terminal:

.. code-block:: console

   dect tx -t 1 -d leaf_to_root_001
   ping -d fe80::1:0:1 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:1 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:1 -c 4 -l 500 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:1 -c 4 -l 1232 -i 2000 -t 20000

Verify destination payloads, not just ``Send initiated``; repeat with numbered
payloads. Root source ID ``4294967294`` (backend) is expected, because a sink
omits its own address from the type-101 routing header.

Recommended quiet-bench gate: all 32 ping replies and both exact packet payloads,
without CDD fallback, decompression failures, allocation failures or stuck queues.
This qualifies three-hop forwarding and full-MTU segmentation, not peak throughput.

For relay-local delivery, run these separately from device 1:

.. code-block:: console

   ping -d fe80::1:0:2 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:2 -c 4 -l 1232 -i 2000 -t 20000
   ping -d fe80::1:0:3 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:3 -c 4 -l 1232 -i 2000 -t 20000

For the relay-reply flood regression, stop all other traffic and run these
separately, waiting for each command to finish.

Device 4 terminal:

.. code-block:: console

   ping -d fdde:ad00::1:0:2 -c 4 -l 1232 -i 2000 -t 20000

Device 3 terminal:

.. code-block:: console

   ping -d fdde:ad00::1:0:2 -c 4 -l 1232 -i 2000 -t 20000

Both must receive all four replies. Device 2 floods its reply to non-neighbor 4
towards both root 1 and relay 3. Root 1 discards the dead-end copy without an
error; the other copy reaches 4. The reply to directly associated 3 must only
go to 3. With ``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS=y``, discarded floods
are identified by source, destination and ingress.
In the nRF9151 Picolibc image, the old ``rejected: -114`` was ``-ENETUNREACH``,
not ``-EALREADY``. No additional duplicate-error suppression is needed.

The initial four-device cleartext capture achieved endpoint delivery, but showed
approximately 10--14 second single-direction RTTs and 20-second deadline failures
under bidirectional traffic. This remains an open performance qualification issue;
the local-address and shell fixes do not establish an RTT improvement.

``dect mac route_tx`` sends a test SDU below network L2. ``-t`` takes a Long RD ID,
``backend`` or ``broadcast``:

.. code-block:: console

   dect mac route_tx -t broadcast -d hello_all
   dect mac route_tx -t backend -d leaf_to_sink

Multicast needs the same ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_FIRST`` and
``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_COUNT`` range on every device. Then join a
group on the receivers and send to it:

.. code-block:: console

   dect mac route_mcast join 4096
   dect mac route_mcast list
   dect mac route_tx -t 4096 -d hello_group

**Recovery:** test relay 3 first, then relay 2. In each block, leave the node
disconnected long enough to confirm it stays stopped before reconnecting.
Do not reset Mesh state on the unaffected nodes.

Device 3 terminal:

.. code-block:: console

   dect disconnect
   dect status
   dect mac status
   dect connect
   dect status
   dect mac status

Device 2 terminal:

.. code-block:: console

   dect disconnect
   dect status
   dect mac status
   dect connect
   dect status
   dect mac status

An explicit relay disconnect releases its own children; do not require child
retention in that case. Unexpected upstream loss is different: surviving
relays should retain children during bounded parent recovery where possible.
After each case, require the full topology and CDD readiness before any ping;
unaffected nodes must not need a manual reconnect or a traffic-triggered repair.

Also power-cycle relay 3, relay 2 and finally root 1, one at a time. Include a
root outage of at least two minutes to exercise search exhaustion and cascading
recovery. Only the rebooted device needs a new connect request after boot:

.. code-block:: console

   dect connect
   dect status
   dect mac status
   net iface

After each recovery, verify full-MTU traffic again.

Device 1 terminal:

.. code-block:: console

   ping -d fdde:ad00::1:0:4 -c 4 -l 1232 -i 2000 -t 20000

Device 4 terminal:

.. code-block:: console

   ping -d fdde:ad00::1:0:1 -c 4 -l 1232 -i 2000 -t 20000

**Mode 1 gate:** after the cleartext run, stop and deactivate devices in order
4, 3, 2, 1, waiting for each operation to finish. The initial settings reset
made the public lab keys identical; do not reset settings again.

Device 4 terminal:

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --sec_mode mode_1

Device 3 terminal:

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --sec_mode mode_1

Device 2 terminal:

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --sec_mode mode_1

Device 1 terminal:

.. code-block:: console

   dect disconnect
   dect deactivate
   dect sett --sec_mode mode_1

Reconnect root first, waiting for each parent/cluster before proceeding.

Device 1 terminal:

.. code-block:: console

   dect connect
   dect status
   dect mac status

Device 2 terminal:

.. code-block:: console

   dect connect
   dect status
   dect mac status

Device 3 terminal:

.. code-block:: console

   dect connect
   dect status
   dect mac status

Device 4 terminal:

.. code-block:: console

   dect connect
   dect status
   dect mac status

Require Mode 1 at every hop and successful CDD before secured traffic.
Run each ping separately.

Device 1 terminal:

.. code-block:: console

   dect tx -t 4 -d secure_root_to_leaf_001
   ping -d fe80::1:0:4 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:4 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:4 -c 4 -l 500 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:4 -c 4 -l 1232 -i 2000 -t 20000

Device 4 terminal:

.. code-block:: console

   dect tx -t 1 -d secure_leaf_to_root_001
   ping -d fe80::1:0:1 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:1 -c 4 -l 64 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:1 -c 4 -l 500 -i 2000 -t 20000
   ping -d fdde:ad00::1:0:1 -c 4 -l 1232 -i 2000 -t 20000

The recovery cases also remain release gates in Mode 1. Normal traffic must
not cause increasing MIC failures or replay drops; authenticated HARQ duplicates
are reported separately.

**Concurrent soak:** after functional checks pass, start these on the two
endpoints together and retain all four logs. Record loss and RTT separately
from the quiet-bench gate; this is not a throughput benchmark.

Device 1 terminal:

.. code-block:: console

   ping -d fdde:ad00::1:0:4 -c 300 -l 1232 -i 2000 -t 20000

Device 4 terminal:

.. code-block:: console

   ping -d fdde:ad00::1:0:1 -c 300 -l 1232 -i 2000 -t 20000

After the soak, collect CDD state, MAC heap usage/allocation failures and
security counters, plus network-pool, system-heap and stack usage.

Device 1 terminal:

.. code-block:: console

   dect status
   dect mac status
   net mem
   kernel heap
   kernel thread stacks

Device 2 terminal:

.. code-block:: console

   dect status
   dect mac status
   net mem
   kernel heap
   kernel thread stacks

Device 3 terminal:

.. code-block:: console

   dect status
   dect mac status
   net mem
   kernel heap
   kernel thread stacks

Device 4 terminal:

.. code-block:: console

   dect status
   dect mac status
   net mem
   kernel heap
   kernel thread stacks

A successful link does not establish RAM/stack headroom. The reduced-memory
sample configurations leave approximately 32 KiB of linker slack, but the
fixed packet pools, MAC heap and thread stacks still need load measurements.
Native relay recovery coverage and a successful build do not replace this
four-radio qualification.

Mode 1 security (HARQ)
*********************

``CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO=y``, set by ``overlay-phy-mac-sample.conf``,
enables ocrypto AES-128 CTR/CMAC, the benchmark, and Mode 1 settings when HARQ
is enabled. Security remains off
until ``--sec_mode mode_1`` is configured. Mode 1 secures beacons, association,
Keep Alive, release, data and padding responses. FT data is encrypted in the
preparation worker; HARQ retransmits the identical ciphertext. The worker also
secures each PT's next HARQ response without data, which the PCC callback only
copies while it is still the next secured PDU to the PT; otherwise the callback
secures one itself. Changing the keys expands the AES key schedules and CMAC
subkeys once, and every PDU then uses the cached ones. Cleartext is
rejected while Mode 1 is active. Raw PDU injection is unavailable in Mode 1.

Security defaults to ``none`` even in crypto/HARQ builds until on-target security
qualification is complete. Both default keys match the public ``dect_mdm`` trial
key (``JustAdefault!!!!``, 16 bytes). These are not production keys.
Defaults apply on first boot and settings reset; existing persisted keys and mode
are retained. For a trial with default keys on both peers, only
``dect sett --sec_mode mode_1`` is needed; verify neither peer has persisted
different keys.

This first integration requires HARQ on both peers. Non-HARQ builds retain
cleartext and benchmark support but reject Mode 1 settings. Keys remain in
application RAM and persisted settings; this is not isolated-key storage.
Replay checks apply within the current security epoch. To match the reference,
authenticated resynchronization may replace the link HPC with a lower value.
Replay protection does not extend across those resets, association retirement,
discovery resets or reboot. PHY feedback is not authenticated by the MAC MIC.
The zero-payload Security Info marker for partially plaintext signaling is
not supported.

Build from the networking shell sample and flash the same image on both devices:

.. code-block:: console

   cd "$(west topdir)/nrf/samples/dect/dect_shell"
   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_security -- \
     -DEXTRA_CONF_FILE="overlay-phy-mac-sample.conf;overlay-phy-mac-ssr.conf"
   west flash -d build_phy_mac_security --dev-id <JLINK_SERIAL>

Manual image: ``build_phy_mac_security/dect_shell/zephyr/tfm_merged.hex``.

**Two-device trial:** disconnect/deactivate both devices as above. Configure
device 1 as FT, device 2 as PT with strict parent 1:

.. code-block:: console

   dect sett --dev_type FT -n 305419896 -t 1 -b 2 --nw_join_target 0 --mesh on
   dect sett --dev_type PT -n 305419896 -t 2 -b 2 --nw_join_target 1 --mesh on

Generate two different 128-bit trial keys on the host (``openssl rand -hex 16``
twice). On both devices, substitute the same integrity/cipher key pair:

.. code-block:: console

   dect sett --sec_mode mode_1 --sec_integ_key <INTEGRITY_32_HEX> --sec_cipher_key <CIPHER_32_HEX>

Do not share settings readback containing keys. Connect root first, then PT.
Check association and ``Mode: Mode 1`` under ``MAC security`` in ``dect mac status``. Start
``dect rx start`` on both; send on root, then PT:

.. code-block:: console

   dect tx -t 2 -d sec_root_001
   dect tx -t 1 -d sec_pt_001

Verify received payloads and repeat with numbered messages. MIC failures/replay
drops should not grow in normal operation; authenticated HARQ duplicates may.
After disconnect/deactivate, change only the PT integrity key: association must
fail. Repeat with only the cipher key changed, then with PT security ``none``.
Restore the matching keys/Mode 1 and verify recovery.

**Next qualification:** repeat the four-device chain above with Mode 1 and
matching keys everywhere; test relay disconnect/reconnect and power cycles.
Repeat the two-device trial with a compatible reference-MAC image, first as
FT, then as PT, using the same network, keys and HARQ configuration. Capture
both logs and security counters. Reference-peer interoperability and radio
deadline/stack headroom still require these on-target tests.

Crypto benchmark and tests
**************************

Run ``dect mac sec_bench`` on target. It reports minimum/average/maximum batch
cycles and nanoseconds per operation on 17, 50, 200 and 700-byte buffers for:

- ``CTR`` and ``CMAC``: ocrypto one-shot calls, which expand the key every call.
- ``Keyed CTR`` and ``Keyed CMAC``: the cached key schedules that the MAC uses.
- ``Keyed protect``: CMAC and CTR of a PDU with 10 bytes in the clear, as in a
  MAC PDU TX.
- ``PSA CTR`` and ``PSA CMAC``: only when built with
  ``overlay-phy-mac-psa-bench.conf``. The TF-M crypto service (CC310) with the
  key imported once. CTR takes four secure calls for the caller-given IV.
  TF-M copies the inputs and outputs of each call through its 512-byte buffer,
  so the 700-byte PSA rows report ``failed: -141`` (insufficient memory).

Each of 16 samples contains 64 operations after one warm-up
batch, avoiding individual operations rounding to zero on the 32768 Hz system
counter. These are amortized thread-context primitive timings, including call
overhead and any interrupts, not worst-case single-operation ISR timings.
The printed clock frequency indicates the counter resolution; batching does
not improve the underlying timer resolution.
Measure both idle and under radio load before choosing the final scheduling.
The benchmark uses public zero test keys/IVs only; never use these for live traffic.

The PSA overlay enables the PSA AES-CTR and
AES-CMAC support in the minimal TF-M profile, which still fits its 32 kB secure
partition. The MAC keeps using ocrypto. Use it only for the measurement:

.. code-block:: console

   west build -p -b nrf9151dk/nrf9151/ns -d build_phy_mac_psa_bench -- \
     -DEXTRA_CONF_FILE="overlay-phy-mac-sample.conf;overlay-phy-mac-psa-bench.conf"

The security suite runs the actual Cortex-M33 Oberon library under QEMU:

.. code-block:: console

   west twister -p mps2/an521/cpu0 \
     -T nrf/tests/drivers/dect/phy_mac_sample/security \
     -T nrf/tests/drivers/dect/phy_mac_sample/client \
     -T nrf/tests/drivers/dect/phy_mac_sample/ft \
     --outdir nrf/build-phy-mac-security

It checks NIST SP 800-38A CTR and SP 800-38B CMAC vectors and a synthetic
50-byte secured unicast PDU, independently calculated with OpenSSL.
The latter uses integrity key ``2b7e151628aed2a6abf7158809cf4f3c``, cipher key
``000102030405060708090a0b0c0d0e0f``, IV
``010203045566778811223344abc00000``, and plaintext before MIC
``220abc556677880102030450050211223344c24018`` followed by 24 zero octets.
OpenSSL ``mac -macopt cipher:AES-128-CBC -macopt hexkey:<integrity-key> CMAC``
produces ``b4fac5719285355fd47a57270555273c``. Its first five octets are appended;
``enc -aes-128-ctr -K <cipher-key> -iv <IV>`` encrypts from byte offset 18.
These are synthetic test values, not captured reference-peer ciphertext.
The ARM suites also exercise the live envelope implementation and actual
client/FT encoders, shared HPC transitions, tampering, replay, downgrade
rejection, secure sizing/segmentation, identical HARQ retry ciphertext and
old-epoch HARQ rejection after resynchronization or peer retirement.

``dect mac status`` places MAC security before cluster/association status.
It shows mode and separate MIC failure, replay, authenticated duplicate and RX
resynchronization counters. Mode 1 also shows each peer's shared Hyper Packet
Counter (HPC), next TX sequence, last accepted RX HPC/sequence, pending TX
resynchronization and received beacon HPC when available. Beacon-only contexts
are identified separately. Each peer is snapshotted under the security lock;
printing does not hold that lock. Keys are not included.
Each parent and child queue reports current SDUs/bytes against its configured
limit and the highest SDU/byte occupancy observed since queue initialization.

``dect mac status`` and ``dect mac mesh status`` are read-only and available
while connection management is active. Manual radio/TX commands remain blocked
until ``dect disconnect``; use ``dect tx`` for traffic on a managed connection.
The networking sample's PHY MAC overlay uses 1024-byte core and serial-shell
log buffers and disables runtime log filtering to limit RAM use. Log levels
are fixed at build time; burst logging can still overflow under sustained load.
Routine successful PDU dumps, routed queue notifications and data-TX scheduling
details require ``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS=y``. Explicit manual
RX still prints decoded PDUs. Association/lifecycle messages, malformed-packet
diagnostics, warnings and errors remain available without verbose logging.
Verbose builds may need larger log buffers and a separate memory budget.

Random-access response timing
=============================

The FT advertises a 16-subslot response window (field value 15), rather than
the reference MAC's 11 subslots. The extra 1.04 ms budgets secured control
processing and the RX stop. The window still starts three
subslots after the request ends. Request duration includes the zero-based PHY
length correction for both slots and subslots.
Responses target request end plus four subslots, as in the reference control
procedure, rather than the end of the advertised window. A peer can allocate
less RX time than the maximum window. Local processing and TX startup latency can
move the response later, so interoperability still requires on-target timing.

The FT's random access RX is semi-continuous, also without HARQ, and the modem
stops it after a received unicast PDC. The FT doesn't cancel the RX for a
response. It queues the response TX, with a future start time, directly from
the PDC handler. Then it queues an RX restart for the rest of the random
access window, starting after the response TX end and the modem's TX-to-RX
latency. The RX is deaf between the request and the restart.
A request late in the random access window leaves less room for the response,
because the modem MAC PT ends its response RX one subslot after the RA
resource. The FT fits the downlink data of a Keep Alive response to the slots
left, at most four. If not even one slot is left, the FT sends no response and
keeps the data queued for a later request.

At cluster start, the FT sets ``DECT delay`` in its RACH IE when a response
can't end within the normal window: three subslots after the request end plus
the configured response window. The FT budgets the RX stop latency and the
scheduled TX startup latency of the active radio mode, both from the modem
latency info, plus the minimum LBT, a 300 us submission guard and 2.6 ms for
PDC processing and response airtime. The 2.6 ms comes from nRF9151 FT
measurements with a secured association response at MCS 4. The FT then still
canceled the RX before the response, so the allowance must be measured again.
On nRF9151 with the 16-subslot window (3.96 ms), the budget is about 3.6 ms in
the low-latency radio mode and about 4.9 ms in the low-latency radio mode with
standby, so only the ``power`` profile uses the delayed window. A shorter
configured response window can need it also in the low-latency radio mode.
The radio mode changes only at activation while the MAC is idle, so the
cluster start sees the current latencies. Each response is still checked
against its deadline before submission.
With ``DECT delay``, the response window starts half a frame (5 ms) after the
start of the request (ETSI TS 103 636-4 V2.2.1, clause 6.4.3.4), and the FT
responds one subslot into the window. Its cluster reservation grows by the same
amount.
The FT uses this window toward all PTs, also toward PTs without the ``D_Delay``
capability (Table 6.4.3.5-1). This deviates from the informative NOTE of clause
6.4.3.4, which says the FT should then use the normal window. With standby
startup latency, the FT can't meet that window.
The app-core PT advertises ``D_Delay`` 0, because it doesn't receive a Broadcast
Indication IE as a random access response. Its response RX lasts two frames
and also covers the delayed window. Association of a ``dect_mdm`` PT with a
``power`` FT is not supported.
HARQ stays enabled in this mode, because security Mode 1 requires it.

An FT child-created notification follows successful response TX completion,
not confirmed reception of the association response by the PT. Submission,
deadline and TX failures do not create a child; failed reassociation responses
preserve existing children. Association responses have no explicit
receipt acknowledgment. With child inactivity expiry disabled, a child whose
response was missed can remain listed until release or another removal cause.
Do not interpret the FT child list alone as proof of successful association
at the peer.

An authenticated duplicate initial association request can trigger another
response from the direct control handler. It is not delivered again to the MAC
thread, and it does not reinstall the received security epoch. Each response
has a fresh TX counter carried in its Security Info IE; the reference decoder
uses that explicit counter. Replay protection for application data is unchanged.
Secured FT regressions cover retries after failed and successful response TX,
including preservation of queued child data and a single child-table entry.

With security disabled, a non-HARQ Keep Alive fetches prepared or retransmission
data before checking the DLC queue. Background HARQ preparation can already have
emptied that queue. The response still requests HARQ feedback for its downlink
data. Submission, deadline and TX completion failures restore the
pending data for another fetch instead of leaving the HARQ process busy.
HARQ transmissions must be identical, so the FT does not re-segment prepared data
for a late request. When that data doesn't fit the remaining response window,
the FT sends no response and keeps the data prepared for a later request, without
a warning.

The FT answers an association request or Keep Alive only when it is received on
its own random access RX. Another RX, such as the client RX of a PT-FT relay,
can also receive a PDC addressed to the FT. Such a PDC has no response window,
so the FT ignores it before claiming a release or dequeuing data, and the child
retries.

The response deadline is checked again at submission, after encoding, including TX
startup, LBT, the submission guard and the complete response duration. If it
cannot fit, the FT reports the missed deadline and does not transmit outside
the advertised window; the PT must retry. Each newer modem event re-anchors
the app's modem-time estimate to the received timestamp, allowing modem time
to correct an ahead app estimate. The anchor pair is protected by a spinlock.

On two secured devices, repeat association, short bidirectional traffic and PT
disconnect/reconnect at least ten times while capturing both logs. Check for
missed response deadlines and ``ERR_OP_START_TIME_LATE`` on FT RX restart,
and verify association/release notifications and continued FT operation.
These changes do not replace on-target timing validation under radio load.

Random-access RX scheduling
===========================

The FT schedules the random access RX occasions of all beacon intervals with
one repeating scheduler item. The item repeats every two frames within the
advertised validity, then moves to the first occasion of the next beacon
interval. Each submission uses the next handle in the RACH range, so an
occasion waiting for completion doesn't hold back the next one. A scheduler
pass submits the following occasions of the item in the same pass, within the
500 ms submission window and the per-pass operation limit, so the item stays
ahead of the 100 ms scheduler recheck. At the default
2000 ms beacon interval, this replaces 51 heap items of 344 bytes each and
frees about 17 KB of FT heap. Compare ``kernel heap`` on the FT after
``dect mac beacon_start`` with an earlier build.

HARQ downlink polling
=====================

The FT has one HARQ TX process per PT. Each FT HARQ response reports the PT's
remaining DLC TX queue as feedback format 1 buffer status. Bytes already in
the HARQ process are not counted. After a nonzero buffer status, the PT sends
a Keep Alive poll once its HARQ process is free, instead of waiting for the next
paging. Each FT fragment then takes two PT transmissions: one to fetch it and one
to acknowledge it. At most four consecutive polls without FT data are sent; FT data or
paging re-enables them. When paged with HARQ free and uplink data queued, the PT
sends that data instead of a bare Keep Alive; the FT answers any PT HARQ PDU.
This covers HARQ builds only; non-HARQ downlink still advances once per paging.

The FT usually queues a reply to uplink data, for example a ping reply, after it
has sent the HARQ response to that data, so that response reports buffer status 0.
The PT therefore sends up to ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT``
(default 2) ``Reply poll to`` Keep Alives after uplink data, each
``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_DELAY_MS`` (default 20) after the
previous HARQ exchange. The reply then arrives in tens of milliseconds instead of
at the next paging, which can be a full cluster beacon period away. FT data stops
the polls. Periodic uplink traffic sends up to that many extra Keep Alives after
each burst; set the count to 0 to disable the polls. To check, ping the FT from
the PT, for example ``ping -d <peer> -c 4``: the round trip time should be tens of
milliseconds, and ``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS`` shows the
``Reply poll to`` Keep Alives.

To check on two secured HARQ devices, ping with a reply larger than one fragment,
for example ``ping -d <peer> -c 4 -l 500``. With
``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS``, the PT shows
``Buffer status poll to`` Keep Alives between fragments. After the first paging,
later fragments should not wait for further paging rounds.

Error statistics
================

``CONFIG_DECT_PHY_MAC_SAMPLE_STATS`` (default ``y``) counts failures that
otherwise only show up as warnings, and limits how often a repeated warning is logged.
``dect mac stats`` prints the counters that are not zero, and ``dect mac stats reset``
clears them.
``dect mac status`` ends with one line of totals, and prints nothing when no error was
counted.

* Failed radio operations by operation and kind: late start, LBT busy, scheduler
  delayed and other. The operations are named, for example ``RA RX``,
  ``Network Beacon TX``, ``HARQ`` or ``Association``.
* Scheduler operations dispatched late, with the longest delay, and operations
  dropped because they overlap with another one.
* Frames that failed the CRC check, for the control and the data part. A data part
  that fails is attributed to the transmitter of the PHY header that came before it,
  by short RD ID, and a warning also gives the long RD ID of an associated PT.
* PDUs that the security layer held back with ``-EAGAIN``, with the reason. This is
  flow control and not an error. The TX counters must not run ahead of the oldest
  HARQ PDU in flight, so a burst of large PDUs waits until feedback or discard frees
  the pipeline. The caller retries every 5 ms and logs only one warning, with the
  reason.
* HARQ data discarded after the last retransmission.
* The radio time that the scheduler reserved, by operation class, as milliseconds and as
  a percentage of the time since boot or the reset (printed first). Run
  ``dect mac stats reset`` before a traffic test and read the stats during or right after
  it. The time of a TX includes its listen before talk period and its HARQ feedback
  window, so it is a reservation and not the time that the radio transmits.

Warnings about failed operations, CRC errors and scheduler overlaps are logged at
most once in two seconds for each operation and kind.
The next logged warning tells how many were left out, and the count of them is in the
statistics.
A failed HARQ operation of a PT names the parent by long RD ID.
Without the option, every warning is logged and no counters are kept.

The counters show what fails and how often, not why.
For example, many ``scheduler delayed`` failures of ``RA RX`` with a large delay
point to a stalled radio thread, and not to the modem.

Link adaptation
===============

``CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL`` (default ``y`` in HARQ builds) adapts the
TX power and MCS for each peer, open loop as in ``dect_phy_raw``. The TX power
targets ``CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_EXPECTED_RSSI_DBM`` (-60 dBm) at
the peer from the path loss of the received PDUs, so both sides must use the
same value. HARQ ACKs and NACKs step the MCS, and the SNR of the received PDUs
limits it. The L2 ``max_tx_pwr`` and ``max_mcs`` settings cap local TX, and the
cluster max TX power caps the TX power further. The defaults (19 dBm, MCS 4,
cluster max TX power 13 dBm) leave room for adaptation. Settings stored by an
earlier build can still hold -12 dBm and MCS 0, which leave no room. Reset them
on both devices, then set the device type and identities again:

.. code-block:: console

   dect sett --reset

A HARQ retransmission is sent with more power than the first transmission:
``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_POWER_BOOST_DB`` (default 3 dB) times the
number of the retransmission, rounded up to a PHY power step and capped at the L2 maximum
and the cluster max TX power. This applies to the PT's data and to the HARQ
responses of the FT. The boost does not change the adapted power of the link.
A boost of 0 disables it.

The RD Capability IE advertises the modem's maximum **RX** MCS
(TS 103 636-4 V2.2.1, Table 6.4.3.5-1), independently of the local TX setting.
Setting ``--max_mcs 1`` on the PT therefore limits PT-to-FT traffic, not
FT-to-PT traffic. To test the FT's local MCS limit, set it on the FT.

``dect mac status`` prints the TX power, path loss, MCS and SNR of each peer,
the time since the last received PDU and that PDU's RSSI in dBm,
under ``Link adaptation``. Changes are logged as ``Link to RD ID``. The SNR
limits for each MCS are starting values that need calibration on target. See
``DESIGN_mac.rst`` for the algorithm.

Tests
*****

Driver tests are independent suites under
``tests/drivers/dect/phy_mac_sample``. Original sample suites remain under
``tests/samples/dect`` and build only their original implementation.

.. code-block:: console

   west twister -p native_sim/native/64 \
     -T nrf/tests/drivers/dect/phy_mac_sample/client \
     -T nrf/tests/drivers/dect/phy_mac_sample/ft \
     -T nrf/tests/drivers/dect/phy_mac_sample/timing \
     -T nrf/tests/drivers/dect/phy_mac_sample/integration \
     -T nrf/tests/drivers/dect/phy_mac_sample/link \
     --jobs 3 --inline-logs --outdir nrf/build-phy-mac-sample-native
   west twister -p nrf9151dk/nrf9151/ns \
     -T nrf/tests/drivers/dect/phy_mac_sample/runtime \
     --jobs 3 --inline-logs --outdir nrf/build-phy-mac-sample-runtime

FT LMS regressions inject a busy RSSI symbol at every position in a radio frame.
They verify that beacon and RA resource symbols request the appropriate stop,
while symbols outside those resources do not. This checks symbol-mask mapping,
not the separate LMS timing or protection-validity requirements.

Integration scenarios build actual net management, connection management,
DECT L2, driver, Mesh, MAC, routing, DLC, scheduler and PHY control sources,
with HARQ enabled and disabled. Only modem calls and native simulated flash
replace hardware boundaries; settings use real NVS.
Scenarios drive net management, connection management and packet sockets.
Internal helpers reset channel-feasibility history and inspect radio-operation
draining between scenarios; they do not initiate connection or recovery.
Peer frames use independent wire fixtures rather than the production PDU codec.
The libmodem PHY mock captures complete transmitted PHY headers and MAC PDUs,
serializes event callbacks and injects peer frames into scheduled RX windows.
Mesh frame injection matches carrier, network scrambling, short-network and
receiver filters, and optionally an exact RX handle. Combined TX/RX operations
interpret the response RX start relative to the end of TX.
Assertions check association responses, network and radio identities, MCS,
power, transport block size, MAC MUX and routed DLC service headers, sequence
numbers, segment offsets, padding and every payload byte. Downlink cases cover
an unsegmented binary packet, the exact four-slot capacity boundary, one byte
beyond that boundary and first/middle/last segmentation. Uplink cases verify
socket delivery only after reassembly and duplicate suppression.
The PT regression uses nonzero modem latencies, repeatedly reads public status
while two full discovery scans complete on different channels, checks the
libmodem RX parameters, then verifies disconnect stops further radio work.
The FT regression compares the public status and cluster-created event channel
with the actual libmodem TX channel. Simulation does not prove that the shell,
entropy service, or modem IPC remains responsive on hardware.
The Mesh-enabled PT case also sends a binary packet through a packet socket to
its parent and checks the submitted PHY receiver, carrier, network, routed DLC
header and complete payload. Status unit tests verify output callbacks are used
without generating runtime log messages.
Routing memory regressions repeatedly queue two full-MTU SDUs with only enough
heap left for two queue copies and one staging buffer. They cover 1280- and
1500-byte IPv6 packets plus CVG overhead, ordinary routing and source routing,
verify every segmented byte after the staging buffer is freed, and check for
allocation failures and leaks. Oversized copy requests are rejected before the
payload is read; the FT suite also runs with Twister's ``--enable-asan``.
These checks do not replace simultaneous PT/FT ping testing on hardware.
The full-chain Mesh case covers automatic FT channel survey and root creation,
then PT-FT discovery, strict-parent selection, association and child service.
It checks complete beacon PHY/MAC fields, Cluster Beacon, RACH and Route Info
IEs, padding, beacon spacing and SFN advancement. Association requests and
responses are checked independently, including capabilities and combined
response RX timing and filters. Relay operating-mode updates are checked
against the actual transmitted beacon phase. Wrong-channel and wrong-network
frames are rejected, and an eligible-channel beacon from a different FT does
not trigger strict-target association.

Stopping scripted parent beacons exercises the parent search over all band 2
channels, missed-beacon release, UNJOINED notification, unreachable routing and
poisoned route advertisements while retaining the child. The case then checks the bounded cluster pause for full
discovery, reassociation, JOINED notification and restored cluster and route
with the child retained. Recorded network, association and cluster events are
checked at the corresponding transitions. Explicit disconnect must stop
automatic recovery and leave no further radio submissions.

The scripted parent replays a validated FT beacon periodically and responds
to relay association and operating-mode requests inside their scheduled RX
windows. It is not a second MAC stack. Legacy packet fixtures retain their
simpler RX injection helper; strict full-frame filtering is exercised by the
Mesh scenarios.
The manual HAL scenario checks automatic cluster channel selection and startup
failure, child association and socket TX without managed connect, neighbor-list
deduplication and local/peer release notifications in both roles. Scripted parent
rejection, silence and modem submission failure verify distinct public association
results. The parent keeps its beacon phase across those exchanges rather than
resetting its phase for each test stimulus.
The HARQ build uses peer polls with PHY feedback, acknowledges each downlink and
checks the buffer status reported with each fragment;
the non-HARQ build uses ordinary polls. IPv6 discovery, DAD and multicast listener
support remain enabled globally in the fixture. DECT L2 disables them on its
interface, keeping the expected wire sequence deterministic without disabling
these protocols on other interfaces, including Ethernet sink interfaces.
Other cases exercise boot-time auto-activation followed by the user-facing
FT/network/identity/band/join-target settings request, idle-radio band
reconfiguration, deactivation/configuration errors, automatic root service, L2 events,
strict-parent relay discovery, scoped settings readback and explicit stop.
Settings use NVS, but these cases do not simulate a reboot to verify persistence.
These are not a multi-device RF simulation or proof of hardware timing,
interoperability or callback behavior in real modem interrupt/IPC context.
