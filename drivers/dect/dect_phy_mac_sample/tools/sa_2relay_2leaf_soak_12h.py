#!/usr/bin/env python3
#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
"""12-hour 5-device Scheduled Access (SA burst, Mode 1) soak test runner.

Resets the 5 connected nRF9151 DKs so security HPC replay state starts clean,
then launches dect_chain_test.py in 'soak' mode on the 2-relay, 2-leaf chain:
  FT (COM42) <-> relay1 (COM5) <-> relay2 (COM8) <-> {leaf (COM47), leaf2 (COM26)}

Each round runs:
  1. Bring-up with SA burst (--harq off), Mode 1 security (--sec mode_1), band 2.
  2. All-pairs ping across all 5 devices (20 directed pairs).
  3. Simultaneous 2-leaf UL and 2-leaf DL zperf UDP throughput sweep
     (per-leaf 50K-100K UL = 100K-200K aggregate; per-leaf 25K-50K DL = 50K-100K aggregate).
  4. Sustained simultaneous 2-leaf UL + DL perf chunks (75K UL / 40K DL per leaf)
     with concurrent inter-node pings and periodic dect mac status / dect mac stats snapshots.

Run from Windows PowerShell in the tools directory:
  python -u .\\sa_2relay_2leaf_soak_12h.py
"""

import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

DEFAULT_SERIALS = (
    "1052044911",  # COM42: FT (build_sa_perf_ft)
    "1051258242",  # COM5:  relay1 (build_sa_perf_relay)
    "1051241881",  # COM8:  relay2 (build_sa_perf_relay)
    "1052023158",  # COM47: leaf (build_sa_perf_leaf)
    "1051245537",  # COM26: leaf2 (build_sa_perf_leaf)
)


def detect_connected_serials():
    """Return J-Link serial numbers reported by nrfutil device list."""
    try:
        out = subprocess.check_output(
            ["nrfutil", "device", "list"],
            text=True,
            stderr=subprocess.DEVNULL,
        )
    except (FileNotFoundError, subprocess.CalledProcessError):
        return []
    return re.findall(r"(?m)^(\d{9,12})\s*$", out)


def reset_boards(serials):
    if not serials:
        print("Warning: no board serial numbers to reset; skipping board reset.", flush=True)
        return
    print(f"Resetting {len(serials)} nRF9151 DKs for clean security HPC state: "
          f"{', '.join(serials)}", flush=True)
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
    p = argparse.ArgumentParser(description="6h 5-device (2-relay, 2-leaf) SA burst soak test")
    p.add_argument("--hours", type=float, default=6.0, help="Total soak hours (default 6.0)")
    p.add_argument("--round-min", type=int, default=45,
                   help="Sustained longrun minutes per soak round (default 45)")
    p.add_argument("--ft", default="COM42")
    p.add_argument("--relay1", default="COM5")
    p.add_argument("--relay2", default="COM8")
    p.add_argument("--leaf", default="COM47")
    p.add_argument("--leaf2", default="COM26")
    p.add_argument("--band", type=int, default=2)
    p.add_argument("--sec", choices=["none", "mode_1"], default="mode_1")
    p.add_argument("--harq", choices=["on", "off"], default="off")
    p.add_argument("--rates", default="50K,100K",
                   help="Per-leaf UL sweep rates (simultaneous across both leaves)")
    p.add_argument("--dl-rates", default="25K,50K",
                   help="Per-leaf DL sweep rates (simultaneous across both leaves)")
    p.add_argument("--ul-rate", default="75K",
                   help="Sustained per-leaf UL rate during longrun (150K aggregate)")
    p.add_argument("--dl-rate", default="40K",
                   help="Sustained per-leaf DL rate during longrun (80K aggregate)")
    p.add_argument("--chunk", type=int, default=60, help="Seconds per zperf chunk in longrun")
    p.add_argument("--duration", type=int, default=15, help="Seconds per sweep step")
    p.add_argument("--ping-count", type=int, default=3, help="Pings per pair in all-pairs ping")
    p.add_argument("--ping-period", type=int, default=20,
                   help="Seconds between concurrent ping pairs in longrun")
    p.add_argument("--stats-interval", type=int, default=300,
                   help="Seconds between MAC status/stats snapshots in longrun")
    p.add_argument("--out", default=os.path.join("dect_chain_results", "sa_2relay_2leaf_soak_12h"))
    p.add_argument("--serials", default=None,
                   help="Comma-separated J-Link serial numbers to reset (default: auto-detect "
                        "all connected boards with nrfutil, falling back to DEFAULT_SERIALS)")
    p.add_argument("--no-reset", action="store_true",
                   help="Skip nrfutil board reset before start")
    args, extra = p.parse_known_args()

    if not args.no_reset:
        if args.serials:
            serials = [s.strip() for s in args.serials.split(",") if s.strip()]
        else:
            serials = detect_connected_serials() or list(DEFAULT_SERIALS)
        reset_boards(serials)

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
        "--leaf2", args.leaf2,
        "--band", str(args.band),
        "--harq", args.harq,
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
