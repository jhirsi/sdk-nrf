#!/usr/bin/env python3
#
# Copyright (c) 2026 Nordic Semiconductor ASA
#
# SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
#

"""Convert the DECT MAC capture UART stream to a pcap file for Wireshark.

The device side is the CONFIG_DECT_PHY_MAC_SAMPLE_CAPTURE option of the DECT PHY MAC sample
library, enabled by the nrf91-dect-mac-capture-uart snippet. See README.rst in this directory.
"""

import argparse
import struct
import sys
import time
import zlib

MAGIC = b'\xd3\xec'
UART_HEADER_SIZE = 6
UART_TRAILER_SIZE = 4
REC_FIXED_SIZE = 24
REC_VERSION = 1

KIND_PCC_PDC = 0
KIND_PCC_ONLY = 1
KIND_NONE = 2

# Link types of https://www.tcpdump.org/linktypes.html
LINKTYPE_DECT_NR = 301
LINKTYPE_DECT_NR_TAP = 304

# DECT NR+ TAP entry types
TAP_DATA_TYPE = 1
TAP_HEADER_STATUS = 2
TAP_PCC_RSSI2 = 3
TAP_PCC_SNR = 4
TAP_PDC_RSSI2 = 5
TAP_PDC_SNR = 6
TAP_TRANSACTION_ID = 7
TAP_CHANNEL = 8
TAP_TRACE_LINE = 9
TAP_MODEM_TIME_HI = 10
TAP_MODEM_TIME_LO = 11
TAP_IS_TX = 12

PHF_TYPE1_SIZE = 5
PHF_TYPE2_SIZE = 10


class Record:
    """One captured frame as reported by the device."""

    def __init__(self, rec):
        (version, flags, self.phy_type, self.header_status, self.transaction_id, self.channel,
         self.pcc_rssi2, self.pcc_snr, self.pdc_rssi2, self.pdc_snr,
         self.modem_time) = struct.unpack_from('<BBBBHHhhhhQ', rec)
        if version != REC_VERSION:
            raise ValueError(f'unsupported record version {version}')
        self.tx = bool(flags & 1)
        self.kind = (flags >> 1) & 3
        data = rec[REC_FIXED_SIZE:]
        phf_len = 0
        if self.kind != KIND_NONE:
            phf_len = PHF_TYPE1_SIZE if self.phy_type == 0 else PHF_TYPE2_SIZE
        self.phy_header = data[:phf_len]
        self.mac_pdu = data[phf_len:]


class StreamParser:
    """Find and check records in the UART byte stream."""

    def __init__(self):
        self.buf = bytearray()
        self.crc_errors = 0
        self.skipped_bytes = 0

    def feed(self, data):
        self.buf += data
        out = []
        while True:
            start = self.buf.find(MAGIC)
            if start < 0:
                # Keep a possible first magic byte at the end
                keep = 1 if self.buf.endswith(MAGIC[:1]) else 0
                self.skipped_bytes += len(self.buf) - keep
                del self.buf[:len(self.buf) - keep]
                break
            if start > 0:
                self.skipped_bytes += start
                del self.buf[:start]
            if len(self.buf) < UART_HEADER_SIZE:
                break
            rec_len, dropped = struct.unpack_from('<HH', self.buf, 2)
            total = UART_HEADER_SIZE + rec_len + UART_TRAILER_SIZE
            if rec_len < REC_FIXED_SIZE:
                self.crc_errors += 1
                del self.buf[:1]
                continue
            if len(self.buf) < total:
                break
            crc, = struct.unpack_from('<I', self.buf, UART_HEADER_SIZE + rec_len)
            if zlib.crc32(bytes(self.buf[2:UART_HEADER_SIZE + rec_len])) != crc:
                self.crc_errors += 1
                del self.buf[:1]
                continue
            out.append((dropped, bytes(self.buf[UART_HEADER_SIZE:UART_HEADER_SIZE + rec_len])))
            del self.buf[:total]
        return out


def tap_entry(layout, etype, value, length=2):
    if layout == 'tap':
        return struct.pack('<HHI', etype, length, value & 0xffffffff)
    return struct.pack('<HHI', etype, 0, value & 0xffffffff)


