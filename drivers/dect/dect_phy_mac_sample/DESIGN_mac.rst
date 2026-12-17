Application-core DECT NR+ MAC design
===================================

Status: experimental implementation with remaining design proposals.
The *Current state* section distinguishes implemented features from planned extensions.

This document records the design and remaining work for the application-core
DECT NR+ MAC in ``drivers/dect/dect_phy_mac_sample``. It retains the development
history from the original PHY shell implementation and its driver extraction.
It covers the following topics:

- `Current state`_
- `Implementation inventory`_
- `Specification baseline and conformance gaps`_
- `Phase order`_
- `Target architecture`_
- `Interoperability with the modem MAC`_
- `MAC security`_
- `DLC segmentation`_
- `Random access contention`_
- `HARQ`_
- `Copy to the dect_phy_mac driver`_
- `Scheduled access`_
- `Simultaneous FT and PT operation`_
- `Busy-channel cluster migration`_
- `Common scheduler`_
- `Open questions`_

The reference implementation is the modem-hosted MAC in ``dect_sw`` (``mac/``).
It ran on the modem core with its own L2 crypto engine (``l2crypto``) and its own scheduler.
This implementation runs on the application core in Zephyr, so the design reuses the reference only for on-air formats and procedures, not for its code structure.
Spec references are to ETSI TS 103 636-4 (MAC) and TS 103 636-5 (DLC and convergence layer).
The recent routing/SSR work uses Part 4 V2.2.1 (2026-05) and Part 5 V2.2.1 (2026-01).
Earlier sections retain their V1.5.1/V2.1.1 references; this is not a claim that every
MAC/CVG/CDD procedure has been updated to Release 2. See
`Specification versions and local copies <doc/README.rst>`_ for the exact editions,
the separately versioned IPv6 profile, and the remaining Annex A profile gap.
Items marked *verify* must be checked against the spec version in use before implementation.

Current state
-------------

The single-link and experimental three-node PT-FT paths have been tested on nRF9151 DKs.
The implementation now includes:

- FT to PT data with the ``dect mac ul_tx`` command, once or periodically, using paging in the cluster beacon (Broadcast Indication IE), a Keep Alive IE from the PT to the FT's random access resource, and the data in the random access response window.
- Per-peer DLC TX queues (``dect_phy_mac_dlc.c``), with occasion packing for FT
  responses and single-fragment staging for parent RACH transactions.
- An FT association table (``dect_phy_mac_ft_assoc.c``) with paging counters and round robin.
- The PT receives every cluster beacon of the FT by default (``CONFIG_DESH_DECT_PHY_MAC_PT_BEACON_RX_INTERVAL``).
- Per-peer unicast HARQ, enabled by default, with one active process per peer,
  bounded retransmission, stale-attempt rejection, and duplicate suppression.
- DLC service type 1 for all associated data: complete SDUs use segmentation indication
  *complete*, and segmentation/reassembly covers SDUs up to 1536 bytes, including any routing
  header. Native tests cover the segmented path; segmented interoperability still requires
  on-target testing.
- Experimental dual-role radio ownership, protected parent tracking, and child release.
- Configurable 500, 1000, 1500, 2000, and 4000 ms cluster beacon periods.
- Bounded parent recovery that can pause local cluster service, rediscover an
  arbitrarily phased feasible parent, and resume the cluster without clearing children.
- Reference-compatible lower DLC routing and runtime opt-in automatic parent discovery,
  with persistent conservative sink/cost feasibility. CVG remains outside PHY MAC.
- One-hop interoperability with ``dect_mdm`` peers in the normal images. A PT sends its
  own data without DLC routing to a parent without Mesh support and relays no data to it.
  Reference-peer CVG and Mode 1 qualification remains on-target work.
- Optional Mode 1 AES-128 CTR/CMAC security with HARQ, shared per-link HPC,
  authenticated replay tracking and worker-prepared FT ciphertext.

The TX power, MCS, and expected RX RSSI level of the ``dect mac`` commands default to the common dect_shell settings (``dect sett``), and command options override them.

All ``dect mac`` commands are available during managed connections, using the
existing radio arbitration and lifecycle paths. Actual association and cluster
transitions continue to update L2 notifications. Manual controls do not clear
connection intent, so automatic management can recover after a manual stop or
release. Disconnect connection management to keep the network idle. Role checks
and protocol restrictions, including the Mode 1 raw-injection prohibition,
remain enforced.

The following limits still drive the next phases:

- SDUs above 1536 bytes are rejected; DLC ARQ service types 2 and 3 are not implemented.
- The host L2 CVG implements only CVG service type 1 (sequence numbering, TS 103 636-5
  V2.2.1, clause 6.2.2.3): the Data EP IE with a 12-bit sequence number and SI 00 (complete
  SDUs). Segmentation and reassembly (type 2), flow control and lifetime (type 3) and ARQ
  (type 4) are not implemented, and the receiver does not apply duplicate removal or in
  sequence delivery. A received Data EP IE with SI other than 00 is dropped.
- Delivery is best effort after bounded HARQ attempts; a missing segment can expire an SDU.
- Security defaults to cleartext. Mode 1 requires crypto and HARQ enabled;
  non-HARQ security remains deferred. Secured interoperability and radio timing
  still require on-target qualification.
- Direct FT response submission still runs in the modem event handler. It needs
  concrete radio ownership; moving the call into a generic dispatcher is separate work.
- TODO: provide a CVG endpoint solution for non-IP application data in network L2,
  outside the PHY MAC. Explicitly distinguish non-IP delivery from IPv6 rather than
  guessing the protocol from application payload bytes. Short opaque payloads such
  as ``leaf_to_root_001`` now reach packet sockets without entering IPv6 processing;
  that regression fix does not define a general non-IP endpoint. Keep Zephyr
  unchanged; define endpoint identification and demultiplexing at the CVG boundary.
  Cover short and long non-IP payloads with IPv6-like leading bytes, exact-once
  endpoint delivery, and valid IPv6 delivery in regression tests.
- TODO: qualify the implemented per-peer link adaptation with automatic TX power
  and MCS selection against the original dect_shell and reference modem MAC.
  Adaptive TX power must never exceed the configured maximum, including initial
  transmissions, HARQ retransmissions and fallback choices. Keep MCS within the
  configured and peer-supported limits. Cover changing link conditions, power-ceiling
  enforcement and HARQ interactions in regression and interoperability tests.

Implementation inventory
------------------------

The application-core MAC needs changes outside this driver: in the network L2, the L2
shell, the dect_shell sample, the tests and Zephyr. This section lists what is implemented
in each area and what remains. The later sections give the details.

Implemented
~~~~~~~~~~~

PHY MAC driver (``drivers/dect/dect_phy_mac_sample``):

- Runtime: an independently built driver behind the DECT HAL, with live L2 activation,
  scoped persistent settings, binary packet delivery, asynchronous association and cluster
  results, Mesh-aware connection management and the ``dect mac`` shell commands. Heap and
  scheduler memory are bounded (see `Scheduler memory use`_ and `MAC heap`_).
- Access and association: cluster beacons with paging, random access, association with
  RD Capability IE exchange and peer validation, and the FT association table
  (see TODO R2-01).
- Data: per-peer DLC TX queues, DLC service type 1 with segmentation and reassembly of
  SDUs up to 1536 bytes, and per-peer HARQ with one process, prepared FT responses and
  bounded reply polls (see `DLC segmentation`_ and `HARQ`_).
- Security: optional Mode 1 AES-128 CTR/CMAC with HARQ (see `MAC security`_).
- Link adaptation: per-peer TX power and MCS selection. The FT caps data MCS at the
  peer Max MCS (see `Link adaptation`_).
- Routing: the Release 2 DLC routing header and bitmap, backend and broadcast addressing,
  cached downlink routes, multicast membership, IPv6 destination mapping, and opt-in
  Selective Source Routing through the DLC extension service.
- Mesh: automatic parent discovery from Route Info, sink and cost feasibility, bounded
  parent recovery, PT-FT operation with protected parent tracking, and relay cluster
  placement between parent tracking windows (see `Simultaneous FT and PT operation`_).
- Channels: busy-channel cluster migration, queued channel updates, following parent
  channel changes and deployment band alignment (see `Busy-channel cluster migration`_).
- RD IDs: Long and Short RD ID conflict detection, the Short RD ID conflict reject and
  Short RD ID regeneration (see `RD ID conflicts`_).
- Documentation: this design, ``README.rst``, the specification baseline and retained
  copies in ``doc/``, and the architecture diagram in ``drivers/dect/doc/``.

CVG and CDD in the network L2 (``subsys/net/dect/l2``). The PHY MAC carries CVG SDUs as
opaque data, and the shared host CVG/CDD implementation serves both this driver and
``dect_mdm``:

- The CDD Request and Content PDU envelope follows ETSI TS 103 636-5 V2.2.1 Annex C.
- A relay answers CDD Requests from the CDC it received from its parent, and sends a new
  or changed CDC to its children (Annex C.2). A client requests the CDC again when its
  parent advertises a different sink or Application Sequence Number in the Route Info IE.
  A failed CDD Request transmission is retried, up to five attempts in total.
- With DLC routing, the root sends its periodic unsolicited CDD Response as one routing
  broadcast instead of one unicast per child. Relays do not send periodic responses.
- HC SDU reception releases the received fragments before uncompressing and allocates
  the work packet from the RX pool. A full-MTU SDU then holds one copy of RX buffers and
  does not consume the TX buffers needed for replies and forwarding.

Network L2 additions for the application-core MAC and Mesh:

- ``CONFIG_NET_L2_DECT`` and the L2 shell support ``CONFIG_DECT_PHY_MAC_SAMPLE``.
- ``struct dect_mesh_status`` (``include/net/dect/dect_mesh_status.h``) and
  ``struct dect_rd_id_conflict_status`` in ``struct dect_status_info``. A driver sets
  ``supported`` when it provides the snapshot.
- ``struct dect_settings_mesh`` with ``DECT_SETTINGS_WRITE_SCOPE_MESH``. ``dect_mdm``
  rejects writes in this scope.
- Routing-layer Long RD IDs ``DECT_NET_L2_LONG_RD_ID_BACKEND`` and
  ``DECT_NET_L2_LONG_RD_ID_BROADCAST``.
- Driver to L2 notifications for parent Route Info changes and cluster creation, and
  the CDD Application Sequence Number for the Route Info IE.
- Sink-based addressing: the interface ID is the sink Long RD ID followed by the own
  Long RD ID (ETSI TS 103 874-3 V1.2.1 clause 5.4.2), so the /96 prefix of a sink is the
  /64 prefix plus the sink Long RD ID. Own addresses are refreshed on cluster
  creation and identity changes. A PT-FT relay with this MAC uses its parent association,
  so it derives its addresses from the CDD profile like a PT.
- IPv6 destinations of unassigned local RDs are rejected. Opaque SDUs stay at packet
  sockets and do not enter IPv6 processing.
- MLD listener reports are disabled on the PHY MAC interface only.
- Sink Ethernet ND proxy for multi-hop descendants
  (``CONFIG_NET_L2_DECT_BR_IPV6_ETH_ND_PROXY_DESCENDANTS``): the sink learns the GUA of
  an RD below a PT-FT relay from its first uplink packet to a global destination outside
  the DECT prefix, and publishes it on Ethernet like a direct child. The table replaces
  its least recently seen entry when full, and removes entries after an idle timeout.
  A direct child association takes over a learned entry.

L2 shell (``subsys/net/lib/dect/l2_shell``):

- ``dect sett --mesh on|off`` and the ``PT-FT`` device type.
- ``dect status`` prints the Mesh and RD ID conflict status when the driver provides it.
- Scan verdict loops are bounded by element count, and received text is printed with its
  explicit length.

dect_shell sample (``samples/dect/dect_shell``):

- ``overlay-phy-mac-sample.conf`` is the base for every role, with CVG/CDD, header
  compression and Mode 1 support.
- ``overlay-phy-mac-sink.conf`` builds the FT Ethernet sink on top of the Seeed W5500 and
  CVG/CDD sink fragments that ``dect_mdm`` also uses.
- ``overlay-phy-mac-pt.conf`` builds a PT or PT-FT relay on top of the CVG/CDD PT
  fragments.
- ``overlay-phy-mac-ssr.conf`` enables Selective Source Routing on every node. The routed
  build instructions append it by default; the Kconfig option stays off.
- ``overlay-phy-mac-psa-bench.conf`` adds TF-M crypto rows to ``dect mac sec_bench``.
- The README documents the build, flash and traffic commands, the four-device
  FT1 -> PT-FT2 -> PT-FT3 -> PT4 trial and Internet access from multi-hop peers.

Tests:

- Native suites in ``tests/drivers/dect/phy_mac_sample``: client, ft, integration, link,
  runtime, security and timing.
- ``tests/drivers/dect/dect_mdm/integration`` covers the Annex C CDD framing and the
  shared L2 changes with the modem MAC.

Zephyr dependency:

- The sink forwards between Ethernet and DECT (``CONFIG_NET_L2_DECT_BR`` selects
  ``CONFIG_NET_ROUTING``). In a Mesh, traffic from an Internet host to a multi-hop
  descendant is routed, not sent to a neighbor. Zephyr ``ipv6_route_packet()`` then
  added a /128 route back to the off-link Internet host on Ethernet, with that host as
  its own next hop, and later traffic to the host was dropped. The Zephyr change
  ``net: ipv6: Add reverse route only for on-link source`` adds the route only for an
  on-link source, following RFC 4861 clause 5.2. ``west.yml`` points to a Zephyr branch
  with this change until it is available upstream.

Remaining work
~~~~~~~~~~~~~~

Conformance and qualification are tracked in `Release 2 implementation TODOs`_,
`IPv6 profile TODOs`_, `Checkpoint qualification and cleanup TODOs`_,
`Performance TODOs`_, `Default settings TODOs`_, the open items of `RD ID conflicts`_ and
`Open questions`_. The following items are not covered there:

- **Zephyr:** submit the reverse-route change upstream, and restore the NCS Zephyr revision
  in ``west.yml`` when NCS includes it.
- **Non-IP CVG endpoint:** see the CVG endpoint TODO in `Current state`_.
- **Link adaptation qualification:** see the link adaptation TODO in `Current state`_.
- **Full-size link-local ping:** in the four-device trial, ``ping -d fe80::1:0:1 -l 1452``
  from PT4 to the sink fails, while ``-l 1230`` works. Not investigated.
- **Multi-hop latency:** round trips from PT-FT3 and PT4 to the sink take 5 to 9 seconds
  with a 2000 ms beacon period. Measure it per hop as part of PERF-01 and PERF-03.
- **Stale sink route:** after the sink Long RD ID changes, the /96 route for the previous
  sink remains. Remove the route of the previous sink prefix.
- **Proxy Neighbor Advertisements:** the sink sends solicited proxy NAs with the Override
  flag set. RFC 4861 clause 7.2.8 requires solicited proxy NAs to have the Override flag
  set to zero.
- **DNS timing:** DNS lookups from multi-hop peers can time out with the sample timeout of
  13 seconds and backoff of 4 seconds. Define timeouts for the multi-hop latency.
- **Descendant ND proxy:** it publishes only descendants that have sent uplink traffic to a
  global destination, and it is not verified with other MAC drivers.
- **L2 CVG/CDD documentation:** ``doc/nrf/protocols/dect/l2_cvg_cdd.rst`` does not describe
  addressing from the CDD profile, routed operation, relay CDC caching, the Mesh status,
  the RD ID conflict status or the descendant ND proxy. Its *Experimental status* section
  still states that GUA and ULA prefixes are not applied to ``net_if`` addressing.

Specification baseline and conformance gaps
-------------------------------------------

The current published DECT NR+ core Release 2 editions are ETSI TS 103 636-1
through -4 **V2.2.1 (2026-05)** and TS 103 636-5 **V2.2.1 (2026-01)**.
The IPv6 access profile, TS 103 874-3, is independently versioned; its current
edition is **V1.2.1 (2026-01)**. The editions, official sources, and retained
historical copies are listed in `doc/README.rst <doc/README.rst>`_.

The driver has a mixed specification baseline; the latest documents are not a
claim that every feature has been updated or verified against them:

- Recent DLC routing, Cached Downlink Routing and SSR use TS 103 636-5 V2.2.1
  and TS 103 636-4 V2.2.1 for the relevant Source Routing MAC procedures.
  Earlier routing work used Part 5 V2.1.1.
- The MAC foundation retains V1.5.1 references, with some dual-role and
  association procedures checked against V2.1.1. Remaining MAC procedures have
  not received a complete V2.2.1 clause-by-clause review.
- The application-core driver reuses the shared host CVG/CDD implementation.
  CVG cites Part 5 clause 6.3, but its source does not pin an edition and it
  has not been comprehensively checked against the current Release 2 text.
- The CDD Request and Content PDU envelope now follow TS 103 636-5 V2.2.1 Annex C.
  The IPv6 profile payload uses the IPv6 Control and Address elements of TS 103 874-3
  V1.2.1 Annex A. Annex A's stated address-element lengths (9 and 18 octets) are
  inconsistent with its field table (2-octet header), and the table is used, so a
  prefix element is 10 octets. This reading still needs confirmation by an independent
  implementation. The Nordic sink Long RD ID is an optional CDC data item with EP
  ``0xA010``, the only proprietary part.
- RF band definitions cite TS 103 636-2 V1.3.1. The band-1 channel-selection
  helper cites draft EN 301 406-2 V3.0.1, although published V3.1.1 is
  available. This requires a requirements review before changing channel
  selection; the newer document's presence alone does not establish that the
  existing behavior is incorrect.

Known layer and profile gaps
~~~~~~~~~~~~~~~~~~~~~~~~~~~

1. **CDD IPv6 profile:** confirm the Annex A element encoding with an independent
   implementation (see the element-length/table inconsistency above). The Annex C
   CDD Request uses the one-octet complete-content value ``0x00``; the response Content
   PDU now carries the sink Long RD ID, application sequence, and data items. Tests cover
   malformed framing, but on-air interoperability remains required. Keep proprietary
   extensions explicit and do not infer profile conformance from a successful exchange
   between this implementation's own client and server. See `IPv6 profile TODOs`_
   for the remaining encoding confirmation and compression-context gaps.
2. **CVG profile and compatibility:** identify and document the intended Data
   EP and IPv6 profile baseline, then check framing, endpoint interpretation,
   length handling, and compressed/uncompressed IPv6 behavior against the
   current Part 5 and Part 3 texts. Keep this review at the L2 boundary; the
   PHY MAC should continue to treat the inner SDU as opaque.
3. **MAC foundation review:** audit the still-V1.5.1 procedures that are used
   by this driver against Part 4 V2.2.1. Track each applicable change as
   implemented, intentionally unsupported, or requiring a code/test change.
   Prioritize association, random access, HARQ, security, and DLC interaction;
   preserve existing behavior until a specific applicable difference is
   established.
4. **RF/channel citation review:** compare the band and channel-selection
   assumptions with current TS 103 636-2 and published EN 301 406-2 V3.1.1.
   Replace the draft citation only after confirming the applicable regulatory
   requirements and channel behavior.
5. **MAC Radio Device Status IE, Association bit:** TS 103 636-4 V2.2.1 clause 6.4.3.13
   (and clauses 5.3.4 and 5.8.7) requires a PT that receives the IE with the Association bit
   set to 1 to initiate the (re-)association procedure of clause 5.8.3 towards the FT that
   sent it. The PT of this driver ignores the bit, and the FT never sets it (it writes
   the reserved bit and the Association bit as 0). The IE is used only for Memory Full from
   a relay, see PERF-13. Known gap, not planned.

Release 2 implementation TODOs
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The following tasks use TS 103 636-4 V2.2.1 unless another document is named.
They distinguish confirmed implementation gaps from unresolved interpretations
and capability/profile-dependent work; this is not an exhaustive conformance
matrix. Recommended order is capability consistency and feedback, Association
Control and idle maintenance, LMS and random access, then the IPv6 profile work
below. Resolve SFN/channel interpretations before changing their wire behavior.
Complete Mode 1 before a secure-release claim and Network Beacon support before
a conformant Release 2 FT claim. An experimental checkpoint may retain documented
gaps; passing its functional tests does not establish conformance.

- **TODO R2-01 - Capabilities and peer negotiation:** enforce peer limits,
  including MCS and supported services (clause 6.4.3.5, Table 6.4.3.5-1).
  RD Capability IE decoding and presence checks are implemented. Requests and
  responses, including mode changes and rejections, carry a shared local
  capability profile. It advertises Release 2, the configured FT/PT/PT-FT role,
  the enabled security mode, DLC service 1, and the power class and RX gain that the
  modem reports for the configured band (Table 6.4.3.5-1 codes: power class I to VIII
  from 0, RX gain -10 dB to 6 dB in 2 dB steps; power class IV and 0 dB without band
  info). The same power class limits the link power control, as it already limits every
  transmission in ``dect_phy_ctrl_tx_power_limit()``. The sample does not yet use the
  power class or the RX gain of a peer. DLC ARQ types 2 and 3 remain
  unsupported. Association PDUs with missing, malformed or duplicate capability
  IEs are discarded before association dispatch, independently of IE ordering.
  Release-1 peers remain accepted; a Release-1 peer sends no Beacon Nonce, see the
  Beacon Nonce limitations below. Additional PHY blocks are validated but
  only the current numerology is decoded for use by this single-numerology MAC.
  DLC service compatibility is enforced: capability values 1, 3 and 4 include
  service 1; service-0-only and service-2-only peers cannot establish a new
  association. The FT sends a rejection without creating a child at response
  completion. The PT sends Association Release for an accepted but unusable
  configuration, as required by clause 5.8.5, including operating-mode updates.
  Association Response MCS is capped by the requesting peer's Max MCS, with
  packet length recalculated for that MCS for both ACK and NACK responses.
  The FT stores the peer Max MCS and caps associated-data TX before fragment
  sizing and PDU encoding. A lower limit is rejected while HARQ is active or
  PDU preparation is in progress. If idle, the FT reserves the update until the
  association response completes; failed responses roll back the reservation,
  and queued SDUs remain intact. PT-side enforcement of the parent's Max MCS,
  HARQ process/delay negotiation and the remaining capability profile audit
  are unfinished. Local Max MCS now comes from modem RX capability rather than
  the configured TX ceiling.
  Qualify the effect on modem-MAC interoperability rather than restoring the
  inaccurate all-services advertisement as a workaround. The capability initializer
  sets the Mesh bit in every role, as Annex A.2.2 requires for simultaneous FT/PT
  operation. Test capability consistency for each role and supported runtime
  configuration. Check HARQ advertisements against
  actual per-process TX/RX handling. Annex A.2.5 requires feedback formats 1, 2, 3
  and 6 for a single RX stream; the current ACK/NACK validation and buffer-status
  handling cover format 1, not the complete set. Add independent wire tests for
  the missing formats. Formats 5 and 4 are conditional on higher RX stream counts
  and eight HARQ processes, respectively. The release field of the RD Capability IE
  holds only the release number, so it does not tell editions V2.1.1 and V2.2.1 of
  Release 2 apart. It is 2 so that a Release 2 peer, which may also be a Release 2
  FT, applies the Beacon Nonce procedure; the open items in this list remain, and
  the field does not claim full conformance.
- **TODO R2-02 - Association Control IE:** encoding, decoding and the
  ULPeriod exchange are implemented (clause 6.4.3.18) and on by default with
  ``CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_CONTROL_IE``: the PT proposes its
  ULPeriod, the FT echoes it and the PT applies the returned value. Clauses 5.8.4
  and 5.8.5 require the IE in every Association Request and Association Response
  (TS 103 636-4 V2.2.1). The FT sends it in the response only when the request
  carried one. Still to do: test the default with modem-MAC peers, which may
  reject an unknown IE, apply CB_M and DLdataReception (a PT without cluster beacon
  reception), add an FT policy that limits ULPeriod, and test rejected configurations.
- **TODO R2-03 - LMS timing and validity:** replace the current two-frame lead
  with the required one-frame and/or half-frame sensing timing, or establish
  an applicable protection-state exception (clauses 5.1.3, 5.2.2 and 5.3.2).
  Gate beacon TX and RA announcements on valid, complete measurements for the
  correct carrier and resources, or valid protection. Handle failed,
  incomplete, saturated and stale results explicitly; logging a failed scan
  must not leave the transmission authorized. Test each failure and the
  protection expiry boundary. See also the LMS item in `Open questions`_.
- **TODO R2-04 - Random-access lifecycle:** the PT side of clauses 5.3.3 and 5.3.4 is
  implemented in ``dect_phy_mac_client.c`` with the state in ``dect_phy_mac_rach.h``.
  A missing response doubles CW_CURRENT up to CW_MAX and starts the timer
  dectRachResourceFailure (10 s, Table 7.3-1). An ACK, a NACK or an Association Response
  sets CW_CURRENT to CW_MIN and stops the timer, and so does a received Random Access
  Resource IE of the parent. When the timer expires, an associated PT releases the
  association with the long inactivity cause and the existing reacquisition starts, and a
  PT that is still associating ends the attempt. A HARQ transmission without feedback
  counts as a missing response. An Association Request, also for an operating mode
  update, that gets no response in the response window (the end of the response RX, one
  frame as clause 6.4.3.4 says for a MAC PDU response) is sent again at the next random
  access occurrence with a new backoff, up to
  ``CONFIG_DECT_PHY_MAC_SAMPLE_ASSOCIATION_REQUEST_ATTEMPTS`` (4). The clause sets no
  limit, because every beacon stops the timer, so the limit is a project policy. A late
  response is still accepted until the response deadline. Still to do:

  - The response window is the end of the PT response RX, which is later than the window
    of clause 6.4.3.4 and starts independently of the DECT_Delay bit. Derive it from the
    Random Access Resource IE.
  - The FT side is not covered: clause 5.3.2 asks the FT to answer every detected
    transmission, and the response timing is tested only against this implementation.
  - Data without HARQ feedback has no response, so CW_CURRENT stays at CW_MIN there.
    Association Requests are the only non-HARQ transaction with a response.
  - The expiry cuts the lost-parent channel search short (19 of 27 channels at a 500 ms
    period), because the search runs after the first missing feedback. Decide whether
    the search or the timer wins.
  - Test absent and delayed responses against a modem-MAC FT on target.

- **TODO R2-05 - Resolve RA SFN semantics:** clauses 6.4.3.3 and 6.4.3.4 define
  an actual SFN and its next occurrence, while this implementation and the
  reference modem MAC treat the field as an offset from the beacon. Resolve
  this discrepancy with the specification/modem owners before changing either
  side. Add independent FT/PT vectors for nonzero SFN, wraparound, repetition
  and expiry; agreement between two implementations is not sufficient proof.
- **TODO R2-06 - Complete channel-change timing:** verify the next-period
  channel semantics of clause 6.4.2.3, Table 6.4.2.3-1, across scheduler and
  modem-owned operations. Close the 500 ms beacon-period limitation, where
  the first new-channel beacon is two periods after the announcement.
  Coordinate tracking and uplink resource validity; currently uplink stays
  on the old channel until a new-channel beacon is received. Suppress TX if
  valid resources are not known. Cover Frame Offset and PT-FT radio conflicts
  in tests. The busy threshold, announcement-attempt count and bounded parent
  search are implementation policies, not prescribed Release 2 values.
- **TODO R2-07 - Complete Mode 1 when enabled:** the Access Token IE and the
  Beacon Nonce/Association Nonce exchange and validation (clauses 5.8.4, 5.8.5,
  5.9.1.1 and 6.4.3.19) are implemented. Apply the Data Nonce procedure
  if data without association is supported. Preserve counter uniqueness and
  monotonic progression across reboot with unchanged keys, as required by
  clause 5.9.1.1; the current RAM-only state and fresh random initialization
  do not provide that lifetime. Test restart, reassociation, nonce mismatch
  and exhaustion. Qualify supported Security Info forms and HARQ combinations;
  existing AES-CTR/CMAC support alone does not complete the procedure.
- **TODO R2-08 - Define the supported feature/profile set:** record required,
  optional and intentionally unsupported procedures before adding features.
  Scheduled access, group assignment and DLC ARQ are not universal Release 2
  requirements merely because their formats exist. Network Beacon support is
  required for the FT capability in this edition, as tracked in R2-12. Review
  joining beacon, reconfiguration, configuration-request and power-saving coverage
  against the selected role/profile. Keep CVG/CDD and TS 103 874-3 V1.2.1
  Annex A qualification separate from core MAC conformance, and resolve the
  layer/profile gaps above.
- **TODO R2-09 - Band qualification:** public settings now accept bands 1, 2,
  4, 9 and 22 and reject other bands. Native integration tests
  cover settings read/write, modem band-group selection and reconfiguration
  failures for this profile. Qualify configured channels, scans, migration
  and parent search on target after the RF/channel requirements review above.
  Preserve odd-channel-only operation in EU band 1; host tests alone do not
  establish RF compliance.
- **TODO R2-10 - Conformance evidence:** maintain a clause/capability matrix
  with implementation and test references. Add independent wire fixtures and
  negative tests for the tasks above, then qualify modem-MAC interoperability
  and on-target timing/RF behavior for the selected profile. Existing HARQ,
  service-1 segmentation, routing/SSR and link adaptation need qualification,
  not replacement merely because the baseline is Release 2.
- **TODO R2-11 - PT association maintenance:** the PT side of the KeepAlivePeriod
  timer of clause 5.8.7 (Table 7.3-1) is implemented in ``dect_phy_mac_client.c``
  and ``dect_phy_mac_liveness.c``: each HARQ response restarts the timer from
  UL_PERIOD (``CONFIG_DECT_PHY_MAC_SAMPLE_PT_UL_PERIOD``, or the value returned in
  the Association Control IE), and at expiry the PT sends a Keep Alive IE
  (clause 6.4.3.14), repeated every
  ``CONFIG_DECT_PHY_MAC_SAMPLE_PT_KEEP_ALIVE_RETRY_MS`` while no response arrives.
  Missing responses start a failure window of ``dlc.sdu_lifetime`` times
  ``dlc.discard_timer_release_assoc_count``, and the PT releases the association
  locally when it ends (the ``dect_mdm`` policy for DLC discard timer expiries).
  An Association Request at expiry for changed parameters is not needed, because
  the parameters change only in mode changes. The FT side is in R2-15. Still to
  do: tests with modem-MAC peers and on-target tuning.
  Also implement the Radio Device Status IE Association bit (clause 6.4.3.13):
  the PT starts (re-)association when it receives the bit set to 1, and the FT
  can set it for a PT that it no longer knows. Until then, in cleartext mode the
  FT answers a Keep Alive from a PT that is not associated with an Association
  Release with cause "not associated" (clause 5.8.6, Table 6.4.2.6-1). A PT that
  sends only data with the DATA MAC PDU header cannot be answered, because that
  header has no long RD ID; it recovers from a changed parent Short RD ID,
  beacon loss or HARQ failure. Test idle expiry without application traffic,
  response-driven timer restart and loss/reassociation independently of paging.
- **TODO R2-12 - Network Beacon transmission:** the FT sends the Network Beacon
  (clause 6.4.2.2, Annex A.2.1) when ``CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON`` is
  enabled. It is a recurring scheduler item on the cluster channel in the frame before
  the Cluster Beacon (slot 4, in ``dect_phy_mac_cluster_beacon.c``), so it shares the
  radio resource of the cluster. The Next Cluster Channel is the beacon channel, and
  the time to next is the distance to the Cluster Beacon. The period is
  ``CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_PERIOD_MS`` rounded up to a multiple of the
  Cluster Beacon period, and the Cluster Beacon and the Association Request fields
  advertise that value, or 50 ms when the feature is disabled. The payload is
  encoded at dispatch, with the Beacon Nonce, the Access Token (when enabled) and the
  Route Info IE (mesh). With the Network Beacon on the cluster channel, the item follows a
  channel migration and is skipped in the frame of a skipped Cluster Beacon; see
  `Network Beacon channel`_ for a fixed channel. The option sets the state at a cluster start. The L2
  requests ``NET_REQUEST_DECT_NW_BEACON_START`` and ``NET_REQUEST_DECT_NW_BEACON_STOP``
  change it for the running cluster, and ``nw_beacon_running`` of the status information
  shows it. A start request schedules the first Network Beacon in the frame before a
  future Cluster Beacon, so that the Network Beacons keep the cluster phase. The
  ``nw_beacon.beacon_period`` setting is the requested period, and is read at each start.
  Still to do:

  - Send the additional channels of Table 6.4.2.2-1; a start request with additional channels
    is rejected. The Network Beacon channel itself is supported, see `Network Beacon
    channel`_.
  - Include the frame of the Network Beacon in the LMS coverage (see R2-03).
  - Test against a reference peer on air, including discovery of the FT by its Network Beacon.

- **TODO R2-13 - Short RD ID regeneration in active roles:** clauses 5.1.2 and
  5.8.3 require an RD that detects its Short RD ID used by another RD to
  consider the value invalid and generate a new one (clause 4.2.3.3). The
  driver detects the conflict but changes the value only when no cluster
  beacon, parent association or child association uses it; see
  `RD ID conflicts`_. The clauses do not define when the new value takes
  effect. Define a change that the peers can follow, such as a cluster restart
  or re-association. Also decide on sending and handling the Short RD ID
  conflict release causes of Table 6.4.2.6-1. Test conflicts detected by a
  running FT, a PT-FT relay and an associated PT.
- **TODO R2-14 - Broadcast Indication random access response:** the app-core PT
  advertises ``D_Delay`` 0 (Table 6.4.3.5-1), because it handles a Broadcast
  Indication IE only as paging, not as a random access response (clause 5.3.4).
  A ``power`` FT still uses the delayed response window (clause 6.4.3.4,
  ``DECT delay`` 1) toward all PTs, contrary to the informative NOTE of that
  clause. Implement the PT reception, advertise ``D_Delay`` 1, and test
  response, ACK and NACK handling with a delayed window.
- **TODO R2-15 - FT neighbor inactivity release:** implemented in
  ``dect_phy_mac_ft_assoc.c``. The FT keeps a last-heard time for each child,
  restarted by every received PDC from it and every HARQ PCC that matches its
  short RD ID. At the start of each paging round it releases a child that has
  not been heard for the timeout, with the long inactivity cause (Table 6.4.2.6-1)
  and through the child Release procedure, which also removes the child locally
  when it does not answer paging. The timeout is
  ``cluster.neighbor_inactivity_disconnect_timer_ms``
  (default ``CONFIG_DECT_PHY_MAC_SAMPLE_FT_NEIGHBOR_INACTIVITY_TIMER_MS``,
  1 800 000 ms as in ``dect_mdm``, 0 disables it), but never less than the ULPeriod
  of the child plus the DLC release window (clause 5.8.7), so a power-saving PT
  with a long negotiated period is not released while idle. The ULPeriod is taken
  from the Association Control IE of the request, and it is not known for a PT that
  sends no IE. The power performance profile makes the PT propose a ULPeriod of at
  least 5 minutes (``dect_common_settings_mac_pt_ul_period_apply()``) for its next
  association, which saves Keep Alive transmissions. Still to do: tests with
  modem-MAC peers and on-target tuning of the allowance.
- **TODO R2-16 - Channel load based cluster reselection:** the FT moves its cluster
  only after consecutive busy results (busy LMS or LBT busy of a cluster TX). The
  reference MAC (``dect_mdm``) instead reselects when the modem channel load
  notification exceeds ``cluster.channel_loaded_percent`` (default
  ``CONFIG_DECT_MDM_DEFAULT_FT_CLUSTER_CHANNEL_LOADED_PERCENT``, 80), and the sample
  rejects a non-zero value. Measure the busy percentage of the cluster channel
  over time in the gaps of the own radio operations, accept the setting with the
  same default, and start the existing migration when the load exceeds it. Zero
  disables the check. Verify the clause of TS 103 636-4 that defines the
  channel-loaded condition before citing it.
- **TODO R2-17 - Access Token IE in plain-text beacons:** clause 5.8.2 requires an
  FT without MAC security to set the Beacon Nonce in an Access Token IE
  (clause 6.4.3.19) after the Network or Cluster Beacon message. The IE codec, the FT
  side and the PT side are implemented behind
  ``CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN`` (on by default), which uses the 8-bit
  length option of Table 6.3.4-1. The nonce starts from a true random value after a reboot
  and increases for every encoded beacon (clause 5.9.1.1 defines the counters only for
  Mode 1, so this is a project choice). The PT copies the nonce of the beacon into the
  Association Request (clause 5.8.4), and the FT rejects a request without a recent nonce
  with cause 5, security error (clause 5.8.5). The IE is appended after the Release 1 IEs
  (RACH, Route Info, paging) in both Cluster and Network Beacons so Release 1 modem-MAC PTs
  that stop decoding at unknown IE type 29 still parse RACH and route resources. See `Beacon
  Nonce, Association Nonce and replay protection`_ for what this covers. Still to do: confirm
  the nonce semantics for a plain-text beacon with the modem-MAC owners, because clause 5.8.5
  rejects any request without a matching nonce unless
  ``CONFIG_DECT_PHY_MAC_SAMPLE_ACCEPT_RELEASE1_WITHOUT_NONCE`` is enabled.
  TS 103 636-4 V2.2.1.
- **TODO R2-19 - Periodic CDD Content broadcast:** the sink sends the CDD Content as a
  hop-limited broadcast (Dest_Add 100, routing type 101) every 120 seconds with an
  unchanged Application Sequence Number. Annex C.2.3.1 permits the Content only as a
  response to a Request, or unsolicited to every associated RD when the CDC is
  updated, and C.2.3.2 addresses it to the Long RD ID of the receiver. Decide whether
  the periodic broadcast is a supported extension, and then document it as such or
  limit it to changed content. TS 103 636-5 V2.2.1.
- **TODO R2-20 - HARQ redundancy version without feedback:** clause 5.5.1
  (TS 103 636-4 V2.2.1) says redundancy versions "shall be sent in the order
  {0, 2, 3, 1, 0, ...}". ``dect_phy_mac_harq.c`` advances the version on a NACK, but
  repeats the version when no feedback arrived, assuming that the peer missed the
  transmission. A capture shows a PDU sent three times with version 0 while the TX
  power rose. Clause 5.5.2 makes a receiver that cannot decode the PHY Control
  Field send no feedback, and the only permitted retransmission with version 0 is
  the feedback that requests a reset to 0 (Table 6.2.2). The transmitter behaviour
  for missing feedback is not specified, so the repetition is a project decision.
  Check what the modem MAC does, then either advance the version in every
  retransmission or document the exception, test it with a modem-MAC peer on a
  marginal link, and update the V1.5.1 citation in the source comments.

For each resolved gap, add a focused test from a specification-derived vector
and update this section with the verified edition and clause. Then run the
existing native PHY MAC and L2 CVG/CDD suites. Hardware PT/FT testing is still
needed for radio timing and RF behavior; passing native tests alone does not
establish on-air conformance. The Annex C framing change is implemented in the
shared host CDD layer; the PHY MAC continues to treat it as an opaque SDU.

IPv6 profile TODOs
~~~~~~~~~~~~~~~~~~

These tasks use TS 103 874-3 V1.2.1 (2026-01), independently of the core MAC
release field. Keep the generic CDD protocol of TS 103 636-5 V2.2.1 Annex C
separate from its IPv6 data-item payload.

- **TODO IPV6-01 - Confirm the Annex A wire encoding:** the IPv6 profile uses the
  one-octet IPv6 Control element (Re-register sent as 0) and the packed Address
  elements of Annex A.1 and A.2, and the CDC Application Sequence Number is kept
  separate from the profile. Annex A.2 states element lengths of 9 and 18 octets, but
  its field table gives a 2-octet header; the table is implemented (prefix element 10
  octets). Confirm this reading with an independent implementation or a test vector.
  The unit tests use hand-built Annex A elements, not an independent vector. Elements of
  an unknown type or version cannot be skipped because they have no length. Agreement
  between application-core and modem MACs using the same host codec is not independent
  wire validation. The Re-register session refresh is open under IPV6-03.
- **TODO IPV6-02 - Complete enabled header compression:** clause 5.6 requires
  16 contexts, up to full 128-bit IPv6-address length, when HC is supported.
  The current mesh, sink and routed trial profiles enable HC with
  ``CONFIG_NET_MAX_6LO_CONTEXTS=4``. CDD context installation forces 64-bit
  contexts and installs the GUA, ULA and link-local prefix items only.
  Implement full-address context distribution and compression/decompression,
  not just a larger array. Cover all context IDs, prefix/full-address contexts,
  replacement and removal after CDD/sink changes, and context exhaustion.
  Qualify the required LOWPAN_IPHC and extension-header LOWPAN_NHC behavior.
  Preserve uncompressed IPv6 support, which clause 5.6 always requires.
- **TODO IPV6-03 - Address/session refresh integration:** clauses 6.4 and 6.5
  require reading CDD after a new sink or changed ASN. Parent requests, relay
  CDC updates and sink-based address replacement are implemented. Complete and
  qualify application integration: after an address change, the RD must refresh
  its backend connection or inform the backend. Annex A.1 also requires session
  refresh on ASN change when Re-register is set. Determine whether existing
  IPv6/net-management events suffice for the target applications. A dedicated
  sink-change event is an API option, not a normative requirement; notification
  to the IP stack/application in clause 6.4 is a SHOULD. Test address replacement,
  stale-context removal and actual backend reconnection, not only new addresses
  in status. The 60-second mesh sink hold-down is project policy, not an ETSI timer.
- **TODO IPV6-04 - Remove per-association IPv6 neighbor entries on DECT
  (core L2 change implemented 2026-12-14; hardware verification pending):**
  app-core MAC forwarding between DECT peers selects the next hop by RD ID
  and does not consult the Zephyr IPv6 neighbor cache. DECT L2 previously
  installed link-local and global entries for each parent or child using the
  local link-layer address as a placeholder. A three-entry iperf test build
  could not install the child's global entry on either PT-FT relay, even
  though end-to-end ping worked. Raising the test limit to eight was a
  workaround for the cache warning, not a MAC forwarding or throughput fix.
  Implemented in ``dect_net_l2_ipv6.c`` and ``eth_common.conf``:
  association address bookkeeping and Ethernet ND proxy registration are now
  decoupled from ``net_ipv6_nbr_add()``; child link-local entries and parent
  global entries are no longer inserted into the Zephyr neighbor cache, and
  child global entries are inserted only on legacy flat-/64 border routers
  (``CONFIG_NET_L2_DECT_BR && !CONFIG_NET_L2_DECT_BR_IPV6_SINK_ROUTE96``).
  Parent link-local (one entry on PT/relay for default-router forwarding,
  such as ``dect_tether_ipv6``) and the ``p96`` nexthop for the /96 sink
  route are preserved. ``eth_common.conf`` now sets
  ``CONFIG_NET_IPV6_MAX_NEIGHBORS=8``, ``CONFIG_NET_IPV6_MAX_ROUTES=4`` and
  ``CONFIG_NET_IPV6_MAX_NEXTHOPS=4`` (saving 2,468 bytes in the sink capture
  build). Still to verify on hardware: relay-originated traffic and multihop
  transit, CDD and default-router selection, sink-to-child link-local and
  global delivery, Ethernet return traffic for direct children and
  descendants, cleanup on association release or sink change, and shrinking
  ``CONFIG_NET_IPV6_MAX_NEIGHBORS`` / ``CONFIG_NET_IPV6_MAX_ROUTES`` in
  remaining non-sink sample configs (``prj.conf`` still uses 50).
  **Design goal:** Zephyr IPv6 state must not grow with the number of leaves in
  the mesh. The DECT interface already has ``NET_IF_IPV6_NO_ND`` and
  ``NET_IF_IPV6_NO_MLD`` and the L2 derives the target RD ID from the IPv6
  destination, so only prefix-level state is needed: the /96 sink route (one
  next-hop entry), a ULA prefix route and the default router on the PT. Zephyr
  needs a neighbor entry only to select the egress interface and as the
  next hop of a route, which a prefix route provides once for all leaves.
  The design must also cover the Ethernet ND proxy (bounded descendant state
  separate from the Zephyr cache) and tethering (/128 routes and static
  neighbors for the host). Each Zephyr neighbor costs 115 bytes
  (104 B ``net_neighbor_pool`` + 11 B ``net_neighbor_lladdr``) and each route
  68 bytes.

Checkpoint qualification and cleanup TODOs
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

- **TODO QUAL-01 - Qualify the checkpoint on hardware:** repeat the four-device
  strict-parent chain, including isolated 4-to-2 and 3-to-2 pings, root-to-relay
  delivery, full-MTU traffic, parent restart/loss and separate different-sink
  migration. Check root addressing before the first child, idle identity updates,
  dormant transitions and fresh CDD at every hop. Capture all four logs and
  measure loss/RTT and heap, packet-pool and stack peaks after concurrent traffic.
  Qualify reference-MAC IOP in both role combinations and each claimed security
  profile, then Ethernet backend return routing, SSR and DNS separately.
  See ``README.rst`` for the commands. A successful build or encrypted ping
  does not close the conformance and security-lifetime items above.
  The four-device HARQ trial negotiated two processes on both links of each
  relay, but relay 4 hit MAC allocation failures and exhausted its DLC RX
  reassembly contexts under uplink load. Repeat this load test after the
  single-link work in PERF-01 and PERF-02; track relay queue peaks and
  reassembly recovery separately from IPv6 neighbor-cache sizing (IPV6-04).
- **Resolved (2026-12-17) — QUAL-02 - Recover relay beaconing after a failed mode update:**
  ``dect_phy_mac_ctrl_beacon_stop_work_handler()`` previously called
  ``dect_phy_mac_mesh_cluster_stopped()`` unconditionally for every stop cause,
  setting ``mesh.auto_cluster_stopped = true`` even on a
  ``DECT_PHY_MAC_CTRL_BEACON_STOP_CAUSE_PARENT_MODE_CHANGE`` failure stop so
  Mesh never restarted the relay cluster. ``dect_phy_mac_mesh_cluster_stopped()``
  now distinguishes explicit ``USER_INITIATED`` stops (which keep the cluster
  off) from failure stops (which clear ``auto_cluster_owned`` and schedule a
  Mesh retry after ``MESH_RETRY_MS``). Verified with
  ``test_mesh_auto_failure_beacon_stop_allows_automatic_restart`` and
  ``test_mesh_auto_explicit_beacon_stop_prevents_automatic_restart``.
- **TODO QUAL-03 - Keep the logs flowing during blocking shell commands:** the
  ``dect_shell`` sample prints the MAC logs only through the shell log backend
  (``CONFIG_LOG_BACKEND_UART=n``), which the shell thread drains. A blocking
  command such as ``net ping`` holds the shell thread, so the logs wait in the
  backend queue until the command ends and are dropped if the queue fills up.
  Add a second log backend that does not depend on the shell thread, for example
  the RTT backend (``CONFIG_USE_SEGGER_RTT`` and ``CONFIG_LOG_BACKEND_RTT``) in an
  overlay, and measure the RAM use of its buffers, because the PT image has only
  a few KB of RAM free. As an alternative, send the ping from a command that
  returns at once and reports the result in a log line. Document the RTT viewer
  in the sample ``README.rst``.
- **TODO QUAL-04 - Find why a leaf PT stops with a short relay RA window:** with
  ``--rach_start_subslot 0 --rach_length_slots 8 --rach_max_length_slots 8`` on the relay
  (PT-FT), the leaf PT (zperf image) stopped responding on the shell at the start of a zperf
  uplink test, in three of three runs. No fault message came to the serial port. The PT was
  fine with the default RA resource and responded to pings with the short window. A maximum
  RACH length that equals the RA length leaves no room for the response. Reproduce it with
  the log level raised and a RAM-trace or debugger attached, check the watchdog and thread
  state, and validate the combination of the RA length, the maximum RACH length and the
  response window in ``dect_phy_mac_settings_validate()`` at the relay and in the PT on the
  Random Access Resource IE it receives.
- **TODO CLEAN-01 - Remove proven unused inherited entry points:** review the
  driver copies of ``dect_phy_ctrl_time_query``,
  ``dect_phy_ctrl_status_get_n_print``,
  ``dect_phy_ctrl_th_register_default_phy_api_pcc_rcv_cb``,
  ``dect_phy_ctrl_th_register_default_phy_api_pdc_rcv_cb``,
  ``dect_phy_rx_msgq_custom_data_op_add``, ``dect_common_settings_write`` and
  ``dect_common_utils_fill_with_repeating_pattern`` before a separate cleanup.
  They have no driver callers and are absent from the mesh, sink and routed
  trial ELFs. The original PHY shell owns separate copies; its callers do not
  make these driver entry points live. Remove only confirmed unused declarations,
  implementations and fallback state, with tests for retained configurations.
  Their function bodies are already linker-discarded, so deletion does not
  provide additional image RAM savings. Measure any retained-state reduction.
  Keep the live external-command callbacks, generic RX/RSSI worker, background
  tracking debug events, settings loader and modem/STF initialization. RF-test
  compatibility needs a separate scope decision, not automatic deletion.
- **TODO CLEAN-02 - Shrink ``dect status`` and shell-command callstacks:**
  ``dect_shell_status_cmd_impl()`` allocates ``struct dect_status_info`` on
  the shell thread stack (1,080 B frame at ``MAX_CHILD=16``; 1,240 B at 20;
  2,440 B at 50). Most of that size comes from ``struct dect_association_data``
  (40 B per entry: ``long_rd_id`` plus two full ``struct in6_addr`` fields
  for link-local and global IPv6). Because both link-local and global child
  and parent IPv6 addresses are deterministic from ``long_rd_id``, the sink
  long RD ID and the active prefix (already present in ``dect_status_info`` /
  L2 context), replace the per-association IPv6 fields with derived formatting
  at print time (or carry only ``long_rd_id`` and a small flag), reducing each
  entry from 40 B to 4-8 B (saving ~576 B at ``MAX_CHILD=16`` and ~1.8 KB at
  ``MAX_CHILD=50`` for every caller of ``NET_REQUEST_DECT_STATUS_INFO_GET``,
  plus check whether ``dect_net_l2_association_data`` and RPC status encoding
  can follow). In ``dect_phy_mac_sample.c`` ``status()``, format the modem
  firmware version directly into ``out->fw_version_str`` instead of a local
  101-byte stack buffer (saves ~100 B). To actually lower
  ``CONFIG_SHELL_STACK_SIZE`` (currently 5,120 B in ``overlay-phy-mac-sample.conf``),
  also trim the larger shell-thread frames measured in the sink capture ELF:
  ``dect_phy_mac_ft_assoc_status_print`` (2,624 B, ``dect mac status``),
  ``dect_phy_mac_tx_raw_cmd`` (2,160 B) and ``dect_phy_mac_route_tx_cmd``
  (1,560 B).

Performance TODOs
~~~~~~~~~~~~~~~~~

These are required development tasks, not additional universal Release-2
conformance requirements. Single-process scheduling improvements (PERF-06)
and opt-in two-process HARQ (PERF-02) are implemented. The next priority is
to instrument and compare both modes on one PT--FT link before tuning relay
throughput. Use the measurements to prioritize the owned data path (PERF-05)
or advance scheduling (PERF-07), rather than growing queues first.

- **TODO PERF-01 - Establish the throughput baseline:** measure application
  goodput, latency, retransmissions, HARQ feedback wait, RACH contention,
  radio idle time and queue occupancy on target. Cover uplink, downlink and
  bidirectional traffic, representative SDU sizes, MCS values and beacon
  periods, single and multiple peers, and a PT-FT relay. Record security and
  link-adaptation settings, RAM/stack headroom and the reference-MAC comparison.
  Separate scheduling, packet packing, segmentation and HARQ costs rather
  than assuming one outstanding HARQ PDU is the dominant bottleneck.
  Add low-overhead per-peer counters and bounded timing records for SDU arrival,
  queue wait, PDU preparation, scheduled TX start, modem submission, TX and
  response RX completion, feedback handling and next admission. Include PDU
  bytes, slots, process/attempt identity, backoff, admission failures and queue
  high-water marks. Distinguish requested start time from an observed RF start;
  submission success is not a TX-start measurement. Prefer summaries over
  per-PDU serial logs that can perturb the result.
  The current MCS-4 table supports at most 700 bytes per PHY transport block,
  before MAC/security overhead: 1000- and 1220-byte application payloads require
  segmentation, so the DLC path must be included in the throughput investigation.
  Start with PT uplink per-peer summaries: scheduled TX lead time at modem
  submission, late TX completions, RACH spacing, time each HARQ slot stays
  occupied, DLC TX queue high-water marks, and distinct counters for queue
  admission rejects and allocation failures by site. Existing RA response
  timing diagnostics cover FT response TX and RX restart, not PT client TX.
  **First slice (implemented):** per-parent ``dect mac status`` counters for
  DLC queue full and heap rejects, fragment staging allocation, scheduler TX/RX
  item allocation, scheduler queue full, radio reservation, and RACH slot
  selection failures on the DLC admit path.
  **Follow-up:** under sustained offered load, **both** the per-peer MAC DLC
  queue (SDU and byte limits) and the Zephyr TX ``net_pkt`` / data buffer pools
  should show high-water marks, so overload is visible end-to-end. The current
  HAL copies into the MAC heap and returns immediately on admit, which releases
  the ``net_pkt`` while the MAC queue can still fill; ``net mem`` then understates
  L2 pressure when ``dect mac status`` shows hundreds of ``queue full`` rejects.
  Align pool sizing with MAC queue depth, add matching L2 high-water counters or
  ``dect mac status`` summaries, and evaluate holding packets until DLC dequeue
  or modem completion only if it improves backpressure without hiding MAC
  limits.
  The earlier receiver baseline was 115--120 kbit/s. The initial two-process
  trial reached 226 kbit/s without loss at 230 kbit/s offered with both
  620- and 1220-byte UDP payloads. In a later run at 256 kbit/s offered,
  620-byte payloads reached 235 kbit/s with 1.2% loss and 1000-byte payloads
  reached 195 kbit/s with 14% loss. That session showed late PT TX
  completions and MAC allocation failures. These are not a controlled
  one-versus-two-process comparison or a measured capacity limit. The
  1 Mbit/s target remains open.
  **Measurements of 2026-12-02** (setup, steps and tables in
  `TESTING_throughput.rst <TESTING_throughput.rst>`_; two-process HARQ, throughput
  profile, MCS 4, 1220-byte UDP): one PT uplink reaches 430 kbit/s with no loss and
  the downlink 300 to 310 kbit/s. The uplink saturates at about 91 PDUs per second for
  payloads of 500 and 600 bytes (one PDU each) and for 1220 bytes (two PDUs each).
  That is one exchange per 10 ms frame in the 14-slot RA window with 8-slot PDUs.
  The counters show no late starts, no radio errors and no idle refill windows, so
  the single exchange per window is the limit here, not scheduling gaps. More goodput
  needs more than one exchange per RA window (the packing follow-up of PERF-07), a
  fuller use of each PDU (a 1220-byte datagram fills two PDUs only to 87%) or more RA
  windows per frame. Behind a PT-FT relay the capacity is 150 kbit/s uplink and
  105 kbit/s downlink, and the relay MAC heap (36 KiB) was exhausted at 180 kbit/s
  offered load (641 allocation failures). Two PTs sending at the same time reach
  about 200 kbit/s together because of collisions in the shared RA window.
  A relay cluster with ``--rach_start_subslot 0 --rach_length_slots 8
  --rach_max_length_slots 8`` made the leaf PT stop responding on the shell (cause
  not identified).
  **Measurements after PT uplink packing, the L2 TX wait and the relay overlay
  (2026-12-02, same setup):** one PT uplink reaches 497 kbit/s with no loss (430 before,
  the PHY limit of about 91 PDUs per second with 700 bytes is 510 kbit/s) and the downlink
  328 kbit/s at 400 kbit/s offered with no loss on the receiver. Behind a relay with
  ``--cluster_beacon_period 1000`` on the FT and the relay and the relay overlay
  (:file:`overlay-phy-mac-relay.conf`) the uplink carries 197 kbit/s with no loss at
  200 kbit/s offered (150 before) and the downlink 143 kbit/s at 150 kbit/s offered with
  3% loss (105 kbit/s with 21% loss before). See
  `TESTING_throughput.rst <TESTING_throughput.rst>`_ for the table.
- **TODO PERF-02 - Qualify HARQ pipelining per peer:** the implementation
  replaces the single outstanding TX PDU with independently tracked HARQ
  processes.
  Negotiate usable TX/RX process limits and soft-buffer budgets; add
  per-process NDI, retransmission, duplicate detection, feedback, timeout
  and lifecycle handling in both roles. Preserve one-process peer
  interoperability and shared-radio scheduling. Test out-of-order feedback,
  process reuse, loss, release/reassociation and security state. Select the
  process count and memory budget after PERF-01, then compare against that
  baseline. Increasing modem RX buffers alone is not pipelining. Treat any
  less-frequent or aggregated-feedback proposal as a separate protocol and
  interoperability decision, not an implied part of this task.
  The default build admits one TX process (process 0). The engine and client
  have two independently owned process slots, including
  TX/response handles, watchdogs, retries, duplicate history and feedback.
  Focused client tests admit two distinct, nonoverlapping TX/response
  transactions before either ACK, exercise out-of-order feedback and timeout,
  and retain stop-and-wait with a one-process limit. FT response records bind
  their process and attempt; selection prioritizes retransmissions, then the
  oldest prepared PDU, independently of another busy process. The FT preparation
  worker fills available process slots from the existing child queue, and both
  paging and the MCS update gate account for all occupied slots.
  In two-process tests, FT feedback deadlines start at successful TX completion
  and are checked at the next response opportunity. Missing feedback does not
  immediately retry a different process. Secured TX defers new PDUs while a
  process drains at a local HPC rollover, pending resynchronization or a guard
  against aging the oldest active PDU out of the replay window. The FT checks
  this before removing queued data. RX replay acceptance is unchanged.
  The experimental ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE`` option makes
  two processes available through normal association on paired PT and FT
  builds. The FT commits counts after successful response transmission.
  Both ends report the negotiated counts in ``dect mac status``. An existing
  child must release before changing its counts. One-process operation is the
  default and is the fallback when the peer or local capability limits the
  configuration. Two-process negotiation and short secured uplink runs
  have been demonstrated on hardware. Qualification remains open for downlink,
  one-process peer interoperability, drain liveness with padding-only feedback or
  peer-initiated counter changes, reordered DLC under load, and the matched
  throughput comparison.
  Preserve the exact secured bytes for each retransmission, shared per-link
  HPC/sequence allocation and security epoch validation. Audit replay and
  duplicate handling for interleaved processes and out-of-order reception;
  remembering only the last accepted PDU must not reject another valid
  in-flight process. Test secured CDD, Keep Alive and fragmented data alongside
  the one-process fallback, including process exhaustion and stale callbacks.
  Do not disable HARQ as a throughput shortcut: the current secured client
  requires successful HARQ preparation and otherwise returns ``-EBUSY``.
  The first multi-process implementation is limited to two outstanding PDUs
  per direction and peer, subject to association negotiation, the peer's
  advertised receive process count and soft-buffer capacity. Retain one-process
  operation when those limits do not permit two. Capability advertising alone
  does not activate a second process. ETSI TS 103 636-4 V2.2.1,
  Tables 6.4.2.4-1 and 6.4.2.5-1, define the requested and accepted directional
  counts; response ``HARQ-mod = 0`` accepts the request unchanged. These
  three-bit counts are not the logarithmic capability encoding in
  Table 6.4.3.5-1. Response TX/RX counts describe the responding RD's
  directions, so the client must map them to its opposite directions.
  Each process owns its NDI, immutable secured PDU,
  attempt identity, TX/response handles, retry state and deadline. Admission
  must account for the complete TX/response transaction on the shared radio;
  another free HARQ process is not permission to overlap response windows.
  Route feedback by its process number rather than the most recently
  scheduled peer transaction. Scope absent-feedback timeouts to the matching
  process. An authenticated retransmission of an earlier process must remain
  ACKable after another process advances the shared security receive state,
  without accepting unrelated old PDUs as new data. Audit DLC reassembly for
  out-of-order fragments before enabling overlapping fragmented SDUs.
  Individual feedback remains format 1, whose process field identifies its
  target (clause 6.2.2, Table 6.2.2-2a); aggregated feedback is not required
  for this implementation.
  Validate admission of two distinct scheduler TX/response transactions before
  the first ACK, not only two occupied HARQ slots. Verify independent ACK/NACK
  and timeout handling, byte-identical secured retries, stale completions and
  one-process peers before on-target throughput comparison. Use the same
  payload, offered load, duration, channel, MCS, security and resource profile
  for that comparison. Reassociate between modes, verify the negotiated counts
  on both ends, and report receiver goodput and loss, not only the sender's
  accepted byte count.
- **TODO PERF-03 - Maintain the relay cluster phase (implemented 2026-12-04, untested on
  target):** a PT-FT centers its cluster between parent tracking windows when the cluster
  starts. Relative parent clock drift of about 8 ppm (30 ms per hour, measured between trial
  devices) moves the parent tracking window against the own cluster, and without a follow the
  tracking correction retains the old tracking plan and can cause parent loss. The own cluster
  now follows the parent tracking window (``dect_phy_mac_cluster_beacon_relay_follow()``,
  ``cluster_relay_follow_worker()``): the shift of each parent beacon time is accumulated,
  and when it reaches 15 us the cluster moves by at most 25 us (a child sends to the RA
  resource by the beacon time it has until the next beacon, and the RA receive window opens
  only 83 us before the resource). The reservation, the LMS, the
  beacon, the RA windows, a Network Beacon on the cluster channel and the first beacon time
  move together (``dect_phy_api_scheduler_list_item_frame_time_shift_by_phy_op_handle_range()``),
  after a check that no item is within three frames of the modem and that the radio replan is
  admitted. Occurrences already in the modem (up to 500 ms ahead) keep their time, and the
  children follow the moved beacon like any drift of an FT. A move that is blocked is retried
  at the next parent beacon, and ``dect mac status`` shows the steps, the blocked moves and
  the pending drift. Because the cluster follows, ``cluster_relay_fill_limit()`` keeps only a
  frame of the free time as room for the steps. ``CONFIG_DECT_PHY_MAC_SAMPLE_RELAY_CLUSTER_FOLLOW``
  (default y) turns the follow off, and each step prints a line with the step and the total.
  Still open: delay the own RACH start when
  data is pending for the parent (the reference MAC uses
  ``dect_mac_scheduler_set_ra_start_next_cluster_period``), randomize the initial phase of
  relays that share a parent, and measure full-MTU RTT across each relay hop. Verify on
  target with a run of 30 minutes or longer and the counters above.
- **TODO PERF-04 - Qualify the power profile on hardware:** the ``power``
  profile uses a standby radio mode in a PT that serves no children, and the
  delayed random access response window. An FT and a relay stay in the
  low latency radio mode, because the modem asserted when they sent HARQ
  feedback in standby on the nRF9151 DK (PC 0x84712 in the FT, PC 0x82126 in a
  relay). Verify on target that HARQ feedback, which security Mode 1 requires,
  meets its deadline with standby startup latency. Measure the FT response
  margin in the delayed window, and the current consumption against
  ``balanced``. Re-measure the 2.6 ms RA response processing allowance
  (``DECT_PHY_MAC_RA_RESP_PROCESSING_US``), which decides ``DECT delay``,
  also for other MCS values and response sizes. The PT response RX still lasts
  two frames; limit it to the
  announced window to save power. The FT stops its RA RX at a request and
  restarts it after the response TX, which with the delayed window loses the
  rest of that RA resource; restart the RX before the response instead.
- **TODO PERF-05 - Implement an owned, copy-minimized TX data path:** the
  zero-copy data path is not implemented. The current direct-parent shortcut
  avoids route processing and routing headroom for a parent without Mesh support, but still
  flattens ``net_pkt`` into a MAC-heap buffer. The client copies data into
  parameters or a DLC queue, stages fragments, allocates a temporary encoder
  SDU, encodes into a stack PDU, and copies encoded bytes into HARQ and scheduler
  storage. Remove those intermediate payload allocations and copies, not only
  route dispatch. Retain the SDU once with explicit ownership and encode
  fragments directly into bounded PDU storage shared by HARQ and scheduling.
  Define data length, capacity, security finalization and ownership transitions
  through admission failure, retransmission, completion, cancellation and
  release/reassociation. Storage must remain valid until all users retire.
  **First slice (implemented):** allocate ``dlc_pending`` to the fragment size
  only, encode client data into the scheduler MAC-heap PDU buffer (no full
  transport-block stack frame on ``dect_phy_ctrl_worker_th``), and avoid heap
  SDUs for client data and padding on the DLC admit path.
  One staging buffer per parent is insufficient for multiple in-flight HARQ
  PDUs; budget storage per active process without simply increasing the heap.
  Preserve routing/SSR headroom and the unfragmented path where capacity permits.
  Report queue-full from bounded admission capacity; distinguish allocation
  failures. Measure copies, allocations, CPU time and peak RAM for fragmented
  and unfragmented traffic. State the zero-copy boundary explicitly: removing
  internal MAC copies does not prove zero-copy from Zephyr through the modem.
- **TODO PERF-06 - Optimize single-process HARQ scheduling:** retain one
  outstanding PDU per peer, the existing negotiated limits and secured
  retransmission bytes. This is separate from multi-process HARQ pipelining
  and does not remove the feedback round-trip limit.
  Implemented: DLC prepares one following fragment while the current HARQ
  transaction waits for feedback, without allocating a security sequence,
  changing the active HARQ PDU or submitting the next transaction.
  Retransmissions and already queued transactions retain priority over the
  prepared fragment; pending feedback is carried with data instead of an
  otherwise unnecessary Keep Alive. Matching operation retirement and HARQ
  availability wake DLC immediately, not PCC ACK or TX completion alone.
  The existing HARQ watchdog and non-HARQ completion deadline replace DLC
  completion polling; short retries remain for resource admission failures.
  Queue admission is serialized with teardown and checks a flush generation
  across sleeps; callers on the DLC work queue do not wait for queue capacity.
  DLC TX checks SDU and byte limits before allocating or copying and rechecks
  under the queue lock before insertion. The PT's bounded wait policy is unchanged.
  As a subsequent step, evaluate planning the next eligible RACH occasion
  without submitting it before ACK. Revalidate timing, advertised resources,
  MCS and response windows before admission; do not cache a random backoff
  choice across failed attempts or reserve an empty over-the-air transaction.
  Neither full zero-copy storage nor multiple HARQ processes is a prerequisite.
  Qualify the improvement on target against PERF-01. Preserve completion-race,
  lost-feedback, retry and teardown coverage in both HARQ configurations;
  timeout scheduling must not overwrite an immediate completion wakeup.
- **TODO PERF-07 - Pipeline future RACH transactions:** the throughput goal
  is **no avoidable idle RACH windows under backlog**, not a fixed count of
  modem-pending operations. Filling the modem queue is useful only when it
  prevents idle parent RA opportunities; it is not a success metric on its own.
  Use the PHY shell's ``src/dect/rf_tool/dect_phy_rf_tool.c`` as scheduling
  prior art: it installs repeating TX/RX operations with an interval, repeat
  count and rotating handles instead of scheduling each completed packet by
  hand. Its separate scheduler and predetermined test traffic are not a
  drop-in MAC implementation. The driver scheduler already supports advance
  submission, repeated occurrences and late payload binding; first remove
  client-side serialization rather than raising global scheduler limits.
  Maintain a bounded **rolling host plan** of eligible TX plus feedback-RX
  **exchange slots**, coordinated with the negotiated HARQ processes in
  PERF-02. The plan records candidate timing (resource generation, channel,
  TX and feedback-RX envelope, submission deadline) up to a bounded host
  horizon. It does not need a separate monolithic transaction planner in the
  MAC. Do not bind fresh PDUs to occupied HARQ processes or speculate on
  future ACKs beyond negotiated capacity. Respect advertised RACH repetition,
  validity, maximum length, uniform backoff, LBT, response windows and shared
  parent/child/beacon ownership. Local airtime reservations are not exclusive
  ownership of the over-the-air RACH resource. Do not reserve the whole RACH
  area or transmit empty placeholders.
  **Host plan versus PHY submission policy:** the rolling host plan is
  independent of the PHY API scheduler's **500 ms** submission lookahead
  (``DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS``), its deferral at **18**
  pending operations, and its stop-dispatch threshold at **31**
  (``DECT_DYNAMIC_MAX_COUNT_MODEM_MAX``; see Common scheduler below). Treat
  those limits as modem submission and flow-control policy, not as the planning
  horizon or as a target queue depth. Measure whether they cap utilization
  after idle RACH windows are eliminated; change them only with evidence.
  Count data exchanges separately from beacon and RX work.
  **Layering (merge generic mechanics, not a whole planner):** consolidate
  shared next-fit and paired-window mechanics in ``dect_radio_resource_ctrl``.
  Given a desired TX plus feedback-RX envelope and ``not_before``, find the
  next non-overlapping parent RACH opportunity and reserve the airtime as one
  atomic pair. PT-FT already reserves the parent TX and feedback-RX envelope
  before enqueueing; standalone PT currently claims airtime at scheduler
  dispatch without that reservation path. Unify the overlap checks and
  reservation lifetime in the resource controller; do not duplicate them in a
  MAC-only planner. The **MAC** still chooses what to send (DLC head, retry,
  control), interprets parent RACH resources and backoff, and enforces HARQ,
  security drain and association policy. The **PHY operation scheduler** still
  decides **when** to submit accepted work to the modem within its lookahead
  and pending-operation flow control. Payload binding stays at dispatch; it
  cannot rely on feedback that has not arrived yet. Retire unused reservations
  explicitly and preserve ownership of operations the modem has already
  accepted until normal completion or cancellation. Track planned slots,
  reserved airtime, admitted HARQ transactions and modem-submitted operations
  separately where diagnostics require it.
  **Modem operation budget:** if several dispatch paths (DeSH adapter, raw PHY,
  owned MAC) must share one modem pending budget, account for that in scheduler
  policy. Reserving airtime through the resource controller does **not**
  consume a modem queue entry; do not conflate airtime admission with modem
  pending-operation counts.
  **First slice (implemented):** a standalone PT with two negotiated TX
  processes and one RACH repetition per frame feeds consecutive repeated
  windows from the DLC FIFO while HARQ capacity allows, including SDUs that
  fit one PDU. It may use the tail of an open, unused window without
  shortening the previous feedback-RX reservation. Keep one TX per window in
  this slice.   After each admission the MAC tops up (not replaces) a bounded rolling plan of
  the next eligible exchange slots (not yet bound to payload bytes). It consumes
  planned start times on DLC and HARQ retx only when still reachable at admit
  time (same earliest-start rules as one-shot selection). Expired leading
  slots are popped and counted stale while later planned slots remain; beacon
  time mismatch clears the plan; a larger admitted PDU triggers replan instead
  of discarding the whole queue. Otherwise admit falls back to one-shot
  selection. Parent beacon time updates drop any queued plan so the next
  top-up rebuilds against fresh RACH resources.
  **Next slice (implemented):** paired parent TX and HARQ feedback-RX airtime
  reservation on standalone PT when ``client_rach_refill_enabled`` (two processes,
  repetition interval 1), matching PT-FT combined enqueue and
  ``dect_phy_mac_radio_reserve`` before scheduler queueing. Other PT links keep
  split TX and feedback-RX scheduling.
  ``dect mac status`` reports refill counters:
  scheduled, skipped, busy, unavailable RACH, enqueue failures, late HARQ TX
  completions, and exchange-plan queued, used and stale counts. These are
  scheduling counters, not airtime or goodput.
  **Follow-up under sustained backlog (first slice implemented):** when
  ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE`` is enabled, chained refill
  selection may place a second full HARQ exchange in the same parent RA
  window after the first exchange ends (TX, response delay, feedback RX, LBT)
  when ``length`` still fits ``duration + response_room``. This reuses window
  tail that earlier refill logic skipped by advancing to the next repetition.
  ``dect mac status`` counts ``packed`` admissions. Revalidate on target for
  ``ERR_OP_START_TIME_LATE`` under load.
  Evaluate a 14-slot window with two full-size MCS-4 TXs or one 7-slot MCS-0
  TX as packing targets, not established feasible exchanges.
  Same-window packing in the response gap only (before feedback RX) remains a
  follow-up slice; early trials caused modem start-time late errors there.
  Account for the advertised maximum TX length, response timing, feedback RX,
  LBT, guards and backoff before deciding what fits. Extend the shared
  reservation path to PT-FT and measure radio idle gaps and sustained goodput
  against PERF-01 without attributing a gain to buffering alone. Test burst
  refill, feedback loss/reordering, changed beacon resources and scheduler
  pressure. The broader MAC planning interface in Common scheduler remains a
  separate restructuring goal; PERF-07 does not require implementing it whole.
- **TODO PERF-08 - Reduce PHY control message-thread stack usage:** a secured
  two-process PT overflowed the 4 KiB ``dect_phy_ctrl_msgq_th`` stack when
  starting a 1000-byte UDP throughput test after CDD completed. The temporary
  6 KiB stack increase is for this thread only.
  Measure its stack high-water mark with Zephyr thread analysis on PT, FT and
  PT-FT under full-size bidirectional traffic, retries and error logging.
  Use compiler stack-usage reports and the linked call paths to identify large
  frames and nested formatting. Reuse explicitly owned PDU storage (PERF-05)
  where lifetimes permit, and defer formatting where it contributes to the peak.
  Avoid shared scratch buffers across concurrent contexts. Reduce the stack
  only after measuring worst-case headroom on target.
- **TODO PERF-09 - Scheduler dispatch delay under load:** a PT-FT with two
  leaves that ping a 1220-byte payload through it logged bursts of
  ``DECT_SCHEDULER_DELAYED_ERROR`` for the same repeating RA RX handle within a few
  milliseconds, usually followed by a failed Network Beacon TX. The scheduler found
  ``time_to_frame < 0`` for every queued occurrence, so the dispatch thread ran
  late. This is not a modem error. The delays seem to grow with the amount of data,
  but this is not verified, and the cause of the stall is not identified.
  Candidates are PDU encoding and security work on the same thread or work queue,
  log output, and a lock held by a slow print (the parent association status no
  longer prints under ``client_lock``).
  Use the error statistics (PERF-10) to measure, and to separate the causes:

  - Repeat the traffic test with and without ``dect mac status`` in the loop.
    Compare ``Scheduler dispatched N operations late, at most X ms`` with the
    traffic level and the SDU size.
  - The scheduler thread records the longest time an event waited in its queue,
    waited for the operation list lock, spent in a dispatch pass, in any other
    event and in one modem submission. For the longest late dispatch it keeps the
    wait of its event, the pass time so far, the previous event with its duration
    and its age, the operations pending in the modem and why the previous pass
    ended early (operation limit, empty in-flight pool or flow control).
    ``dect mac stats`` prints them under the late dispatch line. Read them as
    follows. A long event wait means the thread was blocked or preempted before
    the pass. A long pass or modem submit means the thread stalled inside it. A
    long list lock wait means another thread holds the list. A short event wait
    with a previous event that ended about as long ago as the delay means that
    no timer was armed. Deferral counts that grow with the load mean the
    dispatch limits delay due operations.
  - Still missing: the busiest work item of ``dect_phy_ctrl_work_q`` (DLC, RACH TX
    and HARQ workers share it with the control work).
  - Check the thread priorities of the scheduler, the control thread and the work
    queue, and what the log processing thread takes from them.
  - **Partially resolved (2026-12-13) — Mode 1 software AES cooperative starvation in plain RA:**
    In a 2-relay plain-RA Mode 1 soak, ``client_dlc_worker()`` (on cooperative
    ``dect_phy_ctrl_work_q``, ``K_PRIO_COOP(9)``) only yielded between Mode 1 software
    AES-128 CTR/CMAC PDUs (~2 to 4 ms each on the 64 MHz Cortex-M33) during SA bursts.
    With 2 HARQ processes in plain RA, it encrypted PDU #1, scheduled the RACH refill
    only 3.5 ms ahead (``DECT_PHY_MAC_CLIENT_REFILL_SCHEDULING_DELAY_US``), and
    immediately encrypted PDU #2 without yielding—starving higher-priority cooperative
    ``dect_phy_api_scheduler_th`` (``K_PRIO_COOP(5)``) for 6 to 10 ms (~40
    ``DECT_SCHEDULER_DELAYED_ERROR`` per 60 s chunk on ``leaf``). Fixed by yielding
    ``dect_phy_ctrl_work_q`` after each Mode 1 encrypted PDU in ``client_dlc_worker()``
    (both RA HARQ pipeline and SA burst) and in
    ``dect_phy_mac_cluster_beacon_harq_prepare_worker()`` /
    ``dect_phy_mac_cluster_beacon_harq_try_prepare_pt()``, yielding between queued
    modem events in ``dect_phy_ctrl_msgq_thread_handler()`` (``K_PRIO_COOP(8)``), and
    using ``DECT_PHY_MAC_CLIENT_REFILL_SEC_SCHEDULING_DELAY_US`` (8000 us) for Mode 1
    RACH refills (verified with ``test_secured_dlc_worker_yields_between_harq_pdus``
    and ``test_secured_rach_refill_uses_security_lead``, and on a 13-hour 2-relay
    plain-RA Mode 1 soak: **0 ``DECT_SCHEDULER_DELAYED_ERROR``** on all 4 devices,
    **216,495 / 216,495** UDP datagrams with **0.00 %** loss and **0** reordered).

  Corrective actions are not implemented. Decide on them from the measurements:

  - A late occurrence of a repeating operation is re-queued one interval later.
    If that is also in the past, it fails again, once for each missed occurrence.
    Skip to the first occurrence that is still reachable and report one failure
    with the number of skipped occurrences. Callers that count failures, such as
    the RA RX restart and ``rach_refill.late``, must then be checked.
  - Adapt the lead time of an operation class after late starts. The lead is
    static today, from the modem latency values. A larger lead only helps when the
    late start is caused by the submission path and not by a stalled thread, so
    this follows the measurement and is not a first step.
  - Move heavy work away from the scheduler dispatch and the control work queue if
    they turn out to share the stall.
- **TODO PERF-10 - Error statistics follow-ups:** ``CONFIG_DECT_PHY_MAC_SAMPLE_STATS``
  counts failed operations by operation and kind, scheduler late dispatches with the
  longest delay, overlap drops, CRC errors by transmitter, PDUs held back by the
  security TX counter gate, and discarded HARQ data. ``dect mac stats`` prints them,
  ``dect mac stats reset`` clears them, and ``dect mac status`` adds one summary
  line. Warnings of one kind are limited to one in two seconds. Remaining work:

  - Name the peer of every failed operation. Only HARQ operations of a PT name the
    parent. FT-side operations (RA response, HARQ response, data to PT, release)
    and the other PT operations (Keep Alive, association, DLC TX) do not.
    A handle-to-peer lookup is needed for them.
  - The CRC errors use the transmitter of the latest valid PHY header of the same
    operation handle. This is a guess when several transmitters share one RX
    operation. Verify it on target. The table keeps eight transmitters.
  - Keep the scheduler delay as a histogram, not only the maximum, and count the
    consecutive failures of one repeating operation.
  - Periodic failures. The pt-ft-2 log shows ``ERR_OP_START_TIME_LATE`` and
    ``ERR_RF_START_TIME_LATE`` about every 15 s, and RX CRC errors about every
    14.5 s with SNR around 22 dB and RSSI that matches the Release 1 child. The
    source of the period is unknown. With the statistics, find out which
    operations and which transmitter are involved, and whether the CRC errors
    are collisions on the shared RA resource between the children.
  - Record the error totals with each PERF-01 throughput result.
- **TODO PERF-11 - Avoid the encode work of a held-back PT PDU:** the PT builds and
  encodes the full PDU before the security layer refuses it with ``-EAGAIN``, because
  the TX counters must not run ahead of the oldest HARQ PDU in flight. The DLC work
  then retries every 5 ms on ``dect_phy_ctrl_work_q`` and encodes the 1220-byte payload
  again each time, for about 200 to 400 ms per burst in the logs. Only the FT side
  checks ``dect_phy_mac_security_tx_draining()`` before it builds a PDU.
  Check the same condition on the PT before the encode, and retry when HARQ feedback or
  a discard frees the pipeline instead of polling. The held-back PDUs are counted by
  reason in the statistics (resync wait, previous HPC, replay window), so the reason
  that dominates under load shows what limits the pipeline.
  This is flow control, so no PDU is lost, but the wait adds latency and load.
- **TODO PERF-12 - Raise the PT-FT relay throughput:** measured on 2026-12-02 (see
  `TESTING_throughput.rst <TESTING_throughput.rst>`_): a PT-FT carries 150 kbit/s uplink
  and 105 kbit/s downlink through one hop, which is about 35% of the 430 kbit/s of a single
  PT link. A PT-FT sending its own data to the parent, with no child, reaches 150 to
  185 kbit/s, so the bottleneck is the relay's upstream hop and not the downstream hop.
  The relay has one radio and shares it by time: its own cluster receives random access in
  a share of the beacon period and its PT side sends to the parent in the rest
  (``cluster_relay_phase_apply()``, ``cluster_relay_fill_limit()`` and
  ``CONFIG_DECT_PHY_MAC_SAMPLE_RELAY_CLUSTER_SHARE_PERCENT``). With the default share of 50%
  the own RA validity is about 40% of the frames (computed from the formulas, not read from
  the device), and the upstream hop gets about the rest. Both hops then run at about 40% of
  the single-link rate, which matches the measurement.
  Because both hops use the same radio, a single relay cannot exceed about half of the single
  link rate (about 215 kbit/s) with this scheme, so the gain from tuning the split is at most
  about 40%. A larger gain needs a higher single-link rate (see PERF-07 and the
  items below), because it scales both hops.
  Measured: ``--rach_repetition 2`` on the relay lowers the uplink to about 117 to 130 kbit/s.
  ``client_rach_refill_enabled()`` is true only for a PT, not for a PT-FT. An experiment
  that enabled it for the PT-FT (the refill ran: 686 scheduled, no enqueue failures, no
  late starts) did not change the PT-FT uplink (146 to 148 kbit/s at 300 kbit/s and
  1 Mbit/s offered, no child). The upstream hop is therefore limited by the airtime that
  the relay keeps for its own cluster (the RA receive window runs even without a child),
  the parent tracking window and the beacons, not by the pipelining. The experiment was
  reverted. It was repeated on 2026-12-04 together with the fix of PERF-15 and then it
  did help (see ``Implemented (2026-12-04)`` below).
  The own cluster of a relay now stays clear of the random access resource of its parent
  (``dect_phy_mac_nbr_bg_scan_parent_ra_block_get()``, untested on target). Before, the
  own RA windows and the upstream exchanges could overlap in time, so the relay lost
  RA windows to its own upstream traffic. With the parent resource kept clear, the own
  validity takes all the free time instead of the configured share. A parent that
  receives in the whole period (a root FT with a full RACH) leaves no room, and the
  share applies as before.
  **Implemented (2026-12-02):**

  - PT uplink packing (``CONFIG_DECT_PHY_MAC_SAMPLE_PT_DLC_PACKING``): the DLC worker of
    a PT and of a PT-FT puts the next queued SDU, or its first segment, into the room that
    is left in the PDU (``dlc2_*`` in ``struct dect_phy_mac_rach_tx_params``, a second data
    IE in ``dect_phy_mac_client_data_pdu_encode()``). The PDU of the tail of a 1220-byte
    SDU is then filled with the start of the next SDU. The single-link uplink rose from
    430 to 497 kbit/s, and ``dect mac status`` counts the packed PDUs.
  - A cluster beacon period of 1000 ms on the FT and on the relay. The fixed time per period
    (parent tracking window, beacons, the end of the RA window) is then shared by twice as
    many frames. The relay uplink rose from 150 to 180 kbit/s and the downlink from 105 to
    about 140 kbit/s. A period of 2000 ms was worse (a burst of two seconds exceeds the queue
    limits).
  - The relay share was tried at 40, 50 and 65 percent. It changed the result little
    (downlink 126, 143 and a failed run), so the default of 50 stays.
  - :file:`overlay-phy-mac-relay.conf` for a relay that runs no zperf or iperf3: larger MAC
    heap (45056 bytes) and DLC queues (28 SDUs, 32768 bytes) paid for by fewer network
    buffers. With 1000 ms the uplink then carries 197 kbit/s with no loss at 200 kbit/s
    offered, where the default relay lost data at 180 kbit/s.

  **Implemented (2026-12-04):**

  - The refill, the exchange plan and the packing of the PT run also on a PT-FT
    (``client_rach_refill_enabled()`` no longer needs a plain PT). The upstream hop of the
    relay then sends two exchanges in a frame, like a PT. A refill exchange no longer
    reserves two frames for its response in the parent occasion check
    (``dect_phy_mac_client_parent_occasion_check()``, only a plain RA TX does), because the
    exchange has its own feedback window. On the test bed (FT, relay and leaf PT, response
    window 2, 1220-byte datagrams, 10 s runs, 500 to 700 kbit/s offered) the uplink through
    the relay rose from 193 kbit/s without the refill to about 290 kbit/s with it and
    to about 315 kbit/s with the changed occasion check.
  - The relay is time-shared, and the data of its child waits in its queue to the parent
    while the relay receives in its own RA window, because it sends upstream only after
    that window. With a cluster beacon period of 1000 ms the leaf filled the queue to the
    flow control level (50% of 32768 bytes) in about 16 frames, got Memory Full and waited
    for the rest of the window, so one beacon period moved about 16 kbytes. The throughput
    profile of a PT-FT therefore uses a beacon period of 500 ms (two cycles for each
    second), the flow control level of the relay overlay is 70%, and the queue of the relay
    is 32 SDUs and 36864 bytes in a heap of 49152 bytes (the RAM comes from 4 DLC RX contexts
    instead of 6). The uplink then carries 372 kbit/s on average (302, 369 and 376 kbit/s
    at 300K, 500K and 700K offered). A level of 80% gave the same rate with 11 lost
    datagrams and 90% lost data in the relay (queue full and heap above 85%), so 70% stays.
    A period of 250 ms is rejected by the settings.
  - The values of the throughput profile depend on the device type (see PERF-15) and are
    applied when the profile or the device type is written.

  Remaining candidates:

  - Make the split adaptive. Shrink the own RA validity while no child sent data for some
    beacon periods and grow it when a child does, so that a relay without child traffic gives
    all the time to its upstream traffic.
  - Pack two PDUs into one parent RA window (the PERF-07 follow-up), if timing allows.
  - Make 1000 ms the default cluster beacon period of a throughput profile for a Mesh with
    relays, and check the effect on the paging latency (the round trip through a relay is
    about 2 s with 1000 ms).
- **TODO PERF-13 - Backpressure instead of loss at a relay:** at an offered load above the
  relay capacity the relay drops data after it acknowledged it. At 180 kbit/s offered, 78%
  of the datagrams were lost, the relay MAC heap (36864 bytes) was exhausted (peak 36532
  bytes, 641 allocation failures) and its DLC queue to the parent was full (1604 rejects).
  The MAC acknowledges a PDU of a child before ``route_forward()`` queues the SDU for the
  parent, and a failed forward (``Routed data to next hop ... failed: -105`` or ``-12``) is
  only logged. Check the room in the parent queue and the heap before the HARQ feedback of
  a child PDU, and withhold or delay the feedback below a watermark. Check first that
  such feedback does not lower the MCS of the child (the link adaptation counts consecutive
  NACKs, ``LINK_NACK_DOWN_THRESHOLD``) and that a retry of the child stays within the HARQ
  retransmission limit. Bigger queues only delay the loss. The heap holds the queue of
  24 SDUs (24576 bytes) and the HARQ, RX and scheduler buffers, so size the queue limits
  from the heap size.
  After an overload the relay needed some tens of seconds before it answered pings again.
  Measure that recovery time and the cause (queued data of the child and of the relay).
  **Implemented (2026-12-02):** a send of the network stack (``send()`` in
  ``dect_phy_mac_sample.c``) that finds the MAC queue or heap full waits up to 200 ms in
  steps of 5 ms, outside the driver lock, instead of dropping the SDU at once. MAC threads
  and the control work queue still get the error at once. The TX packet pool of the stack
  then fills and the application meets the radio limit (the zperf client stops with a send
  error), instead of the SDU being lost after it was accepted. ``dect mac status`` shows the
  waits, the longest wait, the sends that gave up and the TX data buffer pool (free and
  high-water mark). The first failure of each second is logged with the failure count.
  A downlink at 150 kbit/s offered through a relay lost 3% (21% before). The loss at the
  relay itself, after the acknowledgment of a child PDU, is not removed.
  **Implemented (2026-12-03), uplink flow control:** the MAC cannot withhold the feedback,
  because the modem sets ACK and NACK of the HARQ response. The standard has no explicit
  flow control for DLC service type 1 (TS 103 636-5 V2.1.1, clause 5.2.6, only the implicit
  HARQ feedback). The explicit window and the ARQ Feedback IE belong to CVG service types 3
  (window, ACK only) and 4 (window, ACK and NACK) (TS 103 636-5 V2.2.1, clauses 6.2.2.5,
  6.2.2.6, 6.2.9 and 6.2.10), which are end to end and not implemented. The
  MAC level mechanism is the Radio Device Status IE (TS 103 636-4 V2.2.1, clause 6.4.3.13)
  from an FT: status flag Memory Full tells the PT that the FT is not able to process any
  new MAC PDU for the given duration. A relay puts this IE into its HARQ responses without
  data (also the secured ones) while its DLC queue to a parent is at or above
  ``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HIGH_PERCENT`` of the SDUs or bytes, or while the
  MAC heap is 85% full. The duration is ``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HOLD_MS``
  rounded up to a duration of Table 6.4.3.13-1. A PT holds the new data PDUs to that FT for
  the duration (the DLC worker and the direct send path), and a status of normal operation
  ends the hold. The queue of the PT then fills, and the sender of the PT meets the limit
  through the L2 TX wait.
  Layout, verified against Figure 6.4.3.13-1 and Table 6.4.3.13-1 of TS 103 636-4 V2.2.1
  (2026-05, same in V2.1.1): bit 0 (the most significant bit of the byte) is reserved, bit 1
  is the Association bit, bits 2 and 3 are the Status flag and bits 4 to 7 are the Duration.
  As byte values: Association 0x40, Status flag in bits 5 and 4, Duration in bits 3 to 0, which
  is also how the modem MAC encodes it (``dect_mac_radio_device_status_ie.c``). The IE is a
  1-byte short IE (MAC extension 11, length bit 1, IE type 00001 of Table 6.3.4-4), so the
  multiplexing header is 0xE1.
  Known gap: this driver always writes the reserved bit and the Association bit as 0 and
  ignores them on reception, see `Known layer and profile gaps`_ (the PT does not
  (re-)associate when the bit is set).
  The modem MAC (reference) does it as follows, and this driver differs in the points below.
  The modem MAC stalls when its MAC PDU buffer pool is empty or when the host reports memory
  full (the buffered received SDUs for the host reach a limit, with a hysteresis). It then
  sends Memory Full with the duration unknown in every cluster beacon and in a HARQ response
  without data, sends Back to Normal once in a cluster beacon when the stall ends, does not
  page, does not allocate a buffer for a received PDU that asks for HARQ feedback and does
  not start new data transmissions. It uses the status of a received IE only to report the
  neighbor state, so a modem MAC PT does not hold its own transmissions on a Memory Full of
  its FT. This driver differs: it sends the IE with a finite duration only in HARQ responses,
  it has no Back to Normal and no beacon IE, and a PT holds its new PDUs.
  ``dect mac status`` shows, for a relay, the SDUs forwarded, the SDUs dropped after the
  acknowledgment (queue full, memory, other) and the flow control IEs sent, and for a PT
  the number of holds.
  Measured on 2026-12-03 (relay overlay, beacon period 1000 ms, 1220-byte datagrams, leaf to
  FT through the relay): uplink 180K and 200K offered, 0 loss. At 220K offered the leaf lost
  13% to 18% of the datagrams, none of it in the relay (0 SDUs dropped after the
  acknowledgment). The cause was the Mesh route of the relay: the relay under load did not
  hear the Cluster Beacon of its parent for 12 s (the candidate lifetime of three times the
  longest beacon period), declared the route lost (``Mesh route to sink ... lost``), and
  advertised cost 255 in its own beacon. The leaf withdrew the route
  (``Mesh parent ... withdrew its route``) and its sends failed at once with ``-114``
  (``ENETUNREACH``) for about 3 s, and those datagrams were lost without a send error to
  zperf. ``dect_phy_mac_mesh_parent_heard()`` now refreshes the candidate of the associated
  parent on every PDU that the parent sends. After that, uplink at 220K (two runs) and 300K
  offered gave 0 loss and 0 SDUs dropped in the relay, with 167 to 168 kbit/s received
  (the flow control holds the sender to the rate of the relay).
  Downlink 120K and 150K offered, 3% loss, equal to the SDUs that the relay dropped after the
  acknowledgment because its queue to the child was full (7 of 222 at 150K). The standard has
  no Memory Full indication from a PT to an FT, so a relay cannot use this IE for the
  downlink. The modem MAC avoids this loss at the receiver: while it is stalled it does not
  allocate a buffer for a received PDU that asks for HARQ feedback, so the PDU is not
  acknowledged and the FT retransmits. This driver cannot do that, because the modem fills
  the RX data and the feedback of the HARQ response.
  Downlink flow control at the relay is implemented as an opt-in hold
  (``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_DL_HOLD_MS``, off by default): while the DLC
  queue to a child is at or above the high mark, the relay delays the Keep Alives that answer
  paging, carry HARQ feedback or poll for data, for at most the configured time at once.
  The parent did not retransmit or reset because of the late feedback. Measured on the test
  bed (leaf behind the relay, 1220-byte datagrams, 10 s runs, received rate at 120K, 150K
  and 200K offered): without the hold 121, 143 and 145 kbit/s, 0, 6 and 12 datagrams lost,
  of which 7 were dropped in the relay after the acknowledgment; with a hold of 40 ms 98,
  110 and 106 kbit/s, 1, 12 and 17 lost, 0 dropped in the relay; with 100 ms 86, 94 and
  88 kbit/s, 3, 12 and 18 lost. The hold removes the drop in the relay, but the sender at the
  FT then drops the datagrams (``CVG DLC send failed: modem TX (-105)``) and the downlink
  rate falls by about 25%, so the hold is off by default. Downlink loss at an overload is
  tail drop at the FT, as at any IP router. A lossless downlink needs an end-to-end window,
  see PERF-14.
  **Implemented (2026-12-10), burst-mode uplink flow control and relay forwarding tuning:**
  in scheduled-access burst mode (``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS`` with HARQ
  off) there are no HARQ responses, so a congested relay previously had no channel to send
  the Radio Device Status IE (TS 103 636-4 V2.2.1, clause 6.4.3.13, Figure 6.4.3.13-1 and
  Table 6.4.3.13-1). ``cluster_sa_dl_work_handler()`` now tracks per-PT hold state while
  ``dect_phy_mac_route_upstream_congested()`` is true: it piggybacks the 1-byte Radio Device
  Status IE (``Memory Full`` with duration ``CONFIG_DECT_PHY_MAC_SAMPLE_FLOW_CONTROL_HOLD_MS``
  rounded up to Table 6.4.3.13-1, refreshed every half hold interval) onto burst downlink
  data PDUs (reserving 2 bytes of header overhead), or sends a standalone 1-slot unicast
  burst downlink PDU when no downlink user data is queued. Once congestion clears, it sends
  ``Normal operation`` (duration 0) so the PT resumes immediately. Enqueueing into a
  congested parent queue wakes ``cluster_sa_dl_work`` at once through
  ``dect_phy_mac_cluster_beacon_sa_dl_wake()``. All burst-mode flow control and downlink
  wakes stay under ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS`` so random-access operation
  is unchanged.
  Relay forwarding buffers and threading were also adjusted:

  - :file:`overlay-phy-mac-relay.conf` raises ``CONFIG_DECT_PHY_MAC_SAMPLE_HEAP_SIZE`` to
    53248 bytes, raises ``CONFIG_DECT_PHY_MAC_SAMPLE_DLC_RX_CONTEXTS`` to 6 for concurrent
    UL/DL reassembly, and sets ``CONFIG_DECT_PHY_MAC_SAMPLE_DLC_TX_QUEUE_MAX_BYTES`` to 32768
    bytes so one full TX queue still leaves about 20 KB of MAC heap headroom.
  - ``dect_phy_mac_dlc_rx_receive_alloc()`` allocates ``struct dect_phy_mac_dlc_rx_result``
    from the MAC heap only when an SDU completes, sized to the actual SDU length rather than
    pre-allocating 1556 bytes on every fragment.
  - ``dect_phy_ctrl_msgq_th`` runs at ``K_PRIO_COOP(8)`` (one level above
    ``dect_phy_ctrl_work_q`` at ``K_PRIO_COOP(9)``, still below ``dect_phy_api_scheduler_th``
    at ``K_PRIO_COOP(5)``) so modem RX and op-complete events drain and release MAC heap
    buffers ahead of queued work.
  - ``client_dlc_enqueue_wait()`` skips the 200 ms sleep loop when called on
    ``dect_phy_ctrl_msgq_th`` (checked with ``dect_phy_ctrl_is_msgq_thread()``) so forwarding
    a child SDU into a full parent queue never stalls modem event dispatch.
- **TODO PERF-14 - Lossless downlink (end-to-end flow control):** at an offered downlink
  above the capacity of the path (about 145 kbit/s through one relay on the test bed) the
  FT drops the datagrams at its own queue, and the relay can still drop SDUs after the
  acknowledgment when its queue to the child is full. The standard solves this above the
  MAC: CVG service type 3 (transmission window controlled by ACK only messages, with the
  lifetime timer) or service type 4 (window, ACK and NACK, ARQ), clauses 6.2.2.5, 6.2.2.6,
  6.2.9, 6.2.10 and 6.2.11 of TS 103 636-5 V2.2.1. The window is end to end between the
  CVG entities of the sender and the receiver, so a relay forwards the SDUs and the ARQ
  Feedback IEs without parsing them. Needed: the Data EP IE segmentation fields and the ARQ
  Feedback IE (clause 6.3), the window and the lifetime in the host L2 CVG, a service type
  negotiation or configuration per peer and End Point, a decision on how the window
  interacts with the MAC queue sizes, and the receive side buffering for the retransmissions.
  Test on the relay test bed with the downlink at 150K and 200K offered: 0 datagrams lost
  at the FT and in the relay, and the received rate stays at the path capacity.
- **TODO PERF-15 - Fill the random access window (single link at 1 Mbit/s):** the single
  PT-FT link carries 497 to 499 kbit/s uplink at 1 Mbit/s offered, where the modem MAC
  reaches about 1 Mbit/s. The airtime statistics (``dect mac stats``, measured 2026-12-03,
  throughput profile: RA start subslot 12, length 14 slots, maximum RA transmission 8 slots,
  repetition 1 frame, response window 15, ``harq_feedback_rx_delay_subslot_count`` 4 and
  ``harq_feedback_rx_subslot_count`` 18) show where the time goes:

  - The FT reserves the RA window in every frame: ``RA RX`` 55.6% of the time (95 to 100
    windows per second of 14 slots). This is the offered capacity.
  - The PT sends exactly one exchange (TX and HARQ feedback window) per window: 1008 ``HARQ``
    operations in a 10 s run, 6.1 ms each, 14.4% of the time of the PT. That is one PDU per
    frame.
  - A PDU carries at most 700 bytes (5600 bits, the largest TBS of the table in
    ``dect_common_utils.c``: 4 slots at MCS 4), so 100 PDUs per second give about
    560 kbit/s at most and 499 kbit/s measured (about 624 bytes per PDU with the headers).
    More than 560 kbit/s needs more than one PDU per frame.
  - One exchange reserves the TX of about 3.5 slots plus 2 subslots response delay plus 18
    subslots of feedback RX, about 29 subslots, which is the whole window of 28 subslots. The TX is
    about a quarter of it, and no second exchange fits (``packed`` stays 0). Sending 700
    bytes takes 8 subslots at MCS 4, and the data-less HARQ response of the FT needs one or
    two slots, so the feedback window is 18 subslots only because the PT listens for the whole
    advertised response window (value 15 means 16 subslots, TS 103 636-4 V2.2.1 clause
    6.4.3.4) and not for the response that it needs.
  - On the relay the same holds for the upstream hop: with 168 kbit/s uplink only 39.8% of
    the radio time was reserved, of which the own RA window was 28% (it is reserved also
    without a child, 29.7% idle) and the upstream exchanges 10%. 60% of the time was not
    reserved by anything.

  The limit is therefore the number of exchanges per frame and not the window length.
  Candidates, in the order to try:

  - Advertise a shorter response window (``--cluster_rach_resp_win``) and make the PT
    feedback RX window follow the advertised ``response_win`` of the parent (it is decoded
    in ``ra_ie.response_win`` and not used for the RX duration today) instead of the fixed 18
    subslots. A window of 4 to 6 subslots shortens one exchange by about 12 subslots.
    The FT data in a response is then limited to the window (about 2 to 3 slots, 230 to
    350 bytes at MCS 4), so the downlink in responses falls: measure both directions.
  - With a shorter exchange of about 15 subslots, place two exchanges into one RA window
    (the ``packed`` admission of PERF-07 exists) and widen the window if needed (start
    subslot and ``--rach_length_slots``, up to 36 subslots when the window starts at
    subslot 8). The target is two full PDUs per frame, about 1 Mbit/s.
  - Shorten the response delay of a HARQ exchange. The modem MAC
    (``dect_sw/mac/scheduler/dect_mac_scheduler_rach.c``) sizes a RACH TX and its response
    window as TX length + ``rach_window_delay_subslots_get()`` + the minimum response window,
    where the delay is ``DECT_MAC_RA_RESPONSE_DELAY_FAST_HARQ_SUBSLOTS`` (2 subslots) when
    HARQ is used and ``DECT_MAC_RA_RESPONSE_DELAY_SUBSLOTS`` (4) otherwise
    (``mac/common/dect_mac_common.h``). Here the FT answers 4 subslots after the end of the
    RA TX (``DECT_PHY_MAC_CLUSTER_BEACON_RA_RESP_DELAY_SUBSLOTS``) and the PT reserves the
    envelope of 4 plus the feedback count. A 2 subslot delay for HARQ saves 2 more subslots
    for each exchange, and the minimum response window saves most of the 18.
  - Verify that the FT response (data-less HARQ, HARQ with data) always ends inside the
    shorter window, and that a response that the PT misses does not make the HARQ process
    wait for the watchdog.

  **Implemented (2026-12-04):**

  - Root cause of the missing second exchange of a frame pair: the FT did not restart the
    RA receive operation after a response in the last 210 ms before each beacon.
    ``last_tx_frame_time`` is set when the modem accepts the beacon, which is before its
    transmission, and ``dect_phy_mac_cluster_beacon_frame_start_get()`` returned 0 for a
    time before it. The restart then computed an empty window and the second exchange of
    each pair (one exchange every 5 ms) was never received. The function now returns the
    frame of the previous beacon period (``test_restart_before_last_beacon_frame_uses_previous_period_grid``).
  - The throughput profile depends on the device type. The FT uses the response
    window 8 and the PT-FT the window 8 as well (2 until the chain measurements with the short
    feedback RX of 2026-12-04). Both use the RA window from subslot 2 with 22 slots
    (two exchanges of a PT fit into the window) and the contention window ``cw_min`` 0. The beacon period is 1000 ms for the
    FT and 500 ms for the PT-FT. A PT keeps the values of the profile (response window 15,
    start 12, ``cw_min`` 1). Measured on one link (leaf PT to the FT, 1220-byte datagrams,
    10 s, 1 Mbit/s offered): 577 kbit/s with ``cw_min`` 1 and 948 to 981 kbit/s with ``cw_min`` 0.
    A beacon period of 500 ms gave 914 to 921 kbit/s, so the FT uses 1000 ms.
  - Trade-off of the response window, FT with ``cw_min`` 0, uplink at 1 Mbit/s and downlink
    at 500 kbit/s offered (kbit/s received): window 2 gives 948 and 49, window 5 gives 524 and
    103, window 8 gives 475 and 275, and window 15 gives about 311 downlink. The response
    window limits the FT data in a response and the HARQ feedback of the PT. A repeat on
    band 2 (``dect_chain_test.py --relays 0 compare``) gave 917 and 49 for window 2, about 500
    and 325 for window 8, and the same for window 15. The FT of the throughput profile uses
    window 8, because a downlink of 49 kbit/s is not usable. Use ``--cluster_rach_resp_win 2``
    after ``--profile throughput`` for an uplink-only use.
  - Short feedback RX (untested on target). With the response window 8 the second exchange
    of an RA window never fitted (``packed`` grew by 1128 with window 2, 391 with window 4,
    393 with window 6 and 2 with window 8 in one comparison run), because the PT listened to
    the whole window of 11 subslots after every exchange. A PT with
    ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_PIPELINE`` now listens only
    ``DECT_PHY_MAC_CLIENT_HARQ_FEEDBACK_MIN_SUBSLOTS`` (6) after a data exchange when more data
    is queued behind it and the last FT response reported no buffered data
    (``client_rach_fb_short_wanted()``). The packed start of the next exchange is computed
    from that shorter end. Polls, Keep Alives, retransmissions of exchanges that had the full
    RX, and the last queued data keep the full RX, so the FT data in the response window
    still arrives. This follows the modem MAC, which uses the minimum response window for a
    RACH exchange and extends it only when the RA resource has room.

- **TODO PERF-16 - Contention window of the throughput profile (revisit after the downlink
  is fixed):** the throughput profile of the FT and of the relay (PT-FT) advertises
  ``cw_min_sig`` 0, so every PT of the cluster sends with no random back-off. That fits a
  benchmark with one PT behind each FT or relay, but a network with many devices on one FT
  collides at the first position of the RA window. In addition,
  ``dect_phy_mac_rach_collision()`` doubles ``CW_CURRENT`` from ``MAX(CW_CURRENT, CW_MIN)``,
  and doubling 0 stays 0, so a PT never backs off after a collision when the FT advertises 0
  (ETSI TS 103 636-4 V2.2.1, clause 5.3.4 doubles ``CW_CURRENT`` up to ``CW_MAX``).
  To do:

  - Use the default ``cw_min_sig`` for the FT and the relay in the throughput profile and
    measure the cost on one link (577 kbit/s with ``cw_min`` 1 against 948 to 981 with 0,
    measured before the short feedback RX, so measure it again).
  - Done 2026-12-04, untested on target: the doubling starts from at least one step
    (``DECT_PHY_MAC_RACH_CW_STEP``, 8), so that a PT recovers from collisions also when the
    FT advertises 0. Without a collision ``CW_CURRENT`` stays at ``CW_MIN``, so a signalled 0
    still means no back-off.
  - Done 2026-12-04: ``dect_chain_test.py --leaf2`` adds a second PT to the parent of the
    leaf. Measured on the chain (FT, two relays, two leaves on relay 2, 150 kbit/s offered by
    each leaf, 1220-byte datagrams, RA window 22 slots) with the relays and the FT at
    ``cw_min`` 0, 3 and 7: the two leaves together get 133, 173 and 165 kbit/s with 8, 14 and
    10% loss, against 306 kbit/s with one leaf. The back-off helps a little and does not scale
    with ``cw_min``. Every PT starts at the first possible position of the RA window and
    chains its second exchange straight after the first, so two PTs that follow the same
    beacon overlap. The back-off is at most 8 units of 83 us (``cw_min`` 1), against about 3.5
    slots for one data PDU. To do: place the TX of a PT in the RA window by a rule that does
    not always start at the first position, for example an offset of the PT from its own short
    RD ID or a draw over the whole window, and measure it with two leaves.
  - Found on the same run: with two children a relay ran out of DLC RX reassembly contexts.
    A segment that the sender discarded after a HARQ failure left its SDU incomplete, and the
    context stayed for ``DECT_PHY_MAC_SAMPLE_DLC_RX_TIMEOUT_MS`` (120 s), so all new data was
    rejected with ``-ENOBUFS`` and the relay forwarded 62 SDUs in 5 minutes. When no context is
    free, ``dect_phy_mac_dlc_rx_receive()`` now drops the oldest incomplete SDU, and the status
    shows how many it dropped. The relay then forwarded about 7600 SDUs in 10 minutes.

Default settings TODOs
~~~~~~~~~~~~~~~~~~~~~~

The defaults follow the ``dect_mdm`` driver for TX power (19 dBm), MCS (4),
band (1), region (EU), RSSI scan time (200 ms), cluster beacon TX power
(10 dBm), cluster max TX power (13 dBm), missed-beacon threshold (10), and
the RACH contention window (1/7) and response window (15). The balanced
profile uses a 2 s cluster beacon, 50% RACH allocation and app-core repetition
interval 4; the modem uses its supported FILL configuration.
Settings stored by an earlier build keep their values until the settings
are reset to the defaults.

- **TODO SET-01 - Decide the remaining default differences:** the following
  settings still differ from ``dect_mdm``. Some need a feature that isn't
  implemented yet.

  .. list-table::
     :header-rows: 1

     * - Setting
       - dect_mdm
       - dect_phy_mac_sample
     * - Max associated children
       - 20
       - 16
     * - Minimum RX sensitivity
       - -95 dBm
       - -100 dBm
     * - FT neighbor inactivity timeout
       - 1 800 000 ms
       - 1 800 000 ms
     * - Channel loaded threshold
       - 80 %
       - 0
     * - DLC SDU lifetime
       - 60 s (coded value 31)
       - infinity
     * - Discard release count
       - 1
       - 0
     * - Security
       - Mode 1
       - none
     * - Network beacon period
       - 2000 ms
       - 50 ms

Phase order
-----------

The implementation order has moved segmentation and shared radio coordination
ahead of security. The current dect_shell increment covers:

1. Cleartext data transfer and per-peer HARQ in both directions.
2. DLC service type 1, configurable beacon periods, and routed-traffic latency.
3. A radio admission/lifecycle backend shared with ``dect_phy_raw``.
4. Bounded arbitrary-phase parent recovery and an updated design review.
5. HARQ Mode 1 integration with real-crypto ARM tests and cleartext regressions.

The remaining dect_shell work includes modem-MAC interoperability testing and
secured radio deadline/stack qualification. Mode 1 now uses common per-peer
sequence/HPC state and one finalization and verification boundary. Its tests
cover the Security Info/MIC layout, reduced capacity and segmented traffic.
Additional HARQ processes per peer are tracked in PERF-02, with baseline
performance measurements proposed first; they are not part of this security increment.

The experimental driver extraction now starts before completion of interoperability
and security. The MAC is copied, not moved, to
``nrf/drivers/dect/dect_phy_mac_sample`` (see `Copy to the dect_phy_mac driver`_).
The dect_shell copy stays as it is for testing and experiments.
The driver now provides an independently built runtime, live L2 activation,
scoped persistent settings, binary packet delivery, asynchronous association and
cluster results, and Mesh-aware connection management. Native tests exercise the
public API chain down to a scripted libmodem boundary; hardware qualification and
modem-MAC interoperability remain separate.

The third stage is in the driver and focuses only on scheduled access (see `Scheduled access`_).
The first scoped delivery is **TODO SA-01** (one backbone hop, one allocation).
Scheduled access needs a common scheduler that knows every radio operation of the MAC, so the scheduler is designed first (see `Common scheduler`_), with the dect_shell scheduler as a reference.

Simultaneous FT and PT operation is a separate development track in dect_shell.
It brings the shared radio coordination part of `Common scheduler`_ forward, before the driver copy.
It does not depend on DLC segmentation or completion of all interoperability stages.
The proposed scope, dependencies, and implementation order are in `Simultaneous FT and PT operation`_.

Target architecture
-------------------

The MAC is split into modules that keep the same boundaries in dect_shell and in the later driver.

.. code-block:: none

   +--------------------------------------------------------------+
   | Upper interface: shell commands now, dect_net_l2 API later   |
   +--------------------------------------------------------------+
   | DLC: per-peer queues, service types 0 to 3, segmentation,    |
   |      reassembly, tx_occasion(max_bytes)                      |
   +--------------------------------------------------------------+
   | MAC procedures: beacon, association, paging, keep-alive,     |
   |      peer table (FT) and association data (PT)               |
   +--------------------------------------------------------------+
   | MAC PDU: header and IE codec, security (MIC, ciphering,      |
   |      HPC), HARQ process state                                |
   +--------------------------------------------------------------+
   | Radio access: scheduler integration, direct TX in response   |
   |      windows, modem event demux                              |
   +--------------------------------------------------------------+
   | nrf_modem_dect_phy                                           |
   +--------------------------------------------------------------+

The following execution context rules apply to all phases:

- The modem event handler (``dect_phy_ctrl_mdm_evt_handler()`` and the direct PDC callbacks) runs in interrupt context.
  Code there uses spinlocks, ``printk()``, and no blocking calls.
- Code that can block, such as PSA Crypto calls into TF-M, settings, and memory pools with waits, runs in the dect_phy ctrl thread or the ctrl work queue (``dect_phy_ctrl_work_q``).
- Time-critical responses, such as the random access response, are prepared ahead in thread context where possible, so the interrupt path only selects a ready PDU and submits it.

The peer state is one structure for each peer, on both FT and PT.
It holds the DLC queues, the security context, the HARQ processes, and the paging and access state.
In phase 1, these are ``struct dect_phy_mac_ft_assoc_pt`` on the FT and ``struct dect_phy_mac_client_association_data`` on the PT.
The current integration retains those role-specific structures and shares
security state through a separate bounded table keyed by peer long RD ID.
Merging the role-specific peer structures remains a possible later refactor.

Interoperability with the modem MAC
-----------------------------------

The modem MAC (MAC modem firmware v2.0.0 and later, used through the ``dect_mdm`` driver) is the reference peer.
The ``nrf/samples/dect/dect_shell`` sample runs it, so one DK with that sample and one DK with the DECT PHY shell sample make the test setup.

The first goal is data transfer without security, working in both directions in both role combinations:

- dect_shell FT with a modem MAC PT: the PT finds the cluster beacon and associates, the FT pages the PT and delivers data to it, and the PT's random access data reaches the FT.
- dect_shell PT with a modem MAC FT: the PT associates, the PT's random access data reaches the FT, and the FT's data reaches the PT after paging.

Security is left out of this goal, so that format differences in the beacon, association, Broadcast Indication, Keep Alive, and data PDUs are found before security makes them harder to see.
It is repeated with security after the security phase, with the same keys set on both sides (``settings_write`` on the ``dect_mdm`` side).

The modem MAC carries IPv6 over DLC and the convergence layer.
The modem MAC DLC locks each flow to the segmentation mode of its first received PDU and drops
later PDUs of the other mode (``dect_dlc_entity.c``).
dect_shell therefore sends all associated data with the DLC service type 1 header, including
complete SDUs, and never mixes service types 0 and 1 on a flow.

The modem MAC stops decoding a MAC PDU at the first IE type that it does not support.
ETSI TS 103 636-4 V2.2.1, clause 5.6, sets no order among IEs, so the cluster beacon places
the Source Routing IE after the Broadcast Indication IEs used for paging.

The modem MAC accepts only DLC IE types without routing (``0001`` and ``0011``).
The FT keeps the Mesh bit of the RD Capability IE from each association request.
Routing is Mesh operation (ETSI TS 103 636-5 V2.1.1, clauses 5.3.1 and B.1.3), so a child
without Mesh support gets downlink data without the routing header, and only data addressed
to it or to a group. Its own data has no routing header either; network L2 in the parent
relays that data in the name of the child, as described in `DLC dependencies`_.
The sample always sets its own Mesh bit, independently of the runtime Mesh setting.
The modem MAC does not act on a received Mesh bit. The sample PT keeps the Mesh bit of the
RD Capability IE in the parent's Association Response (ETSI TS 103 636-4 V2.2.1, clause
6.4.3.5). Toward a parent without Mesh support, such as a modem-MAC FT, it sends the data
that it originates without the routing header and does not forward relayed data, which
that parent would take as sent by the PT.

The modem MAC announces Release 1 and sends its Association Request without the Access Token
IE of the Beacon Nonce procedure (ETSI TS 103 636-4 V2.2.1, clauses 5.8.4 and 5.8.5).
The sample FT rejects such a request unless ``CONFIG_DECT_PHY_MAC_SAMPLE_ACCEPT_RELEASE1_WITHOUT_NONCE``
is on, see the Beacon Nonce limitations in `MAC security`_.

MAC security
------------

This section describes Mode 1 for the independent driver. The opt-in
``CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO`` implements ocrypto primitives,
IV construction and MIC/encryption helpers. With HARQ enabled, Mode 1 settings
connect them to live beacons, association, Keep Alive, release and data.
The first secured integration requires HARQ; non-HARQ security preparation
remains deferred. The benchmark remains available in either build.

Requirements from the spec
~~~~~~~~~~~~~~~~~~~~~~~~~~

The following points are taken from TS 103 636-4 and match the reference implementation:

- The MAC header type has a 2-bit ``security`` field with these values:

  - 0: not used.
  - 1: used, without a Security Info IE.
  - 2: used, with a Security Info IE as the first IE after the MAC common header.

- Security Mode 1 uses AES-128 for integrity and for ciphering.
  The reference uses ``EIA2`` (AES-CMAC) for integrity and ``EEA2`` (AES-CTR) for ciphering.
- The Message Integrity Code (MIC) is 5 bytes and is the last field of the MAC PDU (``DECT_MAC_COMMON_MIC_SIZE`` in the reference).
- The MIC is calculated over the whole MAC PDU before the MIC, including the MAC headers.
- Ciphering starts after the clear part, which is the MAC header type, the MAC common header, and the Security Info IE when present.
  The ciphered part includes the MIC.
- The IV (TS 103 636-4 table 5.9.1.3-1) is 16 bytes, in big-endian byte order:

  - Bytes 0 to 3: transmitter long RD ID.
  - Bytes 4 to 7: receiver long RD ID.
  - Bytes 8 to 11: Hyper Packet Counter (HPC).
  - Bytes 12 to 15: the 12-bit MAC sequence number in the most significant bits, with the rest set to zero.
    The AES-CTR block counter runs in the lower bits.

- The Security Info IE (TS 103 636-4 clause 6.4.3.1) is 5 bytes and carries these fields:

  - Security mode, where 0 is Mode 1.
  - Key index.
  - Security IV type: one-time HPC, resynchronizing HPC, or one-time HPC with HPC request.
  - A 32-bit HPC.

- The HPC and the 12-bit sequence number together make the IV unique.
  The HPC is incremented when the sequence number wraps.
- Each link has one shared bidirectional HPC and separate TX/RX sequence
  tracking. An authenticated resynchronizing HPC replaces the link HPC for
  future TX and RX. A one-time HPC applies only to the current PDU; it must
  not overwrite the shared link counter.
- Initial locally generated link/beacon HPCs use the cryptographic random
  generator. Local counter exhaustion fails explicitly rather than wrapping.

The following decisions apply to the first version:

- When security is on, all MAC PDUs are secured, as in the reference:

  - Cluster beacons carry a Security Info IE with a one-time HPC (``dect_mac_lrc_state_cluster_active.c``).
  - The association request carries a Security Info IE and the association response is secured (``dect_mac_neighbor_control_proc.c``).
  - Random access PDUs (Keep Alive, data) are secured.

- The on-air format must interoperate with the reference MAC, so its test vectors are mandatory.

Foundation checks against TS 103 636-4 V1.5.1 and the reference:

- Security Info uses two mode bits (Mode 1 is zero), two key-index bits and four
  IV-type bits, followed by big-endian HPC. IV types 0, 1 and 2 are supported;
  reserved modes/types are rejected. The codec handles the five-byte payload,
  not its MAC MUX header.
- Clause 5.9.1.2 requires AES-CMAC over the complete PDU excluding the MIC,
  truncated to five octets. NIST SP 800-38B truncation takes the leftmost bits.
- Reference beacon RX uses receiver long RD ID ``0xffffffff`` in the IV.
- Reference ciphering bypasses the common header and Security Info IE and
  encrypts the remaining payload, padding and MIC.
- The reference layer security tests mock the cipher and MIC. They verify
  procedure parameters, not cryptographic known answers. The new foundation
  suite instead uses NIST vectors and an OpenSSL-generated synthetic PDU.

Securing all PDU types is the initial interoperability policy. Actual
reference-peer exchanges and on-target timing are still required. Raw PDU
injection is rejected in Mode 1 rather than bypassing that policy.

Mode 1 TODOs (tracked as R2-07 in `Release 2 implementation TODOs`_; the code
marks each gap with ``TODO R2-07``):

- **Nonce exchange:** the Beacon Nonce and Association Nonce exchange and
  validation (TS 103 636-4 V2.2.1 clauses 5.8.4, 5.8.5, 5.9.1.1 and 6.4.3.19)
  are implemented, so association is bound to fresh nonces. The Data Nonce
  procedure is missing.
- **Other resynchronization PDUs:** a PDU with Resynchronizing HPC that is not an
  Association Request or Response is accepted with any HPC, so a captured one can
  roll the link HPC back until the next resynchronization. The standard defines no
  freshness proof for it, and the reference may randomize a lower recovery HPC.
- **HPC lifetime:** local TX beacon and link HPC ceilings are persisted in
  Zephyr ``settings`` (``dect_phy_mac_sample_sec/hpc``) in blocks of 4096,
  bound to ``own_id`` and an AES-CMAC tag of the configured keys, and refilled
  asynchronously on ``k_sys_work_q`` so TX never blocks on flash I/O (TS 103
  636-4 V2.2.1, clause 5.9.1.1). When ``CONFIG_SETTINGS`` is disabled, counters
  fall back to RAM-only random starts. Changing keys or local RD ID resets the
  persisted floor.
- **Keys:** only key index 0 is supported. RX drops other indexes, and there is
  no key set, key update or rekeying procedure. Keys are static settings.
- **Non-HARQ security:** Mode 1 requires ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ``;
  secured TX without HARQ is rejected.
- **Qualification:** restart, reassociation, nonce mismatch, HPC exhaustion and
  reference-peer interoperability on target remain untested.
- **Mode 1 throughput optimizations (TODO):** ``keyed_ctr()`` and ``keyed_cmac()``
  batch 8 AES-CTR blocks per Oberon call and use 32-bit word XORs. Remaining
  throughput opportunities on single-hop high-rate links (>750 kbit/s):
  (1) omit the 7-byte Security Info IE (and full-payload ``memmove()`` on TX/RX)
  on steady-state ``ONE_TIME_HPC`` PDUs using ``SECURITY_USED`` without IE
  (keeping the IE on beacons, ``RESYNC_HPC``, and every 64th PDU including
  every ``sequence 0`` HPC wrap for burst-mode recovery); requires a per-peer
  ``dect_phy_mac_security_overhead_for(receiver)`` API across the ~10 TX
  packing/padding call sites in ``dect_phy_mac_client.c`` and
  ``dect_phy_mac_cluster_beacon.c`` so plaintext padding matches the actual
  5-byte vs. 12-byte overhead (expected gain ~1 %, ~5.5 us per 700 B PDU);
  (2) evaluate hardware AES (CryptoCell CC310) if NS-to-S batching can beat
  software Oberon AES on Cortex-M33; and
  (3) increase FT RX drain / MAC heap headroom when MAC capture UART and Mode 1
  are both active.

In practice, Mode 1 provides AES-128 ciphering, MIC integrity, replay
filtering and nonce-bound association between peers with the same keys, but
not the lifetime guarantees of the full procedure.

Beacon Nonce, Association Nonce and replay protection
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

TS 103 636-4 V2.2.1, clauses 5.8.2, 5.8.4 and 5.8.5, bind an association to
beacons that the FT really sent. The nonces travel in the Access Token IE
(clause 6.4.3.19, 8-bit length option, 4 bytes, big-endian):

.. list-table::
   :header-rows: 1

   * - Mode
     - Beacon Nonce
     - Association Request
     - Association Response
   * - Security off
     - Counter in the Access Token IE of every beacon, from a random start
       (``CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_ACCESS_TOKEN``)
     - The PT copies the nonce of the beacon. The FT rejects a request without a
       recent nonce with cause 5 (security error).
     - No token. Clause 5.8.5 asks for the Association Nonce only when the
       request was ciphered.
   * - Mode 1
     - The HPC of the ciphered beacon, so the beacon has no token
     - The PT copies the beacon HPC into the token and sends the request with
       Resynchronizing HPC. The FT checks the nonce and the replay record below.
     - The FT returns the HPC of the request as the Association Nonce, also in a
       rejection. The PT accepts the response once, and only with the HPC of its
       last request.

Acceptance window. Clause 5.8.5, NOTE 1, leaves the number of earlier nonces to
implementation. The sample limits the age of a nonce instead of the count, because
the beacon period ranges from 10 ms to 32 s and a beacon is re-encoded more than
once for each transmission, so a count does not tell the age. The age is the larger
of ``CONFIG_DECT_PHY_MAC_SAMPLE_BEACON_NONCE_AGE_MS`` (10 s) and two beacon
periods plus one second: the next beacon is encoded when the previous one has been
sent, so a nonce on air is up to two periods old when the request arrives.
``dect_phy_mac_nonce.h`` keeps the window as marks of the first nonce and the last
time of a time step, so a nonce is accepted for the age plus at most one step
(age/16). A window has 32 marks of 12 bytes, 408 bytes in all, and an FT has two of
them, one for the plain-text beacons and one for the secured beacons. The times are
32-bit offsets from a base that moves forward before the offsets reach half of their
range, and a window whose marks are all older than the age is emptied when the next
nonce is issued. The window is cleared when the keys or the age change, and a restart
of the FT starts a new random counter. The request records of the FT are kept for as
many PTs as an FT can have associated, and the oldest one is replaced when they are
full.

What is covered:

- Beacon replay: a PT drops a beacon whose HPC is not above the last one of the FT
  (Mode 1).
- Replay of an Association Request in Mode 1: the FT keeps, for each PT, the Beacon
  Nonce and the HPC of the last accepted request, also after the PT has been
  released. It drops, before the link state changes, a request with a stale or
  unknown nonce, an older nonce, or the same nonce with an HPC that is not higher.
  A PT that has just booted has a lower random HPC, which is accepted with a newer
  nonce. A retry in the same beacon period has a higher HPC, so it is accepted.
- Replay of an Association Response in Mode 1: the response is used once. A replay,
  a response with another Association Nonce, and any PDU with a token that no
  pending request or beacon of the device explains, are dropped before the link
  state changes.
- Stale requests in both modes are rejected with the security error cause.
- Replay of other PDUs: the HPC and sequence number window of the link.
- A cluster start waits for the Association Release TX that the device scheduled
  when it left a parent, because both cannot be on air together.

What is not covered:

- Security off has no integrity protection: the nonce proves only that the PT has
  heard a recent beacon, and the request can be replayed or forged inside the
  window.
- A replayed resynchronization PDU that is not an association message, see the
  Mode 1 TODOs above.
- Replay state is in RAM: after an FT reboot the FT forgets its records, but it
  also starts a new random beacon counter, so old requests do not match. A PT
  reboot starts from a random HPC, which clause 5.9.1.1 forbids without
  persistence (R2-07).
- The record table has one entry for each possible peer. When it is full, an
  entry with an expired nonce is reused first, and then the oldest.
- A Release 1 peer, such as the modem-MAC PT of dect_mdm, sends no token. The
  FT rejects its request, as clause 5.8.5 says, with the security error cause. With
  ``CONFIG_DECT_PHY_MAC_SAMPLE_ACCEPT_RELEASE1_WITHOUT_NONCE`` the FT accepts a
  request without a token when the RD Capability IE of the peer announces Release 1,
  with or without MAC security, and answers without the Association Nonce. The
  option is off by default and
  :file:`samples/dect/dect_shell/overlay-phy-mac-mdm-compat.conf` turns it on. A
  request with a token is still checked, and a Release 2 peer must send one. The
  option allows the replay of a recorded request of a Release 1 peer, so use it
  only in networks that have such peers. The FT logs a warning for every request
  that it accepts this way, and ``dect mac status`` shows the RD Capability IE of
  each child and parent, and "Beacon Nonce: none" for such a child. This is
  project-specific behavior.
- The PT side towards a Release 1 modem-MAC FT is untested: this PT sends the
  token IE in its request, and a decoder that stops at an unknown IE would ignore
  the IEs after it.
- A keyed PT that hears a plain beacon, and a PT and FT in different security
  modes, are not supported.
- The Data Nonce of DWA operation is not implemented.
- A request that changes the operating mode of an existing association (setup
  cause "change operating mode") carries no nonce and is not checked.
- The FT sends one nonce counter to all PTs, so any PT that heard a beacon can
  use it. It is a freshness proof, not an identity proof.
- A PT does not check the freshness of a plain beacon, so it accepts a replayed
  beacon of an FT. With Mode 1 the beacon HPC check stops this.
- A change of the beacon period resets the nonce window, so a request that was
  prepared from an earlier beacon is rejected once, and the PT retries with a
  new nonce.
- The nonce is a project-defined counter in security-off mode, because clause
  5.9.1.1 defines the counters only for Mode 1.
- Nothing has been tested on target or against a modem-MAC peer: the unit,
  integration and security suites use a simulated modem, and a decoder that
  stops at an unknown IE would also hide the Access Token IE.

PDU layout and code changes
~~~~~~~~~~~~~~~~~~~~~~~~~~~

The secured MAC PDU has the following layout:

.. code-block:: none

   | type hdr | common hdr | [Security Info IE] | MUX hdr + SDUs ... | padding | MIC (5) |
   |<------------- clear ------------------->|<------------- ciphered ------------------>|
   |<------------------------- MIC input ----------------------------------->|

Implemented integration:

- ``dect_phy_mac_security.c`` wraps the existing header/MUX codec and crypto
  helpers. TX always includes a five-byte Security Info payload with a
  two-byte MUX header; RX accepts normal fixed/8-bit/16-bit MUX encodings
  and secured PDUs without an explicit HPC.
- PDU encoders reserve Security Info plus MIC before calculating transport
  size and padding. Client fragmentation and FT queue selection subtract
  the same 12-byte overhead before taking DLC data.
- ``dect_phy_mac_sec.c`` now supplies ``protect()`` and ``unprotect()`` helpers
  taking keys, IV and a caller-provided clear length. Length includes the
  reserved MIC. Authentication failure restores ciphertext and returns
  ``-EBADMSG``; successful RX leaves the MIC for the caller to exclude.
  The live adapter excludes MIC/Security Info before SDU decoding.
- ``dect_phy_mac_handle()`` and ``dect_phy_mac_direct_pdc_handle()`` decode the type
  and common headers, resolve the sender, and call ``dect_phy_mac_security_rx()``
  before decoding the SDUs.
  A PDU that fails the MIC check is dropped and counted. Direct reception
  records authentication in the event passed to the thread, so it is not
  decrypted or committed twice. Ordinary data is authenticated in the thread;
  unicast controls needing a direct response use the modem callback.
- FT downlink data is protected in the existing HARQ preparation worker.
  The radio callback copies prepared ciphertext or builds a short secured
  padding/release response. No non-HARQ large-data encryption fallback is
  used in that callback.
- Encoding returns the peer's security epoch with the ciphertext. HARQ checks
  it both when installing a prepared/new PDU and when selecting prepared/retry
  data. Resynchronization advances the epoch and flushes old HARQ state;
  a concurrent worker cannot install ciphertext from the previous epoch
  after that flush. Crypto remains outside spinlocks.

Per-peer security context
~~~~~~~~~~~~~~~~~~~~~~~~~

Each peer has a security context with the following fields:

- ``hpc``: shared link HPC, matching TS 103 636-4 clause 5.9.1.3 and the reference.
- ``tx_sequence``: own 12-bit sequence number towards this peer.
  The earlier global FT/PT sequence counters remain only for cleartext.
- ``rx_hpc``, ``rx_sequence`` and a 64-bit receive window: authenticated replay
  tracking. Beacon replay state is separate from unicast link state.
- ``resync_needed``: set when a MIC check fails or the peer requests an HPC, so the next TX to the peer carries a Security Info IE with a resynchronizing HPC.
- Counters: MIC failures, replays, and resynchronizations.

The following HPC rules apply, following ``dect_mac_neighbor_rach.c`` and
``dect_mac_neighbor.c`` in the reference:

- Initial association requests carry a resynchronizing HPC. Initial responses
  use sequence zero and increment the request HPC; the reference can omit
  Security Info in the response. Own initial responses include it.
- TX sequence zero increments the shared HPC. RX reset/zero and a sequence
  wrap larger than the reference's 200-sequence hysteresis increment it only
  after authentication. Out-of-order packets within the receive window are
  accepted once; duplicates do not increment the counter.
- Implicit-HPC RX also checks the current/pre-wrap counter when necessary:
  the reference snapshots the link HPC before its own TX. Each candidate
  must pass the complete MIC check before any state is committed.
- An authenticated one-time HPC never replaces the shared counter. An HPC
  request triggers resynchronization on the next TX. Authenticated
  resynchronization invalidates old HARQ TX and RX duplicate state.
- An authenticated duplicate is delivered only once. The existing HARQ
  process can ACK its current duplicate; an unrelated replay cannot become
  a successful MAC reception. The modem's automatic FT PHY ACK is CRC-based,
  not an indication that the MAC MIC passed. PHY feedback itself is not
  covered by the MAC MIC.

Replay protection is deliberately limited to the current epoch/lifecycle.
The reference randomizes the HPC during recovery, including values below the
previous counter. For interoperability, an authenticated resynchronizing HPC
is accepted as a new epoch even when lower. This resets the replay window;
it does not establish freshness against replay of an older authenticated
resynchronization. Association retirement, discovery reset and reboot also
remove receive history. Stronger cross-epoch/reboot freshness requires a
separate higher-layer design; it is not claimed by this implementation.

Contexts are bounded to the existing combined neighbor/child capacity.
Association retirement releases a peer context, and clearing discovery
releases beacon-only contexts. Unrelated settings updates retain counters;
key, local-ID or mode changes reset contexts while the driver is idle.
The zero-payload Security Info marker for partially plaintext signaling is
rejected in this first integration.

Keys
~~~~

Mode 1 uses two 128-bit keys: an integrity key and a cipher key.
The keys come from a higher layer and are not derived in the MAC.
This matches both the reference, where the mesh layer owns the keys, and the ``dect_net_l2`` API, which already carries them in ``struct dect_settings_security_conf`` (``integrity_key``, ``cipher_key``, and ``mode``) with ``DECT_SETTINGS_WRITE_SCOPE_SECURITY_CONFIGURATION``.

In dect_shell, the keys are set with new ``dect sett`` options and stored with the other dect_shell settings.
The key index in the Security Info IE is fixed to 0 until key rollover is designed.

Crypto backend
~~~~~~~~~~~~~~

The reference used the modem's ``l2crypto`` engine, which is not available on the application core.
The following options are available in NCS for the nRF91 Series application core, built with TF-M (``nrf9151dk/nrf9151/ns``):

- **PSA Crypto API through TF-M.**
  ``psa_cipher_*`` with ``PSA_ALG_CTR`` and ``psa_mac_compute()`` with ``PSA_ALG_CMAC``.
  In the current build, TF-M runs the crypto partition with the CC3XX (CryptoCell 310) and Oberon drivers (``CONFIG_PSA_CRYPTO_DRIVER_CC3XX``, ``CONFIG_PSA_CRYPTO_DRIVER_OBERON``).
  Imported keys can be kept in the TF-M key store. Existing settings and
  provisioning still expose key material in non-secure RAM; using PSA alone
  does not remove that exposure.
  Each PSA call is a non-secure to secure call, and a cipher operation with a caller-given IV needs several of them (setup, set IV, update, finish).
  PSA calls can't be made from interrupt context.
  The sample's minimal TF-M profile copies the inputs and outputs of each call through a 512-byte buffer, so one CTR update takes less than 256 bytes and one CMAC less than 512 bytes.
- **Oberon ocrypto, linked into the non-secure image.**
  ``ocrypto_aes_ctr_init()`` and ``ocrypto_aes_ctr_update()`` from ``ocrypto_aes_ctr.h``, and ``ocrypto_aes_cmac_authenticate()`` from ``ocrypto_aes_cmac.h`` (``nrfxlib/crypto/nrf_oberon``, with a Cortex-M33 build of the library).
  It is plain function calls with no secure calls and no locking, so it can run in interrupt context.
  The keys are in non-secure RAM.

The selected implementation and later alternatives are:

- The backend is behind ``dect_phy_mac_sec.c`` CTR/CMAC helpers, so it can be
  changed without touching the MAC.
- The current backend uses ocrypto, with keys in non-secure RAM, because the
  interrupt-context paths need it (see `Timing budget`_).
- Keep PSA as a later option for key storage, for example by importing the keys into PSA and running only thread-context operations through it, after the measurements show whether the secure call overhead fits.

Key storage and isolation
~~~~~~~~~~~~~~~~~~~~~~~~~

The current Mode 1 backend does not provide isolated key storage. The complete
L2 settings record, including both keys, is saved as plaintext in non-secure
NVS. Runtime settings, the security configuration and cached AES key schedules
also reside in non-secure RAM. Expanded key schedules are sensitive key material.
The shared ``dect sett -r`` command prints both keys, and the built-in default
keys are public test values. Extracting the shared network keys from one device
exposes traffic protected by those keys throughout that network.

Hardening must distinguish protection at rest from runtime isolation:

- Stop printing keys, avoid public defaults in deployed networks, and erase
  temporary key copies after provisioning. These reduce accidental exposure;
  they do not isolate the keys from compromised non-secure firmware.
- Production debug protection can restrict debugger access to flash and RAM.
  Consider both application and secure debug protection and the destructive
  device-recovery procedure. This is not a substitute for runtime isolation.
- TF-M persistent keys backed by Internal Trusted Storage, with authenticated
  encryption using a device-root key, can protect storage. Exporting those keys
  back into non-secure RAM for ocrypto would still leave runtime exposure.
- Non-exportable PSA keys require all operations using them to execute in secure
  context. Provisioning must also stop retaining keys in ordinary settings.
  Existing interrupt-context RX authentication and HARQ response fallbacks
  cannot call PSA through TF-M; those paths need a measured scheduling redesign.

The nRF9151 sample currently uses the minimal TF-M profile, without ITS/PS flash
partitions or TF-M builtin-key support. Enabling secure storage is not a single
Kconfig switch. The stock full-crypto SRAM layout reserves 88 KiB for secure RAM,
compared with the current 32 KiB, reducing application RAM by 56 KiB. The stock
crypto flash layout reserves 384 KiB for the secure image rather than 32 KiB.
These are reference-layout costs, not minimum requirements for a tailored
secure-storage service. A tailored TF-M profile, flash migration, provisioning
policy, memory measurements and radio-deadline qualification are required
before selecting isolated keys. CVG/CDD memory must be included in that budget.

Timing budget
~~~~~~~~~~~~~

The following paths are time critical:

- **FT data in the random access response window.**
  When the FT's response budget fits the normal window, the RA IE in the cluster beacon announces ``DECT delay`` 0: the response window starts 3 subslots after the end of the PT's request and is 16 subslots long.
  The budget is the RX stop and scheduled TX startup latencies of the active radio mode from the modem latency info, plus the minimum LBT, the submission guard and a measured allowance for processing and response airtime.
  The response also must end within one subslot after the RA resource, for the ``dect_mdm`` PT (see ``README.rst``).
  Otherwise, as with the standby radio mode of the ``power`` profile, the FT announces ``DECT delay`` 1: the window starts half a frame (5 ms) after the start of the request (ETSI TS 103 636-4 V2.2.1, clause 6.4.3.4).
  The request is up to 4 slots long (``Max RACH length: 4``), which is about 1.67 ms with 24 slots in a 10 ms frame.
  The PDC callback arrives after the request ends, so with ``DECT delay`` 1 at least about 3.3 ms remain for the MIC check of the Keep Alive, building the data PDU, and the modem TX lead time.
- **FT association response and PT keep-alive and data RX.**
  These have the same response window budget.
- **RX of data in the ctrl thread.**
  This path isn't tied to a radio deadline, but it must keep up with the RX rate.

The plan to stay within the budget is the following:

- Measure first. ``dect mac sec_bench`` measures ocrypto AES-CTR and AES-CMAC,
  one-shot and with the cached key schedules, and the keyed protect of a PDU,
  on 17, 50, 200 and 700-byte buffers using ``k_cycle_get_32()``. It reports
  minimum/average/maximum over 16 batches of 64 operations after a warm-up.
  Batching avoids zero-duration short operations on the 32768 Hz system timer;
  results are amortized costs, not single-operation worst-case ISR latency.
  With ``overlay-phy-mac-psa-bench.conf`` it also measures PSA AES-CTR (setup,
  set IV, update and finish) and AES-CMAC through the minimal TF-M profile.
  The design numbers are fixed after measurement, not estimated.
- The keys are expanded once when they change: the AES key schedules of both keys and the
  CMAC subkeys (RFC 4493). One-shot ocrypto calls expand the key on every call, which the
  one-shot ``sec_bench`` results put at about 45 us per call on the nRF9151, a large part
  of a short PDU.
- On the FT, secure the data PDU ahead of time in the ctrl work queue, when the beacon that pages the PT is encoded.
  The PDU is built for the PT's MCS and slot limit, ciphered with the next (HPC, sequence number), and stored in the peer.
  The Keep Alive handler in interrupt context then only checks the Keep Alive MIC (a short PDU) and submits the ready PDU.
  If the PT doesn't respond, the same ciphertext is sent at the next occasion, so the IV is never reused with different content.
- Check the MIC of short control PDUs (Keep Alive, association request) in interrupt context with ocrypto.
  Decipher and check data PDUs in the ctrl thread.

Failure handling
~~~~~~~~~~~~~~~~

The MAC handles security failures as follows:

- MIC failure on RX: drop the PDU, count it, and set ``resync_needed`` for the peer.
- Repeated-failure association release and a configurable threshold are deferred;
  the current integration counts failures and requests resynchronization.
- Cleartext association requests while security is on are dropped before SDU
  parsing. An explicit ``DECT_ASSOCIATION_REJECT_CAUSE_SECURITY_NEEDED`` response
  remains a possible later policy, not current behavior.
- Security off (mode none): the MAC behaves as in phase 1, and secured PDUs from peers are dropped.

Testing
~~~~~~~

The plan for testing security is the following:

- Implemented: known-answer tests for IV construction, AES-CTR and CMAC using
  NIST vectors, plus an OpenSSL-calculated secured PDU and tamper rejection.
  These execute the actual Oberon Cortex-M33 library under QEMU, not crypto mocks.
- Next: compare complete secured exchanges with a real reference-MAC peer.
- On target: association, ``rach_tx``, and ``ul_tx`` with matching keys, then
  mismatched keys (expect failed association or dropped data/MIC failures),
  recovery with matching keys, and a sequence wrap starting near 4095.
- Interoperability with a modem running the reference MAC, if one is available.

DLC segmentation
----------------

The dect_shell DLC can now carry SDUs of up to 1536 bytes across several MAC PDUs.
This accommodates a 1500-byte upper-layer packet and the current lower routing header,
but does not implement IP or CVG.

The design keeps the phase 1 entry point.
``dect_phy_mac_dlc_tx_occasion(queue, flow_ie_type, max_bytes, list)`` packs FT
responses. ``dect_phy_mac_dlc_tx_fragment()`` stages one parent-side fragment with
the client's fixed 16-bit-length MUX header. Both use the same segmentation logic
and include wire overhead in the supplied byte budget:

- Service type 1 segmentation is implemented; service types 2 and 3 (DLC ARQ) remain out of scope.
- The service-1 header carries a two-bit segmentation indication and ten-bit sequence number.
  Middle and last segments add a two-byte byte offset, matching the reference wire format.
- On TX, the DLC splits an SDU at the end of the available space and keeps the rest at the head of the queue with its offset.
- RX contexts isolate network, peer, flow, sequence number and routed status. Reassembly
  accepts out-of-order segments and identical duplicates, rejects conflicting overlaps,
  and only delivers a complete SDU. Context count, SDU size and lifetime are bounded.
  There are four contexts and a configurable 120-second default absolute lifetime
  (``CONFIG_DESH_DECT_PHY_MAC_DLC_RX_TIMEOUT_MS``). Duplicates do not extend it.
  This accommodates slow paging-only transfer without HARQ; congestion can still
  exhaust the lifetime. Routing runs only after complete reassembly.
- Mode 1 security is per MAC PDU: each segment is secured independently,
  with Security Info/MIC overhead removed before fragment selection.
- TX queues are limited by both SDU count and remaining byte count. Segments are selected
  from the actual occasion capacity, including MUX and DLC overhead. An occasion too small
  for even one payload byte leaves the queue unchanged. The parent TX worker retains its
  prepared fragment across transient admission failures; HARQ retains submitted packet bytes.
  Without HARQ, a staged fragment stays pending until its matching TX completion.
  Queue acceptance alone does not permit the next fragment to reuse that occasion.
  Failed completions retry the same fragment within a bounded budget; a missing
  completion cancels the operation and discards queued traffic with an explicit error.
  Accepted radio ownership still drains independently after local cancellation.

With random access only, the FT sends fragments in successive response windows.
HARQ feedback and Keep Alive continuation allow progress without paging for every fragment.
Without HARQ, later paging rounds provide the next occasions.
Scheduled access removes this limit, because the FT then sends in the PT's allocated slots.

The reference DLC is in ``mac/dlc/`` (``dect_dlc_encode.c``, ``dect_dlc_decode.c``, ``dect_dlc_entity.c``).

Segmentation is not a prerequisite for simultaneous FT and PT operation.
The first dual-role milestone can use SDUs that fit one admitted TX occasion, sent as complete
service type 1 SDUs.
The existing per-peer queues remain necessary; queue ownership and backpressure must be independent
for parent and child links.
Segmentation becomes necessary when the upper interface requires SDUs larger than the available
PDU capacity, including the planned 1500-byte IP packet support.
See `DLC dependencies`_ for the scheduling implications.

Random access contention
------------------------

The PT selects an RA opportunity after scheduler preparation, then draws a uniform
backoff from zero through CW_CURRENT, inclusive, using Zephyr's random generator.
Start positions are spaced by STF plus GI (two symbols for the supported numerology).
This follows ETSI TS 103 636-4 V1.5.1, clauses 5.3.1, 5.3.3 and 5.3.4, and the reference
MAC's ``dect_mac_scheduler_rach.c`` and ``dect_mac_neighbor_rach.c``.
The existing two-subslot receive-start guard and first-occasion background-scan exclusion
remain in effect. Backoff counts only the available portion of RA resources, carrying
remaining delay into later opportunities. A TX must fit the remaining resource and the
advertised maximum RACH TX length; it is not truncated to fit.
As in the modem MAC PT, the TX must also end at least the response delay (four subslots)
plus a minimum response (two subslots, or the advertised response window if shorter)
before the end of the RA resource, so that the FT's response fits in the resource.

CW_MIN is eight times ``cw_min_sig`` and CW_MAX is 256 times ``cw_max_sig``.
The FT advertises ``cw_min_sig = 1`` and ``cw_max_sig = 7``: CW_MIN is 8 and CW_MAX is 1792.
Previously it advertised a zero minimum and PT transmissions used a fixed offset:
simultaneous PTs could stay synchronized through every retransmission.
CW state is per association. Missing HARQ feedback after a confirmed successful TX
doubles CW up to CW_MAX; receiving ACK or NACK resets it to CW_MIN.
All PT RACH transmission paths draw backoff, including association, release and raw TX.
Peers advertising zero CW_MIN retain their signalled zero minimum.

This is not a claim of full random-access conformance: automatic association-response
retry and the ``dectRachResourceFailure`` timer/reassociation procedure are not implemented.
Non-HARQ transactions do not currently have the complete response-driven CW lifecycle.

The PT neighbor list in ``dect mac status`` shows ``Associated: yes`` only for an
established association with that neighbor's long RD ID, not a pending request.
Neighbor snapshots are copied before querying client state to preserve lock ordering.

HARQ
----

The goal is reliable delivery at the MAC PDU level with the modem's HARQ support.

Interoperability needs it.
The modem MAC PT sends all its data PDUs with HARQ (type 2 PHY header format 000) and only MAC control PDUs (association and release) without it.
The PT doesn't follow the HARQ configuration that the FT gives in the association response, and HARQ can't be turned off on the modem MAC side, because the minimum is one HARQ process.
Without HARQ feedback from the FT, the PT retransmits each PDU until its retransmission limit and then releases the association with a bad radio quality cause.

HARQ is behind ``CONFIG_DESH_DECT_PHY_MAC_HARQ`` (enabled by default) and follows the modem MAC (``mac/neighbor/dect_mac_neighbor_harq.c`` and ``mac/neighbor/dect_mac_neighbor_rach.c``):

- HARQ is used for data and Keep Alive between an FT and its associated PTs.
  Association and release messages, beacons, and ``dect mac tx_raw`` PDUs are sent without HARQ.
- Each peer has one HARQ TX process (process number 0).
  A TX with HARQ uses the type 2 PHY header format 000 with the process number, the new data indicator, and the redundancy version.
- The new data indicator toggles when the process is freed by an ACK or by discarding the data.
  Retransmissions send the same stored MAC PDU with the redundancy versions in the order 0, 2, 3, 1, 0, and so on.
  The redundancy version advances on a NACK and stays the same when no feedback was received, because then the peer missed the TX.
- After ``CONFIG_DESH_DECT_PHY_MAC_HARQ_MAX_RETX`` retransmissions without an ACK, the data is discarded.
- The receiver compares the new data indicator and the MAC sequence number of a received PDC with the last ones from the same peer.
  When both are unchanged, the PDC is a retransmission of data that was already received, for example when the ACK was lost, and the ctrl thread drops the PDU instead of delivering it twice.
  The new data indicator alone isn't enough, because the modem MAC doesn't toggle it for every new PDU, for example for the Keep Alive that it sends after the HARQ feedback for the FT's data.
  The modem MAC itself doesn't check the indicator on reception.
  The indicators are reset when the PT associates or releases the association.
- The shared state is in ``dect_phy_mac_harq.c``, which is safe to call from the modem event context.
- Continuous RX doesn't receive header format 000 packets (``nrf_modem_dect_phy.h``).
  As in the modem MAC, the FT's random access RX uses semi-continuous mode, also without HARQ, which stops after a received unicast PDC, and the PT's RX for the HARQ response uses single-shot mode.
- The FT restarts the random access RX for the rest of the random access window, after the FT's TXs in the window (HARQ response and random access response).
  After a HARQ response, the PCC callback schedules the RX right after the response.
  For other stopped RXes, for example after an association request, the RX is restarted from the operation complete event in the modem event context (``dect_phy_mac_cluster_beacon_phy_api_direct_op_complete_cb()``).
  Non-HARQ PCC reception does not queue a speculative RX before the PDC is decoded:
  an association request may require a response TX in that window.
  Association and non-HARQ Keep Alive responses are queued from the PDC callback without
  canceling the RX, which the modem already stopped. The RX restart is queued right after the
  response TX, to start after the response TX end and the TX-to-RX latency, and the completion
  of the stopped RX is ignored.
  If no restart fits or its submission fails, the response TX completion, including a failed
  one, resumes the RX with the idle recovery budget.
  The restart starts no earlier than the current modem time plus the modem's RX startup
  margin and a 150 microsecond application submission guard, even when the event timestamp
  or the last TX end is already in the past.
  Idle-restart failures in hardware tests had completion timestamps 15--97 microseconds
  after the selected start; the guard provides additional headroom, not a measured
  worst-case latency guarantee.
  After an FT TX, the restart also allows TX active-to-idle latency plus the RX startup
  margin from the scheduled TX end. Like the reference MAC's short-TX recovery path,
  this does not depend on arranging a direct TX-to-RX transition.
  For a completed non-HARQ RX, restart conservatively includes the modem's full RX stop
  latency (``stop_to_rf_off`` and ``active_to_idle_rx``), followed by RX startup and the guard,
  measured from the later of the completion timestamp and estimated current time.
  This covers association messages and unassociated data without assuming that
  a next operation was queued before RX ended. The earlier RF-off-to-idle-only
  budget still produced late starts after non-HARQ data and release reception.
  At the tested low-latency settings, adding the reported 205 microsecond stop latency
  increases the 705 microsecond submission budget to about 910 microseconds.
  Hardware interoperability tests with HARQ data still showed late starts with that budget:
  the modem handled the restart about 50k ticks (about 720 microseconds) after the RX
  completion and rejected it with about 12.7k ticks left. The restart therefore added one
  more RX startup margin. In a five-device chain with a ``dect_mdm`` PT, about 23 % of the
  restarts after a PDC without an immediate response were still rejected as late: the modem
  returned late-start completion timestamps about 1.12 to 1.25 milliseconds after the
  submission-time snapshot, with 87 to 134 microseconds left.
  The restart therefore adds two extra RX startup margins to the RX-to-RX idle budget
  (which already includes one startup), plus the 150 microsecond guard. This gives a lead
  of about 1.66 milliseconds from the later timestamp at the tested settings.
  This conservative full-stop budget still requires on-target validation because the
  application clock estimate does not measure modem event delivery delay.
  If less than one slot remains after that margin, no restart is submitted for that window.
  This direct submission does not use the scheduler's batching delay.
  Failed restart submissions and failed restart completions queue an ``RA RX timing``
  diagnostic for the ctrl work queue; the modem callback does not print it.
  Without ``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS``, only a failure that is not followed
  by a retry is queued, and it is printed as a single warning. Recovered failures and the
  recovery progress reports are only printed in verbose builds. The generic operation failure
  print of the ctrl thread is skipped for restart failures reported here, and for
  ``NRF_MODEM_DECT_PHY_ERR_COMBINED_OP_FAILED``: the RX of a combined TX and RX
  operation fails with it when its TX fails, and that TX failure is already printed.
  TX snapshots from earlier RA windows are not included in the reports.
  A restart completion reporting start-time-late or timeout permits one recovery retry
  per RA window, anchored after both the failed scheduled start and estimated current
  time, with the RX idle recovery budget and submission guard.
  It is suppressed while a response TX is pending and when less than one slot remains.
  In verbose builds, the original failure is still reported; this is bounded recovery, not a guarantee
  that application-side clock estimates eliminate modem delivery latency.
  Each report snapshots the attempt number, status, triggering modem timestamp, estimated
  current time, last TX end, chosen RX start/end, modem latency margin (all in modem ticks),
  API submission duration (microseconds), and completion timestamp (zero for submission errors).
  Submission duration uses the platform's 32-bit cycle counter with wrap-safe subtraction;
  it does not require a 64-bit hardware cycle counter.
  A completion received before the submission API returns is explicitly marked and has no
  final submission duration. Queue overflow is reported as a dropped-report count.
  The reports retain the recovery budget and submission guard so hardware tests can
  validate these budgets without adding the full scheduler batching delay.
  The RX stop/restart budget is printed separately from the TX-to-RX budget.
  A second line with the same attempt number records the preceding HARQ TX's scheduled
  start/end and its completion status/time as observed when the RX failure is reported.
  ``not observed`` means no completion was recorded for that TX at the time of the snapshot;
  its numeric status must not be interpreted as success.
  Completion correlation uses the response's operation handle, also when a different
  response has since updated the latest TX snapshot. The TX end can be compared with ``busy`` to
  determine whether that HARQ TX set the restart's radio-busy boundary.
- The PCC callback doesn't print, because the HARQ response must be scheduled within a few subslots.
  Its HARQ prints are deferred to the work queue.
  The restarted RX uses its own handle (``DECT_PHY_MAC_BEACON_RX_RACH_RESTART_HANDLE``).
  A request PDC also stops a restarted RX; the next restart gets a new modem handle, and the
  completion of the stopped one is ignored.
- A unicast PDC in a random access RX stops the RX in the modem, and the FT doesn't cancel it.
  If the PDC needs no response, for example a Keep Alive without queued data, the RX completion
  restarts the random access RX as for other stopped RXes.
- Both sides print the HARQ result for their own data as ``HARQ ACK from RD ID <long RD ID>``, ``HARQ NACK from RD ID ...``, or ``No HARQ feedback from RD ID ...`` (``dect_phy_mac_harq_tx_result_print()``).
  A received MAC PDU with only padding, which is a HARQ response without data, isn't printed.

The FT side works as follows:

- As in the modem MAC FT, the Random Access Resource IE has the SFN field 1: the random access resource starts one frame after the beacon frame, and the random access RX follows it.
  The beacon frame is then free for the PT's beacon RX in the background scan, which would otherwise conflict with the PT's random access TX.
- One repeating scheduler item covers the random access RX occasions of all beacon intervals.
  It repeats every RA repetition (two frames) within the RA validity, then moves to the first occasion of the next beacon interval (``interval_period_mdm_ticks`` and ``interval_window_mdm_ticks``).
  The RX opens two symbols before the random access resource (``DECT_PHY_MAC_RA_RX_LEAD_IN``) and ends at its end, so that the RX gain has settled for a request at the first RA symbol.
  The item frame time and interval period start are the RA frame minus the lead-in, and the RX duration covers the lead-in and the resource.
  On hardware, without the lead-in, strong requests starting at the RA start had PDC CRC errors in about a third of the cases, compared with about 2 % elsewhere in the resource.
  Each submission takes the next handle from ``DECT_PHY_MAC_BEACON_RX_RACH_HANDLE_START`` up to the restart handle, so an occasion still waiting for completion doesn't hold back the next one.
  When a submitted or late occasion requeues the item ahead of the next list entry, the same scheduler pass handles the item again.
  Following occasions within the 500 ms submission window are then submitted together, up to the per-pass operation limit and flow control, as separately queued occasions would be.
  Otherwise, the 100 ms recheck behind a far entry such as the next beacon TX would submit only one 20 ms occasion per pass, and most occasions would start late.
  A higher-priority operation that overlaps the next occasion doesn't end the item: the occasion stays queued behind that operation, as a separately queued occasion would.
- The FT registers a direct PCC callback while the cluster beacon runs (``dect_phy_mac_cluster_beacon_phy_api_direct_pcc_cb()``).
- For a valid format 000 PCC received in a random access RX operation, addressed to the FT and sent by an associated PT, the callback reserves a response identity before taking the feedback for the FT's own HARQ data from the PT's PHY header.
  A PT TX without feedback format 1 means that the PT missed the FT's data.
- The central shell handle definitions reserve ``200000`` through ``299999``
  for FT HARQ response TX operations, separate from the PT attempt range
  ``100000`` through ``199999``.
  Handles advance across release and restart, wrap within their range, and skip active entries.
  A fixed table of 32 responses tracks data and padding-only operations without allocation
  in the PCC callback. If full, the FT defers the response without consuming feedback or
  prepared data and reports the error on the control work queue.
  Association lookup, reservation, RX bookkeeping, and incoming feedback handling are
  serialized with association lifecycle changes. Lock order is association then HARQ.
- The callback then calls ``nrf_modem_dect_phy_tx_harq()`` during the ongoing RX.
  The HARQ response starts ``harq_feedback_tx_delay_subslot_count`` subslots (``dect sett``) after the end of the received packet, on the beacon channel and without LBT.
- The response has feedback format 1 for the received HARQ process.
  The modem sets ACK or NACK in the feedback from the PDC CRC result, and it does the soft combining of retransmissions with the HARQ RX processes configured at PHY init.
  The driver configures 2 HARQ RX processes, as the modem MAC does, and they share the modem soft buffer equally (for example, 25344 bits on nRF91x1).
  The RD Capability IE in the association response advertises the same process count and the soft buffer size that the modem reports.
  The PT sizes its packets by these values: with more processes, each gets a smaller share, and large packets fail the PDC CRC check.
- As in the modem MAC, the response carries data for the PT: a pending retransmission, or else queued data (up to 4 slots) with HARQ.
  Without data, the response MAC PDU has only the MAC headers and padding, in 1 slot at MCS 0.
- The PCC callback only copies the data, because ``nrf_modem_dect_phy_tx_harq()`` is time critical.
  The ctrl work queue moves queued data into the PT's free HARQ TX process as an encoded MAC PDU in advance (``DECT_PHY_MAC_HARQ_TX_STATE_PREPARED``), after ``dect mac ul_tx`` and after an ACK or discarded data.
  Prepared data that was not transmitted doesn't toggle the new data indicator when it is discarded.
- With Mode 1, the same worker then secures the PT's next response without data, after the PT's data, and keeps it in a per-PT entry allocated on first use.
  The entry has a stamp of the link TX state (security epoch, HPC and next sequence number) right after it.
  The PCC callback copies it only if the link state still equals the stamp, so it is still the next secured PDU to the PT, and no resynchronization is pending.
  Otherwise, the callback secures a response itself, as before.
  After either, it submits the worker to secure the next one.
  Preparing never starts an HPC resynchronization, because that flushes the HARQ data.
  A response that is not sent leaves a gap in the sequence numbers, which receivers, including the reference MAC, accept.
- If the HARQ response with data doesn't start (for example ``ERR_OP_START_TIME_LATE`` in the operation complete event), the data is again prepared or pending for retransmission.
  Synchronous submission failures and asynchronous completions retire only their response handle.
  Failure rollback additionally matches a monotonically increasing TX attempt token,
  so an older response cannot modify another PT, a new PDU, or a newer retransmission
  for the same PT. Duplicate and retired completions have no HARQ effect.
  The PT's feedback before the next TX is then for older data, and it is ignored instead of being taken as an ACK for the data that the PT didn't receive.
- As in the reference MAC, the FT's data and the HARQ response without data use the DATA MAC PDU header (MAC header type 0, reset bit 0), because the short RD IDs in the PHY header identify an associated PT.
  MAC messages (association response) keep the unicast header with the long RD IDs.
- The FT sends its data to a PT on the flow that the PT requested in its association request (MAC MUX IE type, TS 103 636-4 Table 6.3.4-2).
  The modem MAC PT configures only the flows it requests and discards data on other flows in its DLC, after the HARQ ACK.
  The ``dect_mdm`` driver and a dect_shell PT request higher layer signalling flow 1 (IE type 1), and user plane data flow 1 (IE type 3) is the default.
  The modem MAC FT also accepts PT data only on the requested flows.
- The reset bit is set only in the association request and response, which start a new sequence.
  The FT numbers its association response from the same counter as its other PDUs, so the
  next PDU never repeats the sequence number of the response. A response to a request that
  changes the operating mode keeps reset 0.
  The PT's data, Keep Alive, and association release are sent with reset 0, as in the reference MAC.
- The Keep Alive handler doesn't send a separate random access response for a Keep Alive that was already answered with the HARQ response.
- The FT pages a PT while the PT has queued data, or HARQ data waiting for feedback or retransmission.
  The next beacon is encoded when the previous beacon TX completes. When data is queued for a
  PT that had nothing pending, the FT re-encodes the scheduled beacon to page that PT in it,
  not one beacon period later. This is not counted as a paging round. The scheduler hands
  the beacon to the modem up to 500 milliseconds before its TX, so data queued after that
  is paged in the following beacon.
  The PT's response to paging gives the feedback for the FT's data, and the FT retransmits in its HARQ response if needed.
  If the PT doesn't respond within ``CONFIG_DESH_DECT_PHY_MAC_FT_PAGING_MAX_COUNT`` beacons, the HARQ data is discarded together with the queued data.
- Every FT HARQ response uses feedback format 1 with CQI 1 and a buffer status in the ETSI levels.
  The buffer status is the data remaining for the PT after that MAC PDU (ETSI TS 103 636-4
  V2.2.1, clause 6.2.2): the queued DLC data, data taken from the queue but not yet stored in
  HARQ, and a HARQ PDU that waits for its first TX or a retransmission.
  HARQ data already sent and waiting for feedback is not counted, and release responses report zero.
  The FT has one HARQ TX process per PT, so an ACK frees the process and the next fragment is
  prepared after that response. A nonzero buffer status lets the PT fetch it without waiting
  for the next paging.
- When an associated PT associates again, the FT keeps the PT's queued data and HARQ state, also when the short RD ID changes, as in the reference MAC.
  Reassociation retires previous response ownership without declaring an accepted radio TX
  unsent. Feedback on the next PT TX resolves any still-busy data normally.
  Release, HARQ flush, paging exhaustion, and beacon stop also retire affected response
  identities before the association or process can be reused.
  Retirement does not cancel already accepted modem TX operations; their copied payloads
  may finish on air, but late completions cannot change new HARQ state.

The PT side works as follows:

- ``dect mac rach_tx`` data and the Keep Alive sent when paged use HARQ when the PT is associated with the target FT.
  A new ``rach_tx`` is queued while the previous data waits for feedback or retransmission, or while earlier data is queued, up to ``CONFIG_DESH_DECT_PHY_MAC_DLC_TX_QUEUE_MAX_SDUS`` entries, and sent in order when the HARQ TX process is free.
  Data to an associated FT that cannot be scheduled (no random access occasion, no memory, or a scheduling conflict) is also queued, and queued data that cannot be sent goes back to the head of the queue.
  Scheduling failures are retried every ``DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS`` for up to
  ``CONFIG_DESH_DECT_PHY_MAC_HARQ_MAX_RETX`` attempts, then discarded with a message.
  Expired parent RACH resources instead return ``-EAGAIN``: HARQ and queue retries wait for
  a newly observed beacon without spending that budget or repeatedly allocating TX items.
  The wait for that beacon is logged only with ``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS``.
  Both PT and PT-FT apply the same cached-resource expiry and TX-end boundary checks.
  Buffers remain bounded; parent release flushes pending traffic and cancels deferred work.
  ``rach_tx stop`` and the association release flush the queue.
  The PT keeps the TX/RX operation handles, watchdog, and queue per association. Each operation completion is matched against that association's current handle, so a late completion from an older attempt cannot advance a newer attempt or another peer's HARQ state.
  Client state transitions from shell commands, control callbacks, and delayed work are serialized with a mutex.
  An ACK does not release the radio attempt until its feedback RX completes; new data remains queued until then.
  A watchdog expiry invalidates both operation handles before canceling outstanding operations or scheduling recovery, including when scheduling the retransmission fails.
  Release and reassociation retire the old operations and cancel deferred work before reusing the association context.
  Reassociation retires the previous HARQ operations and stops its background scan
  before scheduling the new request. Only one association exchange may be pending,
  because association TX/RX handles are shared.
  Paging received while waiting for an association response is explicitly ignored,
  without scheduling a Keep Alive or reporting a paging failure.
  When paged with HARQ free and data queued, the PT sends that data instead of a bare
  Keep Alive; any PT HARQ PDU polls the FT's HARQ response.
  After a parent HARQ response with a nonzero buffer status, the PT sends a Keep Alive
  poll once its HARQ process is free. ``DECT_PHY_MAC_CLIENT_BUFFER_POLL_MAX`` consecutive
  polls without FT data stop this until FT data or paging arrives.
  After uplink data with HARQ, the PT also sends up to
  ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_COUNT`` reply poll Keep Alives once
  nothing else is pending to the parent, each
  ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_REPLY_POLL_DELAY_MS`` after the previous HARQ
  exchange. The FT usually queues a reply, for example to a ping, after its HARQ
  response to the data, with buffer status 0; the poll fetches the reply instead of
  waiting for paging at the next cluster beacon. FT data stops the reply polls, Keep
  Alives don't arm them, and buffer status polls go first. A pending reply poll keeps
  the extended PHY command active until the polls end.
  Background scan completions after stop update diagnostic history only. On restart,
  the first scheduled scan frame is later than every frame submitted by the previous
  incarnation of that scan slot. Callbacks for earlier frames cannot stop the new
  scan, change its metrics, notify the client, or toggle debug output.
  With HARQ enabled, data produced while waiting for the association response is
  queued, then sent with HARQ after association succeeds. Direct data submission
  during the exchange returns busy; without HARQ the periodic worker reports the
  deferral and tries at its next interval.
  Association timeout or submission failure stops the matching periodic producer;
  timeout also discards queued data. Explicitly starting unassociated traffic is
  still supported, but existing traffic cannot silently fall back after timeout.
  A modem-reported association request TX failure, including LBT busy, aborts the
  exchange immediately, cancels its response RX, and discards queued data rather
  than waiting for a response timeout. A new association requires an explicit request.
  Failure cleanup stops a background scan only if that association has one running.
  A rejected associate, dissociate, data, raw TX, or paging command preserves an
  already-running external command and its callbacks. Only a registration newly
  acquired by the failed command is released. Completion and deferred HARQ cleanup
  also preserve callbacks while an association response is pending.
  Local and remote release also stop the periodic ``rach_tx`` producer when it
  targets the released FT. Its canceled worker checks an active flag before sending
  or rescheduling, so release cannot silently turn periodic associated HARQ traffic
  into unassociated traffic. A producer targeting another FT is left running.
  Canceled watchdog and association-response timeout callbacks check the current deadline before acting, so an already-running old callback cannot expire a new attempt early.
  When paged during a pending retransmission, the PT doesn't send a Keep Alive, because the FT responds to the retransmission in the same way.
- The PT sends in the first random access occasion of the current beacon period that it can still reach, for example right after paging, and in the next beacon period only when the random access resource has ended.
  The occasion is selected after TX allocation and preparation, immediately before enqueueing, with modem startup latency and the configured scheduling margin.
  Forced TX/RX operations wake the scheduler immediately, also when its list is not empty, instead of waiting for the batching timer.
  Normal-priority operations retain their existing batching behavior.
  The modem MAC FT pages a PT to deliver its Association Release and releases the association locally if the PT doesn't respond within about 2 seconds, which is one beacon period of 2 seconds.
- An Association Release from an associated FT, in a MAC PDU header or a unicast header to us, removes the association locally: the background scan stops, HARQ is reset, and the TX queue is flushed.
- Local parent dissociation succeeds once local cleanup is complete, even if stale
  RACH information or submission failure prevents sending the Release. A warning
  reports the submission error and states that the peer was not notified.
- Association Releases are handled in the ctrl thread (``dect_phy_mac_handle()``), for both roles: a release from an associated PT removes the PT from the FT association table and prints ``Association released by PT <long RD ID>``.
- ``dect mac dissociate -t <id>`` resolves parent and child association tables before
  doing any work. A pending parent exchange counts as a parent so acquisition
  cancellation keeps its existing behavior. Unknown IDs return ``-ENOENT``;
  an ID in both roles returns ``-ENOTUNIQ`` without changing either association.
  Child release does not depend on a scanned neighbor entry.
- FT-initiated child release is a control procedure in the existing FT association
  table, not a queued application SDU. Starting it discards only that child's DLC
  queue and HARQ state and stops only its matching periodic ``ul_tx`` producer.
  Data enqueue and HARQ preparation serialize with this state, preventing an old
  preparation worker from repopulating a released child's HARQ process.
  The child remains associated while waiting for a response opportunity.
  Paging uses the existing beacon round robin. Both a non-HARQ Keep Alive response
  and a PCC-triggered HARQ response prioritize the Release over application data.
  The Release uses PHY format 001, with no feedback requested; a HARQ response can
  still carry modem-generated feedback for the child's incoming PDU.
- A successful release means successful modem TX completion, not peer receipt.
  Completion and handle-exhaustion reports use the DECT control work queue for
  shell output, not the small system work queue. Modem callbacks never call the
  mutex-protected shell printer directly.
  No response is expected. Failed submission, cancellation, admission, or modem TX
  completion can retry, with local removal after three failed attempts.
  A separate, non-resettable budget of
  ``CONFIG_DESH_DECT_PHY_MAC_FT_PAGING_MAX_COUNT`` beacon rounds bounds unanswered
  paging and pre-submission resource waits, including an unanswered RX cancellation.
  Refreshing the same encoded beacon or receiving another child response does not
  reset this budget. A modem submission in progress or accepted by the modem instead
  waits for its completion; its concrete radio token is not freed by local cleanup.
- Child Release handles advance without reuse across stop and reassociation.
  A deferred cancellation callback checks that the original procedure still exists
  before submitting; late TX completions cannot remove a replacement association.
  PT-FT Release responses use the existing concrete cluster-operation ownership and
  asynchronous cancellation path. Stopping the cluster may retire association state,
  but accepted operation tokens drain on their own completions. A single child release
  never stops the cluster, parent tracking, other child traffic, or external callbacks.
  Native regressions cover routing, control-PDU encoding, success and failure,
  paging exhaustion, independent producers, and accepted-token draining across reuse.
- The PHY header of a TX with HARQ also carries the PT's pending feedback for the FT's data (feedback format 1), or no feedback.
- When the HARQ TX process is free after the RX for the HARQ response, and the FT sent data in the response, the PT sends the feedback right away in the next random access occasion of the FT: with the queued data, or else with a Keep Alive with HARQ.
  The FT doesn't need to page the PT again to get the feedback, and it can send more data in the HARQ response.
- After a TX with HARQ, an RX of ``harq_feedback_rx_subslot_count`` subslots for the FT's HARQ response starts 2 subslots after the end of the TX, when the modem MAC FT sends it.
- The ctrl thread PCC callback (``dect_phy_mac_client_harq_pcc_handle()``) takes the feedback from the FT's PHY header.
  For a format 000 PCC from the FT, it sets NACK as the pending feedback, which changes to ACK when the PDC of the same packet is received.
  For a response without data (not format 000) it cancels the RX of the exchange and releases the HARQ process at once, without waiting for the completion event of the RX.
  The handle of the cancelled RX is kept only to match its completion event.
  A response with data keeps the process until the RX completes, because the PDC is matched to the RX handle.
- When the RX completes without an ACK, the PT retransmits in the next random access occasion of the FT, with another RX for the HARQ response.
- Data in the HARQ TX process is discarded only after ``CONFIG_DESH_DECT_PHY_MAC_HARQ_MAX_RETX`` retransmissions without an ACK:

  - If the RX for the HARQ response hasn't completed ``DECT_PHY_MAC_CLIENT_HARQ_WATCHDOG_MS`` after the TX, for example because the RX could not be scheduled, a watchdog takes it as no feedback and the PT retransmits.
  - A TX of the data that doesn't start (an error or cancel in the operation complete event, or a failed scheduler add) isn't counted, and the data is sent again with the same redundancy version (``dect_phy_mac_harq_tx_not_sent()``).
    After ``CONFIG_DESH_DECT_PHY_MAC_HARQ_MAX_RETX`` such TXs of the same data, they count toward the retransmission limit.
  - A retransmission that cannot be scheduled is retried every ``DECT_PHY_MAC_CLIENT_HARQ_RETRY_MS``, and the data is discarded with a message after ``CONFIG_DESH_DECT_PHY_MAC_HARQ_MAX_RETX`` failed attempts in a row.
  - After a missing response, the retransmission starts at least ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_INTERVAL_MS`` after the previous TX, as the reference MAC waits for its feedback timeout.
    A NACK retransmits in the next occasion.
  - Retransmission n uses n times ``CONFIG_DECT_PHY_MAC_SAMPLE_HARQ_RETX_POWER_BOOST_DB`` more TX power than the first TX (the reference MAC adds 3 dB per retransmission, up to 12 dB), written into the PHY header, because its transmit power field is the actual TX power.
    The FT does the same for its HARQ responses.

- Discarded data after the retransmission limit does not release the association by itself, as in the reference MAC.
  The release follows from the missing responses: the first unanswered transmission starts a failure window of ``dlc.sdu_lifetime`` times ``dlc.discard_timer_release_assoc_count``, any ACK or NACK ends it, and a timer evaluates the release when no new traffic arrives.
  An idle PT sends a Keep Alive after UL_PERIOD without a response, so idle links are covered too.

- The MAC operation (``ext command``) continues while the HARQ data is pending, also after ``rach_tx stop``.

Interoperability between two dect_shell devices needs ``CONFIG_DESH_DECT_PHY_MAC_HARQ`` to be the same on both, because without it the FT doesn't send HARQ feedback or detect retransmitted data.

Client lifecycle regression tests use the production client, HARQ engine, and codecs with mocked radio/scheduler interfaces.
From the workspace root, run::

  west build -b native_sim/native/64 -d build/client nrf/tests/drivers/dect/phy_mac_sample/client --no-sysbuild
  build/client/zephyr/zephyr.exe

The tests explicitly order timeout, completion, feedback, and release events, including failed retransmission scheduling, interleaved peers, and association-slot reuse.
They also advance modem time during TX allocation to verify that data, Keep Alive, and retransmission use a reachable random access occasion.
Missing-feedback completion and watchdog paths print a failure-only ``HARQ timing FT``
snapshot from thread context, before retiring attempt handles, in builds with
``CONFIG_DECT_PHY_MAC_SAMPLE_VERBOSE_LOGS``. Default builds print only the HARQ result
line. The snapshot includes scheduled TX and feedback RX windows, observed completion
timestamps and statuses, the last received beacon timestamp, and the background scan
handle and running state.
The nearest recently submitted background scan window is included with its scheduler
submission result and any matched completion. A bounded, spinlock-protected history
retains in-flight and completed windows; missing history is reported explicitly.
These are timing observations, not proof of successful RF reception or a collision.
Unobserved completion status must not be interpreted as success.
Healthy HARQ attempts do not print these diagnostics; retry policy is unchanged.

Scheduling regression tests use the production beacon and scheduler with mocked modem interfaces.
They cover stale restart timestamps, radio-busy intervals, the one-slot remaining boundary, and immediate wakeup for forced operations while preserving normal batching.
They also check deferred failure snapshots, submission-duration measurement, and diagnostic
queue overflow accounting.
FT RX999 failures also snapshot the preceding non-HARQ response TX and the
pending/submitted response state, together with the retry decision and budget.
After a late/timeout failure selects recovery, deferred ``RA RX recovery of #``
messages correlate API submission, completion (including cancellation), and skipped
restarts with the original failed attempt. Tracing continues only within that RA
window; ordinary healthy windows remain silent. A zero API return means accepted
submission, not an RX start. Successful completion does not prove a decoded packet.
Recovery completion includes the first valid addressed type-2 PCC timestamp and
peer short ID observed on that RX999 attempt, or zero when none was observed.
This confirms header reception when present, not successful payload decoding.
An explicit insufficient-window message distinguishes an unsubmitted retry from
an accepted one. Queue overflow is reported, so missing messages alone cannot
establish recovery success.
They also check nearest background-scan window selection, out-of-order completion,
and explicit history loss. FT tests verify that non-HARQ PCC reception does not queue
a competing RX before a possible association-response TX.
From the workspace root, run::

  west build -b native_sim/native/64 -d build/timing nrf/tests/drivers/dect/phy_mac_sample/timing --no-sysbuild
  build/timing/zephyr/zephyr.exe

RF timing and throughput still require on-target testing.

FT response ownership tests exercise the production HARQ engine, association lifecycle,
and PCC submission callback with mocked radio calls. They cover interleaved peers,
out-of-order and duplicate completions, newer data and retransmissions for the same peer,
padding responses, synchronous failure, release and slot reuse, reassociation, flush,
table exhaustion, and handle wrap. From the workspace root, run::

  west build -b native_sim/native/64 -d build/ft nrf/tests/drivers/dect/phy_mac_sample/ft --no-sysbuild
  build/ft/zephyr/zephyr.exe

The design for the later stages has the following points:

- The current client supports one HARQ TX process (process 0) per peer. Multiple associated peers can have independent HARQ state and attempts at the same time. Supporting multiple HARQ processes for one peer would require per-process state and operation tracking; the modem capability (``harq_process_count_max`` is 8 and ``harq_feedback_delay`` is 2 on the tested modem) is not sufficient by itself.
- A retransmission sends the same ciphered PDU with the same (HPC, sequence number).
  The TX process keeps the encoded and secured PDU until it is acknowledged or the retransmission limit is reached.
  This is the second reason to secure a PDU once and store it, after the timing budget.
- The receiver's replay check accepts a retransmission of the last accepted (HPC, sequence number) pair without delivering it twice.
- HARQ feedback and retransmissions are short-notice radio operations, which the common scheduler must support (see `Common scheduler`_).

Link adaptation
---------------

``CONFIG_DECT_PHY_MAC_SAMPLE_LINK_CTRL`` (default ``y``, requires HARQ) adapts the TX power
and MCS for each peer in ``mac/dect_phy_mac_link.c``, open loop as in the ``dect_phy_raw``
driver.
The L2 ``max_power_dbm`` and ``max_mcs`` settings cap both, and there is no L2 API for the
feature.

TX power:

- Each received PDU from a peer gives a path loss sample: the TX power in the peer's PHY
  header minus the RSSI.
  The average is weighted by the time since the previous sample, with a 1 s time constant,
  and restarts after ``CONFIG_DECT_PHY_MAC_SAMPLE_LINK_MAX_AGE_MS`` without samples.
- The target TX power is ``CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_EXPECTED_RSSI_DBM``
  (-60 dBm) plus the path loss, rounded up to the next PHY power step and kept between
  ``CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_MIN_TX_DBM`` and the L2 maximum.
  Both sides must use the same expected RSSI.
- The first sample sets the TX power directly.
  After that, the power is updated at most every
  ``CONFIG_DECT_PHY_MAC_SAMPLE_LINK_UPDATE_INTERVAL_MS``:
  up at once when the target is ``CONFIG_DECT_PHY_MAC_SAMPLE_PWR_CTRL_HYSTERESIS_DB`` above
  the current power, and down one PHY power step at a time while that step stays the
  hysteresis above the target.

MCS:

- The SNR of the received PDUs gives a ceiling: an average with weight 1/4 and the minimum
  SNR for MCS 1 to 4 of 6, 10, 14 and 20 dB.
  These are starting values and need calibration on target.
  The first SNR sample starts the MCS at the ceiling.
- HARQ results step the MCS between 0 and the ceiling: up after 5 ACKs in a row (8 after a
  step down), down after 2 NACKs or missing feedbacks in a row.

Senders are known from the long RD ID in the MAC common header, or for data MAC PDUs from
the PCC short RD ID of an associated peer.
Unicast PDUs to other devices are ignored.
Beacons give the samples for the association request to an FT, and the FT takes the
association request in the modem event context before it sends the response.

The adapted values are used for the following TX:

- PT: data, association requests (power only) and Keep Alives.
  DLC fragments are sized for the adapted MCS.
- FT: data at the TX occasions of each PT, association responses (power only) and all HARQ
  responses.
  A HARQ response is encoded earlier, so the PCC callback updates only its TX power.

Releases, raw TX and beacons keep the L2 maximum.
The table has room for the maximum number of associated PTs and parents.
When it is full, the entry with the oldest RX is reused.
Association release removes the entry of the peer.
``dect mac status`` prints the current values.

Copy to the dect_phy_mac driver
-------------------------------

The agreed destination is ``nrf/drivers/dect/dect_phy_mac_sample``, parallel to
``dect_mdm`` and ``dect_phy_raw``. The ``sample`` suffix explicitly marks work in
progress. It is a copy, not a move: the dect_shell MAC stays for testing and
experiments, and the two copies are allowed to diverge.
The first extraction retains the tested protocol behavior and supports running
the existing native regressions against either source tree.
The driver-local README records implemented scope and remaining integration.
The runtime has its own modem-control/RX/scan implementation, configuration
namespace, persistent settings subtree and logging.
No driver source or include path depends on either DECT shell sample.
Standalone firmware link checks cover HARQ enabled/disabled and the optional shell.

The new driver uses ``CONFIG_DECT_PHY_MAC_SAMPLE`` rather than
``CONFIG_DECT_PHY_RAW``. The networking ``samples/dect/dect_shell`` application
will select it with ``overlay-phy-mac-sample.conf``. Connection management and
settings must support automatic Mesh startup with an optional strict network
join target. Disconnect stops managed roles and recovery; persistent reconnect
must not compete with the MAC's own parent-recovery procedure.

The optional driver shell frontend belongs in
``drivers/dect/dect_phy_mac_sample/shell/dect_phy_mac_sample_shell.c``, gated by
``CONFIG_DECT_PHY_MAC_SAMPLE_SHELL``. It registers ``dect mac`` under the existing
networking shell root and uses the same driver state as the L2 API.

The following rules prepare the code for the copy:

- MAC modules don't depend on the shell.
  Shell commands call the ctrl module only, and printing goes through one logging layer, which becomes ``LOG_*`` in the driver.
- The upper interface of the driver is the ``dect_net_l2`` HAL (``struct dect_nr_hal_api`` in ``include/net/dect/dect_net_l2.h``), the same as ``dect_mdm``.
  The MAC functions map to it as follows:

  - Cluster beacon start and stop map to ``cluster_start_req`` and ``cluster_stop_req``.
  - Association maps to ``associate_req`` and ``associate_release``.
  - Data TX maps to ``send`` (``struct net_pkt``), which needs DLC segmentation for 1500-byte packets.
  - Security keys map to ``settings_write`` with the security configuration scope.
    Mode 1 settings require crypto and HARQ enabled; unsupported modes are rejected.

- The radio access layer depends on a scheduler interface, not on ``dect_phy_api_scheduler`` directly, so the driver can bring the common scheduler.
- Kconfig options move from ``DESH_DECT_PHY_MAC_*`` to driver options.

Modem lifecycle/dispatch integration, driver-owned scoped L2 settings, packet TX/RX,
asynchronous L2 events and Mesh-aware connection management are implemented.
Manual association/release and cluster start/stop are wired through the HAL with
managed-ownership guards. Neighbor-list requests merge cached and associated peers.
Public scan/RSSI reporting, detailed neighbor/cluster statistics, live cluster
reconfiguration and the additional channels of the Network Beacon remain unsupported.
Unsupported settings are rejected explicitly.
Scheduled access and unified MAC transaction planning remain separate follow-up
work; neither is implied by moving protocol source files into the driver tree.

Scheduled access
----------------

The goal is scheduled access in addition to random access.
The FT allocates resources to a PT, and both sides use them without contention.

The design has the following points:

- The FT announces allocations with the Resource Allocation IE, in the association response or in a unicast PDU (TS 103 636-4 clause 6.4.3.3, *verify*; the reference codec is ``interfaces/mac_messages/dect_mac_resource_allocation_ie.h``).
- An FT resource allocator assigns downlink and uplink allocations to each PT, around the cluster beacon and the random access resources.
  It works on top of the common scheduler's reservations, so an allocation is never given out over another reservation.
- The PT turns its allocation into periodic RX and TX reservations, timed from the FT's beacon.
- Data uses the allocated slots in both directions.
  The PDU is built when the scheduler dispatches the TX operation, from ``dect_phy_mac_dlc_tx_occasion()``, so the newest data is sent and nothing is sent when the queue is empty.
- Paging and the random access response window stay for PTs without an allocation.
- The direct ``nrf_modem_dect_phy_tx()`` calls of phase 1 (association response, data in the random access response window) become short-notice operations in the common scheduler.
- **TODO SA-01 - One scheduled-access backbone for a core network link:** treat
  one parent-child hop between infrastructure FTs (including an FT parent of a
  PT-FT relay) as a point-to-point core segment and grant it the **only**
  scheduled-access allocation in the cluster.
  The child uses the PT role on that hop even when it acts as FT toward its own
  children elsewhere.
  All other associated PTs stay on random access; paging and the response window
  are unchanged for them.
  The goal is higher sustained goodput and lower hop latency on relay and
  border-router paths without an N-peer resource allocator in the first delivery.
  Build the shared scheduled-access mechanics for this single peer first:
  Resource Allocation IE, beacon-anchored periodic TX and RX reservations,
  dispatch-time DLC binding, and an FT allocator on top of common radio admission.
  Qualify against PERF-01 and modem-MAC interoperability on the one-link case
  before generalizing to multiple allocations.
  PERF-07 random-access pipelining on non-SA peers remains separate work.

The scheduler of the reference MAC (dect_sw) is in ``dect_sw/mac/scheduler/`` (``dect_mac_scheduler.c``, ``dect_mac_scheduler_op.c``, ``dect_mac_scheduler_rach.c``).
This sample dispatches with ``common/dect_phy_api_scheduler.c`` and admits every radio operation in ``common/dect_radio_resource_ctrl.c``.

Scheduled access plan (SA-01 stages)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Reference: ETSI TS 103 636-4 V2.2.1, clause 5.4 (scheduled access data transfer) and clause 6.4.3.3 (Resource Allocation IE).
The Resource Allocation IE has the same layout in V2.1.1.
Normative points that the design follows:

- The FT selects the resources and sends them in the Resource Allocation IE, in a beacon (ID=1, with the Short RD ID of the PT) or in a unicast message (ID=0) (clause 6.4.3.3, clause 5.4.2).
  The Association Response may carry the IE (clause 6.4.2.5).
- The FT may allocate only while the timer ``scanStatusValid`` runs, and it selects the resources that it has detected as free, then possible ones (clause 5.4.2, clause 5.1.2).
  A slot is free when the maximum RSSI-1 is at most -85 dBm (``RSSI_THRESHOLD_MIN``), busy above ``RSSI_THRESHOLD_MAX`` and possible between (clause 5.1.2, Table 7.2-1).
  One single-frame RSSI-1 measurement gives the status of the 24 slots of that frame.
  ``scanStatusValid`` is 300 s on the bands 1, 2, 9, 22 and 23 and 600 s on the other bands (Table 7.3-1).
  It restarts when the FT has updated the measurements of all its free and possible slots, without a need to measure the slots that it transmits or receives on itself (clause 5.1.2).
- With ``DECT_PROTECTED`` TRUE (the default of Table 7.2-1 for band 1), the status of a slot is valid only while ``dectProTime`` runs, which is 800 ms for resources of scheduled access (Table 7.3-1).
  When it is not running, the FT measures RSSI-1 1 and/or 0.5 frames before the slot, before it announces the slot in an allocation and before it transmits on it (clause 5.1.3, clause 5.4.2).
  A measurement is not needed when the FT transmitted in the subslot in the previous frame, which never applies to scheduled access periods of 50 frames or more.
  ``dectProTime`` is a validity time and not a refresh period, so the specification has no requirement for scanning while no allocation or transmission is due.
- Both sides use the allocation without contention.
  A device with nothing to send in an allocated transmit resource should defer the transmission (clause 5.4.3).
  The PT keeps receiving the beacon, and scheduled operations take precedence over the beacon reception when they overlap (clause 5.4.3).
- A scheduled transmission uses the Physical Layer Control Field type 2 with HARQ feedback info (clause 5.4.3).
- A device that detects bad quality of the resources starts ``dectScheduledResourceFailure``: the FT reassigns the resources, the PT sends a Measurement Report IE and keeps using the resources.
  When the timer expires the association is released (clause 5.4.3, clause 5.8.6).
  The timer value is carried in the IE (Table 6.4.3.3-2) or has the default of clause 7.3.

Radio admission design
^^^^^^^^^^^^^^^^^^^^^^

The radio is single and half duplex, so ``dect_radio_resource_ctrl`` must hold every TX, RX and RSSI operation of the device.
Scheduled access adds long-lived periodic reservations to it and does not keep a second map of the air time.
Whatever the controller admits is by definition free for the allocator, and whatever the allocator grants is by definition not used by the other roles.

Audit of the modem submitters (state at the time of writing):

- Admitted: the scheduler items (``dect_phy_api_scheduler.c``) with a reservation, which is acquired at dispatch, or with a claim at submit time.
  Admitted: the FT beacon and RA RX of the cluster, the HARQ response and the RA response TX of the FT, and the restart of the RA RX (``dect_phy_mac_cluster_beacon.c``, reservation or ``prepare`` before the modem call).
  Admitted: the tracking window of the parent (``dect_phy_mac_nbr_bg_scan.c``, periodic reservation with ``PARENT`` role), mesh, channel scan and discovery items.
- Not admitted, but exclusive: the RSSI scan and the RX of ``phy/dect_phy_scan.c`` call ``nrf_modem_dect_phy_rssi()`` and ``dect_phy_common_rx_op()`` directly, and the RX can start at time 0.
  The scans of the MAC itself (``dect_phy_mac_sample.c``, ``mac/dect_phy_mac_ctrl.c``) set ``suspend_scheduler``, which cancels all modem operations and suspends the scheduler, so nothing else is dispatched while they run.
  A scheduled access occurrence that falls into such a scan is missed.
  This is acceptable, because the scans run when there is no parent link or cluster to serve, and the controller map stays correct for everything that the scheduler dispatches.
- Not admitted and not exclusive: the ``rssi_scan`` and ``rx`` shell commands, because ``suspend_scheduler`` is false by default there (``shell/dect_phy_mac_sample_shell.c``).
  They can overlap the MAC operations, which they already can without scheduled access.
- Not an issue: ``nrf_modem_dect_phy_cancel()`` calls and the cancel of all operations at deactivation do not start air time.

Design:

- **Role:** a new owner role ``DECT_RADIO_RESOURCE_CTRL_SCHEDULED`` with the long RD ID of the peer as ``link_id``.
  The check of the role range in the controller moves to the new last role, and the controller keeps its behavior for the existing roles.
- **One reservation for each scheduled PT:** a periodic envelope for the downlink and the uplink slots together (the downlink before the uplink, contiguous), with the SA period in modem ticks as the period.
  Each occurrence is used with ``acquire`` for the downlink TX or RX and the uplink RX or TX, so a PT needs one of the 96 entries of the controller plus the operations that are in flight.
  The size of the SA table is bounded below the free entries.
- **FT allocator:** it searches the first free place with ``reserve_next`` in the controller, one frame at a time from the beacon frame, because one call tries at most 1024 candidates.
  The envelope of the DL and UL slots must not overlap anything in the controller: the beacon, the RA resource with its response window, the parent link of a relay, the other children and the scans.
  The comparison of two periodic windows uses the greatest common divisor of the periods, so the SA period does not need to divide the beacon period.
  This replaces the private map of ``dect_phy_mac_sa.c`` (``cluster_sa_busy_subslots``) and the ``-ENOTSUP`` of a relay.
  The table of the PTs, the level of service and the IE building stay in ``dect_phy_mac_sa.c``.
- **Parent tracking is kept:** the PT keeps its beacon tracking window.
  The FT knows its own beacon time, so it gives a PT an allocation outside the beacon frame, and a leaf PT has no overlap except from clock drift.
  If the allocation and the tracking window still overlap, the scheduled resource wins: the PT shall receive all configured resources, and operations on scheduled resources take precedence when the PT cannot receive the beacon because of them (clause 5.4.3).
  The missed beacon counts like any other missed beacon, and the existing tolerance of missed beacons applies.
  A relay is a PT of its parent, and it places its own cluster with ``reserve_next`` around the tracking windows.
  The relay reserves the allocation of its parent first (association, the IE, the reservation) and starts its cluster after that, so that the cluster avoids the allocation.
  The parent cannot see the cluster of the relay when it allocates, so the relay must be able to place its cluster in what the allocation leaves.
- **An allocation that the PT cannot use:** the specification has no way for a PT to refuse an allocation, so the PT always applies it.
  When a later allocation conflicts with something that the PT cannot move, the PT skips that occurrence and logs it.
  The fallback of the specification then applies: the FT sees a bad quality of the resources and reassigns them, and when this continues until ``dectScheduledResourceFailure`` expires (default 2 s, Table 7.3-1, other values in Table 6.4.3.3-2), the association is released and the PT selects a parent again (clause 5.4.3).
- **Profile:** scheduled access is supported only in the throughput profile, and only when it is compiled in.
  ``dect mac sa add`` and the allocator refuse to work in the power and balanced profiles, so those profiles keep their timing and power behavior.
- **Slot status and measurements:** the controller admits and times, and a new module ``mac/dect_phy_mac_slot_status.[ch]`` keeps the RSSI-1 status of the slots of the operating channel and the two timers.
  The module is built only with the scheduled access Kconfig.

  - ``scanStatusValid``: the module keeps one status for each slot of a frame, with the time of the measurement.
    A background task refreshes it before ``scanStatusValid`` expires, with single-frame RSSI-1 samples placed in the gaps between the admitted operations (``reserve_next`` with a one-frame window).
    The task runs only while at least one PT has a scheduled access configuration.
    The value is 300 s or 600 s from the band of the cluster, as in Table 7.3-1.
    The first scan is the channel selection scan of the start-up survey (clause 5.1.2), whose results are kept.
    The allocator refuses to allocate when the status has expired, and the refresh starts again.
  - ``dectProTime``: after a measurement of a slot, the slot status is valid for ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_PRO_TIME_MS`` (800 ms by Table 7.3-1).
    The allocator measures the candidate slots shortly before it sends the allocation when their status is older, and takes only slots that are free, then possible.
    The FT measures the slot 1 frame before each downlink occurrence when the status is older than the validity time, and skips the occurrence when the slot is busy (a busy result is a quality input of SA-01f).
    The measurement is a short admitted RSSI-1 reservation of the controller, so it cannot collide with a beacon, a tracking window or an occurrence.
  - The uplink slot is not measured before use.
    The FT takes the RSSI-2 and the SNR of the reception (clause 5.4.3), and the RSSI-1 of a slot where the PT deferred its transmission is an interference sample.

- **Settings:** both timers are constants of the specification and not tuning values of a device.
  The validity time of ``dectProTime`` is a Kconfig option that depends on the scheduled access option (default 800), so that the native tests can use a short time, and there is no runtime setting, which keeps ``struct dect_settings`` and the shell unchanged.
  ``scanStatusValid`` comes from the band of the cluster and has no option.
- **Beacon period:** the cluster beacon periods of the sample are 500, 1000, 1500, 2000 and 4000 ms (``dect_phy_mac_cluster_beacon_interval_valid()``), which is 50 to 400 frames.
  The beacon frame, the RA frames and the tracking window of the PT are not available for scheduled access, so a short period with a large RA resource leaves little.
  The IE period is at most 255 frames.
  The map of the first implementation reserves the whole beacon frame.
  A beacon period shorter than 50 frames needs the beacon to reserve only its own slots and the guard.
- **Dispatch:** the PT TX item builds the PDU at dispatch with the late payload binding (``cb_payload_prepare``), uses PCC type 2 with HARQ feedback info, and defers with ``-ENODATA`` when nothing is queued (clause 5.4.3).
  The FT sends the downlink in its DL slots in the same way.
- **Timing sources:** the reservations are in modem ticks and follow the beacon time.
  The drift follow of a relay cluster and of the PT beacon tracking must move the SA reservations and the queued items with the beacon time (``replan`` of the reservation, and the shift of the queued scheduler items).
- **Shell scans:** with the scheduled access Kconfig, the ``rssi_scan`` and ``rx`` shell commands refuse to start without the suspend option while a ``SCHEDULED`` reservation exists.
  The controller does not get an admission adapter for them, because a long scan window would conflict with the periodic cluster and parent reservations, and the scan would stop working.
  Without the Kconfig they behave as before.
- **Open:** how the drift follow of a relay cluster and of the PT beacon tracking moves the SA reservations.

Stages:

- **SA-01a, done:** Resource Allocation IE codec (``dect_phy_mac_pdu_resource_alloc_ie_*``, 8-bit and 9-bit start subslot, release IE, all optional parts) with native tests.
  The IE is an SDU type of ``dect_phy_mac_pdu_sdus_encode()`` and ``dect_phy_mac_pdu_sdus_decode()`` (``dect_phy_mac_pdu_resource_alloc_sdu_alloc()``).
- **SA-01b1, done:** the table of scheduled-access PTs (module ``mac/dect_phy_mac_sa.[ch]``, long RD ID, downlink and uplink slots, period in frames), the ``dect mac sa`` shell command, and the Association Response of a root FT with the IE, with native tests.
  The allocator of this stage works on a private slot map of one beacon cycle.
  A relay gets no allocation, and a PT that gets no place stays in the RA time.
  The place is kept when the PT associates again, and dropped when the PT is released or the cluster stops.
  The PT only prints the IE.
- **SA-01b2, done:** the ``SCHEDULED`` role in the controller (the last enumerator, so the other values do not change) with native tests, and the refusal of the ``rx`` and ``rssi_scan`` commands without the suspend option (``-EBUSY``) while a PT of the SA table has a place (``dect_phy_mac_sa_table_allocated_any()``).
- **SA-01m, done except the last minute measurement:** the module ``mac/dect_phy_mac_slot_status.[ch]`` (status of the 24 slots with the time of the measurement, ``scanStatusValid`` from the band, ``dectProTime`` from ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_PRO_TIME_MS``, the thresholds of Table 7.2-1, the lists of the slots to refresh and of the candidates), the module ``mac/dect_phy_mac_slot_scan.[ch]`` with the background refresh, and the refusal of scheduled access outside the throughput profile (``dect_phy_mac_sa_profile_set()``, called when the settings are applied; the ``custom`` profile is refused as well).
  The refresh measures runs of the slots that the status needs, each as an RSSI operation that the controller admits with the ``SCHEDULED`` role in the first frame of the cycle that has room, so it never meets the beacon, the random access resource or a parent link.
  A slot that no frame of the cycle gives is counted as used by the FT and is tried again after 60 s.
  The scan is started and stopped by hand for now, with ``dect mac sa scan start|stop``, and ``dect mac sa status`` shows the classes of the slots.
  The native tests cover the status module, and the scan needs a test on the target.
  The last minute measurement (``dectProTime``) before the allocation announces a slot, and before each downlink occurrence, comes with the allocator of SA-01b3 and the data path of SA-01d, because only they know the slot and the time.
  The scan will start and stop with the first and the last PT of the table, and with the cluster, in SA-01b3.
- **SA-01b3, allocator on the controller:** the ``SCHEDULED`` role, one periodic reservation for each scheduled PT, the search with ``reserve_next``, release on removal of the PT and when the cluster stops, and support for a relay.
  The private slot map is removed.
  The search takes only slots that the controller map and the slot status both allow (free first, then possible).
- **SA-01c, PT side:** the PT stores the allocation from the Association Response or a unicast IE, reserves it in the controller (the tracking window of the parent stays), turns it into periodic RX and TX scheduler items timed from the parent beacon (with the drift follow) and does not use RACH for data while the allocation is valid.
  The PT builds the uplink PDU when the scheduler dispatches the TX item.
- **SA-01d, FT side data path:** the FT sends the downlink data in the allocated downlink resource and receives the uplink in the allocated uplink resource.
  The direct TX paths of the FT (``dect_phy_mac_cluster_beacon_direct_tx()``) already take airtime from the controller, so they respect the SA reservations without more changes.
  **TODO:** the burst downlink of one PT is about 70 kbit/s when three PTs are associated, also for the PT with 6 places (it is 240 kbit/s with one PT, which holds 10 places).
  The FT and the PT counters show that the FT sent and the PT received the same number of PDUs, so the downlink slots offered to the PT are the limit.
  Find out how the FT downlink work (``cluster_sa_dl_work_handler()``) divides the occurrences between the PTs and why the number of places of a PT does not raise its downlink rate.
- **SA-01f, quality and failure handling:** the FT monitors the RSSI-2 and the SNR of the scheduled reception, starts ``dectScheduledResourceFailure`` when the quality is below the target, reassigns the resources and releases the association when the timer expires.
  The PT sends a Measurement Report IE (clause 6.4.3.12) in the next scheduled resource and keeps using the resources (clause 5.4.3).
  The IE carries the timer value, and the default is 2 s.
  **TODO:** the PT does not send the Measurement Report IE yet.
  The code has the IE type value and the length decode only, with no encoder and no trigger on the PT side (also not in the burst mode).
  **TODO (plan, project-specific):** the PT measures the quality of its own downlink and uplink places and reports it to the FT in the Measurement Report IE in its next scheduled resource.

  - Downlink place: the PT takes the RSSI measurement of the RX operation of the place.
  - Uplink place: the PT reports from the LBT failures of the TX operations of the place, from RSSI measurements of the place, or from both.
  - The FT uses the reports as the quality input of the reassignment above, next to its own RSSI-2 and SNR measurement of the uplink.
  - To decide before the coding: the exact fields of the IE (clause 6.4.3.12) and what they can carry, the trigger and the reporting period, and how the PT reports in the burst mode, where there is no response window.
- **SA-01e, backbone (TODO, see also TODO SA-05k below):** a relay-to-relay hop with scheduled access only (the single allocation of SA-01 above), gated behind a dedicated Kconfig option and sample overlay so intermediate relay-to-relay links carry only scheduled access (minimal or association-only RA) and free more airtime and slot capacity for leaves behind Relay 2.
  The RA resource of that cluster can be shortened to what the association and the keep alive of the one peer need.
- **SA-05 - Scheduled access for the PTs of a relay (plan, HARQ on first):**
  State of the code (measured with an FT, a relay and a leaf, all SA builds): the FT gives the relay places like any PT (4 places, 469 of the 470 TX time selections of the relay are in the places), but a relay gives no places to its own PTs (``cluster_sa_map_build()`` returns ``-ENOTSUP``).
  The leaf then sends in the RA resource of the relay, which repeats every 10 frames (``SA_RELAY_RA_REPETITION_FRAMES``): 31 kbit/s uplink at 50K offered and a failed 50K downlink, where the RA-only chain with two relays and a leaf carries 100K in both directions (the single relay case was not measured).
  The private slot map of the allocator cannot be used for a relay as it is, because the places of the parent are in the time of the parent: the beacon grids of the two devices differ by a phase that is not a whole number of frames (the own cluster follows the parent drift in steps of at most 25 us), the beacon periods differ (500 ms of the relay and 1000 ms of the root FT in the throughput profile), and the PT side does not reserve its places in the controller, it takes the TX time of a place when it sends (``client_sa_ra_get()``).
  Stages:

  - **SA-05a0, the cluster airtime of a relay in pieces (scheduled access builds with places only):** the relay cluster reserves the beacon through the end of the RA validity as one block (``cluster_beacon_reserve()``), and that block overlaps the whole-frame places of the parent in nearly every frame (the places repeat every 4 frames), so a reservation of the places would stop the cluster of the relay from starting.
    The block becomes the beacon and one periodic window per RA repetition, and the relay learns the places of the parent before it chooses the phase of its own beacon.
    The RA-only builds and a relay without places keep the block, so the legacy RA relay is unchanged.
    The share of the FT for a relay is limited, so that the relay has airtime left for its own cluster (the FT cannot know the phase of the relay cluster, therefore a share, not a placement).
  - **SA-05a, the relay reserves the places of its parent in the controller:** a periodic reservation of the role ``SCHEDULED`` for each place (owner link is the parent), replanned with the drift of the tracking window.
    A rule in the controller makes the operations of the same peer (the roles ``PARENT`` and ``SCHEDULED`` with that link) compatible with those reservations, so the PT paths of the places can move to the new owner one at a time and every other role (the cluster of the relay, the RX windows of its children) is refused over the upstream places.
    Native tests for the rule and the windows; after each PT path, the single hop figures of scheduled access are the gate (408 kbit/s uplink, 240 kbit/s burst downlink, three leaves 3 x 204 kbit/s uplink), and the chain test with one relay.
  - **SA-05b, a controller probe instead of the static map for a relay:** the map of the allocator is filled from the controller, with ``dect_radio_resource_ctrl_available()`` for each slot run of each frame of the own cycle (two frames of margin around the places of the parent), so the allocator, the share and the announcements of the places stay as they are.
    A place of a relay is expressed in the frames of the own cluster, and it is checked again for each occurrence against the controller.
  - **SA-05c, the places of the PTs of a relay:** the relay builds the places for its children with that map, announces them in its beacon and in the association response, and receives in the uplink parts like an FT.
    The RA resource of the relay then gets the policy of the FT (a long repetition), and ``SA_RELAY_RA_REPETITION_FRAMES`` becomes the value for a relay without places.
  - **SA-05d, drift and release:** the reservations, the RX windows and the places of the children move with the drift follow of the relay cluster, and a lost parent releases the places of the children.
  - **First measurement (2026-12-09, FT, relay and leaf, scheduled access builds, HARQ on, band 2):** the relay builds its map (SA-05c without the controller), leaves the places of its parent out of it (``dect_phy_mac_sa_map_busy_foreign()``, one slot of guard), has the beacon period of the FT (1000 ms) and gets at most 50 % of the share of the FT (``DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT``).
    The leaf gets 7 places (38 % of the cycle).
    Uplink 52 kbit/s at 50K and 101 kbit/s at 100K, downlink 48 kbit/s at 50K, and 59 kbit/s at 100K with 17 % loss (RA-only relay: 100K both ways), and no admission errors of the relay.
    Before the map exclusion and the share limit the leaf got one place of a frame in 50 frames, uplink 52 kbit/s at 100K and downlink 21 kbit/s at 50K (with the map without the parent places and the 500 ms beacon period: 108 and 70 kbit/s, but 63 failed HARQ responses of the relay).
    Open: the downlink at 100K, places of the parent that change after the places of the children are given, the controller reservations of the stages above.
  - **Downlink of a relay chain (2026-12-09, HARQ on, 100K):** the downlink stays at 52 to 59 kbit/s with 14 to 19 % loss, the uplink is 93 to 101 kbit/s.
    The relay PT windows that lie in a place of the parent are no longer refused by the own cluster block of the relay (``yields_to_place`` of the cluster reservation and ``in_place`` of the PT window, ``dect_phy_mac_cluster_beacon_sa_time_clear()``): 630 windows in a place, 31 blocked by the cluster, 3 refused in a place.
    That is not what limits the downlink.
    The counter ``RACH refill: busy`` does not mean a blocked window, it counts the data that waits for a free HARQ TX process.
    The downlink data flows only in the response to an exchange of the PT (HARQ on), and the response data PDU is at most 4 slots, which is 700 bytes at MCS 4 (``tbs_for_subslots``: the table has no 5 or 6 slot length at MCS 4, so a longer downlink part or response window does not carry more data; a trial with 6 response slots broke the HARQ responses).
    The downlink rate of a hop is therefore the number of exchanges that carry data times at most 700 bytes.
    Measured on the relay chain: about 220 downlink exchanges on each hop in the run (the polls are driven by the HARQ feedback and the buffer status, the poll limit is not reached), with about 45 place occurrences per second available to each hop (5 places of the relay in the cycle of the FT, 7 places of the leaf in the cycle of the relay).
    The relay is half duplex, and a frame of the places of its parent cannot serve its children, so each hop has at most about half of the frames, and the FT queue of the relay fills up (24 kB, heap allocation failures at the FT) when the relay drains it slower than the offered rate.
    Single hop scheduled access gets 198 kbit/s downlink because the one PT has about twice the places.
    Options that remain: more exchanges per place occurrence (several exchanges with data in a place, not only one response part), the burst mode for the relay (needs SA-03 for security), or a share of the FT and the relay that gives the downlink hops more frames.
  - **Qualify:** FT, relay and leaf (HARQ on): the leaf uplink and downlink reach at least the figures of the RA-only relay (100K), then FT with two relays and two leaves, then the burst mode.
  - **TODO SA-05f - Burst mode end to end in a mesh (HARQ off, security none first):** the HARQ-on downlink of a relay chain is limited to the exchanges that carry data (700 bytes each, see above), so the assured throughput of a chain needs the burst mode on every hop.
    Steps: (1) measure the existing burst mode on the chain of an FT, a relay and a leaf as the baseline, uplink and downlink, and find what the relay does not support (the burst PT toward the parent, the burst downlink of the relay cluster to its children, the places of the children in the cycle of the relay); (2) fix the gaps of the relay; (3) chains with two relays, and the mesh with several leaves; (4) security (SA-03 and SA-05e).
    First attempt (2026-12-09): the relay does not start its cluster with HARQ off.
    The burst receive windows of the PT of the relay in the downlink parts of the parent places were refused by the own cluster block and by the channel survey (fixed with ``radio_in_place`` of the scheduler item and by holding the receive windows back until the cluster runs).
    The start then failed with ``Own cluster cannot preserve parent tracking and upstream service: -16``: with bursts the control PDUs of the PT (HARQ, Keep Alive, association maintenance) use the random access resource of the parent, because the places of the burst mode do not answer HARQ.
    The cause was in the TX time selection of that resource: the shift of a whole repetition that an associated PT makes (to keep away from the background scan) put the service probe beyond the forecast of one period, when the parent has one random access resource in a beacon period (100 frames, the policy of an FT with places), and the validity of two beacon periods ended a few milliseconds before the resource of the second period (the PT retries about one scheduling delay after the beacon, so it misses the resource of the first period by about 2 ms every time, and the operating-mode update of the relay timed out).
    Fixed: no shift when the repetition is not shorter than the beacon period, and the validity includes the end of the random access resource of the second period.
  - **Burst baseline (2026-12-09, FT, relay and leaf, HARQ off, security none, band 2, 100K, first run that came up):** uplink 101 kbit/s with 0.9 % loss through the chain (relay has 5 places of the FT, the leaf 7 of the relay).
    The downlink sender of the FT stopped on a send error, after the leaf had received about 73 kB (the FT sent 146 kB to the relay in 308 burst PDUs, the relay sent 72 kB to the leaf in 162).
    The relay logs about 2000 refused burst receive windows of its PT (own cluster activity in the downlink parts of the parent places, and a window that is scheduled twice 20 ticks apart), which is the loss on the first hop.
    Next: let ``client_sa_window_in_place()`` also accept the windows of the random access resource of the parent (its frames from SFN, repetition and validity, with the time clear of the own cluster), and check that the service probe of ``dect_phy_mac_client_parent_service_check()`` then finds a window.
    The burst mode has no retransmission, so the loss rate of a hop has to be measured in the chain test, and it has to be decided whether the upper layers repair the loss or the rate is only a scheduled capacity.
  - **Burst mode on the chain, work of 2026-12-09 (FT, relay and leaf, HARQ off, security none, band 2, 100K):** uplink 99 to 102 kbit/s with 0 to 1.9 % loss; downlink 66 to 81 kbit/s with 19 to 23 % loss (the target is below 1 % and 100 kbit/s).
    All the loss is on the hop from the FT to the relay: the relay delivers to the leaf what it receives, and a lost burst PDU loses the whole datagram (1220 bytes are 3 PDUs), so a loss of 7 % of the windows of the PT of the relay is about 20 % of the datagrams.
    Fixes done: a relay RA resource of ``DECT_PHY_MAC_SAMPLE_SA_RA_LENGTH_SLOTS`` slots; the beacon phase of the relay chosen from the frames of the cycle by the least overlap with the places of its parent, aligned to the frames of the parent (``dect_phy_mac_client_sa_parent_frame_align()``); the parent guard of 2 slots in the map; the TX guard of 3 subslots more in a place from slot 0 (the RX of the downlink part of the frame before and the TX need the startup of the modem); ``place_exempt()`` also exempts the acquired occurrences of a block that yields to places; a part of a slot under an eighth is not a different slot in ``dect_phy_mac_sa_map_busy_foreign()``; a PT that has the FT and PT capability gets the share of a relay from the association response, at most ``DECT_PHY_MAC_SA_RELAY_MAX_PLACES`` places (the places of the association response), so that its places do not change when its cluster starts (before, it got 10 places, planned its cluster against the first 4 and then got 5 others).
    The relay PT windows refused for the admission went from about 2 per second to about 1 per second.
  - **SA-05g, done for the 100K target, TODO for the last 1 % - Relay in the burst mode:** result of 2026-12-10 (FT, one relay and leaf, HARQ off, security none, band 2, 100K both ways): 10 s run: uplink 101 kbit/s with 0.94 % loss, downlink 103 kbit/s with 0 % loss; 30 s run: uplink 101 kbit/s with 1.27 % loss (4 of 316 datagrams), downlink 99 kbit/s with 0.95 % loss (3 of 316).
    The RA resource of the relay is in its beacon frame (SFN 0, ``dect_phy_mac_cluster_beacon_ra_sfn()``, start subslot 24, 5 slots, response window 6), and the LMS ends with the beacon and RA symbols instead of the whole frame.
    The relay keeps the validity of its RA resource at the minimum (2 frames), so that most of the cycle is for scheduled access: its places run up to ``dect_phy_mac_sa_last_frame()`` (the cycle minus ``DECT_PHY_MAC_SA_CYCLE_TAIL_FRAMES``, 7 frames), not up to the RA validity.
    The reservation of the cluster in ``dect_radio_resource_ctrl`` stays short, and ``operation_reach`` lets the SA receive operations be acquired in the place frames after it (the reach is checked against every other window, but not reserved).
    The map of the places of a relay (``cluster_sa_map_fixed()``) also keeps the places away from the beacon frame, the RA slots, the places of the parent with a guard, the tracking window of the parent, the Network Beacon reservation, and the LMS frame with a guard slot before it.
    Fixed: the run-time ``dect_phy_mac_cluster_beacon_sa_time_clear()`` check now excludes the same LMS subslots and guard from parent SA windows. Previously, a parent RX could pass as ``in_place`` during the admitted LMS operation; ``test_sa_time_clear_rejects_lms_overlap`` covers the collision and confirms service resumes after the LMS guard. This corrects local ownership checking, not the LMS timing/conformance TODO.
    Fixed (2026-12-17): ``cluster_sa_map_busy_tracking()`` and ``cluster_sa_map_busy_nw_beacon()`` now guard foreign reservations with ``MAX(cluster_radio_margin(), DECT_RADIO_SLOT_DURATION_IN_MODEM_TICKS)`` instead of a single slot (28,800 ticks < 52,530-tick modem transition margin on nRF9151), preventing SA burst DL TXs from landing inside the parent tracking/NWB admission guard and failing every 1.000 s with ``-16`` (verified with ``test_sa_map_busy_tracking_covers_radio_margin``).
    Fixed (2026-12-17): ``dect_phy_mac_cluster_beacon_radio_plan()`` now checks one additional beacon cycle when the first cycle has no zero-overlap relay phase (e.g. due to a transient startup op blocking FT's tail frames). Long-term TODO (tied to ``R2-03``): shorten the relay's 4-frame fixed LMS+beacon+RA span so zero-overlap phases exist across the whole cycle, not only in the parent's tail frames.
    Several places of a cluster can be in one frame (one pattern in the slots 0 to 11 and another in 12 to 22), so the receive windows are selected with ``struct cluster_window_pick``: periodic operations by their handle (``CLUSTER_SA_RX_HANDLE_START``, 8 handles for each window), and restarts and response windows by the event time. Before that, a restart duplicated the periodic receive of the other window and the uplink failed.
    Open: the remaining loss of about 1 % is probably the relay failing to start an RA receive (``cannot start RA RX: ERR_OP_SCHEDULING_CONFLICT``, about 20 times in 30 s, on the SA RX handles 533 to 538, window index 4); the cause is not investigated.
    The burst mode has no retransmission, so the loss rate of a hop has to be measured in the chain test, and it has to be decided whether the upper layers repair the loss or the rate is only a scheduled capacity.
    The RA regression of 2026-12-10 (5 devices) shows no change: ping loss 0 %, uplink 103 kbit/s, downlink 100K 113 kbit/s without loss.
    The child tracks the beacon with a window of 15 slots, so the RA of the relay must start after slot 10 of the beacon frame and be at least 5 slots long (``client_rach_tx_time_select()``): these values are derived by hand in ``profile_sa_relay_rach_apply()``, and the defaults of all devices of a chain must be derived from each other (static check and unit test open).
    Earlier analysis: the places of the parent cover 40 to 50 % of the frames in whole frames (every 4 frames from frame 2, and every 20 frames from the frames 4, 5 and 8), and the own cluster of the relay needs a contiguous run of frames: 2 frames of LMS before the beacon (``CLUSTER_RADIO_LMS_ADVANCE``), the beacon frame, and the RA frame with the response window.
    The free runs between the places of the parent are 2 frames, so about once a second one place of the parent meets the own block, and its downlink RX window is refused (``in a place with the cluster busy``) or fails with ``ERR_OP_SCHEDULING_CONFLICT``; the measured overlap of the best phase is 3 slots (the guard), but the window that ends at the start of the beacon frame, and the LMS frames, are still hit.
    RAM TODO (relay, measured 2026-12-09; relay overlay updated 2026-12-10 to 53248 B heap, 32768 B TX queue, 6 DLC RX contexts): the neighbour and route tables were cut to 8 and 4 in ``overlay-phy-mac-pt.conf`` (about 9.5 KB). Still open, in the order of the gain: the MAC heap of the relay (size it with flow control), the thread stacks by the measured use (``desh_common_workq`` 272 of 3072 B, ``dect_phy_ctrl_msgq_th`` 2000 of 5120 B, ``dect_phy_api_scheduler_th`` 1144 of 3072 B, ``sysworkq`` 1816 of 4096 B), the ``dect_phy_ctrl_msgq_th`` thread moved to a work queue, ``RADIO_ENTRY_COUNT`` (96 entries of 88 B) from a measured high-water mark, the ``net_mgmt`` event queue (20 entries of 232 B), the DLC RX buffers (SDU of 1536 B), and ``harq_data`` (5.5 KB) compiled out of an SA relay. The message queues are only about 8.8 KB in total, so merging them gains little.
    Fixed (2026-12-13, bu47): in ``client_rach_tx_time_select_in()``, when ``length == guard + duration + response_room`` (for example a 5-slot RA window with a 1-slot PDU) and ``1 <= backoff < positions``, the old overflow formula ``DIV_ROUND_UP(candidate + backoff * unit + duration + response_room - end, unit)`` evaluated to ``backoff`` (fixed point), spinning all ``CLIENT_RACH_TX_SEARCH_ROUNDS_MAX`` rounds (~408 ms CPU stall, causing 12/12 DL 75K timeouts in the 18 h soak). Per ETSI TS 103 636-4 V1.5.1, clauses 5.3.1 and 5.3.3, backoff now resets to ``0`` (transmit at the start of the next RA resource) and the loop checks ``resources_valid_until`` at the top of each iteration (verified with ``test_backoff_exact_fit_ra_window_defers_to_next_window``).
    Also open: unit tests of the new validity rule for the RA once per period, the shift condition, the phase selection, the frame alignment and the relay capability share in the association response; the zperf end-report loss of the downlink (``UDP upload failed (-1)``).
    Fixed (2026-12-11): ``DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_REPETITION_FRAMES`` default raised from 10 to 100 (matching ``DECT_PHY_MAC_SAMPLE_SA_RA_REPETITION_FRAMES`` for minimal once-per-beacon RA) and help text updated.
    Fixed (2026-12-14): replaced magic numbers in ``profile_sa_relay_rach_apply()`` with Kconfig options ``DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_START_SUBSLOT`` (24), ``DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_LENGTH_SLOTS`` (6, raised by +1 slot from 5; ``DECT_PHY_MAC_SAMPLE_SA_RA_LENGTH_SLOTS`` stays at 6 so the FT delayed response window ends at SFN 1 subslot 48 with zero SA pattern spill), and ``DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_RESP_WIN_LENGTH`` (6) with compile-time ``BUILD_ASSERT`` checks, and set ``cw_min_sig`` to ``DECT_SETTINGS_RACH_DEFAULT_CW_MIN_SIG`` in ``profile_sa_rach_apply()`` and ``profile_sa_relay_rach_apply()``. With 2 leaves sharing ``relay2``, the old 5-slot / ``cw_min_sig=0`` window gave only 1 start position, caused repeated Keep Alive collisions and link-adaptation downshift to MCS 0 (2 slots = 12 subslots needed, permanent ``-EINVAL``), and triggered local release/re-association. Also fixed a security race on re-association: pre-encrypted TX items now carry ``security_epoch`` in ``dect_phy_api_scheduler`` (dropped/cancelled on peer retire or HPC resync), and ``dect_phy_mac_sec_rx_accept()`` rejects non-resync HPC jumps exceeding ``DECT_PHY_MAC_SEC_MAX_HPC_ADVANCE`` so a stale ``ONE_TIME_HPC`` PDU from a prior epoch cannot poison ``rx_hpc`` on the newly associated peer.
    Fixed (2026-12-14, SA burst UL): (1) ``client_dlc_capacity()`` now bounds burst PDU size to the widest usable ``sa_place[].ul_slots`` window using shared ``client_sa_burst_place_guard_ticks()`` / ``client_sa_burst_place_window_ticks()`` helpers, and ``client_sa_burst_time_get()`` returns ``-EMSGSIZE`` if no place fits (previously a 7-slot UL / 3-slot DL place built 5-slot PDUs that looped on ``-EAGAIN`` forever and wedged DLC TX with ``-105 ENOBUFS``); (2) ``dect_phy_mac_client_rach_tx_send()`` no longer passes ``client_harq_radio_available()`` as ``not_before`` (which stalled SA burst UL for 1-2 s behind a future RA Keep Alive), and instead ``client_sa_burst_time_get()`` skips only overlapping pending HARQ ``[tx_start, rx_end]`` spans using ``client_harq_busy_end()`` (with ``dect_phy_mac_security_tx_draining()`` still enforcing the replay window).
    Fixed (2026-12-14, 2-relay 2-leaf SA burst soak): (1) ``dect_phy_mac_cluster_beacon_sa_allocate()`` only overwrites ``entry->relay`` from ``dect_phy_mac_ft_assoc_peer_relay_capable()`` once ``dect_phy_mac_ft_assoc_pt_is_associated()`` is true, preventing ``cluster_sa_allocate_work`` from wiping ``entry->relay = true`` (set from RD Capability IE during ``INITIAL_ASSOCIATION``) before Association Response TX completion adds the peer to ``ft_assoc_data`` (previously FT gave ``relay1`` all 10 non-relay places, causing ``relay1`` to pick a colliding cluster beacon phase against FT's SA places); (2) added ``dect_phy_mac_client_parent_rx_activity()`` on authenticated unicast non-beacon PDC RX from an associated parent to refresh PT liveness, added ``client_liveness_next_wait_ms()`` to stagger maintenance Keep Alives across distinct sparse parent RA beacon periods derived from the parent SFN sequence and each PT's earliest SA place, and added LBT-busy phase rotation plus 0 to 1 period retry backoff on repeating sparse RA resources so sibling leaves do not collide on Keep Alives; (3) added ``share_apply_burst_equal()`` in ``dect_phy_mac_sa.c`` (including a second pass against unused global cap prioritized by lowest DL load so per-PT UL rounding does not starve one leaf of an equal DL place count) and UL reclamation in ``place_cap_fit()`` so multiple non-relay leaves under a capped parent split frequent patterns in time (up to period 20, bounded by ``CLUSTER_SA_RX_MAX``) and divide UL, DL, and total SA capacity equally across PTs (verified by ``test_burst_two_leaves_divide_capacity_equally`` and ``test_burst_two_leaves_reclaim_global_ul_remainder_for_equal_dl``); (4) added RX-SNR MCS recovery after ``LINK_RX_UP_HOLDOFF_MS`` (5 s) in ``dect_phy_mac_link_rx()`` so links that dropped MCS on transient HARQ NACKs during bring-up recover back to the SNR ceiling in non-HARQ SA burst mode (verified by ``test_mcs_rx_recovery_without_harq``).
  - **TODO SA-06 - Radio planner and flow API (study first):** the single radio is shared by the beacon, the random access resource, the parent tracking, the places toward the parent and the places toward the children, and today every user picks its own times and ``dect_radio_resource_ctrl`` only arbitrates (the exemptions ``yields_to_place`` and ``in_place``, the exclusion of the parent places from the map of a relay and ``DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT`` are patches for the missing owner of the split).
    The study covers a planner layer above the controller that owns the cycle timetable of the device, splits the frames between the upstream and the downstream hop of a relay, and serves a flow API (open a flow with a peer, direction, rate or bytes per period and mode, get a grant or a refusal, then send).
    A flow request has to cross the hops of a mesh, and to decide before the coding: (1) what TS 103 636-4 V2.2.1 defines (the FT selects the resources and announces them in the Resource Allocation IE, clauses 5.4.2 and 6.4.3.3, the PT reports the buffer status in the HARQ feedback, clause 6.2.2; check that the specification has no reservation signaling and no usable vendor IE type); (2) the options: only the spec signals (buffer status and the FT mode bit, the FT adapts the share of the relay), a private L2 control message over the data path (a leaf asks the relay, the relay asks its parent, with a capability flag so that devices without it keep working), or a private MAC IE; (3) the capacity model of a half-duplex relay (a flow of rate R takes R divided by the bytes per frame in frames on each hop, so one relay caps a chain at about half of the cycle); (4) admission control and what happens to a flow when a place moves.
  - **SA-05e, done for 1-relay chain and 3-leaf star (2026-12-11; 2-relay chain optional once COM26 modem FW updated) - Security in scheduled access:** all the figures of scheduled access above (single hop, three leaves, relay chain) were initially measured with security mode none.
    The burst mode needs SA-03 (secured TX without HARQ) before it can run with security, also on the hops of a relay (the relay PT toward its parent and the downlink and uplink of its own children).
    The steps:

    - Measure scheduled access with HARQ on and the security mode 1 (single hop and the relay chain), to find out what the Security IE, the MIC and the encryption cost in throughput.
      Single hop measured (2026-12-11, ``TESTING_throughput.rst``): HARQ on with ``mode_1`` reaches 78.0 kbit/s UL (0 % loss, vs 118.0 kbit/s with ``sec none``) and 236.0 kbit/s DL at 250K offered (0 % loss, vs 289.0 kbit/s at 300K with ``sec none``).
      1-relay chain measured (2026-12-11, ``TESTING_throughput.rst``): HARQ on with ``mode_1`` passes all 6 ping pairs (0 % loss) and 50K DL (49.0 kbit/s, 0.00 % loss; 50.0 kbit/s DL ceiling at 100K and 50.0 kbit/s UL at 2.50 % loss).
    - Implement SA-03, then qualify the burst mode with security on the single hop, the 1-relay chain, and the 3-leaf star.
      Single hop qualified (2026-12-11, ``TESTING_throughput.rst``): burst mode with ``mode_1`` passes all UL rates up to 700K (649.0 kbit/s, 0.50 % loss) and DL up to 300K (305.0 kbit/s, 0.00 % loss; 306.0 kbit/s ceiling at 350K, vs 314.0 kbit/s with ``sec none``), with 0 MIC failures and 0 replay drops across 12798 encrypted PDUs and two HPC wraps.
      1-relay chain qualified (2026-12-11, ``TESTING_throughput.rst``, band 2): burst mode with ``mode_1`` passes all 6 ping pairs (0 % loss; FT->leaf 109.5 ms, leaf->FT 114.7 ms) and, after the SA-05g parent-RA map fix, passes every rate from 50K to 150K in both directions (**140.0 kbit/s** UL at 0.00 % loss, **153.0 kbit/s** DL at 0.42 % loss; 0 relay queue drops, 0 MIC failures, 0 replay drops, 0 relay admission ``-16`` warnings).
      3-leaf star qualified (2026-12-11, ``TESTING_throughput.rst``, band 2): burst mode with ``mode_1`` passes bring-up, SA place convergence (2 + 3 + 5 places), all 12 ping pairs (0.0 % loss), simultaneous 3-leaf UL at 100K each (306.0 kbit/s aggregate, 0 lost; 583.0 kbit/s aggregate at 200K offered with 1/926 lost vs 610.0 kbit/s ``sec none``), and per-leaf DL at 50K (all 3 PASS, 0 lost) and 100K (97.0 and 91.0 kbit/s PASS, 72.0 kbit/s on leaf2 vs 100/102/93 kbit/s ``sec none``), with 0 MIC failures and 0 replay drops across all 4 devices.
    - Reliable SA place announcements in burst mode (fixed during SA-05e, strictly under ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS``):
      ``ft_assoc_pt_dl_burst()`` and ``cluster_sa_dl_burst_pt()`` now keep paging and HARQ active while ``dect_phy_mac_ft_assoc_pt_harq_dl_pending()`` is true (queued Resource Allocation IEs or in-flight HARQ DL) so burst DL cannot transmit Resource Allocation IEs unacknowledged on places the PT does not yet hold.
      In burst mode, the FT caps paging to 1 PT per cluster beacon round-robin (because HARQ paging replies share one 6-slot RA window per beacon) and tracks ``sa_announce_pending`` / ``sa_announce_retry`` per PT so any Resource Allocation IE flushed on paging timeout or HARQ failure is automatically re-queued on ``dect_phy_ctrl_work_q``.
      Scaling note: paging 1 PT per beacon makes place re-announcement scale as O(N * beacon_period) with child count N.
    - The gate is the same as without security, and the difference to the figures with the security mode none is reported.
  - **SA-05f, done (2026-12-11) - Relay downstream SA capacity capped by parent PT allocation (and relay NW beacon placement):** in a chain of relays or a mesh with scheduled access, a parent relay (PT-FT) must not offer more total scheduled-access capacity (slots per cycle, uplink and downlink) to its child or children than the capacity it currently holds on its PT side with its own parent; a root FT/sink (no parent) stays uncapped.

    - Added ``struct dect_phy_mac_sa_cap`` and ``dect_phy_mac_sa_cap_set()`` in ``dect_phy_mac_sa.h`` / ``.c``, fed by ``dect_phy_mac_client_sa_parent_cap_get()`` in ``dect_phy_mac_cluster_beacon_sa_allocate()`` right before ``dect_phy_mac_sa_table_share_apply()``.
      When ``cap.active`` is true, ``place_cap_fit()`` trims or skips candidate patterns across both whole-pattern and split-pattern allocation (subtracting manual allocations first and bounding ``DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT`` by ``MIN(total, rem_total)``) so aggregate downstream slots (total, UL, and DL) never exceed the relay's parent PT allocation.
      Parent SA release (``DECT_PHY_MAC_RESOURCE_ALLOC_TYPE_RELEASE``) and parent disassociation on a ``PT_FT`` trigger ``dect_phy_mac_cluster_beacon_sa_allocate_request()`` to refresh or clear the cap immediately.
      ``dect mac status`` prints ``Upstream cap: <total> slots/cycle (UL <ul_slots>, DL <dl_slots>)`` when active.
    - Also fixed fixed-channel Network Beacon placement on ``PT_FT`` relays in ``cluster_nw_beacon_reserve()`` (strictly under ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS``) to check ``dect_phy_mac_client_sa_map_busy_parents()`` (including ``before`` / ``after`` transition margins) so the relay's periodic 2000 ms Network Beacon TX does not collide with parent SA places or RA windows (which previously caused periodic ``Adapter radio admission failed: -16`` on ``relay2`` every 2.000 s and ``in a place with the cluster busy`` hits on ``relay1``).
    - Verified with unit tests (``test_sa_share_apply_respects_relay_upstream_cap`` and ``test_sa_parent_cap_get_tracks_role_and_parent_places``) and on a 2-relay band 2 SA burst ``mode_1`` chain (``TESTING_throughput.rst``): ``relay1`` (cap 925: UL 775, DL 150) granted ``relay2`` 4 places / 415 slots (UL 355, DL 60), and ``relay2`` capped ``leaf`` to 2 places / 415 slots (UL 355, DL 60) out of 1390 free share slots (57 %), achieving **98.0 kbit/s** UL at 0.00 % loss (25K, 50K, 100K all PASS, 0/280 lost), **50.0 kbit/s** DL at 0.00 % loss (25K, 50K PASS, 0/122 lost; 100K reaches the 60 DL slots/s hop ceiling at 61.0 kbit/s), 0 MIC failures, 0 replay drops, 0 ``relay2`` queue drops, and 0 idle Network Beacon collisions.
  - **SA-05g, done (2026-12-11) - Residual SA burst warnings (PT ``ERR_OP_TIMEOUT`` and relay admission ``-16`` resolved):**

    - **PT ``ERR_OP_TIMEOUT`` on SA downlink RX and burst TX windows (resolved, 2026-12-11):** isolated to modem firmware ``mfwRD-nr+_nrf91x1_2.0.0-239.main`` and ``mfwRD-nr+-phy_nrf91x1_2.0.0-496.rc`` (both produce periodic ``ERR_OP_TIMEOUT`` completions every 2.5 to 4 s).
      Reflashing with modem firmware that includes the DECT-1417 fix eliminated all ``ERR_OP_TIMEOUT`` completions (0 timeouts, 0.00 % DL loss from 100K to 350K, 614 kbit/s UL at 0.00 % loss, 17.6 ms FT->leaf ping).
    - **Relay periodic ``Radio operation admission failed: -16`` and ``RA RX: DECT_SCHEDULER_DELAYED_ERROR`` (resolved, 2026-12-11):** root-caused on band 2 hardware by instrumenting ``dect_radio_resource_ctrl_acquire()``.
      ``dect_phy_mac_client_sa_map_busy_parents()`` marked the parent's SA places in the relay's SA map but omitted the parent's sparse RA resource (where the relay's PT side sends HARQ keep-alive and control exchanges, e.g. handle ``100030`` every 14 s).
      The relay therefore allocated its own ``Pattern 0`` SA RX within 0.78 slots (less than two transition margins) of the parent RA exchange, causing 14 admission ``-16`` retries and ``DECT_SCHEDULER_DELAYED_ERROR`` on the SA RX handle every 14 s (dropping incoming leaf UL bursts).
      Added ``client_sa_map_busy_parent_ra()`` (strictly under ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS``) to mark the parent's sparse RA resource plus its HARQ response tail and ``CLIENT_SA_PARENT_GUARD_SLOTS`` in ``dect_phy_mac_client_sa_map_busy_parents()`` (keeping the tail of the frame free when HARQ is enabled because HARQ responses use the fixed short delay even when DECT delay is set).
      Verified with ``test_sa_map_busy_parents_marks_parent_ra`` and on band 2 1-relay ``mode_1`` burst hardware: 0 relay ``Radio operation admission failed: -16``, 0 relay ``RA RX: DECT_SCHEDULER_DELAYED_ERROR``, 0 relay queue drops, 0 MIC failures, and full PASS from 50K to 150K in both directions (**140.0 kbit/s** UL at 0.00 % loss, **153.0 kbit/s** DL at 0.42 % loss).
  - **TODO SA-05h - SA HARQ-on uplink throughput ceiling (single hop and chain):** in the 2-device baseline (2026-12-11, ``TESTING_throughput.rst``), SA with ``--harq on`` achieves 289.0 kbit/s DL (0.00 % loss, ``sec none``) and 236.0 kbit/s DL (0.00 % loss, ``mode_1``), exceeding legacy RA DL (252 kbit/s), whereas uplink tops out at 118.0 kbit/s (``sec none``) and 78.0 kbit/s (``mode_1``) with 0.00 % loss (vs 510 kbit/s in legacy RA and 606 kbit/s in SA burst).
    The current HARQ-on place implementation allows only one request/response exchange per place occurrence (no refill chain within a place) and triggers FT flow-control holds under ``mode_1``.
    Investigate multi-exchange refill inside each SA place occurrence (and FT MAC TX heap headroom during concurrent 250K to 300K DL, where FT peaks near 31 KB with ``heap_alloc_fail`` retries) so HARQ-on SA can serve secured high-rate uplink without requiring burst mode.
  - **TODO SA-05i - Remove fixed paging-per-beacon limits (``FT_PAGING_MAX_PER_BEACON`` and SA burst 1-PT cap):** ETSI TS 103 636-4 V2.2.1 (clause 6.4.3.2, Broadcast Indication IE) sets no fixed count cap on Paging IEs per cluster beacon beyond beacon PDU slot capacity.
    Today ``CONFIG_DECT_PHY_MAC_SAMPLE_FT_PAGING_MAX_PER_BEACON`` reserves fixed beacon padding bytes so beacon slot length stays constant, and SA burst mode additionally caps paging to 1 PT per beacon because HARQ paging replies share one 6-slot RA window with ``cw_min = 0``.
    Remove both fixed caps by dynamically packing Paging IEs into available beacon bytes (resizing beacon slots if needed) and either delivering SA control/place updates on existing SA places or sizing/configuring the SA RA window with contention so multiple paged PTs can reply per beacon period without O(N * beacon_period) serialization.
  - **SA-05j, done (2026-12-11) - N-relay SA burst throughput, relay share without geometric halving, and mode-update place preservation:**
    Analysis of 1-relay and 2-relay SA burst chains showed three bottlenecks capping 2-relay ``mode_1`` to 88 to 98 kbit/s UL and 50 to 61 kbit/s DL:
    (1) ``dect_phy_mac_client_parent_tx_enqueue()`` reserved ``before = margin`` and ``after = margin`` (``MAX(rx_to_rx_idle, tx_to_rx_idle) > 625 us``) even for SA burst TX in parent places, causing thousands of ``-EBUSY`` scheduler rejections, preventing multi-PDU bursts inside a single UL window, and blocking PT burst DL RX admission (``Adapter radio admission failed: -16``);
    (2) ``DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT`` (50 %) was applied against ``effective_total`` instead of the full radio cycle and ``DECT_PHY_MAC_SA_RELAY_MAX_PLACES`` was 4, halving capacity by ``0.5^N`` per hop (``relay1`` 925 -> ``relay2`` 415 slots) while ``place_cap_fit()`` could emit unusable <5/6-slot burst UL leftovers;
    (3) on a relay operating-mode update (``CHANGE_OP_MODE``) or re-association with >4 places, ``cluster_sa_sdu_append()`` sent a truncated 4-IE ``add = 0`` list without clearing ``announced``, wiping places 5..8 on ``relay2`` right before ``relay2`` chose its cluster beacon phase.
    Fixes applied: use ``before = 0`` and ``after = min_margin_between_ops`` for SA burst TX inside parent places; bound relay share to ``DECT_PHY_MAC_SA_RELAY_SHARE_PERCENT = 40`` of the full radio cycle with ``DECT_PHY_MAC_SA_RELAY_MAX_PLACES = MIN(8, DECT_PHY_MAC_SA_MAX_PLACES)`` (keeping ``CLUSTER_SA_ASSOC_RESP_IES_MAX = 4``) and enforce minimum usable burst UL length (5 slots, 6 at slot 0) in ``place_cap_fit()``; omit unchanged already-announced Resource Allocation IEs on ``CHANGE_OP_MODE`` and clear ``announced`` whenever an Association Response sends fewer than ``place_count`` places; default ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_REPETITION_FRAMES`` to 100 and downgrade single-slot phase probe rejections in ``dect_radio_resource_ctrl_reserve_next()`` to ``LOG_DBG``.
    Verified with ``west twister`` (all tests passing) and on 2-relay band 2 SA burst ``mode_1`` hardware: ``relay2`` holds 8 places / 845 slots (UL 725, DL 120), 2-relay ``mode_1`` UL rose from 88 to 98 kbit/s to **202 to 272 kbit/s PASS** (**276 kbit/s** ceiling), DL doubled from 50 to 61 kbit/s to **102 kbit/s PASS** (**0.00 %** loss, **121 kbit/s** ceiling), with **0** relay queue drops and **0** traffic-phase admission ``-16`` warnings.
  - **TODO SA-05k - SA-only relay-to-relay backbone mode behind Kconfig / overlay (extends SA-01e):**
    Add a dedicated Kconfig option (for example ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_BACKBONE_ONLY``) and companion sample overlay for relay-to-relay backbone hops so intermediate relays reserve only scheduled access (no ordinary RA user-data service, only minimal association/keep-alive RA or pre-allocated backbone places) and can dedicate a larger, deterministic share of the cycle to downstream hops, increasing capacity available to leaves behind Relay 2 and deeper relays.
  - **TODO SA-05l - Burst downlink slot budget, late-start TX, and residual burst-mode relay findings:**
    Open items observed during 1-relay and 2-relay SA burst qualification (2026-12-11) to investigate and fix:
    - **Downlink slot ratio:** ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_BURST_DL_SLOTS`` defaults to 3 slots per place (12.5 % of a 24-slot frame), capping single-hop DL to ~305 kbit/s and 2-relay DL to ~121 kbit/s while UL reaches 1050 kbit/s (1-hop) and 276 kbit/s (2-relay). Add configurable or adaptive UL/DL slot split (or per-place DL-heavy patterns) for symmetric or DL-heavy workloads.
    - **Resolved (2026-12-13, refined 2026-12-14) — ``ERR_OP_START_TIME_LATE`` on PT data TX (SA burst and RA packed HARQ, both ``sec none`` and ``mode_1``):** on-target instrumentation in ``dect_phy_api_scheduler.c`` showed that failing LBT TX operations were submitted well ahead of time with empty radio on both sides, but failed at ``frame_time - 263..326 us`` right after another modem IPC call entered the modem inside ``[frame_time - 1500 us, frame_time]``. Added ``dect_phy_api_scheduler_inflight_launch_wait_us()`` to defer non-urgent (> 5 ms lead) modem IPC submissions while any in-flight LBT TX operation is within ``[frame_time - 1800 us, frame_time + 250 us]`` (keeping open IPC gaps between back-to-back 5-slot SA burst PDUs while covering the ~1.5 ms modem hazard and ~160 us radio admission), plus an extra 1000 us lead when the queued TX uses dispatch-time ``cb_payload_prepare`` (covering ~611 us Mode 1 beacon encoding that previously slipped past a 1500 us guard in the 13 h RA Mode 1 soak; verified with ``test_non_urgent_submit_defers_during_inflight_launch_window`` and on 2-relay Mode 1 RA and SA burst hardware).
    - **Resolved (2026-12-11) — relay ``sa_time_clear()`` drift mismatch and channel-reselection survey collision:** added ``slot / 8`` clock-drift tolerance to ``dect_phy_mac_cluster_beacon_sa_time_clear()`` (matching ``dect_phy_mac_sa_map_busy_foreign()``, verified with ``test_sa_time_clear_allows_sub_eighth_slot_drift``) and parent-SA avoidance in ``channel_window_reserve()`` during ``PT_FT`` reselection surveys (verified with ``test_channel_reselect_avoids_parent_sa_places``), lifting 2-relay ``mode_1`` DL to **100 % sweep PASS through 150K (137.0 kbit/s, 0.42 % loss; 0.00 % at 25K–100K)**.
    - **Resolved (2026-12-12) — 3-hour 2-relay ``mode_1`` soak findings (``dect_app_time.c`` 1 s clock jump / leaked radio op and fixed-channel Network Beacon drift collision):**
      (1) ``dect_app_ztime_now_in_mdm_ticks()`` passed ``sys_clock_tick_get()`` directly into Zephyr's ``k_ticks_to_ns_floor64()`` macro, which evaluates its argument twice (whole seconds and remainder ticks). Crossing a 1-second RTC rollover between the two reads returned a timestamp 1.000 s in the past inside ``dect_app_modem_time_save()``, making ``dect_app_modem_time_now()`` jump +1.000 s forward on subsequent calls—causing phantom ``.00x`` second-boundary ``DECT_SCHEDULER_DELAYED_ERROR`` spikes and ``Ignoring stale completion`` on an owned SA DL RX handle (permanently leaking 1 ``RADIO_SUBMITTED`` entry in ``dect_radio_resource_ctrl`` and blocking ``dect sett`` with ``-EBUSY`` for subsequent soak rounds). Fixed by sampling ``sys_clock_tick_get()`` into a local variable once (verified with ``test_tick_rollover_across_second_boundary_does_not_jump_clock``).
      (2) ``cluster_relay_follow_worker()`` and ``cluster_follow_items_shift()`` shifted cluster-channel Network Beacons with parent clock drift but left fixed-channel Network Beacons (``beacon_data.nw_channel != 0``, default 2000 ms on channel 1680) stationary; after ~48 min (~-21,900 ticks / 0.76 slots of cumulative drift), the stationary Network Beacon drifted into the relay's SA RX windows, producing periodic 2.000 s ``Radio operation admission failed: -16`` storms and ``DECT_SCHEDULER_DELAYED_ERROR``. Fixed by shifting ``DECT_PHY_MAC_BEACON_NW_TX_HANDLE``, ``beacon_data.nw_reservation`` / ``nw_window``, and ``beacon_data.nw_first_tx_time`` in lockstep with ``beacon_data.reservation`` (with atomic rollback if either replan fails; verified with ``test_pt_ft_fixed_nw_beacon_follows_parent_drift``).
    - **``Burst downlink, FT`` error counter on relays:** ``relay2`` recorded 339 ``Burst downlink, FT`` errors during bring-up/early cycles (0 TX failed, 0 data lost at steady state). Trace which failure path increments the counter (radio admission vs. late occurrence vs. empty/busy window) and eliminate spurious increments.
    - **Resolved (2026-12-12) — Multi-relay guard channels on all bands and soft channel-distance spread:** ``dect_common_utils_channel_guards_add()`` previously returned immediately for ``band_nbr != 1``, so on band 2 (0.864 MHz per channel number, ETSI TS 103 636-2 Table 5.4.2-1) neither overlapping half-carriers (``ch +/- 1``) nor adjacent carriers (``ch +/- 2``) were excluded, letting 2-relay chains pile onto consecutive channels (for example NWB 1680, FT 1681, relay2 1682, relay1 1683 -> 40.7 % soak Round 1 loss). Generalized ``dect_common_utils_channel_guards_add()`` to exclude ``+/- 1`` and ``+/- 2`` supported channel numbers on every band (odd-only band 1 automatically skips even ``+/- 1`` and keeps ``+/- 2``), raised ``DECT_PHY_MAC_CHANNEL_EXCLUDED_MAX`` to ``5 * (...)``, and added a soft channel-distance preference in ``dect_phy_mac_channel.c`` (for both start and reselection surveys): among usable channels tied on minimum possible subslots and within ``CHANNEL_DISTANCE_RSSI_MARGIN_DB`` (4 dB) of the lowest peak RSSI, prefer the largest minimum distance from excluded channels, then lowest peak RSSI, then scan order (verified with ``test_cluster_survey_adds_guard_channels_on_band_2``, ``test_channel_guards_cover_overlapping_and_adjacent_carriers``, ``test_band2_multi_relay_channel_selection_spreads_across_band``, ``test_channel_selection_rssi_beyond_margin_beats_distance``, and ``test_channel_reselect_prefers_distant_channel_within_rssi_margin``).
    - **Startup ``Adapter radio admission failed: -16`` (1x on relay cluster start), bringup ``ft`` RA RX ``DECT_SCHEDULER_DELAYED_ERROR`` (handle ``500``), and occasional ``client associated bg scan failed: DECT_SCHEDULER_DELAYED_ERROR``:** trace the single transient admission conflict right when a cluster starts (on FT RA RX bringup and when a relay starts its cluster while parent SA DL RX windows are already queued in the scheduler).
    - **Residual 2-relay Mode 1 regression items (2026-12-14, 10-minute RA and SA burst runs after split launch guard):**
      (1) ``relay2`` SA burst logged 2x ``PT data TX: DECT_SCHEDULER_DELAYED_ERROR`` in 21 min (matching the only 2 lost UL datagrams in the run, 1/159 at 100K sweep and 1/5450 in 10 min long run); trace what delayed the scheduler thread past the SA burst TX target time on ``relay2``.
      (2) Rare non-PT-data-TX late starts (0 PT data TX ``ERR_OP_START_TIME_LATE`` across both modes): 1x ``relay1`` ``Direct FT TX/RX`` ``ERR_OP_START_TIME_LATE`` in 20 min RA, 1x ``relay2`` ``Direct FT TX/RX`` ``ERR_RF_START_TIME_LATE`` and 1x ``relay1`` SA DL RX ``ERR_OP_START_TIME_LATE`` in 21 min SA burst. Investigate whether non-LBT direct TX or urgent (<= 5 ms) IPCs overlap those starts.
  - **Resolved (2026-12-16) — SA-05m, switching from ``throughput`` to ``balanced`` or ``power`` left stale ``throughput`` RACH geometry and ``HARQ: off``:**
    Observed on both SA-compiled (``build_sa_ft_sink_capt``) and plain-RA (``build_ra_ft``) FT images when running ``dect sett --profile balanced`` after a ``throughput`` run: persisted NVS settings kept ``RACH start subslot: 2``, ``RACH resource length: 6 slots``, and ``HARQ: off``, causing every ``balanced`` Association Response to miss its advertised deadline by ~1.4–1.7 ms. Fixed in ``profile_apply()`` by restoring default RACH geometry (``start_subslot``, ``length_slots``, ``max_transmission_length_slots``, ``cw_min_sig``, ``cw_max_sig``) and ``harq_disabled = false`` for ``DECT_SETTINGS_PROFILE_BALANCED`` and ``DECT_SETTINGS_PROFILE_POWER``.

- **SA-02, done - HARQ switch in the L2 settings:** ``dect sett --harq on|off`` (``struct dect_settings_dlc::harq_disabled``, default on) switches the burst mode of scheduled access on and off (see the burst mode below).
  The value is applied on the FT and on every PT, and it has to be the same on both sides.
  The MAC sample refuses HARQ off in a build without scheduled access.
  Mode 1 is allowed with HARQ off when scheduled access and crypto are enabled (SA-03; control signaling and random access still use HARQ).
  ``dect_mdm`` refuses the value, because the modem MAC always uses HARQ for the user data, so the burst mode applies only between devices of this sample.
  Random access does not support data without HARQ, so with HARQ off the data in the RA resource still uses HARQ.

RA policy (SA-01b3 and SA-01e):

An RA resource of 22 slots in every frame (the throughput profile) leaves no slot at all.
The resource takes the slots 1 to 22, and the response window of a request starts 3 subslots after the request ends (clause 6.4.3.4, DECT_Delay 0), so the responses to the requests of the last slots take the slot 23 and the slots 0 to 5 of the next frame, which the next RA resource takes again.
The result on the boards was ``-ENOSPC`` for one downlink slot in every frame.
The two Kconfig options ``DECT_PHY_MAC_SAMPLE_SA_RA_LENGTH_SLOTS`` and ``DECT_PHY_MAC_SAMPLE_SA_RA_REPETITION_FRAMES`` are the interim solution.
They set the RA resource of an SA build for every cluster, also when the table is empty, and the policy below replaces them.
The defaults are 6 slots and a repetition of 100 frames (once in a beacon period of 1000 ms), so the RA resource and its response window are in 2 frames of every 100 only, and about 90 % of the cycle is for scheduled access.
The RA resource that a relay advertises to its own PTs also defaults to 100 frames (``DECT_PHY_MAC_SAMPLE_SA_RELAY_RA_REPETITION_FRAMES``, updated from 10 once relays allocate scheduled access places to their own PTs).
A repetition of 2 took the slots of every frame, because a response window of the DECT delay 1 goes on to the next frame, so it left 8 % of the cycle to scheduled access.
A change of the RA settings makes the profile ``custom``, which scheduled access refuses, so the policy has to set the RA resource itself.

- **Order:** the SA places come first and the RA resource takes the largest contiguous run of free subslots that is left.
  The footprint of the RA resource is more than its length.
  It also has to cover the response window of the last request, which starts at the end of the request plus the HARQ feedback delay plus 1 subslot (clause 6.4.3.4, DECT_Delay 0), and, when the response is a MAC PDU to a request with the PHY header format 001, the PT takes the response window as one frame (clause 6.4.3.4).
  The slot map of the allocator reserves the footprint, so that no SA place meets it.
  The Random Access Resource IE has one start subslot and one length that repeat in the frames of its repetition (clause 6.4.3.4, Repeat 01), so the free run has to be the same in every frame of the repetition.
  With an SA period of one frame the SA places are in every frame, and the RA resource uses what is left of every frame.
  The beacon frame stays as it is today.
- **Size:** the length is at least the maximum RACH transmission length of the settings (MAX RACH Length in the IE) and grows with the number of PTs that use random access, up to the free run.
  The PTs that use random access are the neighbors that are not in the SA table: the neighbor limit minus the PTs of the table (the neighbor limit is 16 in the throughput profile).
  Each PT that moves to scheduled access frees RA time, and the RA resource grows back when its place is released.
  The throughput of the PTs that use random access depends on the length of the resource, so a shorter RA resource costs uplink throughput, which a cluster with scheduled PTs accepts.
- **Contention window:** ``Cwmin_sig`` and ``Cwmax_sig`` follow the number of PTs that use random access (clause 6.4.3.4: CW_MIN = 8 x Cwmin_sig, CW_MAX = 256 x Cwmax_sig, both 0 to 7).
  The throughput profile uses 0 now, which fits a single PT.
  The formula is tuned on the boards.
- **Change at any time:** the FT sends a new Random Access Resource IE in the cluster beacon (the beacon is re-encoded, with the SFN field of the IE), and a new Resource Allocation IE for each PT whose SA place moves (clause 5.11.2, in the association response, a cluster beacon or a unicast message).
  A PT reads the RA IE only from the beacons, so for up to one beacon period it may still use the old resource.
  The change therefore never overlaps the old and the new resource.
  When the RA resource shrinks, the new IE comes first, and the SA place in the freed time is announced after the new RA resource is in force.
  When the RA resource grows, the SA places that are in the way are moved or released first.
- **Controller:** the RA RX windows and the beacon of the FT are scheduler operations and not reservations of the controller today.
  The allocator of SA-01b3 therefore has to treat them as unavailable, or the RA resource has to become a reservation of the controller.
  The second way is the one the allocator needs when the RA resource moves.

Fair share of the scheduled access resources (SA-01b3):

- **Who:** every associated PT gets a share automatically, up to ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PTS``, which is also the size of the table.
  The PTs after the maximum stay in the random access time.
  The PT is added to the table when its association response is built, and is removed when it is released or the cluster stops.
  The ``dect mac sa set`` command makes a PT a set PT instead: it keeps its service, its place is searched first, and the share is what that leaves.
  ``sa del`` removes the entry, and the PT is in the share again when it associates the next time.
- **Share:** the FT finds the frames and slots that nothing else uses, in the work queue ahead of the response, after the beacon frame, the RA footprint and the places of the set PTs are in the map.
  A candidate is a phase of a period and the longest run of contiguous slots that is free in all the frames of the phase, at least two slots.
  The period is a divisor of the cycle (the beacon period in frames), because the allocation repeats in the frames of its period (clause 6.4.3.3, Repeat 01).
  One pattern of a period covers only the frames of its phase, so a layout where the RA resource is in some frames of the cycle (for example 1 of every 10) has several patterns: the share is the best pattern, then the best pattern in what is left, and so on, up to ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_MAX_PLACES`` patterns.
  A pattern is the slots of the run times the frames of the phase in a cycle, the smaller period wins a tie, and a pattern after the first one needs 2 % of the slots of the cycle, so a small leftover does not cost an IE.
  With the throughput profile, the RA resource of 22 slots every 10 frames from the frame 1 and the beacon frame, the cycle of 100 frames has the patterns of the frames 3 and 8 of every 10 (period 5, 24 slots), the frames 4 and 9 of every 10, the frames 5, 6 and 7 of every 10 (period 10), and a smaller one of the frames 10, 30, ..., which is about 70 % of the cycle.
  With the RA resource in every second frame and DECT delay 1 the response window takes half a frame more, so there is the single pattern of the slots 16 to 23 of the even frames, which makes 8 slots in 25 frames, 8 % of the cycle.
- **Parts of the PTs:** with as many PTs as patterns or fewer, each PT gets whole patterns, the next biggest pattern always to the PT with the fewest slots so far, so one PT gets all the patterns, and two PTs get about half each.
  With more PTs than patterns, the PT number i takes the pattern i modulo the number of patterns, and the PTs of a pattern split its run equally.
  Each part is an uplink resource and a downlink resource right after it, with the downlink one slot shorter when the part is odd, so that the response of the FT to a request in the uplink part is in the downlink part (see the use of the places below).
  A PT has one place, so one Resource Allocation IE, for each of its parts (clause 5.11.2: the first IE has Add 0 and replaces the allocation of the PT, the next ones have Add 1 and are additional allocations).
  The patterns do not depend on the number of the PTs, so a PT that associates or is released changes which patterns a PT has and the lengths of the parts, and not the frame patterns.
  A PT that does not get at least two slots stays in the random access time.
- **On the fly:** the association response runs in the modem callback with a deadline, so it only takes the part of the new PT from the share that was found ahead, without the map, and asks the work queue to find the share again.
  The places of the PTs that are in the table change with the number of PTs.
- **Announcement of changed places:** the table keeps a hash of the places that each PT was told last, in the association response or in unicast messages.
  The association response carries the first 4 IEs at most, so that it fits its response window.
  A PT with more places is told all of them again, with the first IE replacing the allocation, in unicast messages 300 ms after the response.
  When the work queue finds a PT whose places differ, it queues the Resource Allocation IEs (clause 5.11.2) for the associated PT, in the DLC queue of the PT as MAC IE items with no DLC header and no sequence number (``dect_phy_mac_dlc_tx_queue_add_resource_alloc()``).
  The queue pages the PT, and the IE goes in the next TX occasion of the PT, in the order of the queue, as any data (with HARQ in the throughput profile).
  The new IE is sent as soon as the place changes, and the PT is not asked to confirm it before the new PT gets its place.
  A PT that has not received the IEs yet can use the old places for a short time, and the old and the new places can overlap in that time.
  The make-before-break order of the RA policy, with the confirmation of the PT, comes with the PT side (SA-01c).
  A PT that loses its place (the number of PTs is more than the share holds) is not told yet, and it keeps the old place until it associates again.
- **Status:** ``dect mac status`` shows the access method of each child (random access, or scheduled access with its number of places, its slots of the cycle and whether the PT was told) and a section with the profile, the patterns of the share with their share of the cycle, and the places of each PT of the table.
  ``dect mac sa list`` shows every place of each PT.
- **Use of the places (SA-01c, first implementation):** a place is a private random access window.
  The PT keeps the places of the Resource Allocation IEs of its parent (``struct client_sa_place`` in the association: first frame, period, start slot and slots of the uplink and downlink part together).
  Only a place with both resources, a repeat in frames, the validity 0xFF and the SFN is used, and the other IEs are printed and ignored.
  The IE with the type 00 releases all the places, and the Add 0 replaces them (clause 6.4.3.3, Table 6.4.3.3-1).
  The places are cleared when the association ends.
  The TX time selection of the PT (``client_rach_tx_time_select()``) takes the place with the earliest window whose uplink part is long enough for the PDU, and builds the request and waits for the response exactly as in the random access resource, with no contention window because the window is private.
  The window that the selection uses ends so that the request is in the uplink part and the response room (the delay and the minimum response window) is in the downlink part.
  When there is no place that fits (for example a PDU that is too long for the uplink part), the PT uses the random access resource of the parent as before.
  The frames of a place are counted from the beacon frame up to the validity of the random access resource of the parent, as the reservation of the cluster covers them.
  The FT has one periodic RX item for each uplink part of a place (places with the same first frame, period and start together, handles 500 to 507 and so on in ranges of 8, ``cluster_sa_rx_rebuild()``), with the same filter, the identification of the PT by its Short RD ID and the response as the random access RX.
  The downlink part has no RX item, so the response of the FT is sent in it, and the RX items of the frames next to each other do not meet (a whole frame of RX in every frame took the radio from the responses on the boards).
  The random access end, the response window and the RX duration of the FT use the window of the frame (``cluster_ra_window_get()``), so a frame of the scheduled access is handled as a frame of random access with its own geometry.
  The RX restart after a response finds no room in the uplink part and does nothing.
  The FT data for the PT goes with the paging in the beacon and the exchange that the PT starts, as before, so there is no FT-initiated transmission in the downlink part (with HARQ on; the burst mode below sends it without being asked).
  Limits: one exchange for each place and each occurrence (no refill chain, so the throughput of one PT is below that of a random access resource in every frame), the frames after the validity of the random access resource are not used, a part that is too small for the PDU falls back to the random access resource, and a relay gives no places.
  The native tests cover the IEs of the PT, the choice of the place and the windows of the FT.
- **Burst mode (SA-01d, SA-02, SA-03):** ``dect sett --harq`` is the direct switch between the two Scheduled Access modes (``dect_phy_mac_sa_burst_set(s->dlc.harq_disabled)`` in ``dect_phy_mac_sample_settings.c``):

  - **``--harq on`` (burst mode OFF — private-window HARQ mode, SA-01c):** ``dect mac status`` reports ``Burst mode: off``.
    Scheduled Access still allocates places, but each place operates as a private random access window with one HARQ-protected exchange per occurrence (zero contention backoff) and a HARQ ACK/NACK response in the downlink part (up to half the place, capped at 6 slots; FT uses semi-continuous RX).
    Unsolicited FT downlink burst TX (``cluster_sa_dl_work_handler()``) and PT downlink burst RX (``client_sa_dl_rx_work_handler()``) are disabled; the FT pages the PT in the cluster beacon and delivers downlink data with HARQ inside PT-initiated exchanges or HARQ responses.
    PDUs that do not fit in a place fall back to the parent's RA window.
  - **``--harq off`` (burst mode ON):** user data (DLC SDUs: IP, ICMP, UDP, TCP) goes in bursts in the scheduled places, with **HARQ off** and no response window.
    Without HARQ a lost user-data PDU is not retransmitted, so the sender gets no feedback and the loss is left to the layers above (about 0.1 % of the datagrams in the tests).
    **HARQ for MAC control PDUs remains active in burst mode:** Keep Alive, Association Request/Response, Release, Resource Allocation IE updates, and paging responses still use HARQ on the parent's sparse random access (RA) window (once per 1000 ms in the SA profile) so association state and link liveness stay reliably acknowledged.
    Security Mode 1 is supported in burst mode when ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS`` and ``CONFIG_DECT_PHY_MAC_SAMPLE_SECURITY_CRYPTO`` are enabled (SA-03).
    A place is a whole frame of the pattern, with a downlink part of ``CONFIG_DECT_PHY_MAC_SAMPLE_SA_BURST_DL_SLOTS`` slots (default 3, at most 6) and the other slots as the uplink part (21 slots with the default).
    The share patterns and their assignment to the PTs are the same as without the burst mode.

  - **Uplink:** the PT sends the PDUs of the DLC one after the other in the uplink part, with a gap of 3 subslots between them, each PDU with its own handle and no wait for a completion (``client_sa_burst_time_get()``).
    The first PDU of a window starts 4 subslots after the window start (the guard of the TX; +3 subslots when the place starts at slot 0), and the last 3 subslots of the uplink part stay free, so that the PT can switch from TX to the RX of the downlink part.
    ``client_dlc_capacity()`` caps burst PDU size to the widest usable ``window - guard`` across the PT's ``sa_place[]`` entries (using shared ``client_sa_burst_place_guard_ticks()`` and ``client_sa_burst_place_window_ticks()`` helpers), so narrow uplink places (for example 7 UL / 3 DL slots, where at most a 3-slot PDU fits) fragment cleanly instead of looping on oversized PDUs.
    **Coexistence with RA control HARQ:** because the parent's RA window repeats only once per 1000 ms, a pending MAC control HARQ transaction (such as a Keep Alive with backoff or retry) can have its ``harq_timing.tx_start .. rx_end`` scheduled 1000 to 1800 ms in the future.
    Burst uplink does **not** use ``client_harq_radio_available()`` as a ``not_before`` floor (doing so would push ``earliest`` past the 40 ms burst horizon and stall all SA user data during the entire idle gap ``[now, tx_start)``).
    Instead, ``client_sa_burst_time_get()`` checks ``client_harq_busy_end(start, end)`` and skips only candidate slots that overlap a pending HARQ ``[tx_start, rx_end]`` interval (with ``dect_phy_mac_security_tx_draining()`` still enforcing the replay window), and ``client_dlc_work_locked()`` does not gate burst DLC traffic on HARQ process availability.
    On a PT-FT relay, ``client_sa_burst_time_get()`` skips parent occurrences that overlap the relay's own cluster (``dect_phy_mac_cluster_beacon_sa_time_clear()``), avoiding ``ERR_OP_START_TIME_LATE`` and scheduler contention on the upstream hop.
    The PDUs are scheduled at most 40 ms ahead, so a burst of the next place does not wait in the modem, and a PDU that does not fit in the window goes to the next place.
    A PDU that is not yet to be scheduled makes the DLC worker retry after 5 ms, which is the normal pacing and not logged.
    The FT receives each uplink part with one continuous RX that starts 3 subslots after the window start (``CLUSTER_SA_RX_START_SUBSLOTS``), because the downlink TX of the frame before may have just ended.
  - **Downlink:** the FT sends the downlink data of a PT in the downlink part of its places without being asked (``cluster_sa_dl_work_handler()``, woken immediately by ``dect_phy_mac_cluster_beacon_sa_dl_wake()`` on data enqueue or upstream congestion and polled every 10 ms, for occurrences in the next 40 ms).
    ``cluster_sa_dl_occurrence_get()`` steps ``base`` back into the active cycle when ``beacon_data.last_tx_frame_time`` has already moved to the next submitted cluster beacon, avoiding a 350 to 500 ms blackout before each beacon.
    The PDU is a unicast PDU with PHY header type 2 and no HARQ feedback request, built from the queue of the PT, and an occurrence with nothing queued is left empty (clause 5.4.3) unless a Radio Device Status IE (clause 6.4.3.13, ``Memory Full`` or ``Normal operation``) is due for flow control, in which case a standalone 1-slot PDU is sent (or the IE is piggybacked on queued data).
    The PT receives with one continuous RX in each downlink part (``client_sa_dl_rx_work_handler()``), scheduled from the latest beacon time with the priority of a forced RX.
    On a PT-FT relay, ``client_sa_dl_rx_schedule()`` skips parent downlink RX windows that collide with the relay's own cluster (``!rx_conf->radio_in_place``) instead of submitting them to the scheduler.
    The PT stops scheduling these RX windows while its parent tracking has missed two or more beacons, because the tracking has the radio then and the windows would only fail the admission.
    The FT does not page a PT for its data, as long as the PT has been told its places and the burst mode is on (``ft_assoc_pt_dl_burst()``), because the PT answers a page only with an uplink PDU and a PT that only receives would be counted as a paging failure and its queue discarded.
    The paging stays for the announcement of the places and for the release.
  - **Reassembly:** a lost fragment leaves an incomplete SDU.
    The scheduled access overlay sets the reassembly lifetime (``CONFIG_DECT_PHY_MAC_SAMPLE_DLC_RX_TIMEOUT_MS``) to 2 s, because nothing arrives later without HARQ and the 10 bit DLC sequence number wraps in about 16 s at 60 SDUs/s.
    A segment that conflicts with an incomplete context of the same sequence number is taken as the first segment of a new SDU, and the stale context is replaced (counted in ``dect mac status``).
  - **Status:** ``dect mac status`` shows the burst mode and, with it on, the counters of the FT (occurrences of the downlink parts, PDUs, slots, bytes, empty, busy and failed occurrences, TX done and failed) and of the PT (scheduled RX windows, done and failed, received PDUs and bytes).
    The counters are cleared when the mode changes.
  - **Measured** (nRF9151 DK, 1 s beacon period, throughput profile, MCS 4, UDP): one PT 613 kbit/s uplink, two PTs 611 and 610 kbit/s, three PTs 437, 454 and 239 kbit/s (about 1.13 Mbit/s in total), and downlink about 220 kbit/s with 3 downlink slots (a slot carries about 155 bytes, 60 occurrences a second).
    The share patterns give each of 3 PTs 30 % of the cycle.
    The PT with 239 kbit/s had its MCS lowered to 2 or 3 although its SNR allowed 4, and its TX queue was full (open: the cause of the MCS drop is not found yet).
    When a PT associates, the FT rebuilds its RX items and announces the new places, and the radio operations that overlap in that time fail with ``-16`` and CRC errors for a short time.
  - **Open:** all the airtime of the cycle (the frames after the validity of the RA resource, the patterns that start late), a longer beacon period with a longer RA repetition, more PTs than ``DECT_PHY_MAC_SAMPLE_SA_MAX_PTS``, and a measurement report IE.
  - **SA-03, done (single hop, 1-relay chain, and 3-leaf star verified 2026-12-11) - Security in the burst mode:** Mode 1 (AES-128 CTR/CMAC, 5-byte MIC, ETSI TS 103 636-4 V2.2.1 clauses 5.9 and 6.4.2.5) is enabled for scheduled-access burst TX/RX strictly under ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS`` (legacy RA-only builds are unchanged and still reject ``--harq off``).

    - **Gates and ordering:** removed the security-off gates in ``validate()``, ``ft_assoc_pt_dl_burst()``, ``cluster_sa_dl_burst_pt()``, and ``dect_phy_mac_client_rach_tx_send()``.
      On the PT, ``dect_phy_mac_client_rach_tx_send()`` checks ``dect_phy_mac_security_tx_draining()`` and plans ``client_sa_burst_time_get()`` before encoding so ``-EAGAIN`` horizon deferrals never burn TX sequence numbers or drop a pending ``RESYNC_HPC`` PDU (and restores ``sa_burst_next`` on any subsequent failure).
      On the FT, ``cluster_sa_dl_pdu_send()`` checks ``dect_phy_mac_security_tx_draining()`` before popping an SDU, and ``cluster_sa_dl_work_handler()`` schedules places in chronological order so security sequence numbers and DLC segments go on air monotonically.
    - **Crypto scheduling lead and cooperative yielding:** software AES-128 CTR/CMAC on a 500 to 700 B PDU takes ~2 to 4 ms on the 64 MHz Cortex-M33.
      When Mode 1 is active, ``CLIENT_SA_BURST_SEC_LEAD_MS`` (10 ms) and ``CLUSTER_SA_DL_SEC_LEAD_MS`` (8 ms) add lead time inside the 40 ms burst horizon, and both burst loops yield cooperative ``dect_phy_ctrl_work_q`` between encrypted PDUs (``K_NO_WAIT`` reschedule on the PT, ``k_yield()`` on the FT) so ``dect_phy_api_scheduler_th`` and ``dect_phy_ctrl_msgq_th`` are not starved.
    - **Unit tests and hardware verification:** covered by ``test_burst_mode_survives_dropped_pdus_and_multi_wrap_outage`` (dropped PDUs, multi-wrap outage > 4096 PDUs, lost ``RESYNC_HPC`` recovery, replay-window drain), ``test_secured_sa_burst_capacity_horizon_and_tx`` (12-byte overhead, horizon retry sequence preservation), and ``test_secured_sa_dl_burst_order_overhead_and_drain`` (chronological place ordering, 12-byte overhead, drain SDU preservation).
      On nRF9151 DK (2026-12-11, ``TESTING_throughput.rst``, band 2): single hop UL passes 100K to 700K (**649.0 kbit/s**, 0.50 % loss) and DL passes 100K to 300K (**305.0 kbit/s**, 0.00 % loss; 306.0 kbit/s ceiling at 350K vs 314.0 kbit/s ``sec none``); 1-relay chain passes 50K to 150K in both directions (**140.0 kbit/s** UL at 0.00 % loss and **153.0 kbit/s** DL at 0.42 % loss after SA-05g); 3-leaf star simultaneous UL passes 100K x 3 (**306.0 kbit/s**, 0 % loss) and reaches **583.0 kbit/s** aggregate at 200K x 3 (vs 610.0 kbit/s ``sec none``) with **0 MIC failures** and **0 replay drops** across all runs.
  - **TODO SA-04 - Header compression in the performance overlay:** ``overlay-phy-mac-sa-perf.conf`` turns the CVG header compression off (``CONFIG_NET_L2_DECT_CVG_HC=n``), because the compression adds several copies of every datagram and the receive path of the FT takes more CPU time than the burst rate allows.
    Study the optimizations that make it possible to enable the compression again in that overlay: fewer copies of the datagram in the compression and the decompression, in-place header rewrite in the net buffer, and a measurement of the CPU time of each step on the FT receive path with the compression on and off (the 1.2 Mbit/s rate of the overlay, and the other debug options of the overlay, which are part of that difference).
    The compression saves bytes in every datagram on air, so the gain of the throughput has to be weighed against the CPU time.
- **Beacon frame:** the whole beacon frame is not available, so every period that contains the frame 0 of the cycle (the phase 0) has no place.

All of scheduled access is under ``CONFIG_DECT_PHY_MAC_SAMPLE_SCHEDULED_ACCESS`` (default off), which ``overlay-phy-mac-scheduled-access.conf`` of the ``dect_shell`` sample enables.
Without it the sources, the shell command and the Resource Allocation IE SDU are not built, and nothing on the air or in the memory changes.
The new controller role is an enumerator only, and no existing behavior of the controller changes.

Configuration (proposal, confirmed by the list, slots-per-period and short-RA decisions): ``dect mac sa add <long_rd_id> <dl_slots> <ul_slots> <period_frames>``, ``sa del <long_rd_id>``, ``sa list`` and a ``--sa_max_pts`` setting for the table size.

Simultaneous FT and PT operation
-------------------------------

This section describes the experimental implementation and remaining design work,
not a conformance claim.
FT and PT describe relationships: the device acts as PT toward a parent FT, and as FT toward
its associated children, using one half-duplex radio.
Role concurrency alone does not provide routing or the convergence layer.
The lower DLC routing subset is described in `DLC dependencies`_; CVG remains outside MAC.
Signaling requirements and timing limits still need conformance and interoperability testing.

Device-type groundwork
~~~~~~~~~~~~~~~~~~~~~

The persistent ``dect sett --dev_type PT|FT|PT-FT`` setting selects allowed roles.
The option name and uppercase role values follow the L2 DECT shell convention.
It defaults to PT; existing stores without the new key also default to PT.
The value uses FT=1 and PT=2 capability bits, matching the networking interface, with PT-FT=3.
It is stored as a separate one-byte ``dect_phy_settings/mac_device_type`` entry so the existing
common and embedded FMAC settings layouts do not change.
Malformed stored values and failed reads/writes are reported explicitly.

PT permits parent association, parent RACH data/raw TX, and paging responses.
FT permits own beaconing and child data.
PT-FT permits both command families; discovery and cleanup commands remain available to all types.
This setting configures the experimental MAC, not the modem MAC or raw PHY test tools.
Both settings readout and MAC status show the selected type.

Type changes take effect after successful persistence, without reboot.
Reject changes while a local cluster is starting/running, a parent association exists or is pending,
background scanning or MAC traffic is active, or external-command callbacks are still registered.
An idle established parent association still blocks a type change.
Settings reset restores PT and follows the same activity check.
Select FT explicitly on existing beacon devices after upgrading.

Selection alone does not provide complete concurrent operation, FT-mode association signaling,
or the later driver configuration API.
The role model is kept separate from shell parsing so it can be mapped to driver configuration
when the MAC is copied alongside the modem-MAC implementation.

Reservation-core groundwork
~~~~~~~~~~~~~~~~~~~~~~~~~~

``drivers/dect/common`` provides the bounded, spinlock-protected radio backend.
``dect_phy_mac_radio`` retains the MAC adapter interface.
PT-FT parent tracking, own-cluster operations, and direct responses use concrete
ownership inside admitted reservations. DeSH and raw PHY dispatch policies remain
separate; sharing admission does not make them a single generic dispatcher.
This remains experimental rather than a supported concurrent FT/PT product API.

Each reservation has a role, link identity, lifecycle generation, carrier, and modem-time window.
Explicit before/after allowances cover acquisition and transitions; callers must derive these
allowances from modem latency information, including a carrier switch where applicable.
Admission treats the radio as half-duplex across all carriers and rejects overlaps regardless of
owner or priority.
Periodic admission checks the complete recurring pattern, not just the current dispatch horizon.
An atomic earliest-fit search selects a phase on a caller-selected timing grid.
The search is bounded to 1024 candidates; failure leaves the caller's window and token unchanged.
The first implementation supports single windows and indefinitely repeated windows.
Finite repeat counts remain adapter policy. Only explicitly preemptible,
unsubmitted work can be displaced, with notice to its owner.

Concrete operations are acquired within one occurrence of an admitted envelope.
Acquisition checks owner, carrier, the complete window including allowances, and other operations.
Mark ownership submitted before calling the modem, and complete it on API rejection or modem
completion. A cancellation request alone does not release submitted airtime.
Canceling a reservation prevents new acquisitions and retires its unsubmitted operations;
submitted operations retain immutable windows until individually completed.
Atomic replanning changes only future reservation timing and rejects conflicts without losing
the previous reservation. Already acquired operations keep their original windows.
Pool tokens include a slot serial so stale completion cannot retire a reused slot.
The core does not allocate memory or call the modem.

Scheduler dispatch calls optional ownership hooks before submitting an operation.
It allocates and installs the completion snapshot before the modem call, and rejects a handle
that still has an accepted snapshot. An owned TX/RX requires distinct nonzero handles.
For combined operations, admission includes the response delay and complete RX duration.
Ownership retires only after both completions, regardless of completion order.
API rejection retires the snapshot immediately; a later failure to requeue a periodic operation
does not retire the already accepted occurrence.
Completion timestamps older than snapshot submission cannot retire a reused owned handle.
Purging scheduler bookkeeping retains accepted owned snapshots until their completions arrive.
Allocation failure prevents submission rather than losing ownership after acceptance.
The existing scheduler still allocates in thread context; its new adapter does not make the
general scheduler interrupt-safe.

Each background-scan start advances a non-wrapping lifecycle generation.
The scheduler preserves that generation in queued operations and accepted completion snapshots.
Submission and completion callbacks must match the running scan's generation before changing
tracking state, metrics, or debug indications. Scheduled timestamps remain timing information,
not lifecycle identity: a negative drift correction may move a valid RX before its initial frame.
Old completions may still update their generation-matched diagnostic history.
Generation exhaustion rejects another start and requires a reboot.
In PT-FT mode, each background scan also has a recurring tracking reservation.
Parent association admits and starts tracking before queuing the association request.
The response retains that admitted scan instead of tearing it down and reserving it again.
Request setup failure rolls back the scan. A response cannot retain a parent association if
protected tracking has been lost and cannot be restarted; child state remains independent.
Drift correction replans that reservation before moving queued operations.
A conflicting correction retains the old plan and reports the conflict while preserving the
valid newly received beacon observation. General tracking uncertainty growth is
still pending; bounded discovery/rephasing handles parent loss separately.
Successful tracking RX windows without a valid parent beacon increment a saturating consecutive
miss counter. Valid beacon observations reset it, including observations received while a
timing replan conflicts. Failed RX/submission, duplicate or older completion windows, and
intentionally skipped beacons do not increment it. Failed windows do not reset it either.
Both PT and PT-FT release the affected parent at the persistent configured threshold
(``max_beacon_rx_fails``, Kconfig default 20, zero disables). This replaces the old
180-second scan timeout and indefinite PT-FT tracking policy.
The threshold is captured when creating an association, matching L2 DECT shell usage.
Changing the persistent default affects new associations only, not active links or their
tracking restarts.
The release is deferred to the control work queue, outside scheduler locks.
Before cleanup, the client rechecks the scan generation and captured threshold condition, so
reception or stop/restart can invalidate a queued loss notification.
Local release clears parent-only queues, HARQ, producers and tracking and attempts a
long-inactivity Association Release without requiring peer notification to succeed.
Children and unrelated parent links remain active. Runtime opt-in Mesh management
can discover and associate a feasible replacement parent; manual mode does not.
Parent RACH selection rejects resources beyond the later of two beacon periods and advertised
validity, including a TX selected beyond that deadline.
If association request selection encounters either freshness limit, the attempt retains its
protected scan rather than rolling tracking back. The response-wait worker checks for new
beacon observations every 100 ms and retries selection once per observation. Invalid resource
parameters, admission failure, and queue failure remain terminal errors.
Acquisition expires after the greater of three seconds and two advertised beacon periods
plus two scheduler horizons (currently one second). Once a request is queued, a separate
three-second response deadline starts. Responses received before request submission are ignored.
Release during acquisition cancels tracking and pending work without sending a release PDU.
Association acquisition retains its separate bounded wait rather than using the release trigger.

Own-cluster admission reserves a conservative contiguous envelope from LMS through the last
advertised RACH response tail, repeated at the beacon period.
It searches alternative frame-grid phases around parent reservations and checks that every
parent retains a reachable upstream transaction in a complete future parent beacon period,
not merely in initially free airtime before the first own-cluster envelope.
This is a feasibility probe, not a recurring parent service grant or a throughput guarantee.
The probe requires a fresh parent observation, but forecasts one future beacon period using
the advertised recurring layout. The cached observation's absolute expiry is not a deadline
for this hypothetical period. Forecasting never updates the neighbor cache or authorizes TX:
actual transmissions still require resources fresh through the selected packet's end.
Beacon TX, LMS, and scheduled RACH RX acquire concrete operations inside that envelope.
Failure to allocate or enqueue the full layout rolls back future operations and reservations.
Automatic startup uses a separate asynchronous, scheduler-owned channel survey rather than
the global RSSI scanner that suspends scheduling. FT and PT-FT both use the configured RSSI
dwell (``dect sett --rssi_scan_time``, default 200 ms), rounded up to whole frames with a minimum
of one frame. ETSI TS 103 636-4 V2.2.1, clause 5.1.2 and Table 7.2-1 require at least
``SCAN_MEAS_DURATION`` (24 slots) per channel; longer dwells reduce the chance of missing
sparse beacons.
Each measurement window starts 50 ms ahead, within a quarter of the scheduler window,
so scheduler flow control does not defer it.
The dwell is split into windows of whole frames that fit admitted gaps, for example
between PT-FT parent tracking windows. Later windows for the same channel stay on the first
window's frame grid and use a new operation handle. Per-subslot maxima, counts and
diagnostics accumulate across the windows, and the result is printed once per channel.
The search for a window covers up to 2 s; if no frame fits, the survey fails.
Measurements include modem RX/TX transition allowances.
Scheduler batching lead time is included separately from modem startup latency.
Existing band helpers enforce allowed carriers, including odd-only band 1 operation.
Candidates are tried in ascending channel order, excluding
the parent carriers themselves. All bands survey all allowed candidates. Eligible channels are
ranked by the fewest possible subslots (all-free first); among candidates within
``CHANNEL_DISTANCE_RSSI_MARGIN_DB`` (4 dB) of the lowest peak RSSI for that possible count, the
largest minimum distance from excluded channels wins, then lowest peak RSSI, then scan order.
Channels quieter by more than 4 dB still beat channel separation.
Symbol maxima are accumulated per frame-relative subslot across the complete dwell;
busy observations late in a multi-frame measurement cannot be hidden by quiet frames.
Since the current fixed resource map cannot omit
busy subslots, all 48 subslots must have complete, nonsaturated measurements at or below
the stricter of the configured busy threshold and Table 7.2-1's band-specific
``SCAN_RSSI_MAX`` minus the modem's maximum transmit power for the carrier.
This conservative policy can reject a partially occupied
channel that a future adaptive resource map could use.
Each measurement has a non-reused handle and concrete ownership until modem completion.
RSSI callbacks only accumulate measurements; selection and shell output run on the control
queue. Stop waits for the bounded measurement to drain; a missing completion is reported
and ownership is retained rather than allowing a conflicting restart.
Parent carrier or configured band changes invalidate the survey before beacon startup.
An explicit own-cluster carrier retains the admitted-LMS path.
Busy-LMS migration of a running cluster is described in `Busy-channel cluster migration`_.
Adaptive busy-subslot exclusion remains separate work.
Planning is refused while a parent association exchange is pending: the queued exchange does
not yet establish the stable parent link needed to validate a future upstream service period.
This does not improve the existing LMS procedure into a conformance claim.
Finer-grained RACH layout and packing remain future work.

Direct FT responses and restarted RACH RX in PT-FT mode acquire concrete operations inside the
same cluster envelope. HARQ response TX, association/Keep Alive response TX including LBT,
and RX recovery cannot bypass admission or fall back to an unowned modem submission.
Association and Keep Alive responses refresh their startup budget at submission, after encoding,
including LBT and callback/IPC headroom. The refreshed interval must still pass
cluster admission, and an exhausted budget after admission is reported without submitting TX.
The initial target is request end plus four subslots, not the advertised window's tail:
the reference peer can allocate a shorter response RX interval.
The modem MAC PT also ends its response RX one subslot after the end of the RA resource.
For a request in the RA resource, the response deadline is therefore the earlier of the
advertised window end and the RA end plus one subslot.
A Keep Alive response fits its downlink data to the slots left before that deadline, at most
four. If not even one slot is left, no response is sent and the data stays queued.
The RA resource is 14 slots (28 subslots): a secured association response, with the measured
processing and TX startup latencies, needs about 21.5 subslots from the request start.
Initial association state is
published only after successful response TX completion. Submission, deadline and TX failures
leave no new child; a failed reassociation response preserves the existing child.
TX completion does not confirm PT reception. Without child inactivity expiry, a response
transmitted successfully but missed by the PT can still leave a locally admitted child listed.
In cleartext mode, a format 001 Keep Alive also fetches prepared or retransmission HARQ data:
the preparation worker may already have moved all DLC queue bytes into the HARQ process.
The response retains its logical HARQ reservation through TX
completion. Failure restores the prepared/retransmission state; successful TX waits for the
peer's HARQ feedback. Prepared data that doesn't fit the remaining response window is not
re-segmented, because HARQ transmissions must be identical; the FT releases the reservation
without sending and keeps the data prepared for a later request.
Association requests and Keep Alives not received on an owned random access RX, such as on
the client RX of a PT-FT relay, have no response window and are ignored before a release is
claimed or data is dequeued.
The physical completion handle remains intact when clearing the pending
response, even though its logical identity belongs to the HARQ response range.
The response clock also retains elapsed hardware-cycle time from the request handling.
Re-anchoring the general app modem-time estimate to a delayed event must not erase time already
spent on encoding. A newer modem-time estimate still takes precedence.
The additional 300 us submission allowance covers the observed approximately 214 us admission
path, 31 us TX API call, and approximately 31 us app-clock quantization. It is separate from
the modem-reported startup and LBT budgets and still requires on-target validation.
RX recovery uses the refreshed response end, not the request timestamp.
Failed response submissions and modem completions emit deferred ``RA response timing``
diagnostics with the request, request handling, submission, and completion timestamps, configured
startup/LBT budgets, response subtype, radio reservation begin/end relative to request handling,
remaining modem-startup/LBT margin at the TX API call, and measured API duration. Printing stays
outside modem callbacks;
the bounded reporting queue counts dropped reports explicitly. These diagnostics are needed
to validate the submission budget on target; native timing tests do not establish that budget.
The bounded direct-operation table allocates no memory in modem callbacks.
Each operation gets a non-reused boot-local modem handle; its logical HARQ identity remains
separate. Late completions cannot retire a later response or restarted RX. Exhausting the
direct handle range reports an error and requires a reboot.

Semi-continuous RX stops after a unicast PDC. A valid addressed HARQ-request PCC supplies that
PDC's end for an explicit RX tail handoff, before queuing the timed response.
The end of a random access request and RX completion also permit this handoff. The received prefix
remains submitted and pinned until its normal completion; this is not early token retirement.
Siblings inside one envelope must not overlap in airtime, but do not pay the envelope's
external transition guard twice. Their protocol builders supply TX/RX transition timing.
After envelope removal, submitted descendants retain their individual external guards.

Stopping the cluster invalidates future admissions and cancels direct operations. A submission
already entering the modem API is canceled after that API accepts it, not before.
API rejection retires its concrete token immediately; successful submissions retain ownership
through cancellation until completion. Accepted scheduler operations also stay pinned until
completion, and prevent restarting the cluster while draining.
MAC callbacks remain installed until cluster operations drain, with a work-queue check covering
asynchronous scheduler retirement. An independent parent link keeps its callbacks and tracking.

Parent RACH candidate selection probes the full conservative TX/response window against
tracking and cluster reservations, including LBT and idle-transition allowances on all carriers.
It does not use the legacy fixed 500 ms own-beacon delay in PT-FT mode.
The selection probes remain advisory, but enqueueing now reserves the actual complete parent
transaction atomically. Association, HARQ data, HARQ retries, and Keep Alive use one combined
modem TX/RX request in PT-FT mode; no separately allocated RX can fail after TX has been queued.
Non-HARQ raw/data/release TX also receive a one-shot reservation.
Each queued transaction owns its reservation and releases it on rejection, removal, or dispatch.
Completion snapshots do not own that reservation: the independently submitted concrete operation
retains exclusivity until all modem completions, including after removal of the queue item.
The single-role paths retain their existing separate TX and RX scheduling.

Parent teardown invalidates remaining unsubmitted reservations for that parent only.
Queued work with invalidated tokens is rejected at dispatch; already submitted airtime stays
owned until completion. This does not yet cancel every submitted non-HARQ operation at the modem.
PT-FT association requests have unique TX and RX handles from a dedicated non-wrapping boot-local
range. Late request failures are matched to the exact pending attempt, not a reused fixed handle.
Exhaustion is explicit and requires a reboot, rather than permitting stale-handle aliasing.
Parent release and reassociation retire the old control handles before allocating new identities.
Other fixed control handles and modem-event routing still need review.

Stopping own beaconing stops its child-data producer without clearing parent state or unregistering
callbacks required by the parent. Stopping a parent producer also preserves active cluster callbacks.
Device-type changes remain blocked while reservations or submitted radio ownership remain.
MAC status prints reservation, operation, submitted, and cancellation-pending counts.

Native tests in ``tests/drivers/dect/phy_mac_sample/timing`` cover recurring conflicts beyond the dispatch
horizon, cross-carrier exclusion, transition margins, atomic replan failure, immutable submitted
windows, pool exhaustion, lifecycle reuse, independent role ownership, and interrupt-context
operation acquisition, submission, cancellation, RX handoff, and completion.
Integration tests also exercise the production scheduler with the ownership adapter, parent
tracking drift/lifecycle, own-cluster phase selection, parent resource expiry, and independent
role cleanup. The FT HARQ suite covers direct operation admission, RX handoff, cancellation
ordering, stale direct handles, capacity exhaustion, and submission/stop races.
FT-mode association fields and operating-mode changes have native regression coverage.
General tracking uncertainty growth remains incomplete. Earlier three-device
recovery was tested on target; this segmentation/scheduler/rephasing increment
still requires the combined hardware retest described in the sample README.

Agreed first concurrent milestone
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The parent and local cluster use the same network but may use different carriers.
Carrier-switch allowances are therefore part of admission, not a later optional extension.
The first milestone is an explicitly experimental pair of independent parent and child links,
without forwarding, Mesh capability claims, or Route Info procedures.
Parent loss must not automatically stop local beaconing or release children.
Invalidate expired parent resources and continue parent tracking until the configured
missed-beacon release threshold is reached (or indefinitely when that trigger is disabled).
Parent release retires only that association and its operations.
Do not treat one missed beacon as an immediate association release.

This separation follows reference MAC parent tracking and cluster-active release handling.
ETSI TS 103 636-4 V1.5.1 and V2.1.1 clause 5.8.6 require clearing state for the released
association, not unrelated child associations.
Release 1 clause 5.8.5 requires continued parent beacon reception after association;
Release 2 adds an explicitly negotiated exception for associations without cluster monitoring.
The initial milestone retains monitoring.

Annex A.2.2 in both versions requires an RD advertising simultaneous FT/PT operating-mode
support to indicate Mesh support as well.
The reservation core does not implement that capability, Route Info handling, or forwarding.
Do not claim Mesh or advertise a conformant simultaneous-mode capability solely because the
local device-type setting is PT-FT.

Current building blocks and gaps
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The client association state, FT child table, per-peer queues, HARQ, and neighbor beacon tracking
provide useful building blocks.
The client already has limited own-beacon avoidance when choosing a parent RACH occasion.
However, a scheduling-window delay and a beacon-overlap heuristic do not protect all radio use.
Direct FT response submissions are not visible to the general scheduler, and fixed child RACH
advertisements do not account for parent tracking and transactions.

The reference MAC in ``dect_sw/mac/`` provides relevant prior art:

- ``local_radio_control/dect_mac_lrc_state_cluster_active.c`` initially places the local cluster
  around the middle of the parent's period and budgets parent activity before child RACH resources.
- ``scheduler/dect_mac_scheduler.c`` protects future child RACH space even before all repeated
  operations exist in the concrete operation list.
- ``neighbor/dect_mac_neighbor_control_proc.c`` contains FT-mode association fields, but also
  explicitly incomplete PTFT support.
  Parent synchronization maintenance is also marked unfinished in cluster control.

These are planning patterns to reuse, not evidence that the reference fully supports dual role.
In particular, choosing the middle of a parent period is only an initial phase candidate:
the complete repeated reservation pattern must still pass admission checks.

Role contexts and radio ownership
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Keep the parent/PT and local-cluster/FT procedure state independent.
One radio coordinator owns reservations, transition margins, admission, and operation routing.
Do not introduce a single global role switch that makes these contexts mutually exclusive.

- Parent loss, release, or reassociation must not accidentally flush child queues or HARQ state.
  Whether to continue serving children after parent loss is an explicit policy decision.
- Stopping the local cluster must not unregister callbacks needed by the parent relationship.
  MAC callback registration remains active while either role or an accepted operation needs it.
- Every operation carries its owner, link identity, and lifecycle generation.
  Late completion or cancellation events retire only that operation, not a newer role instance.
- Audit peer lookup, release routing, and HARQ keys for parent/child ambiguity.
  Long or short RD identity alone must not silently select the wrong link context.
- Changes to shared network, channel, and radio settings require coordinated validation.
  Reject incompatible changes explicitly rather than changing the other role underneath it.

Reservations and transaction envelopes
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Plan radio obligations before submitting individual modem calls:

- Parent beacon RX includes timing uncertainty, acquisition time, and transition margins.
- Parent RACH access includes LBT, TX, turnaround, and the complete response/feedback RX window.
- Child RACH resources include advertised RX availability and the response tail that reception
  near the end of the resource can create.
- Own beacon TX and associated measurement activity are explicit reservations.

Check periodic reservations beyond the current modem dispatch window.
Compute transition margins from operation types, channel changes, and measured modem latencies.
Do not assume the reference scheduler already provides a complete transition model.

Reserve parent tracking and transaction capacity before constructing future child advertisements.
Choose an own-beacon phase and advertise only child RACH resources that the admitted plan can serve.
If capacity is unavailable, defer optional traffic or change future advertisements using the
applicable protocol procedure; do not silently remove already advertised resources.

Priority is not permission to overlap two committed obligations.
Only explicitly preemptible work can be displaced.
Cancellation is asynchronous, so a cancellation request does not immediately free accepted airtime.
Provide bounded service opportunities for parent and child traffic and report admission failures.

Continuous background timing
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Parent beacon tracking is an essential recurring service, not spare-time discovery scanning.
Keep discovery and optional RSSI work separately classified.
Maintain the observed beacon time, predicted phase, uncertainty, and missed tracking opportunities
for each relevant neighbor.
The receive window must account for uncertainty growth between observations.

A received beacon can move future reservations.
Revalidate conflicts after drift correction instead of only shifting a queued operation timestamp.
Keep the old ownership identity for already accepted operations until they retire.
Use lifecycle generations as well as scheduled time; a timing correction must not make an old
callback appear to belong to a restarted scan.

Preserve valid received beacon timing independently of scan scheduling lifecycle.
Distinguish planner displacement, modem failure, completed RX without a beacon, and parent loss.
Loss of synchronization needs an explicit degraded-state and recovery policy, not silent removal
of child state.

Immediate responses and protocol integration
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Keep the short-latency modem callback response path, but make its radio ownership visible.
Pre-reserve the possible response envelope; use preallocated, interrupt-safe insertion to select
and submit the response inside that envelope.
Do not put mutexes or heap allocation into this new scheduling path.

Association requests advertise actual FT operation while an admitted own cluster is running.
Network/cluster beacon periods and channel match the local cluster's advertised configuration.
TimeToNext uses the selected parent RACH TX start and the admitted local phase, including before
the first beacon completion; it is not calculated from encoder wall time.
This does not add Network Beacon transmission, Mesh capability, Route Info, or forwarding.

An associated parent is updated with setup cause 5 when the local cluster starts or stops.
The request carries zero flows and does not reset sequence state, HARQ, queues, or tracking.
The FT preserves the existing child's flow and response ownership when recording a mode update;
an unknown, mismatched, or releasing child is rejected rather than recreated.
Each exchange uses new TX/RX handles, and response delivery includes the RX handle so a response
from a retired exchange cannot complete a newer mode update or association.

Own-cluster startup is provisional until all parent updates succeed.
A rejected FT update retains the existing parent and rolls back the new cluster.
Accepted or unconfirmed FT updates require compensating PT-only notifications after rollback.
An explicit NACK does not require compensation for that parent because its old state is known.
Cluster stop does not wait for notification; an inverse update waits for any pending FT exchange.
A rejected, timed-out, or unsendable PT-only notification releases only the affected parent with
the incompatible-configuration cause. Notifications may wait, within a bounded acquisition
deadline, for a fresh parent beacon; they never authorize TX using expired RACH information.
Parent and child traffic state remains independent during these exchanges.

Announced cluster phase changes and timing-conflict recovery remain separate work.
Route PCC, PDC, and completion events using operation and peer context, not only a short RD ID.

DLC dependencies
~~~~~~~~~~~~~~~~

Routed data sits below the upper-layer SDU boundary in ``dect_phy_mac_route.c``.
It implements the Release 2 routing service of ETSI TS 103 636-5 V2.2.1 clause 5.2.8,
not a CVG entity. The header codec covers the complete routing bitmap of clause 5.3.4:
QoS, Delay, hop count and hop limit presence, and every Dest_Add value. Omitted addresses
decode as the backend (``0xfffffffe``) or broadcast (``0xffffffff``) identifiers;
valid Long RD IDs are 1 to ``0xfffffffd``. Reserved bits, reserved QoS or hop field values,
and Dest_Add values that the routing type does not allow are rejected.
The Delay field is carried unchanged; relays do not add their queuing delay.
Only the routing header is interpreted. The inner SDU remains opaque through parent/child queues;
local delivery removes the routing header and calls ``dect_phy_mac_route_sdu_received()``.
The networking adapter delivers those bytes to network L2 as a ``net_pkt``,
preserving the source Long RD ID, without decoding CVG in the MAC.

CVG/CDD already belongs to network L2 on ``desh_mdm_mac_dev``, where optional routing also
exists. Integration must select one routing owner: L2 routing over a direct DLC service,
or this DLC routing below L2 with L2 routing disabled. Do not nest routing headers or parse
CVG in the transit path. The PHY MAC sample uses the second arrangement:
the existing L2 CVG/CDD implementation frames/compresses IPv6 and exchanges
profiles, while MAC owns routing and DLC segmentation. The PHY MAC overlay
enables CDD client and server roles for runtime FT/PT selection. The IPv6 MTU
defaults to 1280; the Ethernet sink trial uses 1500 on every RD. The adapter admits
``DECT_L2_SDU_MAX`` (MTU plus five bytes with CVG) to include the Data EP header
on an uncompressed full-size packet.
The shell ``route_tx`` supplies a transparent CVG test IE independently of the DLC router.
The other branch's current optional L2 encoder uses a 12-byte type-101 header without the
sequence byte; that format is not assumed interoperable with this standards-based subset.

The originated routing types are:

- Type ``0b000`` (uplink to the backend): 6-byte header with Dest_Add ``010``.
  It follows the first usable parent only.
- Type ``0b011`` (downlink from the backend): 6-byte header with Dest_Add ``011``.
  Only a sink originates it, for packets that the IP stack forwards from outside the network.
- Type ``0b101`` (RD-to-RD): hop count 1, a configured hop limit, and a sequence byte.
  An RD includes both addresses (13 bytes). A sink omits its own address, as clause 5.2.8.4.1
  requires: Dest_Add ``011`` (9 bytes) for unicast and ``100`` (5 bytes) for broadcast.
  The sink uses this type for its own traffic, including CDD responses.
- Type ``0b100`` (Selective Source Routing) is originated for backend downlink
  when the opt-in SSR feature has a registered path. Otherwise type ``0b011`` is used.

Unicast data to a direct parent or child selects only that association. Data that this RD
originates for its parent, including the CDD Request, carries the routing header when the
parent supports Mesh (ETSI TS 103 636-5 V2.2.1, clause 5.2.8.4.1 and Annex C.2.2.1), and
needs only a usable link to that parent, not a usable route to the sink. This is selected by
``CONFIG_DECT_PHY_MAC_SAMPLE_PARENT_DATA_ROUTING_HEADER`` (on by default). A reference MAC may
not accept the header in data addressed to itself. Without the option, such data is sent
without the header, as for a parent without Mesh support. Downlink unicast
then uses a cached downlink route. Other unicast data is flooded over parent links and
FT-mode children, never PT-only children, except the incoming link. Downlink never goes
to a parent and uplink never goes to a child. Broadcast and multicast data goes to every
parent and child, including PT-only children, except the incoming link. A relay delivers
broadcast data and data for a joined multicast group locally and still forwards it.
Group data that reaches its hop limit or has no further hop is not an error.
Relayed unicast data that is flooded, without a known next hop, and finds no eligible link
is also dropped silently. A leaf relay receives every flood for a destination elsewhere
in the tree; reassembly must not report that as a delivery failure. Clauses 5.2.8.3
and 5.2.8.4.1 define flooding for unknown unicast destinations but no error for a flood
dead end. Uplink data, a known downlink next hop, and a parent route that is not usable
still report ``-ENETUNREACH``.
Verbose routing logs identify the source, destination and ingress of a discarded flood.
For the nRF9151 Picolibc build, ``ENETUNREACH`` is 114 and ``EALREADY`` is 120;
the native Linux errno numbering is different. The reported
``Reassembled routed SDU from 35021 rejected: -114`` therefore meant that
forwarding had no next hop, not that DLC reassembly failed or a duplicate was rejected.
In the four-device chain, 35021 was relay 2's short ID. A reply from relay 2 to
non-neighbor 4 is flooded towards both root 1 and relay 3. Root 1 has no onward
link after excluding ingress 2, so it discards its copy; the other copy reaches 4.
A reply to directly associated 3 selects only 3 and must not reach root 1.
Root errors during that isolated test need a routing trace; the device 4 flood
does not explain them. Duplicate suppression already returns success.
A bounded duplicate cache and hop limit constrain RD-to-RD loops. The sequence increments
instead of copying the reference's fixed-zero placeholder; hop count increases for every
forwarded hop that carries one, including the final direct link.
Uplink is accepted only from a child while a cluster runs, and downlink only from a parent,
which preserves cluster-tree direction. Backend types do not use duplicate suppression.

Cached Downlink Routing (clauses 5.2.8.2 and 5.2.8.3) is enabled with
``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL``. An FT relay or the sink records the child
that delivered each type ``0b000`` uplink source that is not its own direct child.
A downlink to that source then goes only to the recorded child while it is an FT-mode
child, until ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL_LIFETIME_S`` expires.
The table has ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_CACHED_DL_ENTRIES`` entries and replaces
the oldest one when full. Releasing a peer removes the entries that use it.

Selective Source Routing (clauses 5.2.8.3 and 5.2.9) is disabled by default.
``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_SSR`` enables the Source Routing MAC IE,
periodic upstream registration and a bounded sink table. A relay propagates the
sink's hop limit and validity, increments the advertised hop count, and substitutes
its own Source Routing ID within the covered depth. Registrations record the
advertised parent pointer, not necessarily the immediately associated parent.
The sink builds a reverse path, rejects cycles/incomplete paths, expires entries
after two validity intervals and removes affected records when a peer is released.
Registration submission failures are logged and retried after five seconds;
accepted registrations are refreshed at the advertised interval.

Each Next Hop, Routing Header, CVG, Register and Error element has its own DLC
extension header. Next Hop elements precede the Routing Header; CVG consumes
the remainder, while Register and Error terminate the control SDU without CVG.
Service-1 extension SDUs use ordinary DLC segmentation and reassembly; service-0
extensions are also accepted. An FT strips the next explicit hop before forwarding.
A missing/ineligible hop produces a Route Error upstream and falls back to ordinary
downlink routing without discarding the payload. The sink invalidates the reported
path. Optional hop fields are checked and advanced; Delay remains unchanged.
The explicit path is shortened when necessary to fit the 1536-byte DLC SDU bound,
and ordinary downlink routing completes the remaining path. Even the maximum
configured coverage does not reduce the 1500-byte IPv6 MTU.

Multicast Long RD IDs are a configured range: ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_FIRST``
and ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_COUNT``, which is empty by default.
An RD joins up to ``CONFIG_DECT_PHY_MAC_SAMPLE_ROUTE_MCAST_MEMBERSHIPS`` groups with
``dect mac route_mcast join``. Membership controls local delivery only; all RDs flood
group data. The standard does not define a multicast address range, so all RDs in a network
must use the same configuration.

Network L2 maps an IPv6 destination to a routing destination when MAC routing is in use:

- Multicast IPv6 destinations use the broadcast ID.
- Link-local destinations and destinations that share the first 96 bits of the own global
  address, or the first 64 bits of the configured ULA prefix, use the low 32 bits of the
  address as the Long RD ID.
- Any other destination uses the backend ID.

The mapping assumes that in-network addresses embed the Long RD ID in their low 32 bits.
A host behind an RD with another interface identifier in the same prefix is not reachable.

A child without Mesh support sends its data to its parent without a routing header. The MAC
delivers that data to network L2 with the child as the link-layer source and the parent as
the destination. L2 relays it to the MAC in the name of the child, because link-local scope
covers the whole mesh-under network (TS 103 874-3 V1.2.1 clause 5.2):

- Unicast data uses the mapping above. Data for the parent itself or for the child is
  not relayed.
- A sink relays only link-local unicast data, as downlink data (clause 6.1.2): type
  ``0b011``, or Selective Source Routing when a path is registered. IPv6 forwarding
  handles other unicast data at the sink.
- Link-local scope multicast data goes to the broadcast ID (clause 6.2.2), and L2 also
  passes it up for local delivery. Multicast data with a larger scope is not relayed.

The driver passes other relayed data to ``dect_phy_mac_route_relay_tx_in_place()``.
The MAC accepts it only from an associated child without Mesh support. It builds the header
that its own data to the destination would get, sets the child as the source, and excludes
the child as the ingress, so group data and floods do not return to the child. A sink
therefore includes the source address of a relayed broadcast instead of omitting it.
The relay itself is project-specific, because the standard does not define routing for a
child without a routing layer. The parent numbers relayed RD-to-RD data with its own
sequence counter, so if the child moves to another parent within the 30-second duplicate
cache lifetime, the new parent can reuse a sequence number for the same source and a
receiver can drop that packet as a duplicate.

The interface identifier is the sink Long RD ID followed by the own Long RD ID
(TS 103 874-3 V1.2.1 clause 5.4.2). The driver sets the link address from the
sink of the parent route; network L2 owns the IPv6 addresses and the interface state:

- The interface stays dormant until the first parent or child association and returns to
  dormant after the last one is released. A running cluster alone does not make it up.
- A root FT installs its link-local address, ULA and sink prefix when its cluster is
  created, without waiting for the first child.
- Writing a new transmitter ID while no association exists refreshes the link-local
  address at once and removes the stale ULA. A cluster or the next association rebuilds
  the rest.
- When the last association is released and the interface is dormant, the driver
  resets its link address to the own-ID form and L2 refreshes the link-local address.
  Zephyr rejects link-address changes while the interface is running, so a relay that
  loses its parent but keeps children keeps its old sink-based address until its
  children are released or reassociate.
A sink rejects backend-bound data with ``-ENETUNREACH``, because it is the backend end point,
and routes forwarded IP packets as type ``0b011``. L2 accepts a CDD response from the
backend ID when it has an associated parent, which is how a PT sees a response
from a sink that omitted its address. CDD requests address the immediate parent.
A root FT supplies its own CDC; a relay answers its children from its cached parent
CDC and does not invent a profile while waiting for that cache. Parent Route Info
sink/ASN changes trigger a refresh, and an accepted CDC update is sent to children.
With Mesh enabled, the driver reports a new parent association to L2, and the network as
joined, only after the Mesh evaluation finds the route to that parent usable, or after
1 second. Otherwise, the first CDD request after the association can fail with
``-ENETUNREACH``. A new parent association also starts the Mesh evaluation at once.
Later association events stay queued behind the held event, in their original order.
Root profile announcements also reach its children.
Ordinary MAC PDUs omit long addresses, so RX resolves the incoming short ID
against live associations and rejects ambiguous parent/child matches.
Per-link queues retain their existing HARQ/paging behavior and explicit capacity/backpressure.
Acceptance is not an end-to-end acknowledgment; next-hop failures are logged locally.
The backend connection mode persists independently of the settings structure and
defaults to auto: FT enables it, PT-FT and PT do not. The shared ``dect sett``
shell has no option for it, so a PT-FT sink override is not reachable from the shell.
Changes require idle MAC roles and traffic.
Backend connection is a routing endpoint declaration, not an external network connection;
a root FT without Ethernet is still the sink of its Mesh network.
The optional DeSH W5500 sink configuration adds IPv6 forwarding and existing L2
prefix/CDD handling. Ethernet supplies the upstream default router and /64;
the DECT subnet embeds the sink ID to form a /96. The Ethernet ND proxy publishes
direct children on association and multihop peers after their first uplink packet
to a global destination outside the /96; an upstream return route to the /96 is
only needed for inbound-first traffic to multihop peers.
This is IPv6 routing, not IPv4/NAT or automatic upstream route setup.
Opt-in automatic parent management now uses Route Info in configurable cluster beacons
and one parent. ``mesh start --auto`` starts the configured device's roles: FT starts a
cluster, PT acquires a parent, and non-sink PT-FT acquires a parent before starting a cluster.
Own clusters reuse automatic RSSI/channel selection and the persistent cluster period.
The start-up survey measures each channel for the longer of the configured RSSI scan time and
the own beacon period plus one 10 ms frame, so the beacon of a nearby cluster with the same
period is always inside the window. A neighbor with a longer period can still be missed.
Without explicit discovery channels, automatic mode visits all supported channels in the
configured band using a bounded cursor and phase sweep; ``-c`` restricts that search.
Stopping automatic mode also releases its selected parent and stops its owned cluster,
including pending surveys and paused recovery, without resuming that cluster. An explicit
beacon stop suppresses automatic cluster restart. Plain ``mesh start`` retains manual role
startup and explicit-channel discovery, and its stop retains established links.
Root advertises its Long RD ID at cost zero;
relays propagate the sink and application sequence with a strictly higher local cost.
Supported periods are 500, 1000, 1500, 2000, and 4000 ms; the default remains 2000 ms.
Beacon encoding, repeating scheduler operations, RACH validity, SFN, and association
TimeToNext use the same selected period. RACH validity is half the period in 10 ms frames
and never exceeds the 8-bit field. Root FT and PT-FT both reserve complete cluster
envelopes, including LMS and the last RACH response tail, and bind accepted operations
and direct responses to concrete ownership until terminal callbacks.
The application sequence is not a topology epoch and must not be used as one.
Network Beacon RX fields are decoded, and the discovery of a cluster by its Network Beacon is
described in `Network Beacon channel`_.
The RD Capability Mesh bit is always set (see `Interoperability with the modem MAC`_).

Automatic mode preserves manual defaults and must be enabled while idle. Discovery operations
reserve radio gaps separately from essential parent tracking and the local cluster.
Parent loss retains local child service. Stale advertisements withdraw reachability without
shortening the configured tracking-loss threshold. Cost 255 retains a healthy local parent link,
but disables routed forwarding toward it until a feasible advertisement returns.
Finite infeasibility or a changed reachable sink still releases the parent.
Candidate selection excludes associated children and revalidates the neighbor snapshot.
Association rejection backoff is preserved across subsequent advertisements.
Idle discovery without a local cluster or parent admits a continuous 4020 ms RX promptly,
covering every supported period plus two frames. Recovery gap discovery maintains an independent phase
cursor for each configured channel in a 4000 ms phase domain.
After admission, the next 480 ms scan targets a phase 240 ms later;
admission may move it forward to protect existing cluster airtime.
Before moving the requested phase, discovery tries shorter RX lengths in 10 ms steps down
to 20 ms. This samples the tail of a gap that cannot fit a full scan.
If the minimum length cannot fit at that phase, discovery searches forward for a
20 ms gap before choosing its longest fitting length up to 480 ms. Searching only
for 480 ms would starve recovery at short cluster periods with narrower gaps.
The next phase advances by half the actual admitted length. Advisory availability checks
choose the length; atomic reservation remains mandatory before submission.
This avoids repeatedly sampling only the beginning of a recurring gap.
Repeated scheduler handles wait for the previous terminal callback before resubmission,
including when single-role PT tracking widens to a full beacon period. Waiting does not
emit synthetic submission/completion failures or replace the accepted operation's snapshot.
Unrelated handles can still be dispatched.
For continuous dynamically sized RX, a deferred occurrence which is overdue after the
terminal callback advances to the next future occurrence on the original phase without
synthetic failure callbacks. Finite schedules and unrelated late operations retain their
existing error handling.
Continuous includes both zero and negative remaining interval counts; production tracking
leaves this count zero. Positive counts retain finite-schedule failure semantics.
If a parent transaction exhausts HARQ retries without feedback after a confirmed TX,
the client releases the stale association and notifies Mesh of parent loss. This repairs
one-sided association state after an explicit parent cluster restart even while its
beacons remain fresh. Existing target selection and persistent feasibility bounds still
apply to reacquisition. Valid NACKs do not imply lost association; packets which never
reached a successful modem TX also do not invalidate it.
After 17 successful gap scans per configured channel without a parent, PT-FT can pause its
local cluster for discovery and association with a 30000 ms deadline. Draining and cluster
restoration can take longer. The same fallback is attempted after 17 consecutive discovery
scheduling or completion failures; a successful scan resets that failure count. The child
table is retained. Accepted operations remain owned until terminal callbacks, and no new
discovery RX starts while accepted cluster work remains. Full-period RX rotates through
the explicit discovery channels while paused, and only fresh advertisements observed after
the pause can trigger acquisition. Full-band parent loss schedules one last-parent-carrier
probe before the normal channel walk continues. Each pause repeats this probe with full-period
RX, then advances an independent recovery band cursor from the lowest supported channel.
The recovery cursor survives pause deadlines, so lower carriers are revisited without starving
later carriers by restarting the first window on every pause.
After a configured target parent is lost, automatic band discovery prioritizes its Network
Beacon on the common channel for 60 seconds, including during paused discovery. An announced
Cluster Beacon is scanned at its announced time. After the priority period, last-parent
probing and the band sweep continue; the target remains mandatory.
Association keeps the stored sink and requires the
neighbor cost to be strictly below the stored local bound; resulting local cost may stay
equal or improve, never increase. An acquired parent is protected before
the local cluster tries its old phase and, if necessary, admits a new phase.
Failure or the deadline restores the cluster and imposes a 30000 ms cooldown before the
next pause. If a new parent leaves no safe cluster phase, it is released to prefer the
children. Missing terminal callbacks keep ownership pinned and produce explicit warnings,
not unsafe RX or fabricated completion. Mesh stop cancels discovery/acquisition and restores
the cluster after accepted work drains; explicit beacon stop abandons the pause and cannot
implicitly restart the cluster. Single-role PT children widen phase reacquisition after
two missed beacons, but a long pause or RF loss can still exceed their configured loss
threshold. Three-device continuity remains subject to hardware validation.
An FT stop/start retains the last successfully installed beacon phase for the same network,
local RD ID, channel, and period, selecting the next occurrence at least one second in the future.
The phase cache is RAM-only and is updated only after complete scheduler installation.
A regressed modem start clock invalidates reuse.
PT-FT startup does not reuse that cache. It centers its complete cluster envelope in the
free time between admitted parent tracking windows, using the greatest common divisor of
both periods, then applies the normal earliest-fit and parent-service admission from that
candidate. Earliest-fit placement alone put the envelope just after the parent beacon,
leaving about one parent RACH occasion per period for upstream traffic. Centering keeps the
parent RACH occasions before the envelope usable and leaves equal drift tolerance on both
sides. This is implementation policy, similar to the reference MAC's middle-of-period
relay start, not a specification requirement. Resume keeps the phase known to children.
Same-root phase reuse avoids unnecessary conflicts; bounded pause discovery handles a root
restarting at an arbitrary conflicting phase without requiring that cache.
Scan timing/completion diagnostics and candidate status expose missing reception separately
from stale, infeasible, child, or cooldown exclusions.
The single ``dect mac status`` command includes a compact Mesh section only when enabled.
It reports management mode, reachability, sink/cost, parent target, discovery, recovery,
and the persisted feasibility bound without repeating association identities.
Scan counters, modem timestamps, and cached candidate details require verbose MAC output;
there is no separate Mesh status command.
An automatically selected parent's ownership is recorded independently of pending acquisition.
Recovery restoration clears the acquisition marker but retains ownership, allowing automatic
Mesh stop to release the recovered parent and tracking before restart. Manual stop still
retains established associations.
Decoded PDU control and routing actions precede verbose output. Discovery completion waits
50 ms for queued candidate processing before further selection/scanning, and eligible
advertisements wake the manager promptly. Gap scans never interrupt reserved child service;
only the explicit bounded recovery pause temporarily stops beacon/RACH service.

Conservative feasibility is persisted before parent acquisition: the sink must remain the same
and local cost may only decrease, including across restart or unsuccessful acquisition.
Equal/better recovery is supported; arbitrary longer-path repair is intentionally unavailable.
Storage errors block acquisition; corrupt records block automatic startup.
A bound of another network or another local Long RD ID is cleared at startup with a warning,
because it protects nothing in the new context. An explicit coordinated reset with the
topology stopped is required to relax a bound of the current network and identity. Ordinary
settings reset does not erase it. Manual parent selection or independent resets in a live
topology are outside this loop-prevention policy.
A configured join target is the only parent to follow, so the bound does not limit it and
there is no sink hold-down: the bound follows the route of the target (its sink, and its cost
plus one), is stored when that changes, and still gives the cost that this RD advertises.
The mode is runtime opt-in, not persistent. Stop cancels pending acquisition and discovery,
preserves established links, and advertises withdrawal while retaining the stored bound.

Per-link queues now carry short service-0 SDUs and segmented service-1 SDUs.
The maximum reassembled SDU is 1536 bytes, including any routing header.
Oversized input is rejected rather than truncated. Queue admission has both count
and remaining-byte limits, independent for parent and child links.

Capacity comes from the actual MCS, PHY transport block, MAC/MUX/DLC headers,
and advertised RACH resource. Parent traffic stages one fragment and retains it
across transient admission failure. HARQ retries retain the original encoded packet.
Mode 1 subtracts its overhead before selecting any fragment.
DLC ARQ service types 2 and 3, multiple HARQ processes, security, and packet forwarding are not
inherent requirements of radio coexistence, although interoperability or product requirements
can require them independently.

Proposed milestones and validation
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The proposed first scope is one parent, one local cluster, the same network and carrier, existing
HARQ limits, and independent traffic on both links.
This scope and the parent-loss policy need agreement before implementation.
Different carriers, multiple parents, forwarding, and scheduled access are separate extensions.

1. Add owner-aware reservations and operation lifecycle handling, preserving single-role behavior.
2. Integrate protected parent tracking, drift correction, and stop/restart handling.
3. Admit the own-cluster phase and child RACH advertisements around parent commitments.
4. Integrate complete parent transactions and scheduler-visible immediate FT response envelopes.
5. Add dual-role signaling and independent role start, release, reassociation, and stop behavior.
6. Validate a parent FT, a dual-role device, and a child PT, then increase child count and load.

Steps 3 and 4 must both be complete before enabling live concurrent operation.
Native tests must cover periodic conflicts, response tails, drift in both directions, asynchronous
cancellation, stale callbacks, admission rejection without queue loss, and role-local teardown.
On-target tests must show continued parent beacon tracking and bounded progress on both traffic
directions, including reassociation and role stop under load.
Every missed tracking opportunity or rejected reservation needs a reason and a counter.
Single-role FT/PT operation must retain its existing regression coverage.

Busy-channel cluster migration
------------------------------

ETSI TS 103 636-4 V2.2.1 clause 5.1.3 requires an RSSI-1 measurement before an RD announces
resources or transmits on them (Last Minute Scan, LMS). Clause 6.4.2.3 and Table 6.4.2.3-1
let a cluster beacon set Next Channel and carry Next Cluster Channel, the operating channel
of the cluster for the next cluster beacon period. The specification does not define when an
FT changes the channel, how many busy beacons it tolerates, or how a child that missed the
announcement finds the cluster again. The FT side follows the reference MAC; the PT side adds
a bounded band search before releasing the parent.

FT side (``dect_phy_mac_cluster_beacon.c`` and ``dect_phy_mac_channel.c``):

* A busy LMS cancels that beacon occurrence and logs
  ``Cluster beacon skipped: channel <n> busy at LMS (<count>/<limit>)``. A free LMS before the
  decision resets the count and logs ``Cluster channel <n> free again after <count> busy
  results``.
* An LBT busy result of a cluster TX (data or release to a child, HARQ response, RA or
  association response) counts as one busy result without skipping a beacon. The log shows
  ``Cluster TX hit LBT busy: channel <n> (<count>/<limit>)``. A cluster TX that passes LBT
  ends a streak that has no busy LMS; a streak with a busy LMS ends only at a free LMS. The
  limit is ``CONFIG_DECT_PHY_MAC_SAMPLE_CLUSTER_MIGRATION_BUSY_LIMIT`` (default 4). A move
  that an LBT result triggers is anchored to the next beacon that is at least four frames
  ahead. This is project-specific. The reference MAC (``dect_mdm``) instead reselects from
  the modem channel load notification against ``cluster.channel_loaded_percent``
  (default 80); the sample does not support that setting yet (TODO R2-16).
* The first busy LMS or LBT result starts a background reselection survey. It takes one 10 ms single-frame
  RSSI sample per candidate in the gaps between the cluster's own radio operations, starting
  50 ms ahead and spanning up to 5 s, and retries after 100 ms when no gap fits.
* Candidates are the next 32 harmonized channels after the current one in band order, with
  wraparound. The current channel, the parent channels, the channels of the other clusters of
  the network that the Network Beacons gave, the Network Beacon channel, the guard channels
  within one carrier (``+/- 1`` overlapping and ``+/- 2`` adjacent channel numbers, skipping
  unsupported even numbers on odd-only band #1) of the parents, the other clusters and the
  Network Beacon channel, and the four most recently left channels are excluded and do
  not count toward the 32.
  When no other candidate exists, the exclusions are dropped in steps: first the channels next
  to the others, then the recently left channels, and last the other clusters and the Network
  Beacon channel, which leaves the current channel and the parents.
* A candidate is usable only when every sample is complete, unsaturated and at or below the
  busy threshold. Usable channels are ranked by the fewest possible subslots, then largest
  minimum distance from excluded channels within ``CHANNEL_DISTANCE_RSSI_MARGIN_DB`` (4 dB) of
  the lowest peak RSSI, then lowest peak; free uses the stricter of the configured free
  threshold and -85 dBm.
* After the limit of consecutive busy results (four by default), the FT selects the best channel, logs
  ``Cluster moving from channel <old> to <new>`` and sets Next Channel with Next Cluster
  Channel in the following beacons. The beacon length always reserves the two octets of
  Next Cluster Channel. The cluster moves at the end of the radio window of the first
  announcing beacon that passes LMS. Without one within three beacon periods, it moves
  unannounced.
* The move replans the cluster reservation and updates queued scheduler operations to the
  new channel. With a 500 ms beacon period, the first beacon on the new channel comes two
  periods after the announcement, otherwise one period.
* Without a usable channel, the cluster stays (``No usable channel for cluster migration
  from <n> (survey <k>)``) and the next busy LMS starts a fresh survey. The survey also samples
  the current channel, as a reference only.
* After ``CONFIG_DECT_PHY_MAC_SAMPLE_CLUSTER_MIGRATION_FALLBACK_SURVEYS`` surveys in a row
  without a usable channel (default 3, zero disables), the FT takes the least busy candidate,
  with the ranking of usable channels (fewest possible subslots, then lowest peak), but only
  when it ranks better than the current channel in the same survey. Otherwise the cluster
  stays. The move is announced like any other, and the log adds ``(least busy, no usable
  channel)``. A move, or a free LMS that ends the streak, resets the count. This is
  project-specific. The recently left channels stay excluded, so repeated moves go through
  other channels, and each move needs a new busy streak of the limit again.
* Resuming the cluster after an announced move uses the announced channel.
* ``dect mac status`` reports skipped beacons and channel changes, including unannounced
  changes.

PT side (``dect_phy_mac.c`` and ``dect_phy_mac_nbr_bg_scan.c``):

* Every stored beacon of the tracked parent sets parent tracking to the channel of the next
  cluster beacon period: Next Cluster Channel when Next Channel is set, otherwise the receive
  channel. One received beacon therefore also recovers a missed announcement.
* Only the periodic tracking RX moves. Operations already handed to the modem keep their
  channel. Their completions, before the first occurrence on the new channel, neither count
  as misses nor trigger a release. A PT-FT replans its parent reservation first.
* Uplink TX uses the neighbor channel, which the first beacon received on the new channel
  updates. Uplink sent between the announcement and that beacon still uses the old channel.
* At the missed-beacon release threshold, the PT searches the parent on the harmonized
  channels after the lost channel in band order, one channel per tracking occurrence
  (``Parent <id> lost on channel <n>; searching channel <m> (<i>/<max>)``). A received
  beacon ends the search and the parent is followed on that channel. By default, the search
  is limited to 27 channels, which covers all alternatives in the enabled bands.
  Band 1 search uses only odd channels, per the harmonized standard.
  ``CONFIG_DECT_PHY_MAC_SAMPLE_PT_PARENT_SEARCH_MAX_CHANNELS`` sets this limit; zero releases
  at the threshold without a search. A disabled release threshold also disables the search.
* Miss counting includes elapsed tracking windows, including those skipped by the scheduler.
  At the default RX interval of one, the threshold of 10 is crossed after about 20 s.
  Recovery starts at the next completed RX window, then searches before releasing the parent.
  Full-period phase probes overlap the next occurrence, so the search normally takes two
  beacon periods per channel for a PT (about 4 s at the default period).
* With a parent beacon RX interval above one, the PT can miss the announcement and depends
  on the search.

Open items:

* Migration also runs for a cluster started on an explicit channel. Decide whether an
  explicit channel pins the cluster.
* A PT-FT whose parent moves onto the PT-FT's own cluster channel is not handled; both
  clusters then share the channel.
* Frame Offset is not used to time the move.
* No network management event reports a cluster channel change.
* Invalid LMS measurements are not counted as busy and do not trigger migration; see the LMS
  TODO in `Open questions`_.
* Possible TODO: a Network Beacon on a fixed channel that ends with LBT busy is lost for one
  Network Beacon period, because the periodic item has no retry. Consider a retry in a later
  free frame of the same period, with a limit.
* Possible TODO: a Network Beacon with LBT busy does not count toward the busy results of the
  cluster channel. It is on another channel than the cluster, unless both are the same, so
  the count would need the channel check first.
* Possible TODO: Next Channel comes from a survey that starts at the first busy result and
  needs the whole busy streak to finish, and each candidate has one 10 ms sample. Consider a
  standing candidate table that idle gaps refresh, so a move can start at the decision and
  rank the channels by more than one sample.

RD ID conflicts
---------------

ETSI TS 103 636-4 V2.2.1 clause 4.2.3.2 requires a Long RD ID to identify an RD uniquely in
one network. The Long RD ID is provisioned (``dect sett -t`` in dect_shell), so a duplicate is
a configuration error, and the specification defines no on-air procedure to find one.
Clause 4.2.3.3 lets every RD select its Short RD ID at random, with equal probability for all
values in 0x0001-0xFFFE. Clauses 5.1.2 and 5.8.3 require an RD that detects another RD using
its Short RD ID to consider the value invalid and generate a new one. Clause 5.8.5 requires
the FT to reject an Association Request whose Short RD ID it knows to be in use by an RD with
a different Long RD ID. Table 6.4.2.5-2 provides the reject cause "Conflict with Short-RD ID
detected".

``dect_phy_mac_rd_id.c`` detects and reports conflicts. A Long RD ID conflict does not stop
the cluster or release associations:

* ``dect_phy_mac_handle()`` checks every received MAC PDU first. The direct PDC path handles
  Association Requests earlier, in interrupt context. The module therefore keeps its own
  spinlock-protected cache of up to 16 Long/Short RD ID pairs heard in the local network,
  instead of using the neighbor and parent lists, which use mutexes.
* A PDU is in the local network when the PCC Short Network ID equals the 8 LSB of the
  local Network ID. For a beacon, the 24 MSB in the MAC header must also match.
* **Local Long RD ID in use:** a PDU in the local network that carries the local Long RD ID
  as transmitter is dropped. The first one for each Long/Short pair in the four-entry report
  history logs ``Duplicate long RD ID: another RD uses the local long RD ID <id> (short RD
  ID <s>, channel <c>)``.
* **Earlier Short RD ID still transmits:** a child that associates again with a new Short RD
  ID, or a parent beacon with a new Short RD ID, puts the earlier pair in a four-entry list.
  A PDU with the earlier Short RD ID and the same Long RD ID logs ``Duplicate long RD ID
  <id>: earlier short RD ID <s> still transmits (channel <c>)``, subject to the same
  four-entry report history. A PDU without a Long RD ID matches only if no other cached RD
  uses that Short RD ID. These PDUs are still processed. An association that uses the Short
  RD ID again removes the entry.
* An FT rejects an Association Request that carries the local Long RD ID with cause "Other
  reason". It rejects a request with cause "Conflict with Short-RD ID detected" (Reject IE
  octet ``0x20``) when the Short RD ID is the local one, or belongs to a child or a cached RD
  with a different Long RD ID.
* **Local Short RD ID in use:** a PCC in the local network from another RD with the local
  Short RD ID as transmitter makes the local Short RD ID invalid and logs ``Short RD ID <s>
  is used by another RD``. For a beacon, the 24 MSB in the MAC header must also match.
  An Association Response with the conflict reject cause does the same on the PT. A new
  random value (clause 4.2.3.3) replaces the invalid one only when no cluster beacon, parent
  association or child association uses it. This happens at once, or before the next cluster
  start or association attempt.
* ``dect mac status`` and ``dect status`` report the detections, the last Long RD ID conflict,
  Short RD ID regenerations and conflict rejects. The counters count received PDUs, not
  distinct conflicts. No network management event is raised.

The specification defines Short RD ID conflict handling, but not Long RD ID conflict
detection. The Long RD ID checks, the earlier-Short-RD-ID list and the log-only policy are
project behavior. Regenerating the PT Short RD ID after a conflict reject follows the
reference MAC; clause 5.8.5 requires only the FT reject.

Open items:

* Two RDs with the same Long RD ID can both associate with one FT. The FT treats the second
  request as a new association of the first RD and replaces it, then reports the earlier
  Short RD ID that still transmits. It does not reject the second RD.
* A PT-FT with a running cluster beacon or children, and a PT with a parent, keep an invalid
  Short RD ID until the role stops. A PT-FT with a running cluster beacon therefore repeats a
  rejected association request with the same Short RD ID. See TODO R2-13.
* The Association Release causes "Short RD ID Conflict detected in PT side" and "... in FT
  side" (Table 6.4.2.6-1) are neither sent nor handled.
* The known-identity cache retains at most 16 pairs and replaces its oldest entry when full.
  Entries do not age, and an identity or settings change does not clear them. A stale entry
  can therefore cause a false reject until it is replaced; an evicted identity can no longer
  support a conflict reject unless it is heard again.
* Two other RDs that share a Long RD ID are detected only when one of them associates again
  with the local RD.
* A DATA MAC PDU from an unknown RD that reuses an earlier Short RD ID can be reported as a
  conflict, because that header has no Long RD ID.
* The reject for the local Long RD ID uses a Reject Timer of 0 s.

Network Beacon channel
----------------------

ETSI TS 103 636-4 V2.2.1 clause 5.1.5 allows the Network Beacon on a limited set of channels,
to reduce the search time of other RDs, and clause 5.1.4 lets an RD that detects a Network
Beacon receive the Cluster Beacon that it announces. Which channel carries the Network Beacon
is a policy of the network, which the specification leaves open. Table 6.4.2.2-1 gives the
Next Cluster Channel and the Time to next, relative to the start of the packet that contains
the field. The sample uses one fixed channel, so that a searching PT starts there.

Setting
~~~~~~~

* ``CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_CHANNEL`` is the default: -1 is the first
  channel of the band (the default), 0 is the cluster channel, and any other value is the
  channel.
* The ``nw_beacon.channel`` setting overrides it. ``DECT_NW_BEACON_CHANNEL_NOT_USED`` takes the
  Kconfig value, 0 is the cluster channel, and any other value must be a channel of the
  band. The request ``NET_REQUEST_DECT_NW_BEACON_START`` takes a channel in the same way for
  the running cluster, and 0 is the configured value.
* The value is not signaled. An RD with another value only loses search time (see the PT
  and the cluster start below), so a mixed network works, but the search is then longer.
* The network ID is the only filter of the Network Beacon: the receive filter has the short
  network ID, and the MAC compares the whole network ID before it stores the Network Beacon.
  A Network Beacon of another network is not used.

FT transmission
~~~~~~~~~~~~~~~

* A value of 0 keeps the placement of R2-12 (same channel, frame before the Cluster Beacon).
* Otherwise the Network Beacon is a recurring scheduler item on its own channel. It has its
  own radio reservation (``cluster_nw_beacon_reserve()``), with the Network Beacon period, the
  length of the packet and the LBT before it, and the same margin as the cluster. The
  reservation searches the first free frame after the first Cluster Beacon, so it does not meet
  the cluster, the parent tracking or other owners, and it stays on its channel when the cluster
  migrates. A start fails with a warning, and the cluster runs without the Network Beacon,
  when no free frame exists in a Network Beacon period.
* The reservation check repeats the phases of both reservations every Cluster Beacon period,
  so the Network Beacon needs a free frame next to the cluster reservation in every period,
  although it is sent only once in a number of them. A full RACH, as in the throughput
  profile with the 500 ms Cluster Beacon, fills the period and leaves none. The FT limits the
  RACH fill (``cluster_nw_fill_limit()``) only when the cluster reservation at the configured
  fill leaves less time than the Network Beacon needs (LBT, one frame of transmission, one
  frame of alignment and the margins). The limit shortens the advertised random access
  validity, and the status of the start prints the limited fill. A cluster that is already
  running keeps its fill when the Network Beacon is started later by the L2 request.
* The transmission uses the minimum LBT period and the busy threshold of the RSSI settings. A
  busy channel skips that occurrence, and the next one is sent a period later.
* Time to next is computed when the scheduler takes the occurrence to the modem, from the
  start of that transmission and the times of the Cluster Beacons (the first one and each
  cluster period after it). The Next Cluster Channel is the channel of that Cluster Beacon.
* A busy cluster channel and a migration (see `Busy-channel cluster migration`_) change only
  that channel. The cluster moves right after the radio window of the Cluster Beacon that
  announces the migration, so a Network Beacon that points to a later Cluster Beacon carries
  the new channel, and one that points to the announcing or an earlier Cluster Beacon carries
  the old one. The announcing Cluster Beacon is known when its payload has been prepared;
  until then the old channel is sent. The Network Beacon item stays on its channel and
  reservation. If the move fails, the next Network Beacon carries the old channel again.

Cluster start (FT)
~~~~~~~~~~~~~~~~~~

With a fixed channel and an automatic cluster channel, the cluster start first listens on
the Network Beacon channel for the longest Network Beacon period (4000 ms) and two frames.
A PT-FT with a parent skips the listen: the parent tracking repeats every Cluster Beacon
period, so no window of that length is free. The Network Beacons that were heard during the
discovery of the parent stay in the table for the channel survey.
The listen is a radio reservation of the discovery owner and a scheduler receive item with the
network filter. The Network Beacons that are heard give the cluster channels of the network
(Next Cluster Channel, and the current channel when present). Then the channel survey runs,
and leaves out these channels and the parents, like a channel of a parent. Nothing heard
means no channel is left out. The Network Beacon channel itself is left out as well, and so are
the guard channels within one carrier (``+/- 1`` overlapping and ``+/- 2`` adjacent channel
numbers; odd-only band #1 skips unsupported even numbers) of the parents, the other clusters
and the Network Beacon channel, because a transmitter on an overlapping or neighbouring carrier
leaks into the channel. When the survey finds no other usable channel, it runs once more
without the channels next to the others, and then once more without the Network Beacon channel
exclusion. The reservation of an FT separates only its own Network Beacon from its own random
access. The other FTs of the network (the PT-FTs of a Mesh) send their Network Beacons on the
same fixed channel at times that the cluster does not know. On the channel of a cluster those
Network Beacons fall into its random access, where they make the listen before talk of a PT
fail and can overlap a random access TX at the FT. A start with an explicit channel does not
apply these exclusions. The channel reselection of a running cluster applies them, see the
busy-channel migration. A stop request cancels
the listen. The
parent list alone decides whether the survey result is stale.

PT discovery (Mesh automatic band search)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

1. The first scan is the Network Beacon channel, for the longest cluster period and two frames.
2. When a Network Beacon of the network was heard (``dect_phy_mac_nwb.c`` keeps one entry for
   each FT, valid for 12 s), the next scan is the announced Cluster Beacon: the channel is the
   Next Cluster Channel, and the start is the Network Beacon start plus Time to next (and
   cluster periods, when that is in the past), less two frames. The scan is at the exact
   time and lasts five frames. The normal flow follows: the Cluster Beacon is a candidate
   and the PT associates.
3. A scan that does not find the Cluster Beacon counts as a try of that FT, and the entry is
   dropped after two tries. A scan that cannot be reserved counts as a try as well.
4. When no entry remains, the existing sweep of the band goes on where it was. The Network
   Beacon channel is scanned again every 30 s while the sweep goes on.

The Network Beacon logic is for the first discovery of the automatic band search. The
recovery of a parent loss, an explicit channel list and the manual scan keep the existing
behavior.

Limitations
~~~~~~~~~~~

* The additional channels of Table 6.4.2.2-1 are not sent.
* Without a configured target parent, the PT scans first the cluster with the lowest path
  loss, which is the TX power of the Network Beacon (PHY header) minus its RSSI-2, and the
  earliest Cluster Beacon among equal ones. The RSSI alone would prefer a far RD that
  transmits with a high power. A Network Beacon with an RSSI below the minimum RX sensitivity
  (``association.min_sensitivity_dbm``, clause 5.1.4) or without a measured RSSI is skipped,
  also for a target parent; the check is on the RSSI, because it tells whether this RD
  receives the beacon. A Network Beacon has no Min Quality, so the margin of the Cluster
  Beacon check is not available for it. The parent selection uses the same path loss of the
  Cluster Beacon for equal route costs, then the lowest Long RD ID. The path loss is not
  checked against the own maximum TX power, so an uplink that is too weak is not detected
  before the association. With a target
  parent, only the cluster announced by the Network Beacon of that RD is scanned. The Network
  Beacon channel is listened to again when it is not in the table.
  A cluster whose scan found the Cluster Beacons is not selected again until a new Network
  Beacon of its RD arrives, so that a cluster that Mesh does not use as a parent does not keep
  the PT from the other clusters.
* The table keeps the RSSI and the TX power of each Network Beacon and the
  ``CONFIG_DECT_PHY_MAC_SAMPLE_NETWORK_BEACON_TABLE_SIZE`` RDs (default 4) with the lowest
  path loss: a new RD takes a free or an expired entry, otherwise it replaces the entry with
  the highest path loss when its own is lower, and is not stored when it is not.
* The Network Beacon of a fixed channel is not in the LMS coverage (see R2-03).
* The clock error over Time to next (up to 4 s) is covered by the margin of the scan only,
  not measured.
* A Network Beacon that is prepared before the announcing Cluster Beacon, but points to the
  Cluster Beacon after it, still carries the old channel. A PT that follows it misses once and
  tries again.
* Not tested on air against a reference peer.

Cluster and parent selection
----------------------------

A PT picks its parent in two steps: it first chooses which cluster to listen to, and then it
chooses a parent from the Cluster Beacons that it received.
The implementation is ``dect_phy_mac_mesh.c`` (candidates and ``mesh_run()``) and
``dect_phy_mac_nwb.c`` (Network Beacon table).

ETSI TS 103 636-4 V2.2.1 clause 5.1.4 (Selecting RD for association) requires that an RD that
detects Cluster Beacons evaluates the radio quality, RSSI-2 >= MIN_SENSITIVITY_LEVEL +
MIN_QUALITY. Among the beacons that meet it, an RD with Route Info IE (and optionally Load Info
IE) *should* calculate its own route cost to each detected RD and select the lowest, and from
equal costs the highest RSSI-2. Without Route Info it should select the highest RSSI-2. If no
beacon meets the minimum quality, the RD may associate with the highest RSSI-2, or continue
scanning. Clause 6.4.3.2 leaves the calculation of the route cost to the implementation: it is
between 0 and 255, linearly increasing, and every hop adds at least one. The link cost below,
the Long RD ID as the last key, the route bound and the sink hold are project-specific.

Step 1: which cluster to scan
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

This step is the first discovery of the automatic band search, before any Cluster Beacon
candidate exists (see `PT discovery (Mesh automatic band search)`_).

* A configured target parent (``network_join.target_ft_long_rd_id`` other than 0) is the only
  RD whose Network Beacon is used.
* Otherwise the Network Beacon with the lowest path loss wins, and the earliest Cluster
  Beacon wins among equal ones. The path loss is the TX power in the PHY header minus
  RSSI-2, not the RSSI, so that a far RD with a high TX power is not preferred.
* A Network Beacon without a measured RSSI, or with an RSSI-2 below the minimum RX
  sensitivity (``association.min_sensitivity_dbm``), is skipped.
* The route cost of a Network Beacon is not used here. The step only decides where to look.

Step 2: which parent to associate with
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Each valid Cluster Beacon of the network makes or updates a candidate (``dect_phy_mac_mesh_observe()``).
A candidate has the Long and Short RD ID, the channel, the route information (sink and route cost),
RSSI-2, Min Quality and TX power of the beacon. A candidate that was not heard for 12 s
(three times the longest Cluster Beacon period) is not used. While a PT has no parent, ``mesh_run()``
filters the candidates, and then orders the rest:

#. A configured target parent excludes every other RD.
#. An RD that is a child of this PT is excluded, so that a loop cannot form.
#. A candidate with cost 0 must be the sink itself. A route that says cost 0 with another sink
   address is not accepted.
#. The RSSI-2 must be at least the minimum RX sensitivity plus 3 dB times the Min Quality of
   that Cluster Beacon (clause 5.1.4). This check is made only when the PT has no parent.
#. When Mesh route selection is enabled, the route must be feasible: the sink must be the sink of the
   bound, and the advertised cost must not be above the bound (see below). A configured target
   parent is not limited by the bound, and the bound follows its route instead.
#. A candidate that was tried lately is skipped for 30 s (a longer time when the FT rejected the
   association with a wait time).
#. The order of the rest is: the lowest own route cost, then the highest RSSI-2, then the lowest
   Long RD ID.

The own route cost of a candidate is its advertised route cost plus the cost of the link to it.
The link costs 1 when the RSSI-2 of the Cluster Beacon is at least
``CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_GOOD_MARGIN`` dB (default 20) over the minimum quality
level of clause 5.1.4, and one more for each started
``CONFIG_DECT_PHY_MAC_SAMPLE_MESH_LINK_COST_STEP`` dB (default 6) below that. With the defaults a
link at -95 dBm with a minimum sensitivity of -100 dBm costs 4 (5 dB margin, 15 dB short, 3 steps).
A step of 0 gives every link the cost 1, so the own route cost is the hop count. An RSSI-2 that
was not measured costs 1. A candidate whose own cost is above 254 is not used.

The PT stores the own route cost of the selected parent in the bound and advertises it in its
own Route Info IE, so the cost of a link adds up toward the leaves, and every hop adds at least 1
as clause 6.4.3.2 requires. Strong links (more than 20 dB over the minimum) cost 1 and give
the hop count.
When Mesh route selection is off, every candidate is treated as a direct route to itself, all
costs are equal, and the RSSI-2 decides alone.

Example (test bed, band 2, minimum sensitivity -100 dBm): sink #1 (cost 0, RSSI-2 -49 dBm),
PT-FT #3 (cost 1, -42 dBm) and PT-FT #4 (cost 2, -46 dBm). All links are far above the good margin,
so each costs 1: the own costs are 1, 2 and 3, and a PT picks #1 although #3 and #4 have a higher RSSI-2.
If the link to #1 were at -95 dBm instead, its own cost would be 4 and the PT would pick #3
(own cost 2). To use #4 anyway, set ``network_join.target_ft_long_rd_id`` to 4. After the first
association of this PT, the route bound (below) limits the candidates to advertised costs up to
the cost of this PT, so #4 (cost 2) is not selected without a target, and #3 only
when the link to #1 is poor.

Route bound (loop prevention)
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

* When the PT starts an association with a parent, it stores a bound: the sink of the parent and the
  own route cost of the PT, which is the advertised cost of the parent plus the cost of the link.
  The bound is persisted and is used again after a restart (see the feasibility text of the
  Mesh design above). A target parent is followed in hops: the bound is its cost plus one,
  so that a changing link does not rewrite the stored bound.
* A PT with a parent accepts only a parent route that has the same sink and a cost below the bound,
  and it releases the parent when the route no longer qualifies. So a PT only moves toward the sink.
* A PT without a parent also accepts a route whose advertised cost equals the bound. Such a
  route is not from a descendant: a descendant advertises its own route cost, and every hop adds at
  least one to the advertised cost, so the descendants of this PT advertise more than the cost of
  this PT. A poor link to the stored parent therefore gives way to the next best route of the
  same cost class, for example a sibling at the same cost, also after a restart when the children are not
  known. A route with a higher cost stays refused. The PT does not take more than that, because a
  larger bound would admit its own descendants and could form a loop.
* While the PT has a parent, it does not search for a better one. It releases the parent only when the
  parent advertises a route that no longer qualifies, so a parent that gets a poor link later is kept
  (see CSEL-01).
* A configured target parent replaces the bound by the route of that parent.
* The bound can be relaxed by ``dect mac mesh reset`` after disconnecting, or by the sink hold.

Sink hold
~~~~~~~~~

If no feasible candidate advertises the stored sink after a start, the PT keeps the bound for
``CONFIG_DECT_PHY_MAC_SAMPLE_MESH_SINK_HOLD_TIME`` seconds (default 60) and logs
``Mesh sink N not reachable; holding it for 60 s``. This is normal in the first seconds after a reboot,
because no Cluster Beacon has been received yet. The warning does not stop the association,
as a feasible candidate that arrives within the hold time is used. When the time has passed
without a candidate, the PT clears the bound, and releases its children, and then any sink
can be selected.

Remaining work
~~~~~~~~~~~~~~

* **TODO CSEL-01 - Switching parent:** the selection runs only while the PT has no parent. A parent
  that gets a poor link later is kept until it is lost or its route becomes infeasible. Consider a
  switch rule with hysteresis (own cost difference and a minimum time) among feasible routes, and
  take care that the advertised cost of a PT that switches may rise, which its children see as a
  withdrawn route.
* **TODO CSEL-02 - Cost changes with the link:** the own route cost is calculated from one Cluster
  Beacon, so the RSSI-2 of that beacon sets the link cost. Filter it (average of beacons, or a
  hysteresis between the steps) before the cost is used for a decision, and check that the cost of a
  parent that changes does not release its children too often.
* **TODO CSEL-03 - Load:** the selection does not consider the load of a parent. Clause 5.1.4 allows
  the Load Info IE in the route cost. A PT in range of the sink with a good link always selects
  the sink, so the sink can carry all of the traffic.
* **TODO CSEL-04 - Step 1 and step 2 differ:** step 1 ignores the route cost and the link cost, so the PT
  can scan the cluster of an RD that step 2 does not select. The Network Beacon also has Route
  Info. Store it in the Network Beacon table and rank by the own route cost, so that step 1 prefers
  the same RD as step 2.
* **TODO CSEL-05 - Highest RSSI-2 when no beacon meets the minimum quality:** clause 5.1.4 lets the RD
  associate with the highest RSSI-2 in that case. The sample continues scanning.

Common scheduler
----------------

Scheduled access and simultaneous FT/PT operation need one scheduler that knows every radio operation of the MAC: beacon TX, random access RX and TX, allocations, scans, RSSI measurements, and short-notice responses.
The first shared component is implemented in ``drivers/dect/common`` with the
public interface ``drivers/dect/common/dect_radio_resource_ctrl.h``. It is selected by dect_shell
and ``dect_phy_raw`` and can be used by the future MAC driver.
Its name is ``dect_radio_resource_ctrl``: it controls radio resource admission and
ownership, rather than queueing and dispatching PHY operations. The existing DeSH
and raw PHY operation schedulers remain separate users of this controller.

Implemented backend capabilities include bounded static reservations and concrete
operations, recurring overlap checks, earliest-fit admission, generation-safe tokens,
accepted-operation draining, generated handles with owner event routing, and
displacement of explicitly preemptible unsubmitted work. Payload binding and
variable RX duration are evaluated at dispatch before modem submission.
All DeSH scheduler TX/RX/RSSI submissions share admission with raw PHY and owned
MAC operations, including single-role legacy jobs. Root FT direct responses also
use concrete cluster ownership. Other PHY tools that call the modem directly,
outside these adapters, are not brought into this backend by this increment.

The backend owns radio admission and lifecycle, not every producer's dispatch policy.
The DeSH adapter still has its thread, batching, queues, and legacy handles.
The raw PHY adapter retains its hopping, bursts, and owner preparation policy.
This is not yet a replacement generic dispatcher or the scheduled-access allocator.
Legacy queue allocation is not made interrupt-safe by a spinlock-protected backend.

Near-term restructuring: MAC transaction planning
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

Introduce one MAC planning interface for requests such as "send this many bytes to
this peer". Resolve association settings, encoded packet overhead, MCS, advertised
RACH resources, contention/backoff, LBT, feedback RX, and modem lead times internally.
The planner must find and atomically reserve a valid transaction, returning its
start time and ownership token, or an explicit failure/defer result. Returning an
unreserved timestamp is insufficient.

Reuse the existing timing and admission helpers rather than adding a second timing
implementation. Keep protocol-specific RACH rules in MAC planning, radio conflict
checking and ownership in the common backend, and modem submission in the PHY
operation scheduler. This is planned restructuring, not implemented behavior.

The dect_shell scheduler as a reference
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The dect_shell scheduler (``src/dect/common/dect_phy_api_scheduler.c``) is the reference.
The following features are kept:

- Operations are timed in modem time, as a frame time plus a start slot or subslot and a length or duration.
- Priorities, including forced TX and RX that may be scheduled past the normal window (``DECT_PRIORITY0_FORCE_TX``, ``DECT_PRIORITY0_FORCE_RX``).
- Periodic operations with an interval and an optional count, and completion callbacks for each operation and after the last one.
- Overlap check when an operation is added, with a margin from the modem latency information (``dect_phy_ctrl_modem_latency_min_margin_between_ops_get()``).
- Flow control on the number of operations pending in the modem, with a dynamic batch size (the dect_shell scheduler assumes at most 31 pending operations, ``DECT_DYNAMIC_MAX_COUNT_MODEM_MAX``).
- Combined TX and RX operations (``nrf_modem_dect_phy_tx_rx()``) and a channel callback for each operation (carrier hopping).

The following legacy behavior and remaining work matter for scheduled access:

- Operations can still be sent up to 500 ms ahead
  (``DECT_PHY_API_SCHEDULER_OP_TIME_WINDOW_MS``). Dispatch-time binding does not
  itself shorten that horizon; a lower horizon needs on-target latency measurements.
- The legacy list's priority policy is not permission to overlap owned airtime.
  Final shared admission must succeed before modem submission. An accepted operation
  is never displaced merely because a higher-priority item appears.
- Queued items and TX payloads are allocated from the MAC heap and the list is protected with a mutex, so the scheduler can't be used from interrupt context.
  Direct random access responses instead use the bounded radio backend from
  interrupt context; the legacy scheduler list is not used there.
- An explicitly owned RACH TX can cross a frame boundary when its whole admitted
  resource permits it. Legacy unowned TX retains its old boundary checks.
- Existing DeSH users retain fixed handle ranges (``DECT_PHY_MAC_*_HANDLE`` in
  ``dect_phy_shell.h``). New owners can use generated handles and event routing.
- The shared backend is independent of shell output, but the DeSH policy adapter
  remains a global instance tied to shell control code.
- It contains a workaround for a modem issue (``CONFIG_DESH_DECT_PHY_API_SCHEDULER_SEND_GUARD``, DECT-1417), which must be checked against the modem firmware in use.

Scheduler memory use
~~~~~~~~~~~~~~~~~~~~

The scheduler serves only this MAC, so the following DeSH-only parts are removed:

- APIs without MAC callers: beacon configuration and PHY header updates by handle, the
  list status print, the last scheduled frame time query and the empty-list trigger delay.
  Adding an item to an empty list, or a forced TX or RX, wakes the scheduler immediately.
  Other additions use the 5 ms batching timer.
- Fields that the MAC never sets.

A queued item holds the common timing fields and a union of the TX, RX and RSSI
configuration. Only the member that matches the item priority is valid, and the priority
kind must not change after allocation. ``duration`` is common, since RSSI items also use it.
On nRF91 targets, a queued item takes 200 bytes of heap, compared with 296 bytes before.
Only TX items own a payload buffer.

Each operation accepted by the modem has a 56-byte completion record from a static pool of
``DECT_DYNAMIC_MAX_COUNT_MODEM_MAX`` + 1 entries, instead of a heap copy of the queued item.
A combined TX and RX operation uses one record for both completions.
When the pool is empty, dispatch waits and retries after 5 ms.
The records also fix a leak: a suspended periodic RX left its completion copy in the done list.

Scheduler events use a static message queue of 64 entries.
``CONFIG_DECT_PHY_MAC_SAMPLE_RA_TIMING_DIAG`` (default with verbose logs) holds the detailed
random access timing records. ``CONFIG_DECT_PHY_MAC_SAMPLE_MAX_PARENTS`` (default 1) sizes the
parent association and parent background scan tables.

MAC heap
~~~~~~~~

The MAC allocates its dynamic memory from its own heap of
``CONFIG_DECT_PHY_MAC_SAMPLE_HEAP_SIZE`` bytes (default 8192), not from the system heap.
The MAC heap is in addition to the system heap, so the MAC can't exhaust the memory of the
network stack and the application, and the other way around.
Use ``dect_phy_mac_mem_alloc()``, ``dect_phy_mac_mem_calloc()`` and
``dect_phy_mac_mem_free()`` from ``common/dect_phy_mac_mem.h``.
Never free MAC heap memory with ``k_free()``.
Allocation never waits, so it can be used in modem event context.

Allocations are sized to their content:

- An SDU node from ``dect_phy_mac_sdu_alloc()`` holds either a fixed-size control message or
  the given amount of data, not the 700-byte maximum.
  Never copy an SDU node by value.
  A new fixed-size member of ``dect_phy_mac_message_t`` must also be added to
  ``dect_phy_mac_fixed_message_t``.
- A TX item without late payload binding has its payload buffer shrunk to the encoded PDU when
  it is added to the scheduler list.
  Only the cluster beacon, which binds its payload at dispatch, keeps the full buffer.
- A received PDC is passed to the control thread with only its received bytes.
- Client TX queue items and the pending DLC fragment hold only the used part of their data.
- The network driver reserves ``DECT_PHY_MAC_ROUTE_TX_HEADROOM`` bytes before its packet copy.
  The routing header and the source-routing prefix are written into that headroom, so a
  routed IPv6 packet has one temporary copy and the next-hop DLC queue copy.

The RSSI scan window-round results (40 bytes per round) and the ``sec_bench`` shell command
(about 1.2 KB) still use the system heap.
The RSSI scan counts the free, possible, busy, saturated and unmeasured subslots of each
report as it arrives and keeps no per-frame data, so a longer scan time doesn't need more heap.
The counts are reset for each channel.
The ``dect_shell`` PHY MAC overlay sets a system heap of 8192 bytes.

``dect mac status`` prints the MAC heap size, the allocated and peak bytes (with
``CONFIG_SYS_HEAP_RUNTIME_STATS``) and the number of failed allocations.
Set the heap size from the peak measured on target under the expected load.
The ``dect_shell`` PHY MAC overlay uses 16384 bytes to provide headroom for full-MTU
packets queued in both directions. The required peak still depends on queue depth,
active peers and radio scheduling; verify simultaneous traffic on target.

Sample RAM budget
~~~~~~~~~~~~~~~~~

The nRF9151 non-secure application region is 209112 bytes in these builds.
With the 8 KiB system heap, 1024-byte shell command buffers, AT command mode disabled,
a 512-byte AT response buffer and a 2048-byte socket service stack, the measured
linker use is:

.. list-table::
   :header-rows: 1

   * - Configuration
     - Used RAM (bytes)
     - Unallocated region (bytes)
   * - Mesh, CVG, Mode 1 support
     - 175840
     - 33272
   * - Seeed W5500 sink, SSR, thread analyzer
     - 175976
     - 33136
   * - Routed PT/PT-FT, SSR
     - 176696
     - 32416

This saves approximately 31 KiB compared with the previous sample configurations.
DNS caching, the 16 KiB MAC heap and the bounded network packet pools are retained.
Linker slack does not enlarge any of those pools automatically.

``dect status`` has no dedicated static buffer: its 936-byte ``dect_status_info``
snapshot is on the shell stack, with additional stack use in its callees.
Splitting that snapshot alone would not reduce the allocated shell stack.
The 208-byte network management event payload limit accommodates the public
204-byte neighbor-list event; reducing it requires an API/event design change,
not simply shortening status output.

Remaining driver consumers include the 8448-byte radio entry table, 7088-byte DLC RX
context storage and independent beacon/HARQ buffers. Their concurrency and lifetimes
must be preserved. ``kernel thread stacks`` measures stack high-water marks, not radio
table or RX-context occupancy; those tables need separate instrumentation before sizing
them down. Validate the reduced system heap and socket-service stack during Ethernet,
DNS, long scans and bidirectional full-MTU traffic before release.

Requirements
~~~~~~~~~~~~

The full scheduler design has the following requirements. The shared backend above
implements admission/lifecycle groundwork; requirements involving a generic
dispatcher, static legacy queues, or measured dispatch horizons remain extensions.

- **Reservations and operations.**
  Owners add reservations, which are long-term and usually periodic: beacon TX, random access RX, allocations, and PT beacon RX for paging.
  The scheduler turns reservations into concrete modem operations inside a dispatch window.
  Conflicts are checked when a reservation is added, not only when an operation is sent.
- **Late payload binding.**
  A TX reservation asks its owner for the PDU when the operation is dispatched, through a callback with the maximum size.
  If the owner has nothing to send, the occasion is skipped.
- **Short dispatch window.**
  The window is as short as the modem latency allows, so that late binding gets the newest data.
  The window length is a trade-off against batching and flow control, and is set from measurements on target.
- **Short-notice operations from interrupt context.**
  Random access responses, association responses, and HARQ feedback and retransmissions are added from the modem event handler.
  This path uses a spinlock and preallocated memory, never blocks, and succeeds only inside an owned
  response envelope, in free time, or by displacing explicitly preemptible lower priority work.
- **Displacement with notice.**
  A higher priority operation may displace a preemptible lower priority one, and the displaced owner gets a callback.
  Committed protocol obligations are not displaced merely because their priority is lower.
  An operation that is already in the modem is cancelled with ``nrf_modem_dect_phy_cancel()``.
  Its airtime is not available for reuse until cancellation or completion establishes that it is safe.
- **Static memory.**
  Operations come from a ``k_mem_slab`` and PDU buffers belong to the owners, so there is no allocation in the radio path.
- **Scheduler-allocated handles.**
  The scheduler gives out operation handles and routes completion and PDC events to the owner of each handle.
- **Several owners at the same time.**
  The FT role, the PT role (dual role, mesh later), scanning, and RSSI measurement share the radio.
- **Timing references.**
  A reservation is timed from a reference: the own frame timing on the FT, or the parent FT's beacon timing on the PT, with drift correction when the beacon is received.
- **Spec-compliant random access TX**, which may cross a frame boundary as long as it fits into the random access resource.
- **Observability.**
  Counters for late, displaced, rejected, and failed operations, and a status print through ``LOG_*``.
- **Testability.**
  The scheduling logic is separate from ``nrf_modem_dect_phy`` behind a small radio interface, so it can be unit tested on ``native_sim`` with simulated modem time.

Interface sketch
~~~~~~~~~~~~~~~~

The following sketch describes a possible future generic dispatcher, not the
implemented public backend API. Names and fields are not final.

.. code-block:: c

   struct dect_sched_owner_ops {
           /* Called at dispatch, returns PDU length or 0 to skip the occasion */
           int (*pdu_get)(void *owner, uint64_t start_time, uint8_t *buf, size_t max_len);
           void (*op_done)(void *owner, uint64_t start_time, int status);
           void (*pdc_received)(void *owner, const struct dect_sched_rx_info *info,
                                const uint8_t *data, size_t len);
           void (*displaced)(void *owner, uint64_t start_time);
   };

   struct dect_sched_resv {
           enum dect_sched_op_type type;     /* TX, RX, TX_RX, RSSI */
           enum dect_sched_prio prio;
           const struct dect_sched_timing_ref *ref;
           uint32_t start_subslot;           /* Relative to the reference frame */
           uint32_t length_subslots;
           uint32_t period_frames;           /* 0: one-shot */
           int32_t count;                    /* -1: until removed */
           uint16_t channel;
           const struct dect_sched_owner_ops *ops;
           void *owner;
   };

   int dect_sched_resv_add(const struct dect_sched_resv *resv, uint32_t *resv_id);
   int dect_sched_resv_remove(uint32_t resv_id);

   /* Interrupt-safe, for responses inside the current dispatch window */
   int dect_sched_op_insert(const struct dect_sched_op *op);

Open points for the scheduler design
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The scheduler design must answer the following:

- How long is the dispatch window, given the modem latency information (``nrf_modem_dect_phy_latency_get()``) and the measured interrupt and thread latencies?
- How many operations does the current modem firmware accept as pending, and does it need the dect_shell send guard workaround?
- Does the scheduler run in its own thread, in the ctrl work queue, or from the modem event handler for the dispatch step?
- How should the existing raw and DeSH dispatch policies converge on a generic
  dispatcher without losing hopping, bursts, or protocol-specific timing?

Open questions
--------------

The following questions are open:

- TODO: implement bounded LMS failure handling. The RSSI callback currently ignores
  saturated and unmeasured symbols, and scan-operation failures are only logged.
  Check valid coverage of the beacon TX and announced RA resources, including report
  timing, carrier, completeness and operation completion. Treat saturation as busy,
  and missing, malformed or stale measurements as unknown rather than free.
  Gate new beacon transmissions and RA announcements unless valid sensing or
  unexpired protection permits them, consistent with ETSI TS 103 636-4 V2.2.1
  clauses 5.1.3, 5.2.2 and 5.3.2. Retry invalid sensing within a bounded deadline;
  if valid coverage never arrives, report an LMS timeout and stop the cluster.
  The retry deadline and timeout policy are project-specific and remain to be defined.
  Missing measurements alone must not trigger channel migration; valid busy results
  already drive `Busy-channel cluster migration`_. Add regression coverage for
  saturation, missing coverage, stale/malformed reports and failed/missing completion,
  and verify transmission gating and cancellation timing on hardware.
- TODO: resolve Random Access Resource IE SFN semantics against ETSI TS 103 636-4
  V2.2.1 clauses 6.4.3.4 and 6.4.3.3, including Table 6.4.3.3-1.
  The published text defines an actual SFN and its next occurrence, whereas the
  application-core MAC and modem reference interpret the field as a frame offset
  from the beacon. Confirm the intended interpretation with the modem MAC and
  specification owners before changing the wire behavior. Update FT announcement
  and PT resource selection together; cover nonzero beacon SFNs, modulo-256
  wraparound, repetition and allocation expiry with independent wire fixtures.
  If legacy offset semantics must remain supported, define explicit compatibility
  behavior rather than detecting the interpretation heuristically.
- Does the security phase include key rollover (key index), or is the key index fixed to 0?
- Does service-1 segmentation and the existing per-peer HARQ interoperate with
  the target modem MAC in both directions, including out-of-order and duplicate segments?
- What does "good enough" interoperability mean as the entry condition for the copy: phase 1 procedures and secured data, or also IPv6 over the convergence layer?
- Which generic-dispatcher extensions are needed before scheduled access?
  The shared module scope already includes raw PHY, DeSH, and the future MAC driver.
