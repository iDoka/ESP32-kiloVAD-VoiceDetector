#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Dmitry Murzinov
# SPDX-License-Identifier: MIT

"""capture_console.py -- reset a board through the serial port and save its console until a marker line.

Used by run_board.sh.  The reset is the one esptool makes after flashing: RTS asserted for 0.1 s with DTR released,
which pulls the EN pin low through the auto-reset circuit of a USB-to-UART bridge and resets the chip through its
own USB Serial/JTAG port as well.  The port is opened again if it disappears for a moment after the reset.

Needs pyserial (part of the ESP-IDF Python environment).

Usage:  python capture_console.py PORT --log FILE [--marker "KV done"] [--timeout 180] [--baud 115200] [--no-reset]
Exit status: 0 marker seen, 1 timeout, 2 the port could not be opened.
"""
import argparse
import sys
import time

import serial


def open_port(name, baud):
    port = serial.Serial()
    port.port, port.baudrate, port.timeout = name, baud, 0.2
    port.dtr = False                                   # both lines released: neither reset nor download mode
    port.rts = False
    port.open()
    return port


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("--log", required=True)
    ap.add_argument("--marker", default="KV done")
    ap.add_argument("--timeout", type=float, default=180.0, help="seconds for the whole capture")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--no-reset", action="store_true", help="only listen")
    args = ap.parse_args()

    try:
        port = open_port(args.port, args.baud)
    except (OSError, serial.SerialException) as e:
        print(f"cannot open {args.port}: {e}")
        return 2
    if not args.no_reset:
        port.reset_input_buffer()
        port.rts = True
        time.sleep(0.1)
        port.rts = False
    end = time.monotonic() + args.timeout
    marker = args.marker.encode()
    tail, total, seen = b"", 0, False
    with open(args.log, "wb") as log:
        while time.monotonic() < end and not seen:
            try:
                data = port.read(4096)
            except (OSError, serial.SerialException):
                # the chip's own USB port leaves the bus for a moment when the chip resets
                port.close()
                time.sleep(0.3)
                try:
                    port = open_port(args.port, args.baud)
                except (OSError, serial.SerialException):
                    pass
                continue
            if not data:
                continue
            log.write(data)
            total += len(data)
            tail = (tail + data)[-(len(marker) + 4096):]
            seen = marker in tail
        if seen:                                       # the rest of the marker line
            time.sleep(0.2)
            try:
                log.write(port.read(4096))
            except (OSError, serial.SerialException):
                pass
    port.close()
    print(f"{total} bytes of console output, marker {'seen' if seen else 'NOT seen'}")
    if total == 0:
        print("the console stayed silent: check the connector (see README), the port and that nothing else has it open")
    return 0 if seen else 1


if __name__ == "__main__":
    sys.exit(main())
