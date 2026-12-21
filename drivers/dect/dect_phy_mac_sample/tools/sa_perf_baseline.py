#!/usr/bin/env python3
"""Run max-ceiling SA burst baselines (star, 1-relay chain, 2-relay chain) with
overlay-phy-mac-sa-perf.conf on all nodes, both sec none and sec mode_1.

Usage (from WSL):
  python3 nrf/drivers/dect/dect_phy_mac_sample/tools/sa_perf_baseline.py --only star
  python3 nrf/drivers/dect/dect_phy_mac_sample/tools/sa_perf_baseline.py --only 1relay
  python3 nrf/drivers/dect/dect_phy_mac_sample/tools/sa_perf_baseline.py --only 2relay
  python3 nrf/drivers/dect/dect_phy_mac_sample/tools/sa_perf_baseline.py --only all
"""

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
RUNNER = TOOLS_DIR / "dect_chain_run.sh"

DEFAULT_SERIALS = {
    "ft": "1052044911",
    "relay1": "1051258242",
    "relay2": "1051241881",
    "leaf": "1052023158",
}

SCENARIOS = [
    # Star: 1 leaf alone, max UL/DL sweep
    {
        "group": "star",
        "name": "sa_perf_star_none",
        "relays": 0,
        "sec": "none",
        "park": "COM26,COM5,COM8",
        "ul": "200K,400K,600K,800K,900K,1000K,1100K,1200K,1300K,1400K",
        "dl": "100K,200K,250K,300K,350K,400K",
    },
    {
        "group": "star",
        "name": "sa_perf_star_mode1",
        "relays": 0,
        "sec": "mode_1",
        "park": "COM26,COM5,COM8",
        "ul": "200K,400K,600K,800K,900K,1000K,1100K,1200K,1300K,1400K",
        "dl": "100K,200K,250K,300K,350K,400K",
    },
    # 1-relay chain: FT -> relay1 -> leaf
    {
        "group": "1relay",
        "name": "sa_perf_1r_none",
        "relays": 1,
        "sec": "none",
        "park": "COM26,COM8",
        "ul": "50K,100K,150K,200K,250K,300K,350K,400K,500K,600K",
        "dl": "50K,100K,150K,200K,250K",
    },
    {
        "group": "1relay",
        "name": "sa_perf_1r_mode1",
        "relays": 1,
        "sec": "mode_1",
        "park": "COM26,COM8",
        "ul": "50K,100K,150K,200K,250K,300K,350K,400K,500K,600K",
        "dl": "50K,100K,150K,200K,250K",
    },
    # 2-relay chain: FT -> relay1 -> relay2 -> leaf
    {
        "group": "2relay",
        "name": "sa_perf_2r_none",
        "relays": 2,
        "sec": "none",
        "park": "COM26",
        "ul": "25K,50K,100K,150K,200K,250K,300K,350K",
        "dl": "25K,50K,75K,100K,150K",
    },
    {
        "group": "2relay",
        "name": "sa_perf_2r_mode1",
        "relays": 2,
        "sec": "mode_1",
        "park": "COM26",
        "ul": "25K,50K,100K,150K,200K,250K,300K,350K",
        "dl": "25K,50K,75K,100K,150K",
    },
]


def reset_boards(serials):
    procs = [
        subprocess.Popen(
            ["nrfutil.exe", "device", "reset", "--serial-number", sn],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for sn in serials
    ]
    for proc in procs:
        proc.wait()
    time.sleep(2.5)


def run_scenario(sc, args):
    env = os.environ.copy()
    env.update(
        {
            "RELAYS": str(sc["relays"]),
            "FT": args.ft,
            "RELAY1": args.relay1,
            "RELAY2": args.relay2,
            "LEAF": args.leaf,
            "BAND": str(args.band),
        }
    )
    cmd = [
        str(RUNNER),
        sc["name"],
        "--harq",
        "off",
        "--sec",
        sc["sec"],
        "--profile",
        "throughput",
        "--duration",
        str(args.duration),
        "--ping-count",
        str(args.ping_count),
        "--rates",
        sc["ul"],
        "--dl-rates",
        sc["dl"],
        "--park",
        sc["park"],
        "suite",
    ]
    print(f"\n=== [{time.strftime('%H:%M:%S')}] Starting {sc['name']} ===", flush=True)
    if args.reset:
        reset_boards(DEFAULT_SERIALS.values())
    t0 = time.monotonic()
    res = subprocess.run(cmd, env=env)
    dt = time.monotonic() - t0
    print(
        f"=== [{time.strftime('%H:%M:%S')}] Finished {sc['name']} "
        f"(rc={res.returncode}, {dt:.1f}s) ===",
        flush=True,
    )
    return res.returncode


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument(
        "--only",
        choices=["all", "star", "1relay", "2relay"],
        default="all",
        help="Subset of topologies to run",
    )
    p.add_argument("--sec", choices=["both", "none", "mode_1"], default="both")
    p.add_argument("--ft", default="COM42")
    p.add_argument("--relay1", default="COM5")
    p.add_argument("--relay2", default="COM8")
    p.add_argument("--leaf", default="COM47")
    p.add_argument("--band", type=int, default=2)
    p.add_argument("--duration", type=int, default=15)
    p.add_argument("--ping-count", type=int, default=3)
    p.add_argument("--no-reset", dest="reset", action="store_false", default=True)
    args = p.parse_args()

    selected = [
        s
        for s in SCENARIOS
        if (args.only == "all" or s["group"] == args.only)
        and (args.sec == "both" or s["sec"] == args.sec)
    ]
    for sc in selected:
        run_scenario(sc, args)


if __name__ == "__main__":
    sys.exit(main())
