DECT NR+ sample Twister tests
=============================

Host ztest suites for the DECT NR+ samples. The HARQ, client, FT and timing
tests of the PHY MAC sample live in tests/drivers/dect/phy_mac_sample.

Suite            | Twister id                         | Source basis
-----------------|------------------------------------|----------------------------
dect_shell/      | samples.dect.dect_shell.net_events | dect_shell network event paths


Building and running
====================

Platform: native_sim/native/64.

Run all sample DECT tests
-------------------------

  export NCS_ROOT="$(west topdir)"
  cd "${NCS_ROOT}/nrf"
  source "${NCS_ROOT}/zephyr/zephyr-env.sh"

  west twister -T tests/samples/dect -p native_sim/native/64 \
    -O twister-out-dect-samples


Run together with PHY MAC driver tests
--------------------------------------

  west twister -T tests/drivers/dect -T tests/samples/dect \
    -p native_sim/native/64 -O twister-out-dect-nr

Full host sweep (includes subsys RPC and tether on native_sim):

  west twister -T tests/drivers/dect -T tests/samples/dect \
    -T tests/subsys/net/dect -T tests/subsys/net/lib/dect \
    -p native_sim -p native_sim/native/64 \
    -O twister-out-dect-nr-host

See tests/drivers/dect/README.txt for the full host matrix and optional
mps2/nrf9151dk targets.


Per-suite Twister
-----------------

  cd "${NCS_ROOT}/nrf/tests/samples/dect/dect_shell"
  west twister -T . -p native_sim/native/64 -O twister-out-dect-shell


Handler logs
------------

  find twister-out-dect-samples -name handler.log


Requirements
------------

- NCS workspace (nrf + zephyr)
- native_sim/native/64
