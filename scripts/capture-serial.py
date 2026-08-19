#!/usr/bin/env python3
"""Capture a hardware run without overwriting an existing log."""

import argparse
import pathlib
import time

import serial


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("port")
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--seconds", type=float, default=60.0)
    parser.add_argument("--reset", action="store_true")
    args = parser.parse_args()
    if args.output.exists():
        raise SystemExit(f"refusing to overwrite {args.output}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with serial.Serial(args.port, 115200, timeout=0.1) as uart, args.output.open("xb") as log:
        if args.reset:
            uart.dtr = False
            uart.rts = True
            time.sleep(0.1)
            uart.rts = False
        deadline = time.monotonic() + args.seconds
        while time.monotonic() < deadline:
            data = uart.read(4096)
            if data:
                log.write(data)
                log.flush()
                print(data.decode(errors="replace"), end="", flush=True)
                if b"METRIC,endurance_transactions," in data:
                    return 0
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
