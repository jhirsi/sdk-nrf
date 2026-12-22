PHY MAC sample driver tests
===========================

Zephyr ztest suites for drivers/dect/dect_phy_mac_sample. Tests compile
selected driver sources into the test application and replace modem and
neighbor boundaries with FFF fakes. Integration tests additionally link
the sample network driver and mock libmodem for end-to-end net_mgmt paths.

Architecture (typical unit suite)
=================================

  +------------------------------------------+
  |  ztest (tests/.../src/main.c)            |
  |    FFF fakes for modem, scheduler, mesh  |
  +-------------------+----------------------+
                      |
                      v  #include or target_sources
  +------------------------------------------+
  |  dect_phy_mac_sample/*.c (real MAC code) |
  +------------------------------------------+

Integration (integration/) adds DECT L2, conn_mgr, settings, and
src/modem.c mock backend instead of linking only isolated MAC units.


Test suites
===========

Directory      | Twister id prefix              | Focus
---------------|--------------------------------|----------------------------------
client/        | drivers.dect.phy_mac_sample.client* | PT association, HARQ TX/RX, RACH,
               |                                | pipeline, liveness hooks
ft/            | drivers.dect.phy_mac_sample.ft*     | FT cluster beacon, paging,
               |                                | association, channel migration (LMS/LBT)
timing/        | drivers.dect.phy_mac_sample.timing* | Scheduler, RA timing, bg scan,
               |                                | beacon restart (quiet_logs variant)
link/          | drivers.dect.phy_mac_sample.link    | Mesh/link helpers, route edges
liveness/      | drivers.dect.phy_mac_sample.liveness | Parent liveness, release window
integration/   | drivers.dect.phy_mac_sample.integration* | Full stack, mesh, SSR, CVG/CDD
runtime/       | drivers.dect.phy_mac_sample.runtime*   | Build-only firmware checks (DK)
security/      | drivers.dect.phy_mac_sample.security   | PDU security (mps2 / Oberon)
stats/         | drivers.dect.phy_mac_sample.stats      | Error counters, log rate limit,
               |                                | captured status print


Integration Twister scenarios
-----------------------------

  drivers.dect.phy_mac_sample.integration
      Default HARQ + mesh stack exercise.

  ...integration.shell
      CONFIG_DECT_PHY_MAC_SAMPLE_SHELL — shell command help paths.

  ...integration.no_stats
      CONFIG_DECT_PHY_MAC_SAMPLE_STATS=n with the shell.

  ...integration.no_harq
      CONFIG_DECT_PHY_MAC_SAMPLE_HARQ=n.

  ...integration.l2_shell
      DECT L2 shell library.

  ...integration.ssr
      Release 2 SSR routing.

  ...integration.ssr_no_harq
      SSR without HARQ.

  ...integration.cvg
      L2 CVG + CDD server (no SSR).

  ...integration.ssr_cvg
      SSR + CVG + CDD + HC + addressing profile (longest host run).

Client variants: ...client.verbose_logs (CMake DECT_MAC_CLIENT_VERBOSE_LOGS=1).

Crypto variants (mps2/an521/cpu0, not in the native_sim sweep):
...client.security, ...ft.security, ...security.


Building and running
====================

All suites below: platform native_sim/native/64 unless noted.

Twister — entire PHY MAC sample tree
------------------------------------

  export NCS_ROOT="$(west topdir)"
  cd "${NCS_ROOT}/nrf/tests/drivers/dect/phy_mac_sample"
  source "${NCS_ROOT}/zephyr/zephyr-env.sh"

  west twister -T . -p native_sim/native/64 -O twister-out-phy-mac

Twister — one suite
-------------------

Examples (run from this directory):

  west twister -T client -p native_sim/native/64 -O twister-out-client
  west twister -T ft -p native_sim/native/64 -O twister-out-ft
  west twister -T timing -p native_sim/native/64 -O twister-out-timing
  west twister -T integration -p native_sim/native/64 -O twister-out-integration

Single scenario:

  west twister -T integration -p native_sim/native/64 \
    -s drivers.dect.phy_mac_sample.integration.ssr_cvg \
    -O twister-out-ssr-cvg

Integration tests use timeout 120 s in testcase.yaml; allow several minutes
for ssr_cvg on slow hosts.


Direct build (one suite)
------------------------

  cd "${NCS_ROOT}/nrf/tests/drivers/dect/phy_mac_sample/client"
  west build -p -b native_sim/native/64
  ./build/client/zephyr/zephyr.exe

Use the matching subdirectory name (ft, timing, integration, ...).


Run with full DECT NR+ host sweep
---------------------------------

From sdk-nrf:

  cd "${NCS_ROOT}/nrf"
  source "${NCS_ROOT}/zephyr/zephyr-env.sh"
  west twister -T tests/drivers/dect -T tests/samples/dect \
    -p native_sim/native/64 -O twister-out-dect-nr

See ../README.txt for crypto and nrf9151dk runtime build-only targets.


Handler logs
------------

  find twister-out-phy-mac -name handler.log


Requirements
------------

- NCS with PHY MAC sample Kconfig options used by each suite (HARQ, SSR, etc.
  are set in CMakeLists.txt or testcase.yaml extra_configs)
- native_sim/native/64
- No hardware required for client, ft, timing, link, liveness, integration

When changing product code under drivers/dect/dect_phy_mac_sample/, update
the matching suite(s) in the same change — Twister is the regression gate
for this driver.