#!/usr/bin/env python3
#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
"""Automated tests of a chain of four DECT NR+ MAC sample devices.

The chain is FT (Ethernet sink) - relay 1 - relay 2 - leaf PT. Each device is an nRF9151 DK
with the DeSh shell on its first serial port. The devices are already flashed (see
TESTING_throughput.rst). The script runs on the PC that has the serial ports, for example
from PowerShell:

    python dect_chain_test.py --ft COM8 --relay1 COM42 --relay2 COM47 --leaf COM5 suite

Needs pyserial (pip install pyserial). The commands are:

    bringup     Apply the settings of a profile and start the chain from the FT outwards.
    ping        Ping between all pairs of devices.
    sweep       Uplink (leaf to FT) and downlink (FT to leaf) UDP rates with zperf.
    longrun     Constant uplink load (with --dl-rate alternating with downlink chunks) with pings
                between the devices and statistics snapshots.
    suite       For each profile: bringup, ping, sweep and an optional short longrun.
    soak        Endurance test, 18 hours by default: for the single link and the chain and for each
                profile bring-up, ping, sweep and a long run, repeated until the time is used
                (--soak-hours, --soak-longrun, --soak-reserve, --soak-topologies, --profiles).
    compare     Bringup and sweep for each --variant (extra settings of the FT and the relays),
                then a table of the highest passing rate of each direction for each variant.

--relays 0 tests the single link, an FT and a leaf PT (give only --ft and --leaf); --relays 1 has one relay.
--leaf3 PORT adds a third one. --perf-leaves limits the traffic runs to some of the leaves.
--sec none|mode_1 sets the security mode of all devices (the stored default is mode_1, and the
scheduled access burst mode, --harq off, needs none).
--leaf2 PORT adds a second leaf PT to the parent of the first leaf. In the long run both leaves
send at the same time to the FT, --rate is the rate of each, so that they contend for the random
access resource of their parent. Their results are the traffic rows uplink and uplink2.

The profile is chosen with --profile (one profile) or --profiles (a list, for the suite).
The defaults of the ping interval, the join timeout and the sweep rates follow the profile
(see PROFILE_DEFAULTS) and can be overridden with the options of the same name.

Each test ends with a verdict, PASS or FAIL, with the reasons of a failure, and the script
ends with an overall verdict. The exit code is 0 only when every test passed. The limits
are --loss-max (datagram loss of a traffic run), --min-delivery (received rate as a percentage
of the offered rate), --ping-loss-max (idle ping test), --run-ping-loss-max (pings during
the long run) and --drops-max (relay drops in the long run). The defaults are in LIMITS at the top of the script and --no-limits
turns all limits off. A run in which the sender stops on a send error fails, and the receiver count is
used for the numbers.

The leaf and the FT run zperf (the leaf image needs the zperf build). The relays run no zperf,
they only forward. The results of a run are written to a new directory: summary.txt and
summary.json, one CSV file for the traffic and one for the pings, the statistics snapshots
(snapshots.jsonl) and the full serial log of each device with time stamps.
"""

import argparse
import csv
import datetime
import json
import os
import queue
import random
import re
import sys
import threading
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial is needed: pip install pyserial")

PROMPT = "desh:~$"
ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
IPV6 = re.compile(r"\b[0-9a-fA-F]{1,4}(?::[0-9a-fA-F]{0,4}){2,7}\b")
# Pass/fail limits of the verdicts. Change the limits here, or per run with the option of the same
# name (for example --loss-max 0.5). --no-limits turns all of them off. A run that stops on a send
# error, a failed bring-up and a restart of a device are failures regardless of the limits.
LIMITS = {
    "loss_max": 1.0,           # percent of datagrams lost in a traffic run
    "min_delivery": 90.0,      # received rate, percent of the offered rate
    "ping_loss_max": 0.0,      # percent of pings lost per pair in the ping test
    "run_ping_loss_max": 5.0,  # percent of pings lost in the long run
    "drops_max": 0,            # growth of relay drops and heap allocation failures, long run
}
PROFILE_DEFAULTS = {
    # Test parameters of each profile, not performance claims. Override with the options.
    "throughput": {"ping_interval": 6000, "join_timeout": 180,
                   "ul_rates": "100K,200K", "dl_rates": "50K,100K"},
    "balanced": {"ping_interval": 8000, "join_timeout": 240,
                 "ul_rates": "30K,60K", "dl_rates": "10K,15K"},
    "power": {"ping_interval": 15000, "join_timeout": 300,
              "ul_rates": "5K,10K", "dl_rates": "2K,4K"},
}
ZPERF_PORT = 5001
ZPERF_LEN = 1220
DEVICE_TYPE = {"ft": "FT", "relay1": "PT-FT", "relay2": "PT-FT", "relay3": "PT-FT",
               "leaf": "PT", "leaf2": "PT", "leaf3": "PT"}
# Number that the result rows add to the direction of each leaf (uplink2, downlink3)
LEAF_SUFFIX = {"leaf": "", "leaf2": "2", "leaf3": "3"}


def now_str():
    return datetime.datetime.now().strftime("%H:%M:%S")


def rate_kbps(text):
    """Parses 300K, 1M or a number of bit/s into kbit/s"""
    m = re.fullmatch(r"([0-9.]+)([KkMm]?)", text)
    if not m:
        raise ValueError(f"bad rate {text}")
    return float(m[1]) * {"": 0.001, "k": 1, "m": 1000}[m[2].lower()]


