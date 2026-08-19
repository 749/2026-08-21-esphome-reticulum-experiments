#!/usr/bin/env python3
"""Inject malformed modem frames and prove bounded resynchronisation on hardware."""
from __future__ import annotations

import argparse
import pathlib
import time

import serial

from esphome_reticulum_gateway.protocol import (
    Frame, MessageType, StreamDecoder, cobs_encode, crc16_x25, encode,
)

PUBLIC = bytes.fromhex(
    "bf9a83a93e8b7d557155485876799c3021ef9675c769fa89f2c79ef1ec213531"
    "e1fc434bfb894883377d08a7c0e14d6482805d3ded8cc250e9375c3fc4a5bc02"
)


def raw_frame(version: int, kind: int, sequence: int, payload: bytes, declared: int | None = None):
    length = len(payload) if declared is None else declared
    raw = bytes((version, kind)) + length.to_bytes(2, "little") + sequence.to_bytes(2, "little") + payload
    return cobs_encode(raw + crc16_x25(raw).to_bytes(2, "little")) + b"\0"


def receive(port, decoder, timeout=.8):
    deadline = time.monotonic() + timeout; frames = []
    while time.monotonic() < deadline:
        frames.extend(decoder.feed(port.read(512)))
        if frames: break
    return frames


def request(port, decoder, frame, expected, timeout=2):
    port.write(encode(frame)); port.flush(); deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for response in receive(port, decoder, .2):
            if response.sequence == frame.sequence and response.type == expected:
                return response
    raise TimeoutError(f"no {expected.name} for sequence {frame.sequence}")


def status_values(frame):
    return [int.from_bytes(frame.payload[i:i+4], "little") for i in range(0, len(frame.payload), 4)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    args = parser.parse_args(); args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open("x", buffering=1) as log:
        def emit(line): print(line, flush=True); print(line, file=log, flush=True)
        with serial.Serial(args.modem, 921600, timeout=.05) as port:
            port.dtr = False; port.rts = False; time.sleep(.4)
            decoder = StreamDecoder(); receive(port, decoder, .5)
            request(port, decoder, Frame(MessageType.HELLO, 1), MessageType.HELLO)
            request(port, decoder, Frame(MessageType.CONFIGURE, 2, b"\x01" + PUBLIC), MessageType.TX_RESULT)
            before = status_values(request(port, decoder, Frame(MessageType.STATUS, 3), MessageType.STATUS))
            corruptions = [
                ("bad_crc", bytearray(encode(Frame(MessageType.HELLO, 10)))[:-3] + b"xx\0"),
                ("truncated_cobs", b"\x05\x01\x02\0"),
                ("oversized_packet", raw_frame(1, int(MessageType.PACKET_TX), 12, b"", declared=501)),
                ("garbage_before_delimiter", b"garbage\0"),
                ("unsupported_version", raw_frame(2, int(MessageType.HELLO), 14, b"")),
                ("unknown_message", raw_frame(1, 0xfe, 15, b"")),
            ]
            for name, wire in corruptions:
                port.write(wire); port.flush(); receive(port, decoder, .15)
                emit(f"EVENT,malformed_serial,name={name},bytes={len(wire)}")
            # Correlation keys are not replay state: duplicate requests remain
            # individually bounded and must not desynchronise the stream.
            for _ in range(2):
                request(port, decoder, Frame(MessageType.HELLO, 16), MessageType.HELLO)
            hello = request(port, decoder, Frame(MessageType.HELLO, 17), MessageType.HELLO)
            after = status_values(request(port, decoder, Frame(MessageType.STATUS, 18), MessageType.STATUS))
            ok = len(hello.payload) == 15 and before[4] == after[4] and before[5] == after[5]
            emit(f"METRIC,malformed_resync,{int(ok)},cases={len(corruptions)+1},tx_frames_before={before[4]},tx_frames_after={after[4]},tx_packets_before={before[5]},tx_packets_after={after[5]},decoder_errors={decoder.errors}")
            return 0 if ok else 2


if __name__ == "__main__":
    raise SystemExit(main())
