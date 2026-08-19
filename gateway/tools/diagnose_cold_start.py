#!/usr/bin/env python3
"""Repeat timestamped cold Native API starts against physical gateway nodes."""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import queue
import signal
import socket
import subprocess
import sys
import threading
import time

import serial

from esphome_reticulum_gateway.native_api import TCPFrameDecoder, encode_tcp_frame

HELLO_REQUEST, HELLO_RESPONSE = 1, 2
LIST_REQUEST, LIST_DONE, SUBSCRIBE = 11, 19, 20
INITIAL_TYPES = {21, 25, 26}


def varint(value: int) -> bytes:
    out = bytearray()
    while value > 0x7f:
        out.append((value & 0x7f) | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


class Recorder:
    def __init__(self, path: pathlib.Path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self.output = path.open("x", buffering=1)
        self.lock = threading.Lock()
        self.origin = time.monotonic()

    def emit(self, kind: str, **values) -> None:
        item = {"at": round(time.monotonic() - self.origin, 6), "kind": kind, **values}
        line = json.dumps(item, sort_keys=True)
        with self.lock:
            self.output.write(line + "\n")
        print(line, flush=True)

    def close(self):
        self.output.close()


class NodeSerial:
    def __init__(self, name: str, device: str, recorder: Recorder):
        self.name, self.recorder = name, recorder
        self.trial = 0
        self.port = serial.Serial(device, 115200, timeout=.1)
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def reset(self):
        self.port.dtr = False
        self.port.rts = True
        time.sleep(.1)
        self.port.rts = False
        self.recorder.emit("node_reset", node=self.name)

    def _read(self):
        pending = bytearray()
        while not self.stop.is_set():
            pending.extend(self.port.read(4096))
            while b"\n" in pending:
                raw, _, pending = pending.partition(b"\n")
                line = raw.decode("utf-8", "replace").strip()
                if "TRACE," in line or "EVENT," in line or "METRIC," in line or "[E]" in line or "[W]" in line:
                    self.recorder.emit("node_log", node=self.name, trial=self.trial, line=line)

    def close(self):
        self.stop.set()
        self.thread.join(1)
        self.port.close()


def recv_until(sock: socket.socket, decoder: TCPFrameDecoder, wanted: set[int], timeout: float,
               timeline: list[dict], phase: str) -> set[int]:
    deadline = time.monotonic() + timeout
    seen = set()
    while time.monotonic() < deadline and not wanted <= seen:
        sock.settimeout(max(.1, deadline - time.monotonic()))
        data = sock.recv(4096)
        if not data:
            raise ConnectionError(f"EOF during {phase}")
        for message_type, body in decoder.feed(data):
            timeline.append({"event": "tcp_rx", "type": message_type, "body": len(body),
                             "at": time.monotonic()})
            seen.add(message_type)
    if not wanted <= seen:
        raise TimeoutError(f"{phase} timeout; missing {sorted(wanted - seen)}")
    return seen


def run_client(name: str, host: str, port: int, stage: str, timeout: float,
               start_gate: threading.Event, delay: float, result: dict):
    start_gate.wait()
    if delay:
        time.sleep(delay)
    timeline: list[dict] = []
    started = time.monotonic()
    phase = "tcp_connect"
    sock = None
    try:
        sock = socket.create_connection((host, port), timeout)
        timeline.append({"event": "tcp_connected", "at": time.monotonic()})
        if stage == "bare":
            time.sleep(min(timeout, 3))
            result.update(success=True, phase="connected_only")
            return
        decoder = TCPFrameDecoder()
        client_name = f"cold-{name}".encode()
        hello = b"\x0a" + varint(len(client_name)) + client_name + b"\x10\x01\x18\x0e"
        phase = "hello"
        sock.sendall(encode_tcp_frame(HELLO_REQUEST, hello))
        timeline.append({"event": "hello_sent", "at": time.monotonic()})
        recv_until(sock, decoder, {HELLO_RESPONSE}, timeout, timeline, phase)
        timeline.append({"event": "hello_complete", "at": time.monotonic()})
        if stage in ("list", "full"):
            phase = "list_entities"
            sock.sendall(encode_tcp_frame(LIST_REQUEST, b""))
            timeline.append({"event": "list_sent", "at": time.monotonic()})
            recv_until(sock, decoder, {LIST_DONE}, timeout, timeline, phase)
            timeline.append({"event": "list_complete", "at": time.monotonic()})
        if stage == "full":
            phase = "initial_states"
            sock.sendall(encode_tcp_frame(SUBSCRIBE, b""))
            timeline.append({"event": "subscribe_sent", "at": time.monotonic()})
            recv_until(sock, decoder, INITIAL_TYPES, timeout, timeline, phase)
            timeline.append({"event": "initial_states_complete", "at": time.monotonic()})
        result.update(success=True, phase="complete")
    except Exception as error:
        result.update(success=False, phase=phase, error=f"{type(error).__name__}: {error}")
    finally:
        if sock is not None:
            sock.close()
        for item in timeline:
            item["ms"] = round((item.pop("at") - started) * 1000, 3)
        result.update(node=name, elapsed_ms=round((time.monotonic() - started) * 1000, 3),
                      timeline=timeline)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", type=pathlib.Path, required=True)
    parser.add_argument("--node", action="append", required=True, metavar="NAME:HOST:PORT:SERIAL")
    parser.add_argument("--trials", type=int, default=10)
    parser.add_argument("--stage", choices=("bare", "hello", "list", "full"), default="full")
    parser.add_argument("--stagger-ms", type=float, default=0)
    parser.add_argument("--reverse", action="store_true")
    parser.add_argument("--nodes-cold", action="store_true")
    parser.add_argument("--nodes-cold-first", action="store_true",
                        help="reset nodes once before the first trial")
    parser.add_argument("--modem-cold", action="store_true")
    parser.add_argument("--skip-modem-snapshots", action="store_true",
                        help="do not issue diagnostic STATUS requests during trials")
    parser.add_argument("--gateway-warm", action="store_true",
                        help="keep one gateway process running across all client trials")
    parser.add_argument("--timeout", type=float, default=15)
    parser.add_argument("--gateway-ready-timeout", type=float, default=15)
    parser.add_argument("--gateway-listeners", type=int, default=2)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    args = parser.parse_args()

    parsed = []
    for value in args.node:
        name, host, port, device = value.split(":", 3)
        parsed.append((name, host, int(port), device))
    if args.reverse:
        parsed.reverse()
    recorder = Recorder(args.log)
    serials = [NodeSerial(name, device, recorder) for name, _host, _port, device in parsed]
    process = None
    reader = None
    lines: queue.Queue[str] = queue.Queue()
    gateway_lines: list[str] = []
    current_trial = {"value": 0}

    def start_gateway() -> int:
        nonlocal process, reader
        env = os.environ.copy()
        root = pathlib.Path(__file__).resolve().parents[2]
        env["PYTHONPATH"] = str(root / "gateway")
        process = subprocess.Popen(
            [sys.executable, "-m", "esphome_reticulum_gateway.main", str(args.config)],
            cwd=root, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, bufsize=1,
        )

        def capture_gateway():
            assert process is not None and process.stdout is not None
            for line in process.stdout:
                clean = line.rstrip()
                gateway_lines.append(clean)
                lines.put(clean)
                recorder.emit("gateway_log", trial=current_trial["value"], line=clean)

        reader = threading.Thread(target=capture_gateway, daemon=True)
        reader.start()
        ready = 0
        deadline = time.monotonic() + args.gateway_ready_timeout
        while ready < args.gateway_listeners and time.monotonic() < deadline:
            try:
                line = lines.get(timeout=.2)
            except queue.Empty:
                if process.poll() is not None:
                    break
                continue
            if "listening on" in line:
                ready += 1
        return ready

    def stop_gateway() -> None:
        nonlocal process, reader
        if process is None:
            return
        if process.poll() is None:
            process.send_signal(signal.SIGTERM)
            try:
                process.wait(8)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if reader is not None:
            reader.join(1)
        process = None
        reader = None

    try:
        recorder.emit("matrix_start", trials=args.trials, stage=args.stage,
                      stagger_ms=args.stagger_ms, order=[item[0] for item in parsed],
                      gateway_cold=not args.gateway_warm, modem_cold=args.modem_cold,
                      nodes_cold=args.nodes_cold,
                      nodes_cold_first=args.nodes_cold_first)
        if args.nodes_cold_first:
            for monitor in serials:
                monitor.reset()
            time.sleep(2)
        warm_ready = start_gateway() if args.gateway_warm else 0
        for trial in range(1, args.trials + 1):
            current_trial["value"] = trial
            gateway_lines.clear()
            for monitor in serials:
                monitor.trial = trial
            if args.nodes_cold:
                for monitor in serials:
                    monitor.reset()
                time.sleep(2)
            ready = warm_ready if args.gateway_warm else start_gateway()
            assert process is not None
            trial_result = {"trial": trial, "gateway_ready": ready == args.gateway_listeners,
                            "clients": []}
            try:
                if not trial_result["gateway_ready"]:
                    trial_result["gateway_error"] = f"only {ready}/{args.gateway_listeners} listeners ready"
                    continue
                if args.modem_cold:
                    process.send_signal(signal.SIGUSR1)
                    recovered = False
                    deadline = time.monotonic() + 20
                    while time.monotonic() < deadline:
                        try:
                            if "reset and reconfiguration complete" in lines.get(timeout=.2):
                                recovered = True
                                break
                        except queue.Empty:
                            pass
                    trial_result["modem_recovered"] = recovered
                if not args.skip_modem_snapshots:
                    process.send_signal(signal.SIGUSR2)
                start_gate = threading.Event()
                threads = []
                for index, (name, host, port, _device) in enumerate(parsed):
                    result = {}
                    trial_result["clients"].append(result)
                    thread = threading.Thread(
                        target=run_client,
                        args=(name, host, port, args.stage, args.timeout, start_gate,
                              index * args.stagger_ms / 1000, result),
                    )
                    threads.append(thread)
                    thread.start()
                start_gate.set()
                for thread in threads:
                    thread.join(args.timeout * 4)
                if args.stage == "bare":
                    for result in trial_result["clients"]:
                        marker = f"gateway.node.api-node-{result['node']}:TRACE"
                        result["link_active"] = any(
                            marker in line and "event=link_active_buffer_open" in line
                            for line in gateway_lines
                        )
                if not args.skip_modem_snapshots:
                    process.send_signal(signal.SIGUSR2)
                time.sleep(.5)
            finally:
                recorder.emit("trial_result", **trial_result)
                if not args.gateway_warm:
                    stop_gateway()
        recorder.emit("matrix_complete")
        return 0
    finally:
        stop_gateway()
        for monitor in serials:
            monitor.close()
        recorder.close()


if __name__ == "__main__":
    raise SystemExit(main())