class Dev:
    """One DeSh shell on a serial port, with a reader thread that keeps the whole output"""

    def __init__(self, role, port, logdir):
        self.role = role
        self.port = port
        self.ser = serial.Serial(port, 115200, timeout=0.1, write_timeout=5)
        self.reopens = 0
        self.buf = ""
        self.buf_lock = threading.Lock()
        self.cmd_lock = threading.RLock()
        # Held by the reader during a read and by reopen() while it swaps the port, so a
        # reopen never closes the handle in the middle of a read.
        self.ser_lock = threading.Lock()
        self.log = open(os.path.join(logdir, f"{role}.log"), "a", encoding="utf-8",
                        errors="replace")
        self.at_line_start = True
        self.stop = False
        self.rd_id = None
        self.addr = None
        # The log file can be on a slow share (the WSL file system seen from Windows), so a
        # separate thread writes it and a stall of the file never stops the serial reads.
        self.logq = queue.Queue()
        self.log_thread = threading.Thread(target=self._log_writer, daemon=True)
        self.log_thread.start()
        threading.Thread(target=self._reader, daemon=True).start()

    def _log_writer(self):
        while True:
            text = self.logq.get()
            if text is None:
                break
            parts = [text]
            try:
                while True:
                    more = self.logq.get_nowait()
                    if more is None:
                        self.logq.put(None)
                        break
                    parts.append(more)
            except queue.Empty:
                pass
            self.log.write("".join(parts))
            self.log.flush()

    def _log(self, text):
        out = []
        for ch in text:
            if self.at_line_start and ch != "\n":
                out.append(f"[{now_str()}] ")
                self.at_line_start = False
            out.append(ch)
            if ch == "\n":
                self.at_line_start = True
        self.logq.put("".join(out))

    def _reader(self):
        # The thread must never end: without it the log and the answers of the board are lost
        # while the board itself is fine. A port that is closed in the middle of a read raises
        # AttributeError or TypeError inside pyserial, so every exception reopens the port.
        while not self.stop:
            try:
                with self.ser_lock:
                    data = self.ser.read(4096)
                if not data:
                    continue
                text = ANSI.sub("", data.decode("utf-8", "replace")).replace("\r", "")
                with self.buf_lock:
                    self.buf += text
                self._log(text)
            except Exception as e:  # pylint: disable=broad-except
                if self.stop:
                    break
                self._log(f"\n[serial port error: {type(e).__name__}: {e}]\n")
                time.sleep(0.5)
                self.reopen()

    def reopen(self):
        """Opens the serial port again, because the handle of a port can go stale while the
        board is fine. The commands in progress wait for the lock.
        """
        with self.cmd_lock:
            # A read that hangs must not block the reopen for ever
            locked = self.ser_lock.acquire(timeout=3)
            try:
                try:
                    self.ser.close()
                except Exception:  # pylint: disable=broad-except
                    pass
                try:
                    self.ser = serial.Serial(self.port, 115200, timeout=0.1, write_timeout=5)
                except (serial.SerialException, OSError) as e:
                    self._log(f"\n[serial port reopen failed: {e}]\n")
                    return False
            finally:
                if locked:
                    self.ser_lock.release()
            self.reopens += 1
            self._log("\n[serial port reopened]\n")
            return True

    def close(self):
        self.stop = True
        time.sleep(0.3)
        self.ser.close()
        self.logq.put(None)
        self.log_thread.join(timeout=30)
        self.log.close()

    def write(self, data):
        """Writes to the serial port. A write timeout (the port or the board does not take the
        bytes) opens the port again and repeats the write, three times at most.
        """
        for attempt in range(3):
            try:
                self.ser.write(data)
                return
            except (serial.SerialTimeoutException, serial.SerialException, OSError) as e:
                self._log(f"\n[serial write error: {e}]\n")
                time.sleep(1)
                self.reopen()
        self.ser.write(data)

    def _mark(self):
        with self.buf_lock:
            return len(self.buf)

    def _since(self, mark):
        with self.buf_lock:
            return ANSI.sub("", self.buf[mark:])

    def _type(self, cmd):
        # The shell drops characters when it is typed to quickly while logs are printed
        for ch in cmd:
            self.write(ch.encode())
            time.sleep(0.004)
        self.write(b"\r")

    def run(self, cmd, timeout=10.0, until=None, retries=2):
        """Runs a shell command and returns its output.
        Waits for until (a regular expression or a function of the output) or for the next
        prompt.
        """
        with self.cmd_lock:
            out = ""
            for _ in range(retries + 1):
                self.write(b"\x15")
                time.sleep(0.1)
                mark = self._mark()
                self._type(cmd)
                end = time.time() + timeout
                while time.time() < end:
                    out = self._since(mark)
                    body = out.split("\n", 1)[1] if "\n" in out else ""
                    if until:
                        if callable(until):
                            if until(body):
                                break
                        elif re.search(until, body):
                            break
                    elif body.rstrip().endswith(PROMPT):
                        break
                    time.sleep(0.1)
                out = self._since(mark)
                if not re.search(r"command not found|unknown (command|option)|Unrecognized",
                                 out, re.I):
                    break
            return out

    def uptime_resets(self):
        """Number of boots seen in the log of this run"""
        with self.buf_lock:
            return len(re.findall(r"\*\*\* Booting", self.buf))

    def halted(self):
        """True when the device has stopped on a fatal error and has not booted since"""
        with self.buf_lock:
            # Without a boot message in the buffer, the whole buffer is the run since the start
            return "Halting system" in self.buf[max(self.buf.rfind("*** Booting"), 0):]

    def answers(self, timeout=3.0):
        """True when the shell prints a prompt for an empty line. A board that halted before this
        run printed nothing to this run, so the log cannot tell.
        """
        with self.cmd_lock:
            self.write(b"\x15")
            time.sleep(0.1)
            mark = self._mark()
            self.write(b"\r")
            end = time.time() + timeout
            while time.time() < end:
                if PROMPT in self._since(mark):
                    return True
                time.sleep(0.1)
            return False

    def log_counts(self):
        with self.buf_lock:
            return {"errors": self.buf.count("<err>"), "warnings": self.buf.count("<wrn>"),
                    "boots": len(re.findall(r"\*\*\* Booting", self.buf))}


def long_rd_id(dev):
    out = dev.run("dect mac status", 6)
    m = re.search(r"Local long RD ID:\s*(\d+)", out)
    if not m:
        raise RuntimeError(f"{dev.role}: no long RD ID in the status")
    return int(m[1])


def get_addr(dev, wait_s=90):
    """Global IPv6 address of the device's DECT interface. A device that has just joined has
    only the link-local address for a moment, so this waits for the address from the router
    advertisement. Prefer the DECT interface when multiple interfaces (such as eth0 on an
    Ethernet sink FT) are present.
    """
    end = time.time() + wait_s
    while True:
        out = dev.run("net iface", 8)
        sections = re.split(r"(?m)^Interface\s+", out)
        dect_sections = [s for s in sections[1:] if s.lower().startswith("dect")]
        target = dect_sections[0] if dect_sections else out
        if "IPv6 unicast addresses" in target:
            unicast = target.split("IPv6 unicast addresses", 1)[1].split("IPv6 multicast")[0]
            cands = [a for a in IPV6.findall(unicast) if not a.lower().startswith("fe80")]
            if cands:
                return cands[0]
        if time.time() > end:
            raise RuntimeError(f"{dev.role}: no global IPv6 address in {wait_s} s")
        time.sleep(3)


def sett(dev, opts, check=None, wait_s=90):
    """Writes settings and reads them back. check is a list of regular expressions of
    `dect sett -r`. A device that still has radio operations or a child to release refuses
    the write (-16), so the write is repeated, with a new disconnect, for up to wait_s seconds.
    """
    end = time.time() + wait_s
    tries = 0
    while time.time() < end:
        tries += 1
        out = dev.run(f"dect sett {opts}", 8)
        if "Settings updated" in out:
            if not check:
                return
            rd = dev.run("dect sett -r", 8)
            if all(re.search(c, rd) for c in check):
                return
        elif "-16" in out and tries % 5 == 0:
            dev.run("dect disconnect", 10)
        time.sleep(2)
    raise RuntimeError(f"{dev.role}: settings '{opts}' did not apply in {wait_s} s")


def parse_status(text):
    s = {}
    m = re.search(r"MAC heap: (\d+) bytes, (\d+) allocated, (\d+) peak, (\d+) allocation fail",
                  text)
    if m:
        s["heap_peak"] = int(m[3])
        s["heap_alloc_fail"] = int(m[4])
    m = re.search(r"Relay: (\d+) SDUs forwarded, dropped after ACK: (\d+) queue full, "
                  r"(\d+) memory, (\d+) other; flow control \(memory full\) sent (\d+)", text)
    if m:
        s.update(relay_forwarded=int(m[1]), relay_drop_queue=int(m[2]),
                 relay_drop_memory=int(m[3]), relay_drop_other=int(m[4]),
                 relay_flow_sent=int(m[5]))
    m = re.search(r"Flow control: (\d+) holds", text)
    if m:
        s["flow_holds"] = int(m[1])
    m = re.search(r"Consecutive missed beacons: (\d+)", text)
    if m:
        s["missed_beacons"] = int(m[1])
    m = re.search(r"Parent drift follow:\s+(\d+) steps, (-?\d+) ticks, (\d+) blocked, "
                  r"(-?\d+) ticks pending", text)
    if m:
        # A relay moves its own cluster with the parent clock; 69.12 modem ticks are 1 us
        s.update(follow_steps=int(m[1]), follow_us=round(int(m[2]) / 69.12, 1),
                 follow_blocked=int(m[3]), follow_pending_us=round(int(m[4]) / 69.12, 1))
    m = re.search(r"Beacon running: (\w+)", text)
    if m:
        s["beacon"] = m[1]
    s["associated"] = len(re.findall(r"associated", text))
    s["sa_places"] = len(re.findall(r"Scheduled access place \d+:", text))
    m = re.search(r"Scheduled access TX time selections: (\d+) in the places, "
                  r"(\d+) in the RA resource", text)
    if m:
        s.update(sa_selected=int(m[1]), ra_selected=int(m[2]))
    return s


class Results:
    def __init__(self, outdir):
        self.dir = outdir
        self.lock = threading.Lock()
        self.traffic = []
        self.pings = []
        self.events = []
        self.verdicts = []
        self.snap = open(os.path.join(outdir, "snapshots.jsonl"), "a", encoding="utf-8")

    def event(self, text):
        line = f"[{now_str()}] {text}"
        print(line, flush=True)
        with self.lock:
            self.events.append(line)

    def add_verdict(self, test, scenario, status, reasons):
        rec = {"test": test, "scenario": scenario, "status": status, "reasons": reasons}
        with self.lock:
            self.verdicts.append(rec)
        self.event(f"VERDICT {test} [{scenario}]: {status}" +
                   (" - " + "; ".join(reasons) if reasons else ""))

    def add_traffic(self, rec):
        with self.lock:
            self.traffic.append(rec)
        self.event("traffic {scenario} {dir} offered {offered} -> {rate_kbps} kbit/s "
                   "(client {client_kbps}), lost {lost}, out of order {out_of_order}: {status}"
                   .format(**rec) + (" - " + rec["reason"] if rec["reason"] else ""))

    def add_ping(self, rec):
        with self.lock:
            self.pings.append(rec)
        self.event("ping {src}->{dst}: {recv}/{sent}, avg {avg_ms} ms".format(**rec))

    def add_snapshot(self, scenario, role, status, raw_stats):
        rec = {"time": now_str(), "scenario": scenario, "device": role, **parse_status(status)}
        with self.lock:
            self.snap.write(json.dumps(rec) + "\n")
            self.snap.flush()
        with open(os.path.join(self.dir, f"{role}_stats.log"), "a", encoding="utf-8") as f:
            f.write(f"===== {now_str()} {scenario}\n{status}\n{raw_stats}\n")
        return rec

    def write_csv(self):
        for name, rows in (("traffic.csv", self.traffic), ("pings.csv", self.pings)):
            with open(os.path.join(self.dir, name), "w", newline="", encoding="utf-8") as f:
                if rows:
                    w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
                    w.writeheader()
                    w.writerows(rows)


