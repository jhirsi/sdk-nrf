#!/usr/bin/env python3
#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
"""13-hour 2-relay plain Random Access (RA-only, HARQ on, Mode 1) soak test runner.

Resets the 4 connected nRF9151 DKs so security HPC replay state starts clean,
then launches dect_chain_test.py in 'soak' mode on the 2-relay chain:
  FT (COM42) <-> relay1 (COM5) <-> relay2 (COM8) <-> leaf (COM47) [COM26 parked]

Each round runs:
  1. Bring-up with plain RA (no scheduled access), Mode 1 security (--sec mode_1), band 2.
  2. All-pairs ping across all 4 devices (12 pairs).
  3. UL + DL zperf UDP throughput sweep (50K-100K UL, 25K-100K DL).
  4. Sustained UL + DL perf chunks with concurrent inter-node pings and periodic
     dect mac status / dect mac stats snapshots.

Run from Windows PowerShell in the tools directory:
  python -u .\\ra_2relay_soak_13h.py
"""

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

DEFAULT_SERIALS = (
    "1052044911",  # COM42: FT (build_ra_ft)
    "1051258242",  # COM5:  relay1 (build_ra_relay)
    "1051241881",  # COM8:  relay2 (build_ra_relay)
    "1052023158",  # COM47: leaf (build_ra_leaf)
)


def reset_boards(serials):
    print(f"Resetting {len(serials)} nRF9151 DKs for clean security HPC state...", flush=True)
    for sn in serials:
        try:
            subprocess.run(
                ["nrfutil", "device", "reset", "--reset-kind", "RESET_PIN", "--serial-number", sn],
                check=False,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except FileNotFoundError:
            print("Warning: nrfutil not found in PATH; skipping board reset.", flush=True)
            return
    time.sleep(5.0)


def main():
    p = argparse.ArgumentParser(description="13h 2-relay plain RA soak test")
    p.add_argument("--hours", type=float, default=13.0, help="Total soak hours (default 13.0)")
    p.add_argument("--round-min", type=int, default=45,
                   help="Sustained longrun minutes per soak round (default 45)")
    p.add_argument("--ft", default="COM42")
    p.add_argument("--relay1", default="COM5")
    p.add_argument("--relay2", default="COM8")
    p.add_argument("--leaf", default="COM47")
    p.add_argument("--park", default="COM26")
    p.add_argument("--band", type=int, default=2)
    p.add_argument("--sec", choices=["none", "mode_1"], default="mode_1")
    p.add_argument("--rates", default="50K,100K", help="UL sweep rates")
    p.add_argument("--dl-rates", default="25K,50K,100K", help="DL sweep rates")
    p.add_argument("--ul-rate", default="75K", help="Sustained UL rate during longrun")
    p.add_argument("--dl-rate", default="75K", help="Sustained DL rate during longrun")
    p.add_argument("--chunk", type=int, default=60, help="Seconds per zperf chunk in longrun")
    p.add_argument("--duration", type=int, default=15, help="Seconds per sweep step")
    p.add_argument("--ping-count", type=int, default=3, help="Pings per pair in all-pairs ping")
    p.add_argument("--ping-period", type=int, default=20,
                   help="Seconds between concurrent ping pairs in longrun")
    p.add_argument("--stats-interval", type=int, default=300,
                   help="Seconds between MAC status/stats snapshots in longrun")
    p.add_argument("--out", default=os.path.join("dect_chain_results", "ra_2relay_soak_13h"))
    p.add_argument("--no-reset", action="store_true", help="Skip nrfutil board reset before start")
    args, extra = p.parse_known_args()

    if not args.no_reset:
        reset_boards(DEFAULT_SERIALS)

    tools_dir = Path(__file__).resolve().parent
    chain_script = tools_dir / "dect_chain_test.py"
    cmd = [
        sys.executable,
        "-u",
        str(chain_script),
        "--relays", "2",
        "--ft", args.ft,
        "--relay1", args.relay1,
        "--relay2", args.relay2,
        "--leaf", args.leaf,
        "--park", args.park,
        "--band", str(args.band),
        "--sec", args.sec,
        "--profiles", "throughput",
        "--soak-topologies", "2",
        "--soak-hours", str(args.hours),
        "--soak-longrun", str(args.round_min),
        "--soak-reserve", "15",
        "--rates", args.rates,
        "--dl-rates", args.dl_rates,
        "--rate", args.ul_rate,
        "--dl-rate", args.dl_rate,
        "--chunk", str(args.chunk),
        "--duration", str(args.duration),
        "--ping-count", str(args.ping_count),
        "--ping-period", str(args.ping_period),
        "--stats-interval", str(args.stats_interval),
        "--out", args.out,
        *extra,
        "soak",
    ]
    print("Launching:", " ".join(cmd), flush=True)
    return subprocess.call(cmd, cwd=str(tools_dir))


if __name__ == "__main__":
    sys.exit(main())
