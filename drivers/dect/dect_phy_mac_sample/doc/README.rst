DECT NR+ specification versions and local copies
################################################

Verified against the ETSI public delivery directories and PDF covers on
**2026-11-08**. Dates below are the publication dates printed on the documents,
not the download date or the directory modification date.

This collection contains the current core Release 2 reference set, the editions
used or explicitly cited during driver development, and the IPv6/CDD and header
compression references. It is not a complete collection of every transitive
reference used by the modem firmware or the Zephyr IPv6 stack.

The original documents are unchanged. ETSI and RFC copyright notices and reuse
conditions remain applicable; copying them here does not license them under the
driver's Nordic source-code license or grant redistribution permission.

Directory layout
****************

The documents are grouped by protocol layer:

.. list-table::
   :header-rows: 1
   :widths: 20 80

   * - Directory
     - Contents
   * - ``overview/``
     - TS 103 636-1 overview
   * - ``reqs/``
     - TS 103 636-2 radio requirements and EN 301 406-2 spectrum access
   * - ``phy/``
     - TS 103 636-3 physical layer
   * - ``mac/``
     - TS 103 636-4 MAC layer
   * - ``dlc_cvg/``
     - TS 103 636-5 DLC and Convergence layers, including CDD in Annex C
   * - ``ipv6/``
     - TS 103 874-3 IPv6 profile and RFC 6282 header compression

Official core Release 2 editions
********************************

The DECT-2020 NR core specifications are **ETSI TS 103 636 parts 1 through 5**.
The first published Release 2 edition was **V2.1.1 (2024-10)**.
The latest published Release 2 edition found for each part is **V2.2.1**.
Its publication month differs between Part 5 and the other four parts.

.. list-table::
   :header-rows: 1
   :widths: 36 20 44

   * - Specification
     - Current Release 2 edition
     - Local copy and official source
   * - TS 103 636-1: Overview
     - V2.2.1 (2026-05)
     - `overview/ts_10363601v020201p.pdf <overview/ts_10363601v020201p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363601/02.02.01_60/ts_10363601v020201p.pdf>`__)
   * - TS 103 636-2: Radio reception and transmission requirements
     - V2.2.1 (2026-05)
     - `reqs/ts_10363602v020201p.pdf <reqs/ts_10363602v020201p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363602/02.02.01_60/ts_10363602v020201p.pdf>`__)
   * - TS 103 636-3: Physical layer
     - V2.2.1 (2026-05)
     - `phy/ts_10363603v020201p.pdf <phy/ts_10363603v020201p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363603/02.02.01_60/ts_10363603v020201p.pdf>`__)
   * - TS 103 636-4: MAC layer
     - V2.2.1 (2026-05)
     - `mac/ts_10363604v020201p.pdf <mac/ts_10363604v020201p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363604/02.02.01_60/ts_10363604v020201p.pdf>`__)
   * - TS 103 636-5: DLC and Convergence layers
     - V2.2.1 (2026-01)
     - `dlc_cvg/ts_10363605v020201p.pdf <dlc_cvg/ts_10363605v020201p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363605/02.02.01_60/ts_10363605v020201p.pdf>`__)

Part 5 contains DLC in clause 5, CVG in clause 6, and the normative generic
**Configuration Data Distribution (CDD) protocol in Annex C**.
CDD is not defined solely by the IPv6 profile.

IPv6 profile and CDD contents
*****************************

**ETSI TS 103 874-3** defines the IPv6 access profile, including the IPv6
configuration-data definition in normative Annex A. Its edition numbering is
independent of the TS 103 636 core Release 2 series. The current published
edition is **V1.2.1 (2026-01)**, not V2.2.1; its cover does not label it
Release 1 or Release 2.

.. list-table::
   :header-rows: 1
   :widths: 25 31 44

   * - Edition
     - Role in this collection
     - Local copy and official source
   * - V1.2.1 (2026-01)
     - Current IPv6 profile review reference
     - `ipv6/ts_10387403v010201p.pdf <ipv6/ts_10387403v010201p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103800_103899/10387403/01.02.01_60/ts_10387403v010201p.pdf>`__)
   * - V1.1.1 (2024-10)
     - Historical comparison; not asserted to be the original code baseline
     - `ipv6/ts_10387403v010101p.pdf <ipv6/ts_10387403v010101p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103800_103899/10387403/01.01.01_60/ts_10387403v010101p.pdf>`__)

The other TS 103 874 access-profile parts are separate specifications, not
evidence that this driver implements their features. In particular, MAC Mode 1
support does not establish access-profile security or commissioning conformance.

Actual implementation baseline
******************************

This is a **mixed implementation history**, not a blanket Release 2 conformance
claim:

* **MAC foundation:** the codec, random-access, HARQ and security implementation
  retain TS 103 636-4 **V1.5.1** references. Earlier dual-role, association and
  discovery work also consulted **V2.1.1**. See
  `dect_phy_mac_pdu.h <../mac/dect_phy_mac_pdu.h>`__,
  `dect_phy_mac_harq.c <../mac/dect_phy_mac_harq.c>`__, and
  `DESIGN_mac.rst <../DESIGN_mac.rst>`__.
* **Recent Release 2 routing and SSR:** the routing header, backend/RD routing,
  cached downlink, extension framing and Source Routing work uses
  TS 103 636-5 **V2.2.1**, clauses 5.2.8, 5.2.9 and 5.3. The MAC Source Routing
  IE and advertisement procedures were checked against TS 103 636-4
  **V2.2.1**, including clause 6.4.3.16. Earlier DLC/routing work used Part 5
  **V2.1.1**. See `dect_phy_mac_route.h <../mac/dect_phy_mac_route.h>`__ and
  `dect_phy_mac_ssr.c <../mac/dect_phy_mac_ssr.c>`__.
