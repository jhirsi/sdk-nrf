DECT NR+ driver tests (NCS)
============================

Zephyr Twister test trees for DECT PHY, PHY MAC sample, radio planning, and
(elsewhere under this directory) the reference stack integration against
dect_mdm. Most host-runnable suites use native_sim/native/64 and FFF mocks.

Layouts:

  tests/drivers/dect/
    phy_mac_sample/     PHY MAC sample driver (ztest, see phy_mac_sample/README.txt)
    radio_resource_ctrl/  Shared radio resource controller
    dect_mdm/integration/   Full nRF91 stack (Unity, see integration/README.txt)

  tests/samples/dect/
    dect_shell  (see tests/samples/dect/README.txt)

  tests/subsys/net/dect/
    rpc/              DECT NR+ RPC client/server ztests (see subsys/net/dect/README.txt)

  tests/subsys/net/lib/dect/
    tether_ipv6/      dect_tether_ipv6 integration (see subsys/net/lib/dect/README.txt)


Run all host DECT NR+ Twister tests
===================================

From the NCS workspace (sdk-nrf repo), after sourcing Zephyr:

  export NCS_ROOT="$(west topdir)"
  cd "${NCS_ROOT}/nrf"
  source "${NCS_ROOT}/zephyr/zephyr-env.sh"

Drivers + samples (PHY MAC, radio resource, sample wrappers):

  west twister -T tests/drivers/dect -T tests/samples/dect \
    -p native_sim/native/64 -O twister-out-dect-nr

Full host sweep (adds subsys RPC + tether; two platforms):

  west twister -T tests/drivers/dect -T tests/samples/dect \
    -T tests/subsys/net/dect -T tests/subsys/net/lib/dect \
    -p native_sim -p native_sim/native/64 \
    -O twister-out-dect-nr-host

Twister runs each scenario only on platforms listed in its testcase metadata.
Subsys suites use native_sim (32-bit, often with sysbuild), not native_sim/native/64.

The drivers + samples command runs every Twister scenario that allows
native_sim/native/64 under those trees (20 configurations, 2000+ ztest cases as of
the PHY MAC sample work).

Neither command runs:

- phy_mac_sample/runtime/* (build-only on nrf9151dk/nrf9151/ns)
- phy_mac_sample/*.security and ft.security / client.security on mps2/an521/cpu0
- dect_mdm/integration (native_sim without /64 — separate README)


PHY MAC sample only
-------------------

  cd "${NCS_ROOT}/nrf/tests/drivers/dect/phy_mac_sample"
  west twister -T . -p native_sim/native/64 -O twister-out-phy-mac

See phy_mac_sample/README.txt for per-suite commands and integration variants.


Radio resource controller
-------------------------

  cd "${NCS_ROOT}/nrf/tests/drivers/dect/radio_resource_ctrl"
  west twister -T . -p native_sim/native/64 -O twister-out-rrc


Reference MAC / nRF91 stack (dect_mdm)
------------------------------------

  cd "${NCS_ROOT}/nrf/tests/drivers/dect/dect_mdm/integration"
  west twister -T . -p native_sim -O twister-out-mdm

See dect_mdm/integration/README.txt for PPP vs eth_sink and CVG/CDD scenarios.


Subsys: DECT NR+ RPC
--------------------

  cd "${NCS_ROOT}/nrf/tests/subsys/net/dect/rpc"
  west twister -T . -p native_sim -O twister-out-rpc

See tests/subsys/net/dect/rpc/README.txt (when rpc/ sources are in the tree).


Subsys: IPv6 tether
-------------------

  cd "${NCS_ROOT}/nrf/tests/subsys/net/lib/dect/tether_ipv6"
  west twister -T . -p native_sim -s net.dect.tether_ipv6.integration \
    -O twister-out-tether

See tests/subsys/net/lib/dect/tether_ipv6/README.txt.


Optional: crypto unit tests (Oberon)
------------------------------------

  west twister -T tests/drivers/dect/phy_mac_sample \
    -p mps2/an521/cpu0 \
    -s drivers.dect.phy_mac_sample.security \
    -s drivers.dect.phy_mac_sample.client.security \
    -s drivers.dect.phy_mac_sample.ft.security \
    -O twister-out-dect-crypto


Optional: PHY MAC sample runtime images (compile on DK)
-------------------------------------------------------

  west twister -T tests/drivers/dect/phy_mac_sample/runtime \
    -p nrf9151dk/nrf9151/ns -O twister-out-runtime

Scenarios are build_only; flash and exercise on hardware separately.


Handler logs
------------

After a Twister run:

  find twister-out-dect-nr -type f -name handler.log

Each path segment under twister-out-<name>/native_sim_native_64/... contains
build.log and handler.log for one scenario.


Requirements
------------

- NCS workspace with nrf, zephyr, modules (west)
- native_sim/native/64 for host suites
- Twister from Zephyr (west twister)