class Chain:
    def __init__(self, args, res, all_ports=False):
        """all_ports opens the serial ports of the relays also when a topology does not use
        them (the soak test), so that the idle relays can be disconnected
        """
        self.args = args
        self.res = res
        self.devs = {}
        ports = {"ft": args.ft, "relay1": args.relay1, "relay2": args.relay2,
                 "relay3": args.relay3, "leaf": args.leaf,
                 "leaf2": args.leaf2, "leaf3": args.leaf3}
        self.set_topology(args.relays)
        extra_relays = tuple(r for r in ("relay1", "relay2", "relay3") if ports[r])
        for role in dict.fromkeys(self.roles + (extra_relays if all_ports else ())):
            if not ports[role]:
                sys.exit(f"--{role} is required for --relays {args.relays}")
            self.devs[role] = Dev(role, ports[role], res.dir)
        # Other devices on the air that the test does not use are disconnected at each bring-up
        self.parked = [Dev(f"parked{i + 1}", port, res.dir)
                       for i, port in enumerate(x for x in (args.park or "").split(",") if x)]
        self.scenario = "none"
        self.label = ""
        self.variant_opts = None
        self.set_profile("throughput")

    def set_topology(self, relays):
        """The devices of the chain from the FT outwards: the FT, the relays and the leaf. With
        no relay the leaf is a PT of the FT, which is the single link. The optional second
        leaf is a PT of the same parent as the first, so that the two contend for its
        random access resource. The relays that the topology does not use are idle.
        """
        self.backbone = ("ft",) + ("relay1", "relay2", "relay3")[:relays]
        self.leaves = ("leaf",) + tuple(x for x in ("leaf2", "leaf3") if getattr(self.args, x))
        if self.args.perf_leaves == "all":
            self.perf_leaves = self.leaves
        else:
            self.perf_leaves = tuple(x for x in self.leaves if x in self.args.perf_leaves.split(","))
            if not self.perf_leaves:
                sys.exit("--perf-leaves has no leaf that the test uses")
        self.roles = self.backbone + self.leaves
        self.idle = tuple(r for r in ("relay1", "relay2", "relay3")
                          if r not in self.roles and getattr(self.args, r))
        self.parent = {role: self.roles[i] for i, role in enumerate(self.roles[1:])}
        for leaf in self.leaves:
            # All the leaves are PTs of the last device of the backbone
            self.parent[leaf] = self.backbone[-1]

    def set_profile(self, profile):
        """Takes the test parameters of the profile, the options override them"""
        a = self.args
        d = PROFILE_DEFAULTS.get(profile, PROFILE_DEFAULTS["throughput"])
        self.scenario = profile + (f"/{self.label}" if self.label else "")
        self.ping_interval = a.ping_interval or d["ping_interval"]
        self.join_timeout = a.join_timeout or d["join_timeout"]
        self.ul_rates = a.rates or d["ul_rates"]
        self.dl_rates = a.dl_rates or a.rates or d["dl_rates"]
        # The long run sends the highest rate of the sweep of the profile, unless --rate is given
        self.run_rate = a.rate or self.ul_rates.split(",")[-1]

    def limit(self, name):
        """The value of a limit, None when the limits are off"""
        return None if self.args.no_limits else getattr(self.args, name)

    def verdict(self, test, ok, reasons):
        self.res.add_verdict(test, self.scenario, "PASS" if ok else "FAIL", reasons)

    def counters(self, roles=None):
        """Status counters of the devices now"""
        return {r: parse_status(self.devs[r].run("dect mac status", 8)) for r in roles or self.roles}

    def close(self):
        for d in list(self.devs.values()) + self.parked:
            d.close()

    def set_variant(self, label, ft_opts, relay_opts):
        """Extra settings of the FT and the relays for the next bring-up, with a name"""
        self.label = label
        self.variant_opts = {"ft": ft_opts, "relay1": relay_opts, "relay2": relay_opts,
                             "relay3": relay_opts, "leaf": self.args.leaf_opts,
                             "leaf2": self.args.leaf_opts, "leaf3": self.args.leaf_opts}

    def extra(self, role):
        if self.variant_opts is not None:
            return self.variant_opts[role]
        return {"ft": self.args.ft_opts, "relay1": self.args.relay_opts,
                "relay2": self.args.relay_opts, "relay3": self.args.relay_opts,
                "leaf": self.args.leaf_opts, "leaf2": self.args.leaf_opts,
                "leaf3": self.args.leaf_opts}[role]

    def answers_or_reopen(self, dev):
        """True when the shell of the device answers. A device that does not answer, or whose
        serial port fails, gets its port opened again once.
        """
        for attempt in range(2):
            try:
                if dev.answers(3.0 if attempt == 0 else 6.0):
                    return True
            except (serial.SerialException, OSError):
                pass
            if attempt == 0:
                self.res.event(f"{dev.role}: does not answer, opening its serial port again")
                dev.reopen()
        return False

    def bringup(self, profile):
        """Brings the chain up with the profile and gives the verdict"""
        self.set_profile(profile)
        try:
            self._bringup(profile)
        except Exception as e:  # the verdict is given, the caller decides to go on
            try:
                # The state of every device at the failure, for the diagnosis
                self.snapshot()
            except Exception:  # pylint: disable=broad-except
                pass
            self.verdict("bringup", False, [str(e)])
            raise
        self.verdict("bringup", True, [f"all {len(self.roles)} devices are up and associated"])
        if profile == "throughput":
            self.sa_check()

    def sa_check(self, wait_s=90):
        """Scheduled access: the FT tells the places and each PT holds them. Skipped when the
        FT has no scheduled access in its status (the build has no support for it)."""
        r = self.res
        if "Scheduled access:" not in self.devs["ft"].run("dect mac status", 8):
            r.event("scheduled access: not in this build, not checked")
            self.sa_base = None
            return
        reasons = []
        self.sa_base = {}
        # A relay gets no places, and the PTs of a relay use its random access resource
        for role in (x for x in self.roles[1:]
                     if self.parent[x] == "ft" and DEVICE_TYPE[x] == "PT"):
            dev = self.devs[role]
            # The places that the parent tells in its status of the child
            parent = self.devs[self.parent[role]]
            t0 = time.time()
            while True:
                told = re.search(
                    rf"Child long RD ID {dev.rd_id} .*?scheduled access \(\w+\), (\d+) places",
                    parent.run("dect mac status", 8), re.S)
                st = parse_status(dev.run("dect mac status", 8))
                if st["sa_places"] and told and st["sa_places"] == int(told[1]):
                    break
                if time.time() - t0 > wait_s:
                    break
                time.sleep(5)
            if not told:
                reasons.append(f"{role}: the parent has no scheduled access places for it")
            elif st["sa_places"] != int(told[1]):
                reasons.append(f"{role}: holds {st['sa_places']} of the {told[1]} places "
                               f"of the parent after {wait_s} s")
            else:
                r.event(f"{role}: holds {st['sa_places']} scheduled access places")
                self.sa_base[role] = (st.get("sa_selected", 0), st.get("ra_selected", 0))
        if not self.sa_base and not reasons:
            r.event("scheduled access: no PT of the FT in this topology, not checked")
            return
        self.verdict("scheduled access places", not reasons,
                     reasons or ["every PT holds the places of the FT"])

    def sa_use_check(self):
        """The PTs have selected the TX times mostly in the places since the places were got"""
        base = getattr(self, "sa_base", None)
        if not base:
            return
        reasons = []
        info = []
        for role, (sa0, ra0) in base.items():
            st = parse_status(self.devs[role].run("dect mac status", 8))
            sa = st.get("sa_selected", 0) - sa0
            ra = st.get("ra_selected", 0) - ra0
            info.append(f"{role} {sa} in the places, {ra} in the RA resource")
            if sa <= 0 or sa < ra:
                reasons.append(f"{role}: {sa} TX times in the places, {ra} in the RA resource")
        self.verdict("scheduled access use", not reasons, reasons or info)

    def _bringup(self, profile):
        """Disconnects everything, applies the settings and starts the chain from the FT"""
        r = self.res
        r.event(f"== bring-up with profile {profile}")
        # The idle relays and the parked devices are not in a verdict, so a device with a stale
        # port is found here, and its port is opened again once
        for name, dev in [(r, self.devs[r]) for r in self.idle if r in self.devs] + \
                [(d.role, d) for d in self.parked] + [(r, self.devs[r]) for r in self.roles]:
            if not self.answers_or_reopen(dev):
                raise RuntimeError(f"{name}: does not answer, reset the board")
        for role in self.idle:
            if role in self.devs:
                self.devs[role].run("auto_connect disable", 5)
                self.devs[role].run("dect disconnect", 10)
        for dev in self.parked:
            dev.run("auto_connect disable", 5)
            dev.run("dect disconnect", 10)
        for role in self.roles:
            self.devs[role].run("auto_connect disable", 5)
            self.devs[role].run("dect disconnect", 10)
        time.sleep(3)
        for role in self.roles:
            self.devs[role].rd_id = long_rd_id(self.devs[role])
        for role in self.roles:
            dev = self.devs[role]
            # The settings are kept over a reset. A profile is applied only when it changes, so
            # the custom profile first makes the device take the values of the present build.
            dev.run("dect sett --profile custom", 8)
            opts = f"--dev_type {DEVICE_TYPE[role]} -b {self.args.band} --profile {profile}"
            if role in self.parent:
                opts += f" --nw_join_target {self.devs[self.parent[role]].rd_id}"
            sett(dev, opts, [rf"Device type:\s+{DEVICE_TYPE[role]}\b", rf"profile:\s+{profile}"])
            if self.args.sec:
                # The security mode of the stored settings is mode_1 by default. HARQ off needs
                # the mode none, so the mode is set before the HARQ setting.
                sett(dev, f"--sec_mode {self.args.sec}",
                     [rf"Security mode:\s+{self.args.sec}\b"])
            if self.extra(role):
                # A profile written in the same command replaces the explicit values, and the
                # device then reports the profile custom. So the extra options go in a second
                # write after the profile.
                sett(dev, self.extra(role))
            if self.args.harq and profile == "throughput":
                # HARQ off is the burst mode of scheduled access. It is a stored setting, and
                # the FT needs it before it makes the places
                sett(dev, f"--harq {self.args.harq}",
                     [rf"HARQ for the user data:\s+{self.args.harq}\b"])
            rd = dev.run("dect sett -r", 8)
            win = re.search(r"RACH response window length:\s+(\d+)", rd)
            prof = re.search(r"Performance profile:\s+(\w+)", rd)
            r.event(f"{role}: profile {prof[1] if prof else '?'}, "
                    f"response window {win[1] if win else '?'}")
        for role in self.roles:
            self.start(role)
        for role in self.roles:
            self.devs[role].addr = get_addr(self.devs[role])
            r.event(f"{role}: long RD ID {self.devs[role].rd_id}, {self.devs[role].addr}")
        self.snapshot()

    def start(self, role):
        dev = self.devs[role]
        r = self.res
        t0 = time.time()
        dev.run("dect connect", 8)
        retried = False
        while time.time() - t0 < self.join_timeout:
            time.sleep(5)
            st = dev.run("dect mac status", 8)
            if role == "ft":
                ok = "Beacon running: yes" in st
            else:
                pid = self.devs[self.parent[role]].rd_id
                ok = re.search(rf"Parent long RD ID {pid} .*: associated", st) is not None
                if ok and role not in self.leaves:
                    ok = "Beacon running: yes" in st
            if ok:
                r.event(f"{role}: up after {time.time() - t0:.0f} s")
                return
            if not retried and time.time() - t0 > self.join_timeout / 2:
                r.event(f"{role}: not up yet, connecting again")
                dev.run("dect disconnect", 10)
                time.sleep(3)
                dev.run("dect connect", 8)
                retried = True
        raise RuntimeError(f"{role}: did not come up in {self.join_timeout} s")

    def snapshot(self, roles=None):
        for role in roles or self.roles:
            dev = self.devs[role]
            st = dev.run("dect mac status", 8)
            sts = dev.run("dect mac stats", 8)
            self.res.add_snapshot(self.scenario, role, st, sts)

    def ping(self, src, dst, count=3, interval_ms=None, record=True):
        """Pings count times. The Zephyr shell waits only 2 s for the reply to the last ping
        and the round trip over the chain is 1.8 to 2.0 s, so an extra ping is sent and the
        replies to the extra one are not counted.
        """
        s, d = self.devs[src], self.devs[dst]
        interval = interval_ms or self.ping_interval
        out = s.run(f"net ping -c {count + 1} -i {interval} {d.addr}",
                    (count + 1) * interval / 1000 + 15, until=r"packets transmitted")
        replies = {}
        for seq, ms in re.findall(r"icmp_seq=(\d+).*?time=([0-9.]+) ms", out):
            if int(seq) <= count:
                replies[int(seq)] = float(ms)
        recv = len(replies)
        times = list(replies.values())
        rec = {"time": now_str(), "scenario": self.scenario, "src": src, "dst": dst,
               "sent": count, "recv": recv,
               "min_ms": min(times) if times else "", "avg_ms":
               round(sum(times) / len(times), 1) if times else "",
               "max_ms": max(times) if times else ""}
        if record:
            self.res.add_ping(rec)
        return rec

    def ping_all(self, count=3):
        bad = []
        limit = self.limit("ping_loss_max")
        for src in self.roles:
            for dst in self.roles:
                if src != dst:
                    rec = self.ping(src, dst, count)
                    loss = 100.0 * (count - rec["recv"]) / count
                    if limit is not None and loss > limit:
                        bad.append(f"{src}->{dst} {rec['recv']}/{count} replies")
        self.verdict("ping", not bad,
                     [f"{x} (limit {limit}% loss)" for x in bad] or
                     ["no limit" if limit is None else f"all pairs answered within {limit}% loss"])

    def settle(self, failed):
        """Lets the queues of the chain drain after a traffic run and waits until the chain
        answers a ping in both directions, so that a run does not start on a disturbed chain
        """
        time.sleep(self.args.settle * (4 if failed else 1))
        for role in ("ft", "leaf"):
            self.devs[role].run("zperf udp download stop", 5)
        t0 = time.time()
        while time.time() - t0 < 120:
            if (self.ping("leaf", "ft", 1, 4000, record=False)["recv"] and
                    self.ping("ft", "leaf", 1, 4000, record=False)["recv"]):
                return
        self.res.event("the chain did not answer pings 120 s after the run")

    def zperf(self, direction, rate, secs, src="leaf", shared=False):
        """One UDP run. Uplink: leaf to FT. Downlink: FT to leaf. The run fails when the
        sender stops on a send error, when the loss is above --loss-max or when less than
        --min-delivery percent of the offered rate arrives. With shared the caller has
        started the FT server for several leaves (zperf tells the senders apart by their
        address), so this run leaves the server alone and reads only the report that the
        sender receives.
        """
        if direction == "uplink":
            client, server = self.devs[src], self.devs["ft"]
        else:
            client, server = self.devs["ft"], self.devs[src]
        if not shared:
            server.run("zperf udp download stop", 5)
        smark = server._mark()
        if not shared:
            server.run(f"zperf udp download {ZPERF_PORT}", 5)
        out = client.run(
            f"zperf udp upload {server.addr} {ZPERF_PORT} {secs} {self.args.len} {rate}",
            secs + 60, until=r"Rate:\s+\S+ [KMG]?bps\s+\(|upload failed")
        unit = {"": 0.001, "K": 1, "M": 1000, "G": 1e6}
        rec = {"time": now_str(), "scenario": self.scenario,
               "dir": direction + LEAF_SUFFIX[src], "offered": rate, "secs": secs, "lost": "", "received": "", "sent": "",
               "out_of_order": "", "rate_kbps": 0, "client_kbps": 0, "status": "FAIL",
               "reason": "", "failed": False}
        # The fields are parsed one by one: log lines can be mixed into the report.
        # The lost count of zperf includes the datagrams that arrive out of order, so the
        # real loss is the difference of the datagram counts of the client and the server.
        m = re.search(r"Num packets:\s+(\d+)\s+\((\d+)\)", out)
        if m:
            rec["received"], rec["sent"] = int(m[1]), int(m[2])
            rec["lost"] = rec["sent"] - rec["received"]
        m = re.search(r"out order:\s+(\d+)", out)
        if m:
            rec["out_of_order"] = int(m[1])
        rate_m = re.search(r"Rate:\s+([0-9.]+) ([KMG]?)bps\s+\(([0-9.]+) ([KMG]?)bps\)", out)
        if rate_m:
            rec["rate_kbps"] = round(float(rate_m[1]) * unit[rate_m[2]], 1)
            rec["client_kbps"] = round(float(rate_m[3]) * unit[rate_m[4]], 1)
        elif rec["lost"] == "":
            m = re.search(r"Num packets lost:\s+(-?\d+)", out)
            if m:
                rec["lost"] = int(m[1])
        rec["client_errors"] = len(re.findall(r"<err>", out))
        offered = rate_kbps(rate)
        reasons = []
        if "upload failed" in out or not rate_m:
            # The sender stopped. The receiver report tells what arrived.
            rec["failed"] = True
            codes = re.findall(r"(?:modem TX \(|failed: |send error )(-\d+)", out)
            code = codes[-1] if codes else ""
            why = "sender stopped on a send error"
            if code:
                why += f" {code}" + (" (ENOBUFS, transmit queue full)" if code == "-105" else "")
            end = time.time() + (0 if shared else 20)
            while time.time() < end and "received packets" not in server._since(smark):
                time.sleep(1)
            if not shared and "received packets" not in server._since(smark):
                server.run("zperf udp download stop", 5)
                time.sleep(3)
            rep = "" if shared else server._since(smark)
            r1 = re.search(r"received packets:\s*(\d+)", rep)
            r2 = re.search(r"rate:\D*?([0-9.]+)\s*([KMG]?)bps", rep, re.S)
            if r1:
                rec["received"] = int(r1[1])
            if r2:
                rec["rate_kbps"] = round(float(r2[1]) * unit[r2[2]], 1)
            why += (f"; the receiver got {rec['received'] if rec['received'] != '' else '?'} "
                    f"datagrams, {rec['rate_kbps']} kbit/s of {offered:g} offered")
            # zperf ends a run with a statistics request that the server answers. Over a long
            # chain with the long beacon period the answer can take longer than the timeout of
            # zperf, so the sender reports a failure after it has sent everything. When the
            # server received all the datagrams that the run sends, the data path worked.
            pd = re.search(r"Packet duration\s+(\d+)\s*ms", out)
            expected = int(secs * 1000 / int(pd[1])) + 1 if pd and int(pd[1]) else 0
            if not code and expected and rec["received"] != "" and rec["received"] >= expected:
                rec["failed"] = False
                rec["sent"] = expected
                rec["lost"] = 0
                rec["reason"] = (f"the statistics reply to the sender timed out, the receiver got "
                                 f"all {expected} datagrams")
                rec["status"] = "PASS"
                self.res.add_traffic(rec)
                return rec
            reasons.append(why)
        else:
            loss_max = self.limit("loss_max")
            min_delivery = self.limit("min_delivery")
            if loss_max is not None and rec["sent"] and \
                    100.0 * rec["lost"] / rec["sent"] > loss_max:
                reasons.append(f"loss {100.0 * rec['lost'] / rec['sent']:.2f}% "
                               f"(limit {loss_max}%)")
            if min_delivery is not None and offered and \
                    100.0 * rec["rate_kbps"] / offered < min_delivery:
                reasons.append(f"received {rec['rate_kbps']} of {offered:g} kbit/s offered "
                               f"(limit {min_delivery}%)")
        rec["status"] = "FAIL" if reasons else "PASS"
        rec["reason"] = "; ".join(reasons)
        self.res.add_traffic(rec)
        return rec

    def zperf_uplink(self, rate, secs):
        """The uplink run of every leaf. With two leaves they send at the same time to one FT
        server and the rate is that of each leaf.
        """
        if len(self.perf_leaves) == 1:
            return [self.zperf("uplink", rate, secs, src=self.perf_leaves[0])]
        ft = self.devs["ft"]
        ft.run("zperf udp download stop", 5)
        ft.run(f"zperf udp download {ZPERF_PORT}", 5)
        recs = {}

        def one(leaf):
            recs[leaf] = self.zperf("uplink", rate, secs, src=leaf, shared=True)

        threads = [threading.Thread(target=one, args=(leaf,), daemon=True)
                   for leaf in self.perf_leaves]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        ft.run("zperf udp download stop", 5)
        return [recs[leaf] for leaf in self.perf_leaves if leaf in recs]

    def zperf_downlink(self, rate, secs):
        """The downlink run to every leaf. With two leaves the FT sends to both at the same time
        (one asynchronous and one blocking upload of its shell), the rate is that of each leaf,
        and the numbers are those of the reports of the servers of the leaves.
        """
        if len(self.perf_leaves) == 1:
            return [self.zperf("downlink", rate, secs, src=self.perf_leaves[0])]
        if len(self.perf_leaves) > 2:
            # The shell of the FT has one asynchronous upload and the blocking one, so more
            # than two leaves get their downlink one after the other
            recs = []
            for leaf in self.perf_leaves:
                recs.append(self.zperf("downlink", rate, secs, src=leaf))
                time.sleep(self.args.settle)
            return recs
        ft = self.devs["ft"]
        servers = {}
        for leaf in self.perf_leaves:
            dev = self.devs[leaf]
            dev.run("zperf udp download stop", 5)
            servers[leaf] = (dev, dev._mark())
            dev.run(f"zperf udp download {ZPERF_PORT}", 5)
        # The shell of the FT has one asynchronous upload (without CONFIG_ZPERF_SESSION_PER_THREAD)
        # and the blocking one, so two leaves are the most. The asynchronous one goes first.
        started = {}
        for leaf in self.perf_leaves:
            asynchronous = leaf != self.perf_leaves[-1]
            started[leaf] = ft.run(
                f"zperf udp upload {'-a ' if asynchronous else ''}{self.devs[leaf].addr} "
                f"{ZPERF_PORT} {secs} {self.args.len} {rate}",
                10 if asynchronous else secs + 60,
                until=None if asynchronous else r"Rate:\s+\S+ [KMG]?bps\s+\(|upload failed")
        unit = {"": 0.001, "K": 1, "M": 1000, "G": 1e6}
        offered = rate_kbps(rate)
        end = time.time() + secs + 60
        while time.time() < end:
            if all("received packets" in dev._since(mark) and
                   re.search(r"rate:\D*?[0-9.]+\s*[KMG]?bps", dev._since(mark), re.S)
                   for dev, mark in servers.values()):
                break
            time.sleep(1)
        recs = []
        for leaf in self.perf_leaves:
            dev, mark = servers[leaf]
            if "received packets" not in dev._since(mark):
                dev.run("zperf udp download stop", 5)
                time.sleep(3)
            rep = dev._since(mark)
            rec = {"time": now_str(), "scenario": self.scenario,
                   "dir": "downlink" + LEAF_SUFFIX[leaf], "offered": rate,
                   "secs": secs, "lost": "", "received": "", "sent": "", "out_of_order": "",
                   "rate_kbps": 0, "client_kbps": 0, "status": "FAIL", "reason": "",
                   "failed": False, "client_errors": len(re.findall(r"<err>", started[leaf]))}
            r1 = re.search(r"received packets:\s*(\d+)", rep)
            r2 = re.search(r"rate:\D*?([0-9.]+)\s*([KMG]?)bps", rep, re.S)
            r3 = re.search(r"nb packets lost:\s*(-?\d+)", rep)
            reasons = []
            if not r1 or not r2:
                rec["failed"] = True
                reasons.append("no report from the receiver")
            else:
                rec["received"] = int(r1[1])
                rec["lost"] = max(int(r3[1]), 0) if r3 else 0
                rec["sent"] = rec["received"] + rec["lost"]
                rec["rate_kbps"] = round(float(r2[1]) * unit[r2[2]], 1)
                rec["client_kbps"] = rec["rate_kbps"]
                loss_max = self.limit("loss_max")
                min_delivery = self.limit("min_delivery")
                if loss_max is not None and rec["sent"] and \
                        100.0 * rec["lost"] / rec["sent"] > loss_max:
                    reasons.append(f"{leaf}: loss {100.0 * rec['lost'] / rec['sent']:.2f}% "
                                   f"(limit {loss_max}%)")
                if min_delivery is not None and offered and \
                        100.0 * rec["rate_kbps"] / offered < min_delivery:
                    reasons.append(f"{leaf}: received {rec['rate_kbps']} of {offered:g} kbit/s "
                                   f"offered (limit {min_delivery}%)")
            rec["status"] = "FAIL" if reasons else "PASS"
            rec["reason"] = "; ".join(reasons)
            self.res.add_traffic(rec)
            recs.append(rec)
        return recs

    def sweep(self):
        a = self.args
        for direction in ("uplink", "downlink"):
            if direction == "downlink" and a.no_downlink:
                continue
            rates = (self.ul_rates if direction == "uplink" else self.dl_rates).split(",")
            reasons = []
            best = None
            for i, rate in enumerate(rates):
                if direction == "uplink":
                    recs = self.zperf_uplink(rate, a.duration)
                else:
                    recs = self.zperf_downlink(rate, a.duration)
                rec = {"failed": any(x["failed"] for x in recs),
                       "status": "FAIL" if any(x["status"] == "FAIL" for x in recs) else "PASS",
                       "reason": "; ".join(x["reason"] for x in recs if x["reason"])}
                self.settle(rec["failed"])
                if rec["status"] == "FAIL":
                    reasons.append(f"{rate}: {rec['reason']}")
                    if rates[i + 1:]:
                        reasons.append("higher rates skipped: " + ", ".join(rates[i + 1:]))
                    break
                best = rate
            self.verdict(f"{direction} sweep", not reasons,
                         reasons or [f"every rate passed, highest {best}"])
        self.sa_use_check()
        self.snapshot()

    def longrun(self, minutes):
        """Constant uplink load with pings and snapshots in the meantime"""
        a = self.args
        r = self.res
        end = time.time() + minutes * 60
        rate = self.run_rate
        r.event(f"== long run {minutes} min, uplink {rate}"
                + (f", downlink {a.dl_rate}" if a.dl_rate else "")
                + (f" of each of {len(self.leaves)} leaves" if len(self.leaves) > 1 else "")
                + f", chunks of {a.chunk} s")
        stop = threading.Event()
        before = self.counters()
        boots0 = {role: self.devs[role].log_counts()["boots"] for role in self.roles}
        t0, p0 = len(r.traffic), len(r.pings)

        self.loop_errors = []

        def loop_error(who, e):
            # A failure of one step (for example a serial port that stalls) is a failure of the
            # run, but the run goes on with the next step
            self.loop_errors.append(f"{who}: {e}")
            r.event(f"{who} step failed: {e}")
            time.sleep(5)

        def leaf_loop():
            while not stop.is_set() and time.time() < end:
                try:
                    chunk = int(min(a.chunk, max(5, end - time.time())))
                    self.zperf_uplink(rate, chunk)
                    if a.dl_rate and not stop.is_set() and time.time() < end:
                        dl_chunk = int(min(a.chunk, max(5, end - time.time())))
                        self.zperf_downlink(a.dl_rate, dl_chunk)
                    if not stop.is_set() and time.time() < end:
                        for dst in self.backbone:
                            self.ping("leaf", dst, 2)
                        self.snapshot(list(self.leaves))
                except Exception as e:  # the loop goes on with the next chunk
                    loop_error("leaf loop", e)

        t = threading.Thread(target=leaf_loop, daemon=True)
        t.start()
        others = list(self.backbone)
        last_snap = time.time()
        while t.is_alive() and time.time() < end:
            src = random.choice(others)
            dst = random.choice([x for x in self.roles if x != src])
            try:
                self.ping(src, dst, 2)
                if time.time() - last_snap > a.stats_interval:
                    self.snapshot(others)
                    last_snap = time.time()
            except Exception as e:  # the next ping is still tried
                loop_error("ping loop", e)
            for _ in range(int(a.ping_period)):
                if not t.is_alive() or time.time() >= end:
                    break
                time.sleep(1)
        stop.set()
        t.join(timeout=a.chunk + 90)
        self.snapshot()
        self.long_verdict(before, boots0, t0, p0)

    def soak(self, hours, longrun_min, topologies, profiles, reserve=20):
        """Endurance test. Each round goes through the topologies (the single link and the
        chain) and the profiles: bring-up, ping of all pairs, the rate sweep and a long run
        with pings and statistics, all with the pass/fail limits. The rounds repeat until the
        time is used. The results of the finished steps are written after each step.
        """
        r = self.res
        deadline = time.time() + hours * 3600
        names = {0: "single", 1: "chain1", 2: "chain2", 3: "chain3"}
        r.event(f"== soak test {hours} h, long run {longrun_min} min per step, topologies "
                f"{','.join(names[t] for t in topologies)}, profiles {','.join(profiles)}")
        rounds = 0
        while True:
            for relays in topologies:
                for profile in profiles:
                    left = (deadline - time.time()) / 60
                    if left < reserve + min(longrun_min, 20):
                        r.event(f"== soak test: {left:.0f} min left, too little for another step")
                        return rounds
                    stopped = [r for r in self.roles if self.devs[r].halted()]
                    silent = [r for r in self.roles if r not in stopped and
                              not self.answers_or_reopen(self.devs[r])]
                    if stopped or silent:
                        # Nothing can be tested before the board is reset
                        reason = (f"{','.join(stopped)} halted on a fatal error, reset the board"
                                  if stopped else
                                  f"{','.join(silent)} does not answer, reset the board")
                        self.verdict("device", False, [reason])
                        r.event(f"== soak test stopped: {reason}")
                        return rounds
                    # Bring-up, the pings and the sweep take up to 20 minutes
                    minutes = int(min(longrun_min, left - reserve))
                    self.set_topology(relays)
                    self.label = names[relays]
                    r.event(f"== soak round {rounds + 1}: {names[relays]}, {profile}, "
                            f"{left / 60:.1f} h left")
                    try:
                        self.bringup(profile)
                        self.ping_all()
                        self.sweep()
                        self.longrun(minutes)
                    except KeyboardInterrupt:
                        raise
                    except Exception as e:  # the next step is still tested
                        r.event(f"{names[relays]} {profile}: stopped by an error: {e}")
                    summarize(self, r, quiet=True)
            rounds += 1

    def long_verdict(self, before, boots0, t0, p0):
        """Verdict of the long run: runs, loss, pings, restarts and drops in the devices"""
        a = self.args
        runs = self.res.traffic[t0:]
        pings = self.res.pings[p0:]
        after = self.counters()
        reasons = []
        if self.loop_errors:
            reasons.append(f"{len(self.loop_errors)} steps failed, the last: {self.loop_errors[-1]}")
        failed = [x for x in runs if x["failed"]]
        if failed:
            reasons.append(f"{len(failed)} of {len(runs)} runs stopped on a send error")
        sent = sum(x["sent"] for x in runs if x["sent"] != "")
        lost = sum(x["lost"] for x in runs if x["lost"] != "")
        loss_max = self.limit("loss_max")
        min_delivery = self.limit("min_delivery")
        ping_max = self.limit("run_ping_loss_max")
        drops_max = self.limit("drops_max")
        if loss_max is not None and sent and 100.0 * lost / sent > loss_max:
            reasons.append(f"loss {100.0 * lost / sent:.2f}% of {sent} datagrams "
                           f"(limit {loss_max}%)")
        slow = [x for x in runs if not x["failed"] and min_delivery is not None and
                100.0 * x["rate_kbps"] / rate_kbps(x["offered"]) < min_delivery]
        if slow:
            reasons.append(f"{len(slow)} runs received less than {min_delivery}% of the "
                           f"offered rate")
        if not runs:
            reasons.append("no traffic run completed")
        psent = sum(x["sent"] for x in pings)
        precv = sum(x["recv"] for x in pings)
        if ping_max is not None and psent and 100.0 * (psent - precv) / psent > ping_max:
            reasons.append(f"ping loss {100.0 * (psent - precv) / psent:.1f}% "
                           f"({precv} of {psent}, limit {ping_max}%)")
        for role in self.roles:
            dev = self.devs[role]
            boots = dev.log_counts()["boots"] - boots0[role]
            if boots:
                reasons.append(f"{role} restarted {boots} times")
            for key in ("relay_drop_queue", "relay_drop_memory", "relay_drop_other",
                        "heap_alloc_fail"):
                d = after[role].get(key, 0) - before[role].get(key, 0)
                if drops_max is not None and d > drops_max:
                    reasons.append(f"{role} {key} grew by {d} (limit {drops_max})")
        self.verdict("long run", not reasons,
                     reasons or [f"{len(runs)} runs, {sent} datagrams, {lost} lost, "
                                 f"{precv} of {psent} pings, no restarts"])