* **CVG:** the application-core MAC reuses the shared host L2 implementation of
  the Part 5 clause 6.3 Data EP IE. That source cites the clause but does not pin
  an edition; the public L2 header historically linked Part 5 **V1.5.1**.
  Adding Release 2 DLC routing underneath it did not replace or fully audit
  every CVG service. See
  `dect_net_l2_cvg.h <../../../../subsys/net/dect/l2/dect_net_l2_cvg.h>`__ and
  `dect_net_l2.h <../../../../include/net/dect/dect_net_l2.h>`__.
* **CDD and IPv6 profile:** the reused experimental L2 code cites TS 103 874-3
  without recording V1.1.1 or V1.2.1 as its implementation baseline. Both
  editions are therefore retained for comparison rather than retroactively
  assigning one. The applicable current references are Part 5 **V2.2.1 Annex C**
  for CDD and TS 103 874-3 **V1.2.1 Annex A** for the IPv6 profile.
  The profile elements follow Annex A; the Nordic sink Long RD ID is an optional CDC
  data item with EP ``0xA010``, a proprietary extension.
* **RF/channel helpers:** the band table still cites TS 103 636-2 **V1.3.1**,
  and band-1 channel selection cites the **draft** EN 301 406-2 **V3.0.1**.
  The current core RF/PHY documents and published EN **V3.1.1** are included
  for reference; their presence does not establish modem or regulatory conformance.

.. important::

   CDD framing follows Part 5 V2.2.1 Annex C: the request is the one-octet
   complete-content Request PDU and the response carries the Content header and
   data-item headers. The IPv6 profile bytes inside the profile data item are
   **not yet verified** against TS 103 874-3 V1.2.1 Annex A. See
   `dect_net_l2_cdd.c <../../../../subsys/net/dect/l2/dect_net_l2_cdd.c>`__.
   Existing self-consistent integration tests do not establish interoperability
   with another implementation, and this collection does not complete a
   conformance audit.

Historical and auxiliary documents
**********************************

Retaining these editions makes the source comments and earlier design checks
traceable. They are not substitutes for the current Release 2 reference set.

.. list-table::
   :header-rows: 1
   :widths: 27 29 44

   * - Edition
     - Why retained
     - Local copy and official source
   * - TS 103 636-4 V1.5.1 (2024-03)
     - Legacy MAC foundation and public API references
     - `mac/ts_10363604v010501p.pdf <mac/ts_10363604v010501p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363604/01.05.01_60/ts_10363604v010501p.pdf>`__)
   * - TS 103 636-5 V1.5.1 (2024-03)
     - Legacy public DLC/CVG reference
     - `dlc_cvg/ts_10363605v010501p.pdf <dlc_cvg/ts_10363605v010501p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363605/01.05.01_60/ts_10363605v010501p.pdf>`__)
   * - TS 103 636-4 V2.1.1 (2024-10)
     - Earlier Release 2 MAC checks
     - `mac/ts_10363604v020101p.pdf <mac/ts_10363604v020101p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363604/02.01.01_60/ts_10363604v020101p.pdf>`__)
   * - TS 103 636-5 V2.1.1 (2024-10)
     - Earlier Release 2 DLC/routing work
     - `dlc_cvg/ts_10363605v020101p.pdf <dlc_cvg/ts_10363605v020101p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363605/02.01.01_60/ts_10363605v020101p.pdf>`__)
   * - TS 103 636-2 V1.3.1 (2021-12)
     - Band table citation in ``dect_common.h``
     - `reqs/ts_10363602v010301p.pdf <reqs/ts_10363602v010301p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_ts/103600_103699/10363602/01.03.01_60/ts_10363602v010301p.pdf>`__)
   * - Draft EN 301 406-2 V3.0.1 (2023-04)
     - Draft cited by channel-selection helpers; not a published final edition
     - `reqs/en_30140602v030001a.pdf <reqs/en_30140602v030001a.pdf>`__
       (`ETSI draft <https://www.etsi.org/deliver/etsi_en/301400_301499/30140602/03.00.01_20/en_30140602v030001a.pdf>`__)
   * - EN 301 406-2 V3.1.1 (2023-08)
     - Published spectrum-access standard, for comparison with the cited draft
     - `reqs/en_30140602v030101p.pdf <reqs/en_30140602v030101p.pdf>`__
       (`ETSI <https://www.etsi.org/deliver/etsi_en/301400_301499/30140602/03.01.01_60/en_30140602v030101p.pdf>`__)
   * - RFC 6282 (2011-09)
     - IPv6 header compression used by the CVG HC path
     - `ipv6/rfc6282.txt <ipv6/rfc6282.txt>`__
       (`RFC Editor <https://www.rfc-editor.org/rfc/rfc6282.txt>`__)

Integrity and updates
*********************

The RFC text is stored as a binary reference in Git to preserve its original
bytes, including form-feed page separators, without applying source-code
whitespace checks or line-ending conversion.

`SHA256SUMS <SHA256SUMS>`__ records the downloaded document bytes. Verify all
copies from a terminal in the west workspace:

.. code-block:: console

   export NCS_ROOT="$(west topdir)"
   cd "$NCS_ROOT/nrf/drivers/dect/dect_phy_mac_sample/doc"
   sha256sum --check SHA256SUMS

When adopting another edition, record its publication date and source URL,
retain any edition still cited by the implementation, regenerate the checksums,
and review the affected clauses. Updating a citation or downloading a newer
document is not a protocol upgrade.
