#!/usr/bin/env python3
"""Prove an opaque reference-RNS ANNOUNCE traverses the modem radio path."""
import argparse
import hashlib
import pathlib
import time

import RNS

from esphome_reticulum_gateway.protocol import MessageType
from hardware_functional import prepare


def values(frame):
    return [int.from_bytes(frame.payload[i:i+4], "little") for i in range(0, len(frame.payload), 4)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True)
    parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    args = parser.parse_args(); args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open("x", buffering=1) as log:
        def emit(line): print(line, flush=True); print(line, file=log, flush=True)
        identity, _ = prepare(args.state, args.modem, "A")
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_WARNING)
        interface = next(i for i in RNS.Transport.interfaces if hasattr(i, "modem"))
        before = values(interface.modem.request(MessageType.STATUS))
        destination = RNS.Destination(identity, RNS.Destination.IN, RNS.Destination.SINGLE, "gateway", "announce")
        packet = destination.announce(app_data=b"opaque-modem-announce", send=False)
        packet.pack(); raw = bytes(packet.raw); packet.send(); time.sleep(1)
        after = values(interface.modem.request(MessageType.STATUS))
        ok = packet.packet_type == RNS.Packet.ANNOUNCE and after[5] > before[5] and after[3] == before[3]
        emit(f"EVENT,opaque_announce,raw={len(raw)},raw_sha256={hashlib.sha256(raw).hexdigest()[:16]},tx_packets_before={before[5]},tx_packets_after={after[5]}")
        emit(f"METRIC,opaque_announce,{int(ok)},queue_drops={after[3]-before[3]},interface_tx_bytes={interface.txb}")
        RNS.Transport.detach_interfaces(); return 0 if ok else 2


if __name__ == "__main__": raise SystemExit(main())
