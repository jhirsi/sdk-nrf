#!/bin/bash
#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#
# List Windows serial ports from WSL. --show-status briefly opens each port to
# check availability; this may toggle control lines and reset a connected board.
# Requires pyserial in the Windows Python installation.

if [ "$#" -eq 0 ]; then
	command='python -'
elif [ "$#" -eq 1 ] && [ "$1" = "--show-status" ]; then
	command='python - --show-status'
else
	echo "Usage: $0 [--show-status]" >&2
	exit 1
fi

powershell.exe -NoProfile -Command "$command" <<'PY'
import sys

import serial
from serial.tools import list_ports

show_status = "--show-status" in sys.argv
ports = sorted(list_ports.comports())
boards = {}

for port in ports:
    board_id = port.serial_number or f"Unknown ({port.device})"
    usb_id = (f"{port.vid:04X}:{port.pid:04X}"
              if port.vid is not None and port.pid is not None else "Unknown")
    status = "not checked"
    if show_status:
        try:
            with serial.Serial(port.device, timeout=0):
                pass
        except (serial.SerialException, OSError) as exc:
            status = f"unavailable ({exc})"
        else:
            status = "available"
    boards.setdefault((board_id, usb_id), []).append((port.device, status))

print(f"{len(ports)} ports found")
if boards:
    rows = [("Board serial ID", "USB VID:PID", "COM ports", "Status")]
    for (board_id, usb_id), entries in boards.items():
        ports_text = ", ".join(port for port, _ in entries)
        status_text = ", ".join(f"{port}: {status}" for port, status in entries)
        rows.append((board_id, usb_id, ports_text, status_text))

    widths = [max(len(row[i]) for row in rows) for i in range(4)]
    for index, row in enumerate(rows):
        print(" | ".join(value.ljust(widths[i]) for i, value in enumerate(row)).rstrip())
        if index == 0:
            print("-+-".join("-" * width for width in widths))
PY
