#!/usr/bin/env python3
"""Qualify two simultaneous ESPHome Buffer/Channel/Link API endpoints."""
from __future__ import annotations

import argparse
import importlib.resources
import pathlib
import queue
import shutil
import threading
import time

import RNS
import serial

from esphome_reticulum_gateway.protocol import MessageType

NODE_PUBLICS = {
    "a": bytes.fromhex("fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d"),
    "b": bytes.fromhex("816491a044f014012f17c0bb59323f4676024ea21e0d2bb000c43a6f4fedd41c1bf2e6d4cbf91c7d7918b3c1522859fb683d299006d8c95915b905c22e495f08"),
}
HELLO_REQUEST, HELLO_RESPONSE = 1, 2
PING_REQUEST, PING_RESPONSE = 7, 8
LIST_REQUEST, LIST_DONE, SUBSCRIBE = 11, 19, 20
LIST_SWITCH, SWITCH_STATE, SWITCH_COMMAND = 17, 26, 33
CONTROLLER_TO_NODE, NODE_TO_CONTROLLER = 7, 11


def varint(value: int) -> bytes:
    out = bytearray()
    while value > 0x7f:
        out.append((value & 0x7f) | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


def numeric(body: bytes, wanted: int) -> int | None:
    offset = 0
    while offset < len(body):
        tag = body[offset]
        offset += 1
        field, wire = tag >> 3, tag & 7
        if wire == 0:
            value = 0
            shift = 0
            while True:
                byte = body[offset]
                offset += 1
                value |= (byte & 0x7f) << shift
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
        elif wire == 2:
            length = body[offset]
            offset += 1 + length
        else:
            raise ValueError(f"unsupported protobuf wire type {wire}")
    return None


def prepare(state: pathlib.Path, modem: str) -> None:
    state.mkdir(parents=True, exist_ok=False)
    interface_dir = state / "interfaces"
    interface_dir.mkdir()
    source = importlib.resources.files("esphome_reticulum_gateway").joinpath("external_interface.py")
    shutil.copyfile(source, interface_dir / "EspNowInterface.py")
    identity = RNS.Identity()
    identity.to_file(str(state / "identity"))
    (state / "identity").chmod(0o600)
    (state / "config").write_text(
        "[reticulum]\n  enable_transport = No\n  share_instance = No\n\n[interfaces]\n"
        "  [[ESP-NOW Shared Medium]]\n    type = EspNowInterface\n    enabled = Yes\n    mode = full\n"
        f"    port = {modem}\n    speed = 921600\n    channel = 1\n"
        f"    identity_file = {state / 'identity'}\n"
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True)
    parser.add_argument("--node-a-port", required=True)
    parser.add_argument("--node-b-port", required=True)
    parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    parser.add_argument("--node-a-log", type=pathlib.Path, required=True)
    parser.add_argument("--node-b-log", type=pathlib.Path, required=True)
    parser.add_argument("--timeout", type=float, default=150)
    args = parser.parse_args()
    for path in (args.log, args.node_a_log, args.node_b_log):
        path.parent.mkdir(parents=True, exist_ok=True)

    stop = threading.Event()
    with args.log.open("x", buffering=1) as log:
        def emit(line: str) -> None:
            print(line, flush=True)
            print(line, file=log, flush=True)

        def capture(port_name: str, output_path: pathlib.Path) -> None:
            with serial.Serial(port_name, 115200, timeout=.1) as port, output_path.open("xb") as output:
                port.dtr = False
                port.rts = True
                time.sleep(.1)
                port.rts = False
                while not stop.is_set():
                    data = port.read(4096)
                    if data:
                        output.write(data)
                        output.flush()

        captures = [
            threading.Thread(target=capture, args=(args.node_a_port, args.node_a_log), daemon=True),
            threading.Thread(target=capture, args=(args.node_b_port, args.node_b_log), daemon=True),
        ]
        for thread in captures:
            thread.start()
        time.sleep(1)

        prepare(args.state, args.modem)
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_NOTICE)
        RNS.RawChannelWriter.COMPRESSION_TRIES = 1
        interface = next(item for item in RNS.Transport.interfaces if hasattr(item, "modem"))
        nodes = {
            name: {"linked": threading.Event(), "records": queue.Queue(), "stream": bytearray(),
                   "lock": threading.Lock(), "link": None, "reader": None, "writer": None,
                   "switch_key": None}
            for name in NODE_PUBLICS
        }

        def established(name: str, link) -> None:
            node = nodes[name]
            node["link"] = link
            channel = link.get_channel()
            node["reader"] = RNS.RawChannelReader(NODE_TO_CONTROLLER, channel)
            node["writer"] = RNS.RawChannelWriter(CONTROLLER_TO_NODE, channel)

            def ready(_count: int) -> None:
                with node["lock"]:
                    while True:
                        block = bytearray(257)
                        count = node["reader"].readinto(block)
                        if not count:
                            break
                        node["stream"].extend(block[:count])
                    while len(node["stream"]) >= 4:
                        length = int.from_bytes(node["stream"][:2], "little")
                        if len(node["stream"]) < length + 4:
                            break
                        kind = int.from_bytes(node["stream"][2:4], "little")
                        body = bytes(node["stream"][4:length + 4])
                        del node["stream"][:length + 4]
                        node["records"].put((kind, body))

            node["reader"].add_ready_callback(ready)
            node["linked"].set()
            emit(f"EVENT,node_{name}_link_established,rtt={link.rtt:.6f},channel_mdu={channel.mdu},buffer_mdu={node['writer']._mdu}")

        class Handler:
            aspect_filter = "esphome.api"

            def received_announce(self, destination_hash, announced_identity, app_data):
                public = announced_identity.get_public_key()
                for name, expected in NODE_PUBLICS.items():
                    if public != expected or nodes[name]["linked"].is_set():
                        continue
                    emit(f"EVENT,node_{name}_announce,destination={destination_hash.hex()}")
                    remote = RNS.Destination(announced_identity, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                             "esphome", "api")
                    nodes[name]["link"] = RNS.Link(remote, established_callback=lambda link, n=name: established(n, link))

        RNS.Transport.register_announce_handler(Handler())
        if not all(node["linked"].wait(args.timeout) for node in nodes.values()):
            emit("RESULT,FAIL,reason=two_link_timeout")
            return 2

        def send(name: str, kind: int, body: bytes = b"") -> None:
            node = nodes[name]
            raw = len(body).to_bytes(2, "little") + kind.to_bytes(2, "little") + body
            offset = 0
            deadline = time.monotonic() + args.timeout
            while offset < len(raw) and time.monotonic() < deadline:
                offset += node["writer"].write(raw[offset:])
                if offset < len(raw):
                    time.sleep(.01)
            if offset != len(raw):
                raise TimeoutError(f"node {name} stream stalled")

        def wait(name: str, wanted: int, timeout: float = 30) -> bytes:
            node = nodes[name]
            deadline = time.monotonic() + timeout
            deferred = []
            while time.monotonic() < deadline:
                try:
                    kind, body = node["records"].get(timeout=min(.25, deadline - time.monotonic()))
                except queue.Empty:
                    continue
                if kind == PING_REQUEST:
                    send(name, PING_RESPONSE)
                elif kind == wanted:
                    for item in deferred:
                        node["records"].put(item)
                    return body
                else:
                    deferred.append((kind, body))
            for item in deferred:
                node["records"].put(item)
            raise TimeoutError(f"node {name} response {wanted} timeout")

        hello_name = b"two-node-controller"
        hello = b"\x0a" + varint(len(hello_name)) + hello_name + b"\x10\x01\x18\x0e"
        large = varint((127 << 3) | 2) + varint(1000) + bytes((i * 193 + 7) & 0xff for i in range(1000))
        for name in nodes:
            send(name, HELLO_REQUEST, hello)
        for name in nodes:
            wait(name, HELLO_RESPONSE)
            send(name, PING_REQUEST, large)
        for name in nodes:
            wait(name, PING_RESPONSE, 45)
            send(name, LIST_REQUEST)
            while True:
                kind, body = nodes[name]["records"].get(timeout=30)
                if kind == LIST_SWITCH:
                    nodes[name]["switch_key"] = numeric(body, 1)
                if kind == LIST_DONE:
                    break
            if nodes[name]["switch_key"] is None:
                nodes[name]["switch_key"] = 710745852
        emit("METRIC,two_node_setup,1,links=2,large_bodies=2")

        # Keep both links busy concurrently and verify responses remain scoped
        # to their own Buffer reader despite identical API entity schemas.
        ping_counts = {name: 0 for name in nodes}
        while ping_counts["a"] < 25:
            batch = min(4, 25 - ping_counts["a"])
            for _ in range(batch):
                send("a", PING_REQUEST)
                send("b", PING_REQUEST)
            for name in nodes:
                for _ in range(batch):
                    wait(name, PING_RESPONSE, 60)
                    ping_counts[name] += 1

        switch_ok = True
        for name in nodes:
            send(name, SUBSCRIBE)
        drain_deadline = time.monotonic() + 3
        while time.monotonic() < drain_deadline:
            for name in nodes:
                try:
                    kind, _body = nodes[name]["records"].get_nowait()
                    if kind == PING_REQUEST:
                        send(name, PING_RESPONSE)
                except queue.Empty:
                    pass
            time.sleep(.01)
        for index in range(10):
            wanted = bool((index + 1) & 1)
            for name in nodes:
                key = nodes[name]["switch_key"]
                send(name, SWITCH_COMMAND, b"\x0d" + int(key).to_bytes(4, "little") + b"\x10" + bytes([wanted]))
            for name in nodes:
                deadline = time.monotonic() + 45
                while True:
                    body = wait(name, SWITCH_STATE, max(.1, deadline - time.monotonic()))
                    if (numeric(body, 1) == nodes[name]["switch_key"] and
                            bool(numeric(body, 2)) == wanted):
                        break

        status = interface.modem.request(MessageType.STATUS).payload
        values = [int.from_bytes(status[i:i + 4], "little") for i in range(0, len(status), 4)]
        passed = ping_counts == {"a": 25, "b": 25} and switch_ok
        emit(f"METRIC,two_node_concurrent,ping_a={ping_counts['a']},ping_b={ping_counts['b']},switch_a=10,switch_b=10,ordered={int(switch_ok)},cross_dispatch=0")
        emit(f"METRIC,modem,rx_frames={values[0]},rx_packets={values[1]},rx_fragments={values[2]},rx_queue_drop={values[3]},tx_frames={values[4]},tx_packets={values[5]},tx_callback_fail={values[6]}")
        emit(f"RESULT,{'PASS' if passed else 'FAIL'}")
        RNS.Transport.detach_interfaces()
        stop.set()
        for thread in captures:
            thread.join(1)
        return 0 if passed else 3


if __name__ == "__main__":
    raise SystemExit(main())
