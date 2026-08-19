#!/usr/bin/env python3
"""Qualify a real bidirectional Buffer stream through the ESP-NOW modem."""
from __future__ import annotations

import argparse
import hashlib
import importlib.resources
import pathlib
import shutil
import threading
import time

import RNS
import serial

from esphome_reticulum_gateway.protocol import MessageType

LINUX_TO_NODE = 7
NODE_TO_LINUX = 11
NODE_PUBLIC = bytes.fromhex(
    "fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739"
    "066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d"
)
PAYLOADS = (
    b"buffer-small-payload",
    bytes((i * 131 + 0x31) & 0xFF for i in range(1024)),
    bytes((i * 193 + 0x52) & 0xFF for i in range(4096)),
)


def prepare(state: pathlib.Path, modem: str) -> None:
    state.mkdir(parents=True, exist_ok=True)
    (state / "interfaces").mkdir(exist_ok=True)
    source = importlib.resources.files("esphome_reticulum_gateway").joinpath("external_interface.py")
    shutil.copyfile(source, state / "interfaces" / "EspNowInterface.py")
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
    parser.add_argument("--leaf-port", required=True)
    parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    parser.add_argument("--leaf-log", type=pathlib.Path, required=True)
    parser.add_argument("--timeout", type=float, default=90)
    parser.add_argument("--inject-loss", action="store_true")
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)
    args.leaf_log.parent.mkdir(parents=True, exist_ok=True)

    stop = threading.Event()
    with args.log.open("x", buffering=1) as log:
        def emit(line: str) -> None:
            print(line, flush=True)
            print(line, file=log, flush=True)

        def capture_leaf() -> None:
            with serial.Serial(args.leaf_port, 115200, timeout=0.1) as port, args.leaf_log.open("xb") as output:
                port.dtr = False
                port.rts = True
                time.sleep(0.1)
                port.rts = False
                while not stop.is_set():
                    data = port.read(4096)
                    if data:
                        output.write(data)
                        output.flush()

        leaf_thread = threading.Thread(target=capture_leaf, daemon=True)
        leaf_thread.start()
        time.sleep(1)
        prepare(args.state, args.modem)
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_NOTICE)
        interface = next(item for item in RNS.Transport.interfaces if hasattr(item, "modem"))

        state: dict[str, object] = {"link": None, "reader": None, "writer": None}
        linked = threading.Event()
        received = bytearray()
        received_event = threading.Event()
        drops = 0

        def ready(_count: int) -> None:
            reader = state["reader"]
            while reader is not None:
                block = bytearray(257)
                count = reader.readinto(block)
                if not count:
                    break
                received.extend(block[:count])
                received_event.set()

        def established(link) -> None:
            state["link"] = link
            channel = link.get_channel()
            state["reader"] = RNS.RawChannelReader(NODE_TO_LINUX, channel)
            state["reader"].add_ready_callback(ready)
            state["writer"] = RNS.RawChannelWriter(LINUX_TO_NODE, channel)
            emit(f"EVENT,link_established,rtt={link.rtt:.6f},channel_mdu={channel.mdu},buffer_mdu={state['writer']._mdu}")
            linked.set()

        class Handler:
            def __init__(self):
                self.aspect_filter = "esphome.buffer"

            def received_announce(self, destination_hash, announced_identity, app_data):
                if linked.is_set() or announced_identity.get_public_key() != NODE_PUBLIC:
                    return
                emit(f"EVENT,announce,destination={destination_hash.hex()}")
                remote = RNS.Destination(announced_identity, RNS.Destination.OUT,
                                         RNS.Destination.SINGLE, "esphome", "buffer")
                state["link"] = RNS.Link(remote, established_callback=established)

        handler = Handler()
        RNS.Transport.register_announce_handler(handler)
        if not linked.wait(args.timeout):
            emit("RESULT,FAIL,reason=link_timeout")
            return 2

        original_outgoing = interface.process_outgoing
        if args.inject_loss:
            def fault_outgoing(data):
                nonlocal drops
                if drops == 0 and len(data) > 18 and (data[0] & 0x03) == RNS.Packet.DATA and data[18] == RNS.Packet.CHANNEL:
                    drops += 1
                    emit("EVENT,injected_channel_data_drop,count=1")
                    return
                return original_outgoing(data)
            interface.process_outgoing = fault_outgoing

        expected = bytearray()
        started = time.monotonic()
        for index, payload in enumerate(PAYLOADS, 1):
            writer = state["writer"]
            offset = 0
            while offset < len(payload) and time.monotonic() - started < args.timeout:
                accepted = writer.write(payload[offset:offset + 192])
                if not accepted:
                    time.sleep(0.01)
                    continue
                expected.extend(payload[offset:offset + accepted])
                offset += accepted
                # Pace this echo qualification at the application boundary so
                # the half-duplex radio does not manufacture avoidable
                # bidirectional collisions. Channel remains responsible for
                # the injected loss and every underlying segment/proof.
                deadline = time.monotonic() + args.timeout
                while len(received) < len(expected) and time.monotonic() < deadline:
                    received_event.wait(0.25)
                    received_event.clear()
            exact = received == expected
            emit(f"METRIC,buffer_payload,index={index},length={len(payload)},sent={offset},received_total={len(received)},exact={int(exact)},sha256={hashlib.sha256(payload).hexdigest()}")
            if offset != len(payload) or not exact:
                emit("RESULT,FAIL,reason=stream_mismatch")
                return 3

        modem_status = interface.modem.request(MessageType.STATUS).payload
        values = [int.from_bytes(modem_status[i:i + 4], "little") for i in range(0, len(modem_status), 4)]
        emit(f"METRIC,buffer_total,bytes={len(expected)},exact=1,loss_injected={drops},elapsed={time.monotonic()-started:.3f}")
        emit(f"METRIC,modem,rx_frames={values[0]},rx_packets={values[1]},rx_fragments={values[2]},rx_queue_drop={values[3]},tx_frames={values[4]},tx_packets={values[5]},tx_callback_fail={values[6]}")
        emit(f"METRIC,interface,rx_bytes={interface.rxb},tx_bytes={interface.txb},inbound_drops={interface.inbound_drops}")
        emit("RESULT,PASS")
        RNS.Transport.detach_interfaces()
        stop.set()
        leaf_thread.join(1)
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
