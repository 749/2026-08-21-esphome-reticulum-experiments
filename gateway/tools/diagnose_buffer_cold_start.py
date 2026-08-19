#!/usr/bin/env python3
"""Exercise simultaneous Link/Channel/Buffer echo without ESPHome traffic."""
from __future__ import annotations

import argparse
import importlib.resources
import json
import pathlib
import shutil
import threading
import time

import RNS
import serial


PUBLIC_KEYS = {
    "a": bytes.fromhex(
        "fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d"
    ),
    "b": bytes.fromhex(
        "816491a044f014012f17c0bb59323f4676024ea21e0d2bb000c43a6f4fedd41c1bf2e6d4cbf91c7d7918b3c1522859fb683d299006d8c95915b905c22e495f08"
    ),
}
LINUX_TO_NODE, NODE_TO_LINUX = 7, 11


def prepare(state: pathlib.Path, modem: str) -> None:
    state.mkdir(parents=True, exist_ok=False)
    interfaces = state / "interfaces"
    interfaces.mkdir()
    source = importlib.resources.files("esphome_reticulum_gateway").joinpath("external_interface.py")
    shutil.copyfile(source, interfaces / "EspNowInterface.py")
    identity = RNS.Identity()
    identity.to_file(str(state / "identity"))
    (state / "identity").chmod(0o600)
    (state / "config").write_text(
        "[reticulum]\n  enable_transport = No\n  share_instance = No\n\n[interfaces]\n"
        "  [[ESP-NOW Shared Medium]]\n    type = EspNowInterface\n    enabled = Yes\n    mode = full\n"
        f"    port = {modem}\n    speed = 921600\n    channel = 1\n"
        f"    identity_file = {state / 'identity'}\n"
    )


