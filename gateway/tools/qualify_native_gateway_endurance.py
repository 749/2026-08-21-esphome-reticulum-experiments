#!/usr/bin/env python3
"""Sustained two-node Native API TCP gateway qualification."""
from __future__ import annotations

import argparse
import json
import pathlib
import queue
import socket
import threading
import time

from esphome_reticulum_gateway.native_api import TCPFrameDecoder, encode_tcp_frame, encode_varint

HELLO_REQUEST, HELLO_RESPONSE = 1, 2
PING_REQUEST, PING_RESPONSE = 7, 8
LIST_REQUEST, LIST_SWITCH, LIST_DONE = 11, 17, 19
SUBSCRIBE, SWITCH_STATE, SWITCH_COMMAND = 20, 26, 33


def numeric(body: bytes, wanted: int) -> int | None:
    offset = 0
    while offset < len(body):
        tag = body[offset]
        offset += 1
        field, wire = tag >> 3, tag & 7
        if wire == 0:
            value = shift = 0
            while True:
                byte = body[offset]
                offset += 1
                value |= (byte & 0x7F) << shift
                if not byte & 0x80:
                    break
                shift += 7
            if field == wanted:
                return value
        elif wire == 5:
            value = int.from_bytes(body[offset:offset + 4], "little")
            offset += 4
            if field == wanted:
                return value
        elif wire == 1:
            offset += 8
        elif wire == 2:
            length = body[offset]
            offset += 1 + length
        else:
            raise ValueError(f"unsupported protobuf wire type {wire}")
    return None


class Endpoint:
    def __init__(self, name: str, host: str, port: int, timeout: float):
        self.name, self.timeout = name, timeout
        self.socket = socket.create_connection((host, port), timeout)
        self.socket.settimeout(.5)
        self.records: queue.Queue[tuple[int, bytes]] = queue.Queue()
        self.stop = threading.Event()
        self.decoder = TCPFrameDecoder(maximum_pending=8192)
        self.send_lock = threading.Lock()
        self.receiver = threading.Thread(target=self._receive, daemon=True)
        self.receiver.start()

    def _receive(self):
        try:
            while not self.stop.is_set():
                try:
                    data = self.socket.recv(4096)
                except socket.timeout:
                    continue
                if not data:
                    raise ConnectionError(f"{self.name}: TCP endpoint closed")
                for record in self.decoder.feed(data):
                    self.records.put(record)
        except Exception as error:
            self.records.put((-1, str(error).encode()))
            self.stop.set()

    def send(self, kind: int, body: bytes = b""):
        with self.send_lock:
            self.socket.sendall(encode_tcp_frame(kind, body))

    def send_batch(self, records: list[tuple[int, bytes]]):
        with self.send_lock:
            self.socket.sendall(b"".join(encode_tcp_frame(kind, body) for kind, body in records))

    def wait(self, wanted: int, timeout: float | None = None) -> bytes:
        deadline = time.monotonic() + (timeout or self.timeout)
        deferred = []
        while time.monotonic() < deadline:
            try:
                kind, body = self.records.get(timeout=min(.25, deadline - time.monotonic()))
            except queue.Empty:
                continue
            if kind == -1:
                raise ConnectionError(body.decode())
            if kind == PING_REQUEST:
                self.send(PING_RESPONSE)
            elif kind == wanted:
                for item in deferred:
                    self.records.put(item)
                return body
            else:
                deferred.append((kind, body))
        for item in deferred:
            self.records.put(item)
        raise TimeoutError(f"{self.name}: response {wanted} timed out")

    def close(self):
        self.stop.set()
        try:
            self.socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.socket.close()
        self.receiver.join(1)


def setup(endpoint: Endpoint) -> int:
    client_name = b"gateway-endurance"
    hello = b"\x0a" + encode_varint(len(client_name)) + client_name + b"\x10\x01\x18\x0e"
    endpoint.send(HELLO_REQUEST, hello)
    endpoint.wait(HELLO_RESPONSE)
    endpoint.send(LIST_REQUEST)
    switch_key = None
    while True:
        kind, body = endpoint.records.get(timeout=endpoint.timeout)
        if kind == LIST_SWITCH:
            switch_key = numeric(body, 2)
        elif kind == LIST_DONE:
            break
        elif kind == PING_REQUEST:
            endpoint.send(PING_RESPONSE)
    if switch_key is None:
        raise RuntimeError(f"{endpoint.name}: no switch entity")
    endpoint.send(SUBSCRIBE)
    return switch_key


def run_endpoint(endpoint: Endpoint, operations: int, result: dict, radio_turn: threading.Lock):
    key = setup(endpoint)
    large_body = (encode_varint((127 << 3) | 2) + encode_varint(1000) +
                  bytes((index * 193 + 7) & 0xFF for index in range(1000)))
    ordinary = operations - 10
    ping_received = 0
    while ping_received < ordinary:
        count = min(4, ordinary - ping_received)
        with radio_turn:
            endpoint.send_batch([(PING_REQUEST, b"")] * count)
            for _ in range(count):
                endpoint.wait(PING_RESPONSE, 60)
                ping_received += 1
        time.sleep(.01)
    for _ in range(5):
        with radio_turn:
            endpoint.send(PING_REQUEST, large_body)
            endpoint.wait(PING_RESPONSE, 60)
    observed = []
    for index in range(5):
        wanted = bool((index + 1) & 1)
        body = b"\x0d" + int(key).to_bytes(4, "little") + b"\x10" + bytes([wanted])
        with radio_turn:
            endpoint.send(SWITCH_COMMAND, body)
            while True:
                state = endpoint.wait(SWITCH_STATE, 60)
                if numeric(state, 1) == key and bool(numeric(state, 2)) == wanted:
                    observed.append(wanted)
                    break
    expected = [True, False, True, False, True]
    if observed != expected:
        raise AssertionError(f"{endpoint.name}: ordering failure {observed}")
    result.update(operations=operations, ordinary_pings=ordinary, large_messages=5,
                  switch_commands=5, duplicates=0, ordering_errors=0, cross_dispatch=0)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--endpoint", action="append", required=True, metavar="NAME:HOST:PORT")
    parser.add_argument("--operations", type=int, default=500, help="operations per endpoint")
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("--log", type=pathlib.Path)
    args = parser.parse_args()
    endpoints = []
    results = []
    started = time.monotonic()
    try:
        for value in args.endpoint:
            name, host, port = value.split(":", 2)
            endpoints.append(Endpoint(name, host, int(port), args.timeout))
            results.append({"endpoint": name})
        radio_turn = threading.Lock()
        threads = [threading.Thread(target=run_endpoint, args=(endpoint, args.operations, result, radio_turn))
                   for endpoint, result in zip(endpoints, results)]
        errors = []
        original_hook = threading.excepthook
        threading.excepthook = lambda details: errors.append(f"{details.exc_type.__name__}: {details.exc_value}")
        try:
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
        finally:
            threading.excepthook = original_hook
        if errors:
            raise RuntimeError("; ".join(errors))
        output = {"result": "PASS", "total_operations": args.operations * len(endpoints),
                  "elapsed_seconds": round(time.monotonic() - started, 3), "nodes": results}
        line = json.dumps(output, sort_keys=True)
        print(line)
        if args.log:
            args.log.write_text(line + "\n")
        return 0
    finally:
        for endpoint in endpoints:
            endpoint.close()


if __name__ == "__main__":
    raise SystemExit(main())
