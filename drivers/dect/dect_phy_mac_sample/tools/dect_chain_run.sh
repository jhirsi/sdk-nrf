#!/bin/bash
#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
# Runs dect_chain_test.py on the Windows side from WSL, where the serial ports are, shows the
# output and keeps it in a file. The file ends with "finished" so a script can wait for it.
# A serial port that is open in another program (a terminal, nrfutil, an earlier run) gives
# "could not open port ... Access is denied".
#
# Usage:
#   dect_chain_run.sh NAME [dect_chain_test.py arguments]
#
# The arguments are given to dect_chain_test.py after the ports, so the command (bringup, ping,
# sweep, longrun, suite) is the last one. The ports are set with the environment variables below
# (defaults in brackets), and the output is in $OUT_DIR/run_NAME.txt ([/tmp]) and the results
# of the test in dect_chain_results/NAME next to dect_chain_test.py.
#
#   RELAYS  number of relays, 0 to 2 [1]
#   FT, RELAY1, RELAY2, LEAF, LEAF2  serial ports of the devices [COM42, COM26, COM5, COM47, none]
#   BAND    operating band [2]
#
# Examples (single relay with COM5, burst mode of scheduled access, 30 s):
#   RELAY1=COM5 dect_chain_run.sh burst --harq off --sec none --rates 100K --dl-rates 100K \
#       --duration 30 --profile throughput sweep
#   RELAYS=2 LEAF2=COM8 dect_chain_run.sh reg --sec none --perf-leaves leaf \
#       --profile throughput --duration 10 --ping-count 2 --rates 100K --dl-rates 25K,50K,100K sweep

if [ $# -lt 2 ]; then
	sed -n '/^# Usage:/,/^# Examples/p' "$0" | sed 's/^# \{0,1\}//' | head -n -1
	exit 1
fi

name=$1
shift
relays=${RELAYS:-1}
ft=${FT:-COM42}
relay1=${RELAY1:-COM26}
relay2=${RELAY2:-COM5}
leaf=${LEAF:-COM47}
band=${BAND:-2}
out_dir=${OUT_DIR:-/tmp}
tools_dir=$(wslpath -w "$(cd "$(dirname "$0")" && pwd)")

ports="--ft $ft --leaf $leaf"
if [ "$relays" -ge 1 ]; then
	ports="$ports --relay1 $relay1"
fi
if [ "$relays" -ge 2 ]; then
	ports="$ports --relay2 $relay2"
fi
if [ -n "$LEAF2" ]; then
	ports="$ports --leaf2 $LEAF2"
fi

# Each argument goes to PowerShell in single quotes, so a value with spaces stays one argument
args=""
for a in "$@"; do
	args="$args '${a//\'/\'\'}'"
done

cd "$out_dir" || exit 1
powershell.exe -NoProfile -Command \
	"cd '$tools_dir'; python -u .\\dect_chain_test.py --relays $relays $ports --band $band"\
	" --out dect_chain_results\\$name $args" 2>&1 |
	sed -u 's/\r$//' | tee "$out_dir/run_$name.txt"
echo finished >> "$out_dir/run_$name.txt"