class NodeMonitor:
    def __init__(self, name: str, device: str, emit):
        self.name = name
        self.emit = emit
        self.trial = 0
        self.port = serial.Serial(device, 115200, timeout=.1)
        self.stop = threading.Event()
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()

    def reset(self) -> None:
        self.port.dtr = False
        self.port.rts = True
        time.sleep(.1)
        self.port.rts = False
        self.emit("node_reset", node=self.name, trial=self.trial)

    def _read(self) -> None:
        pending = bytearray()
        while not self.stop.is_set():
            pending.extend(self.port.read(4096))
            while b"\n" in pending:
                raw, _, pending = pending.partition(b"\n")
                line = raw.decode("utf-8", "replace").strip()
                if "EVENT," in line or "METRIC,buffer_" in line or "[E]" in line:
                    self.emit("node_log", node=self.name, trial=self.trial, line=line)

    def close(self) -> None:
        self.stop.set()
        self.thread.join(1)
        self.port.close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True)
    parser.add_argument("--node-a-port", required=True)
    parser.add_argument("--node-b-port", required=True)
    parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    parser.add_argument("--trials", type=int, default=10)
    parser.add_argument("--timeout", type=float, default=15)
    args = parser.parse_args()
    args.log.parent.mkdir(parents=True, exist_ok=True)
    origin = time.monotonic()
    output = args.log.open("x", buffering=1)
    output_lock = threading.Lock()

    def emit(kind: str, **values) -> None:
        item = {"at": round(time.monotonic() - origin, 6), "kind": kind, **values}
        line = json.dumps(item, sort_keys=True)
        with output_lock:
            output.write(line + "\n")
        print(line, flush=True)

    monitors = [NodeMonitor("a", args.node_a_port, emit), NodeMonitor("b", args.node_b_port, emit)]
    try:
        prepare(args.state, args.modem)
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_NOTICE)
        states = {
            name: {"awaiting": False, "linked": threading.Event(), "received": threading.Event(),
                   "link": None, "reader": None, "writer": None, "data": bytearray(), "started": 0.0}
            for name in PUBLIC_KEYS
        }
        identities = {}

        def established(name: str, link) -> None:
            node = states[name]
            if not node["awaiting"]:
                link.teardown()
                return
            node["link"] = link
            channel = link.get_channel()
            node["reader"] = RNS.RawChannelReader(NODE_TO_LINUX, channel)
            node["writer"] = RNS.RawChannelWriter(LINUX_TO_NODE, channel)

            def ready(_count: int) -> None:
                while True:
                    block = bytearray(128)
                    count = node["reader"].readinto(block)
                    if not count:
                        break
                    node["data"].extend(block[:count])
                    node["received"].set()

            node["reader"].add_ready_callback(ready)
            node["linked"].set()
            emit("link_active", node=name,
                 elapsed_ms=round((time.monotonic() - node["started"]) * 1000, 3),
                 rtt_ms=round(link.rtt * 1000, 3), channel_mdu=channel.mdu)

        class Handler:
            aspect_filter = "esphome.buffer"

            def received_announce(self, destination_hash, announced_identity, app_data):
                del destination_hash, app_data
                public = announced_identity.get_public_key()
                for name, expected in PUBLIC_KEYS.items():
                    node = states[name]
                    if public == expected:
                        identities[name] = announced_identity
                    if public != expected or not node["awaiting"] or node["link"] is not None:
                        continue
                    remote = RNS.Destination(announced_identity, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                             "esphome", "buffer")
                    node["link"] = RNS.Link(
                        remote, established_callback=lambda link, selected=name: established(selected, link)
                    )
                    emit("link_request", node=name,
                         elapsed_ms=round((time.monotonic() - node["started"]) * 1000, 3))

        RNS.Transport.register_announce_handler(Handler())
        emit("matrix_start", trials=args.trials, nodes_cold=True, gateway_cold=False,
             application="raw_buffer_echo")
        for trial in range(1, args.trials + 1):
            # A rebooted deterministic embedded announcer can reproduce the
            # same announce hash; clear the reference process' replay cache so
            # every explicitly reset trial gets a fresh discovery event.
            RNS.Transport.packet_hashlist.clear()
            RNS.Transport.packet_hashlist_prev.clear()
            for monitor in monitors:
                monitor.trial = trial
                monitor.reset()
            for node in states.values():
                node.update(awaiting=True, link=None, reader=None, writer=None,
                            data=bytearray(), started=time.monotonic())
                node["linked"].clear()
                node["received"].clear()
            if len(identities) == len(states):
                # The first trial discovers paths and identities from announces.
                # Later freshly rebooted trials can start both Links directly,
                # avoiding reference-RNS announce replay/rate suppression.
                time.sleep(1)
                for name, identity in identities.items():
                    node = states[name]
                    remote = RNS.Destination(identity, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                             "esphome", "buffer")
                    node["link"] = RNS.Link(
                        remote, established_callback=lambda link, selected=name: established(selected, link)
                    )
                    emit("link_request", node=name,
                         elapsed_ms=round((time.monotonic() - node["started"]) * 1000, 3),
                         source="cached_path")
            started = time.monotonic()
            deadline = started + args.timeout
            while time.monotonic() < deadline and not all(node["linked"].is_set() for node in states.values()):
                time.sleep(.05)
            result = {"trial": trial, "nodes": {}}
            for name, node in states.items():
                payload = f"buffer-cold-{trial}-{name}".encode()
                linked = node["linked"].is_set()
                sent = node["writer"].write(payload) if linked else 0
                while linked and len(node["data"]) < len(payload) and time.monotonic() < deadline:
                    node["received"].wait(.2)
                    node["received"].clear()
                exact = bytes(node["data"]) == payload
                result["nodes"][name] = {"linked": linked, "sent": sent,
                                           "received": len(node["data"]), "exact": exact}
            result["success"] = all(value["exact"] for value in result["nodes"].values())
            result["elapsed_ms"] = round((time.monotonic() - started) * 1000, 3)
            emit("trial_result", **result)
            for node in states.values():
                node["awaiting"] = False
                if node["link"] is not None:
                    node["link"].teardown()
            time.sleep(1.5)
        emit("matrix_complete")
        RNS.Transport.detach_interfaces()
        return 0
    finally:
        for monitor in monitors:
            monitor.close()
        output.close()


if __name__ == "__main__":
    raise SystemExit(main())