def summarize(chain, res, quiet=False):
    lines = []
    sw = max([len(x["scenario"]) for x in res.traffic + res.pings + res.verdicts] + [10]) + 2
    summary = {"traffic": {}, "pings": {}, "devices": {}, "verdicts": res.verdicts}
    overall = bool(res.verdicts) and all(v["status"] == "PASS" for v in res.verdicts)
    lines.append("Verdicts")
    for v in res.verdicts:
        lines.append(f"{v['status']:<8}{v['test']:<18}{v['scenario']:<{sw}}" +
                     "; ".join(v["reasons"]))
    lines.append(f"OVERALL: {'PASS' if overall else 'FAIL'}" +
                 ("" if res.verdicts else " (no test finished)"))
    summary["overall"] = "PASS" if overall else "FAIL"
    counts = {}
    for v in res.verdicts:
        c = counts.setdefault((v["scenario"], v["test"]), [0, 0])
        c[0 if v["status"] == "PASS" else 1] += 1
    if any(sum(c) > 1 for c in counts.values()):
        # The soak test repeats every test, so the verdicts are counted for each scenario
        lines.append("")
        lines.append("Verdict counts of the repeated tests")
        lines.append(f"{'scenario':<{sw}}{'test':<18}{'pass':>6}{'fail':>6}")
        for (sc, test), (ok, bad) in counts.items():
            lines.append(f"{sc:<{sw}}{test:<18}{ok:>6}{bad:>6}")
        summary["verdict_counts"] = {f"{sc}/{test}": {"pass": ok, "fail": bad}
                                     for (sc, test), (ok, bad) in counts.items()}
    lines.append("")
    by = {}
    for rec in res.traffic:
        by.setdefault((rec["scenario"], rec["dir"], rec["offered"]), []).append(rec)
    lines.append("Traffic (zperf UDP)")
    lines.append(f"{'profile':<{sw}}{'dir':<10}{'offered':<9}{'runs':>5}{'avg kbit/s':>12}"
                 f"{'min':>8}{'max':>8}{'sent':>9}{'lost':>7}{'loss %':>8}{'reordered':>10}{'failed':>8}")
    for (sc, d, off), recs in by.items():
        rates = [x["rate_kbps"] for x in recs]
        sent = sum(x["sent"] for x in recs if x["sent"] != "")
        lost = sum(x["lost"] for x in recs if x["lost"] != "")
        reordered = sum(x["out_of_order"] for x in recs if x["out_of_order"] != "")
        pct = 100.0 * lost / sent if sent else 0.0
        fails = sum(1 for x in recs if x["status"] == "FAIL")
        lines.append(f"{sc:<{sw}}{d:<10}{off:<9}{len(recs):>5}{sum(rates) / len(rates):>12.1f}"
                     f"{min(rates):>8.1f}{max(rates):>8.1f}{sent:>9}{lost:>7}{pct:>8.2f}"
                     f"{reordered:>10}{fails:>8}")
        summary["traffic"][f"{sc}/{d}/{off}"] = {
            "runs": len(recs), "avg_kbps": round(sum(rates) / len(rates), 1),
            "min_kbps": min(rates), "max_kbps": max(rates), "sent": sent, "lost": lost,
            "loss_percent": round(pct, 3), "reordered": reordered,
            "failed_runs": fails}
    lines.append("")
    lines.append("Highest passing rate of a run (kbit/s received), the first failing offered rate")
    lines.append(f"{'profile/variant':<{sw}}{'uplink':>20}{'downlink':>20}")
    best = {}
    for rec in res.traffic:
        key = (rec["scenario"], rec["dir"])
        b = best.setdefault(key, {"pass": None, "fail": None})
        if rec["status"] == "PASS":
            b["pass"] = rec["rate_kbps"]
        elif b["fail"] is None:
            b["fail"] = rec["offered"]
    for sc in dict.fromkeys(k[0] for k in best):
        cells = []
        for d in ("uplink", "downlink"):
            b = best.get((sc, d))
            if b is None:
                cells.append("-")
            else:
                cells.append(f"{b['pass'] if b['pass'] is not None else 'none'}"
                             + (f" (fail {b['fail']})" if b["fail"] else ""))
        lines.append(f"{sc:<{sw}}{cells[0]:>20}{cells[1]:>20}")
    lines.append("")
    lines.append("Pings")
    lines.append(f"{'profile':<{sw}}{'pair':<16}{'sent':>6}{'recv':>6}{'loss %':>8}"
                 f"{'avg ms':>9}{'max ms':>9}")
    pb = {}
    for rec in res.pings:
        pb.setdefault((rec["scenario"], f"{rec['src']}->{rec['dst']}"), []).append(rec)
    for (sc, pair), recs in pb.items():
        sent = sum(x["sent"] for x in recs)
        recv = sum(x["recv"] for x in recs)
        avgs = [x["avg_ms"] for x in recs if x["avg_ms"] != ""]
        maxs = [x["max_ms"] for x in recs if x["max_ms"] != ""]
        avg = round(sum(avgs) / len(avgs), 1) if avgs else ""
        lines.append(f"{sc:<{sw}}{pair:<16}{sent:>6}{recv:>6}{100 * (sent - recv) / sent:>8.1f}"
                     f"{avg!s:>9}{(max(maxs) if maxs else '')!s:>9}")
        summary["pings"][f"{sc}/{pair}"] = {"sent": sent, "recv": recv, "avg_ms": avg}
    lines.append("")
    lines.append("Devices (whole run)")
    for role, dev in chain.devs.items():
        c = dev.log_counts()
        summary["devices"][role] = c
        lines.append(f"{role:<8}{dev.port:<7} errors {c['errors']}, warnings {c['warnings']}, "
                     f"boots {c['boots']}")
    lines.append("")
    lines.append("Last snapshot of each device")
    last = {}
    try:
        with open(os.path.join(res.dir, "snapshots.jsonl"), encoding="utf-8") as f:
            for line in f:
                rec = json.loads(line)
                last[rec["device"]] = rec
    except OSError:
        pass
    for role, rec in last.items():
        lines.append(f"{role}: " + ", ".join(f"{k}={v}" for k, v in rec.items()
                                            if k not in ("device", "scenario", "time")))
        summary["devices"].setdefault(role, {})["last_snapshot"] = rec
    text = "\n".join(lines)
    with open(os.path.join(res.dir, "summary.txt"), "w", encoding="utf-8") as f:
        f.write(text + "\n")
    with open(os.path.join(res.dir, "summary.json"), "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=1)
    res.write_csv()
    if not quiet:
        print("\n" + text)
    return overall


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--ft", default="COM8", help="serial port of the FT (Ethernet sink)")
    p.add_argument("--relay1", default="COM42", help="serial port of the relay behind the FT")
    p.add_argument("--relay2", default="COM47", help="serial port of the relay behind relay 1")
    p.add_argument("--relay3", default=None, help="serial port of the relay behind relay 2")
    p.add_argument("--leaf", default="COM5", help="serial port of the leaf PT")
    p.add_argument("--leaf2", default=None,
                   help="serial port of a second leaf PT of the same parent as the leaf. The "
                        "long run then sends from both at the same time (--rate is the rate of "
                        "each), so that they contend for the random access resource")
    p.add_argument("--leaf3", default=None,
                   help="serial port of a third leaf PT of the same parent as the first leaf. "
                        "The uplink runs send from all the leaves at the same time, and the "
                        "downlink runs go to the leaves one after the other")
    p.add_argument("--perf-leaves", default="all",
                   help="leaves that the traffic runs of the sweep use: all (default) or a "
                        "comma separated list, for example leaf for the first leaf only. The "
                        "pings use all the devices")
    p.add_argument("--sec", choices=["none", "mode_1"], default=None,
                   help="sets the security mode of all devices at the bring-up. Without it the "
                        "devices keep the stored setting (mode_1 by default)")
    p.add_argument("--ping-count", type=int, default=3,
                   help="pings of each pair of devices in the ping test (default 3)")
    p.add_argument("--band", type=int, default=1, help="DECT band of all devices (default 1)")
    p.add_argument("--relays", type=int, choices=[0, 1, 2, 3], default=2,
                   help="number of relays between the FT and the leaf, 0 is the single link "
                        "of the FT and the leaf (default 2)")
    p.add_argument("--out", default="dect_chain_results", help="directory of the result runs")
    p.add_argument("--profile", choices=sorted(PROFILE_DEFAULTS),
                   help="performance profile of the devices (default throughput)")
    p.add_argument("--profiles", default=None,
                   help="comma separated list for the suite, for example throughput,balanced,power")
    p.add_argument("--harq", choices=["on", "off"], default=None,
                   help="sets HARQ for the user data of all devices at the bring-up of the "
                        "throughput profile. Off is the scheduled access burst mode. Without "
                        "it the devices keep the stored setting")
    p.add_argument("--sa-burst", choices=["on", "off"], default=None,
                   help="old name: --sa-burst on is --harq off")
    p.add_argument("--ft-opts", default="", help="extra dect sett options of the FT")
    p.add_argument("--relay-opts", default="", help="extra dect sett options of both relays")
    p.add_argument("--leaf-opts", default="", help="extra dect sett options of the leaf")
    p.add_argument("--join-timeout", type=int, default=None,
                   help="seconds to join a parent (default by the profile)")
    p.add_argument("--ping-interval", type=int, default=None,
                   help="ms between the pings, above the round trip time (default by the profile)")
    p.add_argument("--rates", default=None,
                   help="zperf rates of the sweep in both directions (default by the profile)")
    p.add_argument("--dl-rates", default=None,
                   help="zperf rates of the downlink sweep (default --rates or the profile)")
    p.add_argument("--settle", type=int, default=15,
                   help="seconds to wait after a traffic run of a sweep, four times that "
                        "after a failed run")
    p.add_argument("--no-limits", action="store_true",
                   help="turn off all pass/fail limits (see LIMITS in the script)")
    p.add_argument("--loss-max", type=float, default=LIMITS["loss_max"],
                   help="largest datagram loss percentage of a passing traffic run")
    p.add_argument("--min-delivery", type=float, default=LIMITS["min_delivery"],
                   help="smallest received rate as a percentage of the offered rate")
    p.add_argument("--ping-loss-max", type=float, default=LIMITS["ping_loss_max"],
                   help="largest ping loss percentage of a pair in the idle ping test")
    p.add_argument("--run-ping-loss-max", type=float, default=LIMITS["run_ping_loss_max"],
                   help="largest ping loss percentage during the long run")
    p.add_argument("--drops-max", type=int, default=LIMITS["drops_max"],
                   help="largest growth of a relay drop or heap allocation failure counter "
                        "in the long run")
    p.add_argument("--duration", type=int, default=10, help="seconds of a sweep run")
    p.add_argument("--no-downlink", action="store_true", help="skip the downlink sweep")
    p.add_argument("--rate", default=None,
                   help="uplink rate of the long run (of each leaf with --leaf2), default the "
                        "highest uplink rate of the sweep of the profile")
    p.add_argument("--dl-rate", default=None,
                   help="downlink rate of the long run (of each leaf with --leaf2): after each "
                        "uplink chunk the FT sends a chunk of this rate to the leaves, default "
                        "none (uplink only)")
    p.add_argument("--len", type=int, default=ZPERF_LEN,
                   help="UDP payload bytes of the zperf datagrams (default %(default)s fits the "
                        "IPv6 minimum MTU 1280, at most MTU - 48)")
    p.add_argument("--chunk", type=int, default=120, help="seconds of one load run")
    p.add_argument("--ping-period", type=int, default=20,
                   help="seconds between two ping series of the long run")
    p.add_argument("--stats-interval", type=int, default=300,
                   help="seconds between statistics snapshots in the long run")
    p.add_argument("--minutes", type=int, default=60, help="length of the long run in minutes")
    p.add_argument("--suite-longrun", type=int, default=0,
                   help="minutes of a long run for each profile in the suite")
    p.add_argument("--variant", action="append", default=[],
                   help="compare: NAME=SETTINGS for the FT and the relays, or "
                        "NAME=FT_SETTINGS|RELAY_SETTINGS. Can be repeated. Default: response "
                        "windows 2, 4, 6, 8 and 15")
    p.add_argument("--park", default=None,
                   help="comma separated serial ports of other devices that are not part of the "
                        "test (for example a spare leaf), disconnected at each bring-up")
    p.add_argument("--soak-hours", type=float, default=18.0,
                   help="soak: hours of the whole test (default 18)")
    p.add_argument("--soak-longrun", type=int, default=30,
                   help="soak: minutes of the long run of each step (default 30)")
    p.add_argument("--soak-reserve", type=int, default=20,
                   help="soak: minutes reserved in each step for the bring-up, the pings and "
                        "the sweep (default 20, less with --rates and --no-downlink)")
    p.add_argument("--soak-topologies", default="0,2",
                   help="soak: number of relays of each topology, 0 is the single link "
                        "(default 0,2)")
    p.add_argument("command", choices=["bringup", "ping", "sweep", "longrun", "suite", "compare",
                                       "soak"])
    args = p.parse_args()
    if args.sa_burst and not args.harq:
        args.harq = "off" if args.sa_burst == "on" else "on"

    outdir = os.path.join(args.out, datetime.datetime.now().strftime("%Y%m%d_%H%M%S"))
    os.makedirs(outdir, exist_ok=True)
    res = Results(outdir)
    chain = Chain(args, res, all_ports=args.command == "soak")
    profiles = (args.profiles or args.profile or "throughput").split(",")
    for profile in profiles:
        if profile not in PROFILE_DEFAULTS:
            sys.exit(f"unknown profile {profile}")
    overall = False
    try:
        if args.command == "suite":
            for profile in profiles:
                try:
                    chain.bringup(profile)
                    chain.ping_all(args.ping_count)
                    chain.sweep()
                    if args.suite_longrun:
                        chain.longrun(args.suite_longrun)
                except KeyboardInterrupt:
                    raise
                except Exception as e:  # the next profile is still tested
                    res.event(f"profile {profile}: stopped by an error: {e}")
        elif args.command == "soak":
            topologies = [int(x) for x in args.soak_topologies.split(",")]
            if any(t not in (0, 1, 2, 3) for t in topologies):
                sys.exit("--soak-topologies takes 0, 1, 2 and 3")
            profiles = (args.profiles or "throughput,balanced,power").split(",")
            for profile in profiles:
                if profile not in PROFILE_DEFAULTS:
                    sys.exit(f"unknown profile {profile}")
            chain.soak(args.soak_hours, args.soak_longrun, topologies, profiles,
                       args.soak_reserve)
        elif args.command == "compare":
            variants = args.variant or [f"w{w}=--cluster_rach_resp_win {w}"
                                        for w in (2, 4, 6, 8, 15)]
            for spec in variants:
                label, _, opts = spec.partition("=")
                ft_o, _, relay_o = opts.partition("|")
                chain.set_variant(label, ft_o.strip(), (relay_o or ft_o).strip())
                try:
                    chain.bringup(profiles[0])
                    chain.sweep()
                except KeyboardInterrupt:
                    raise
                except Exception as e:  # the next variant is still tested
                    res.event(f"variant {label}: stopped by an error: {e}")
        else:
            chain.bringup(profiles[0])
            if args.command == "ping":
                chain.ping_all(args.ping_count)
            elif args.command == "sweep":
                chain.sweep()
            elif args.command == "longrun":
                chain.longrun(args.minutes)
    except KeyboardInterrupt:
        res.event("stopped by the user")
        res.add_verdict("run", chain.scenario, "FAIL", ["stopped by the user before the end"])
    except Exception as e:  # keep the results of a failed run
        res.event(f"FAILED: {e}")
        res.add_verdict("run", chain.scenario, "FAIL", [str(e)])
    finally:
        overall = summarize(chain, res)
        chain.close()
        print(f"\nResults in {outdir}")
    sys.exit(0 if overall else 1)


if __name__ == "__main__":
    main()
