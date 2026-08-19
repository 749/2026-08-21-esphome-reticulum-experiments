#!/usr/bin/env python3
"""Keep one Linux RNS process alive across modem resets and prove traffic each cycle."""
from __future__ import annotations

import argparse
import hashlib
import pathlib
import threading
import time

import RNS

from esphome_reticulum_gateway.protocol import MessageType
from esphome_reticulum_gateway.retry import retry_exact
from hardware_functional import LEAVES, payload, prepare

EXPECTED_MAC = bytes.fromhex("e68423d99d10")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True)
    parser.add_argument("--cycles", type=int, default=20)
    parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    args = parser.parse_args(); args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open("x", buffering=1) as log:
        def emit(line): print(line, flush=True); print(line, file=log, flush=True)
        _, remote = prepare(args.state, args.modem, "A")
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_WARNING)
        interface = next(i for i in RNS.Transport.interfaces if hasattr(i, "modem"))
        outgoing = RNS.Destination(remote, RNS.Destination.OUT, RNS.Destination.SINGLE, "mixed", "rns")
        passed = 0
        for cycle in range(1, args.cycles + 1):
            interface.modem._configured.clear()
            port = interface.modem._serial
            if port is None: raise ConnectionError("serial port unavailable before reset")
            port.dtr = False; port.rts = True; time.sleep(.1); port.rts = False
            ready = interface.modem.wait_ready(10)
            hello = interface.modem.request(MessageType.HELLO) if ready else None
            mac = hello.payload[-6:] if hello and len(hello.payload) == 15 else b""
            packet = RNS.Packet(outgoing, payload(10000 + cycle, 8)); packet.pack()
            raw = bytes(packet.raw); digest = hashlib.sha256(raw).hexdigest()[:16]
            delivered = threading.Event(); receipt = packet.send()
            receipt.set_timeout(3); receipt.set_delivery_callback(lambda _: delivered.set())
            attempt = 1
            while not delivered.wait(3.2) and attempt < 7:
                attempt += 1; receipt, event = retry_exact(packet, transaction=cycle, attempt=attempt)
                if event.raw_sha256 != digest: raise RuntimeError("reset-cycle retry bytes changed")
                receipt.set_timeout(3); receipt.set_delivery_callback(lambda _: delivered.set())
            ok = ready and mac == EXPECTED_MAC and delivered.is_set()
            passed += int(ok)
            emit(f"EVENT,modem_rns_restart,cycle={cycle},ready={int(ready)},mac={mac.hex()},delivered={int(delivered.is_set())},attempts={attempt},raw_sha256={digest},ok={int(ok)}")
        status = interface.modem.request(MessageType.STATUS).payload
        values = [int.from_bytes(status[i:i+4], "little") for i in range(0, len(status), 4)]
        emit(f"METRIC,modem_rns_restart_recovery,{passed},cycles={args.cycles},reconfigurations={interface.modem.metrics.reconfigurations},serial_reconnects={interface.modem.metrics.reconnects},queue_drops={values[3]},free_heap={values[12]},minimum_heap={values[13]}")
        RNS.Transport.detach_interfaces()
        return 0 if passed == args.cycles and values[3] == 0 else 2


if __name__ == "__main__":
    raise SystemExit(main())