def build_tap(rec, seq, layout):
    """Build a DECT NR+ TAP packet.

    layout 'tap' follows the Wireshark dissector (epan/dissectors/packet-dect-nr-tap.c): the
    header holds the entry bytes and each entry has a length. layout 'spec' follows the
    DSR dect-nr-tap specification: the header holds the entry count and each entry has a
    reserved field instead of a length.
    """
    if rec.kind == KIND_PCC_PDC:
        data_type = 1 if rec.phy_type == 0 else 2
    elif rec.kind == KIND_PCC_ONLY:
        data_type = 3 if rec.phy_type == 0 else 4
    else:
        data_type = 5
    entries = [
        tap_entry(layout, TAP_DATA_TYPE, data_type),
        tap_entry(layout, TAP_HEADER_STATUS, rec.header_status),
    ]
    if not rec.tx:
        entries += [
            tap_entry(layout, TAP_PCC_RSSI2, rec.pcc_rssi2),
            tap_entry(layout, TAP_PCC_SNR, rec.pcc_snr),
        ]
        if rec.kind == KIND_PCC_PDC:
            entries += [
                tap_entry(layout, TAP_PDC_RSSI2, rec.pdc_rssi2),
                tap_entry(layout, TAP_PDC_SNR, rec.pdc_snr),
            ]
    entries += [
        tap_entry(layout, TAP_TRANSACTION_ID, rec.transaction_id),
        tap_entry(layout, TAP_CHANNEL, rec.channel),
        # The capture sequence number goes to the trace line entry.
        tap_entry(layout, TAP_TRACE_LINE, seq, 4),
    ]
    if layout == 'tap':
        entries += [
            tap_entry(layout, TAP_MODEM_TIME_HI, rec.modem_time >> 32, 4),
            tap_entry(layout, TAP_MODEM_TIME_LO, rec.modem_time & 0xffffffff, 4),
            tap_entry(layout, TAP_IS_TX, int(rec.tx)),
        ]
    modem_data = rec.phy_header + rec.mac_pdu
    if layout == 'tap':
        header = struct.pack('<BBHHH', 1, 0, 8 * len(entries), len(modem_data), 0)
    else:
        header = struct.pack('<BBHHH', 1, 0, len(entries), len(modem_data), 0)
    return header + b''.join(entries) + modem_data


def build_nr(rec):
    """Build a DLT_DECT_NR packet: 10-byte physical header field followed by the MAC PDU."""
    if rec.kind == KIND_NONE:
        return None
    return rec.phy_header.ljust(PHF_TYPE2_SIZE, b'\x00') + rec.mac_pdu


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('port', nargs='?', help='serial port of the capture UART, for example '
                        'COM5 or /dev/ttyACM1')
    parser.add_argument('-b', '--baud', type=int, default=1000000,
                        help='UART speed (default: %(default)s)')
    parser.add_argument('-o', '--output', default=None,
                        help='pcap file, or - for standard output to pipe to Wireshark '
                        '(default: dect_mac_<time>.pcap)')
    parser.add_argument('-i', '--input-file', default=None,
                        help='read a raw UART dump from a file instead of a serial port')
    parser.add_argument('-l', '--layout', choices=('tap', 'spec', 'nr'), default='tap',
                        help='tap: link type 304 as the Wireshark dissector reads it, '
                        'spec: link type 304 as in the DSR specification, nr: link type 301 '
                        'without metadata (default: %(default)s)')
    parser.add_argument('--no-rtscts', action='store_true',
                        help='disable UART RTS/CTS hardware flow control')
    args = parser.parse_args()

    if (args.port is None) == (args.input_file is None):
        parser.error('give either the serial port or --input-file')

    if args.input_file:
        source = open(args.input_file, 'rb')
        reader = lambda: source.read(65536)
    else:
        import serial
        source = serial.Serial(args.port, args.baud, timeout=0.1,
                               rtscts=not args.no_rtscts)
        if hasattr(source, 'set_buffer_size'):
            source.set_buffer_size(rx_size=65536, tx_size=65536)
        reader = lambda: source.read(max(1, source.in_waiting))

    output = args.output or time.strftime('dect_mac_%Y%m%d_%H%M%S.pcap')
    if output == '-':
        out = sys.stdout.buffer
    else:
        out = open(output, 'wb')

    linktype = LINKTYPE_DECT_NR if args.layout == 'nr' else LINKTYPE_DECT_NR_TAP
    out.write(struct.pack('<IHHiIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, linktype))
    out.flush()

    stream = StreamParser()
    seq = 0
    last_dropped = 0
    frames = 0
    try:
        while True:
            data = reader()
            if not data and args.input_file:
                break
            for dropped, raw in stream.feed(data):
                now = time.time()
                if dropped != last_dropped:
                    lost = (dropped - last_dropped) & 0xffff
                    print(f'device dropped {lost} frames', file=sys.stderr)
                    last_dropped = dropped
                try:
                    rec = Record(raw)
                except (ValueError, struct.error) as err:
                    print(f'bad record: {err}', file=sys.stderr)
                    continue
                pkt = build_nr(rec) if args.layout == 'nr' else build_tap(rec, seq, args.layout)
                seq += 1
                if pkt is None:
                    continue
                out.write(struct.pack('<IIII', int(now), int((now % 1) * 1e6), len(pkt),
                                      len(pkt)))
                out.write(pkt)
                out.flush()
                frames += 1
    except KeyboardInterrupt:
        pass
    finally:
        print(f'{frames} frames written, {stream.crc_errors} bad records, '
              f'{stream.skipped_bytes} bytes skipped', file=sys.stderr)
        if output != '-':
            out.close()


if __name__ == '__main__':
    main()
