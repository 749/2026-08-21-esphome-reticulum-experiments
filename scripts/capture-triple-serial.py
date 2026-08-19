#!/usr/bin/env python3
"""Reset and capture three serial consoles concurrently without overwriting logs."""

import argparse
import pathlib
import select
import time

import serial


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", action="append", required=True)
    parser.add_argument("--output", action="append", required=True, type=pathlib.Path)
    parser.add_argument("--seconds", type=float, default=75)
    parser.add_argument("--baud", type=int, default=115200)
    args = parser.parse_args()
    if not args.port or len(args.port) != len(args.output):
        raise SystemExit("provide one output for every port")
    if any(path.exists() for path in args.output):
        raise SystemExit("refusing to overwrite an existing log")
    ports = [serial.Serial(port=device, baudrate=args.baud, timeout=0) for device in args.port]
    try:
        for port in ports:
            port.dtr = False
            port.rts = True
        time.sleep(0.1)
        for port in ports:
            port.rts = False
            port.reset_input_buffer()
        outputs = [path.open("xb") for path in args.output]
        try:
            deadline = time.monotonic() + args.seconds
            while time.monotonic() < deadline:
                readable, _, _ = select.select(ports, [], [], 0.1)
                for port in readable:
                    index = ports.index(port)
                    try:
                        data = port.read(port.in_waiting or 1)
                    except serial.SerialException:
                        # FT232 adapters can transiently report readable while
                        # their USB endpoint is being reset. Preserve the other
                        # consoles rather than aborting the entire experiment.
                        continue
                    if not data:
                        continue
                    outputs[index].write(data)
                    outputs[index].flush()
        finally:
            for output in outputs:
                output.close()
    finally:
        for port in ports:
            port.close()


if __name__ == "__main__":
    main()
