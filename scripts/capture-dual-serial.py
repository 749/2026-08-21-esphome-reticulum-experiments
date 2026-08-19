#!/usr/bin/env python3
"""Reset and capture two serial consoles concurrently without an interactive TTY."""

import argparse
import pathlib
import select
import time

import serial


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port-a", required=True)
    parser.add_argument("--port-b", required=True)
    parser.add_argument("--output-a", required=True, type=pathlib.Path)
    parser.add_argument("--output-b", required=True, type=pathlib.Path)
    parser.add_argument("--seconds", type=float, default=40)
    parser.add_argument("--no-reset", action="store_true", help="attach without toggling RTS/DTR")
    args = parser.parse_args()

    ports = []
    for device in (args.port_a, args.port_b):
        port = serial.Serial(port=None, baudrate=115200, timeout=0)
        if args.no_reset:
            port.dtr = False
            port.rts = False
        port.port = device
        port.open()
        ports.append(port)
    outputs = [args.output_a.open("ab"), args.output_b.open("ab")]
    try:
        if not args.no_reset:
            # DTR/RTS reset works with the CP2104 and FT232 adapters used here.
            for port in ports:
                port.dtr = False
                port.rts = True
            time.sleep(0.1)
            for port in ports:
                port.rts = False
                port.reset_input_buffer()

        deadline = time.monotonic() + args.seconds
        while time.monotonic() < deadline:
            readable, _, _ = select.select(ports, [], [], 0.1)
            for port in readable:
                index = ports.index(port)
                data = port.read(port.in_waiting or 1)
                outputs[index].write(data)
                outputs[index].flush()
    finally:
        for output in outputs:
            output.close()
        for port in ports:
            port.close()


if __name__ == "__main__":
    main()
