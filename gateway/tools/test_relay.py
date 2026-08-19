#!/usr/bin/env python3
"""Headless Linux/modem qualification for the ESP8266 Transport relay."""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import threading
import time

import RNS

from esphome_reticulum_gateway.retry import ProvenDuplicateReplay, retry_exact
from hardware_functional import CONTROLLER_PRIVATE, prepare

RELAY_PUBLIC = bytes.fromhex(
    "26eb780f9c388c0ece7ab7292f9e34879446a612b3c194824d82cdac0100df40"
    "afab7cc1e672f4bf25ee4aba5b1fd74d7f027878956f87022466a543544eec74")
LEAF_PUBLIC = bytes.fromhex(
    "fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739"
    "066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d")
STATUS_FIELDS = (
    "boot_count", "uptime_ms", "free_heap", "minimum_heap", "largest_free_block",
    "heap_fragmentation_pct", "transport_started", "espnow_started", "complete_rns_received",
    "packets_considered", "packets_forwarded", "packets_locally_consumed", "outgoing_packets",
    "complete_rx", "complete_tx", "start_rx", "start_tx", "continuation_rx", "continuation_tx",
    "successful_reassemblies", "reassembly_timeouts", "orphan_continuations", "queue_drops",
    "queue_high_water", "path_count", "reverse_path_count", "announces_received",
    "application_dispatch", "proofs_generated", "packets_sent", "packets_received",
    "retry_exhaustion", "duplicate_application_dispatch", "duplicate_rns_suppressed", "reset_count",
    "tx_failures", "reassembly_slot_exhaustion", "allocation_failures",
)

def identity(public: bytes):
    value = RNS.Identity(create_keys=False); value.load_public_key(public); return value

def path_snapshot(destination):
    result = {"known": bool(RNS.Transport.has_path(destination.hash))}
    for key, name in (("hops", "hops_to"), ("next_hop", "next_hop")):
        try:
            value = getattr(RNS.Transport, name)(destination.hash)
            result[key] = value.hex() if isinstance(value, bytes) else value
        except Exception:
            result[key] = None
    return result

class Qualification:
    def __init__(self, interface, local, emit):
        self.interface, self.local, self.emit = interface, local, emit
        self.relay = identity(RELAY_PUBLIC); self.leaf = identity(LEAF_PUBLIC)
        self.destinations = {
            "relay_status": RNS.Destination(self.relay, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                             "relay", "diagnostics"),
            "leaf_status": RNS.Destination(self.leaf, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                            "relay", "diagnostics"),
            "leaf_traffic": RNS.Destination(self.leaf, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                             "relay", "traffic"),
        }
        self.status = {}; self.status_event = threading.Event()
        self.responses = {}; self.response_counts = {}; self.response_event = threading.Event()
        status_in = RNS.Destination(local, RNS.Destination.IN, RNS.Destination.SINGLE,
                                    "relay", "diagnostics")
        traffic_in = RNS.Destination(local, RNS.Destination.IN, RNS.Destination.SINGLE,
                                     "relay", "traffic")
        status_in.set_packet_callback(self._status_received); status_in.set_proof_strategy(RNS.Destination.PROVE_ALL)
        traffic_in.set_packet_callback(self._traffic_received); traffic_in.set_proof_strategy(RNS.Destination.PROVE_ALL)
        self._local_destinations = (status_in, traffic_in)

    def _metadata(self, packet):
        digest = hashlib.sha256(bytes(packet.raw)).hexdigest()
        for item in reversed(self.interface.rx_metadata):
            if item.raw_sha256 == digest:
                return {"immediate_source_mac": item.source_mac.hex(":"), "rssi": item.rssi,
                        "raw_length": item.raw_length, "physical_frames": item.physical_frames,
                        "reassembled": item.reassembled, "received_at": item.received_at}
        return None

    def _status_received(self, data, packet):
        raw = bytes(data)
        if len(raw) < 12 or raw[:4] != b"RDS1" or raw[4] != 1: return
        count = int.from_bytes(raw[6:8], "little")
        if count != len(STATUS_FIELDS) or len(raw) != 12 + count * 4: return
        transaction = int.from_bytes(raw[8:12], "little")
        values = [int.from_bytes(raw[12+i*4:16+i*4], "little") for i in range(count)]
        self.status[transaction] = {"role": "relay" if raw[5] == 1 else "leaf",
                                    **dict(zip(STATUS_FIELDS, values)), "metadata": self._metadata(packet)}
        self.status_event.set()

    def _traffic_received(self, data, packet):
        raw = bytes(data)
        if len(raw) not in (8, 383) or raw[:4] != b"TRS1": return
        transaction = int.from_bytes(raw[4:8], "little")
        valid = all(raw[i] == (i * 17 + transaction) & 0xff for i in range(8, len(raw)))
        self.response_counts[transaction] = self.response_counts.get(transaction, 0) + 1
        self.responses[transaction] = {"length": len(raw), "valid": valid,
                                       "raw_sha256": hashlib.sha256(bytes(packet.raw)).hexdigest(),
                                       "metadata": self._metadata(packet)}
        self.response_event.set()

    def send_proven(self, destination, payload, transaction):
        packet = RNS.Packet(destination, payload); packet.pack()
        wire = bytes(packet.raw); digest = hashlib.sha256(wire).hexdigest()
        delivered = threading.Event(); receipt = packet.send(); receipt.set_timeout(3)
        receipt.set_delivery_callback(lambda _: delivered.set()); attempts = 1
        self.emit("attempt", transaction=transaction, attempt=attempts,
                  packet_hash=bytes(packet.packet_hash).hex(), raw_sha256=digest, raw_length=len(wire))
        while not delivered.wait(3.2) and attempts < 7:
            attempts += 1; receipt, evidence = retry_exact(packet, transaction=transaction, attempt=attempts)
            receipt.set_timeout(3); receipt.set_delivery_callback(lambda _: delivered.set())
            self.emit("attempt", transaction=transaction, attempt=attempts,
                      packet_hash=evidence.packet_hash.hex(), raw_sha256=evidence.raw_sha256,
                      raw_length=evidence.raw_length)
        return delivered.is_set(), attempts, len(wire), digest

    def query_status(self, node, transaction):
        destination = self.destinations[f"{node}_status"]
        request = b"RDQ1" + transaction.to_bytes(4, "little") + self.local.get_public_key()
        delivered, attempts, raw_length, digest = self.send_proven(destination, request, transaction)
        deadline = time.monotonic() + 24
        while transaction not in self.status and time.monotonic() < deadline:
            self.status_event.wait(.25); self.status_event.clear()
        result = self.status.get(transaction)
        self.emit("status", node=node, transaction=transaction, proof=delivered, attempts=attempts,
                  request_raw_length=raw_length, request_raw_sha256=digest, response=result,
                  path=path_snapshot(destination))
        return result

    def traffic(self, transaction, length):
        payload = bytearray(length); payload[:4] = b"TRQ1"; payload[4:8] = transaction.to_bytes(4, "little")
        for i in range(8, length): payload[i] = (i * 17 + transaction) & 0xff
        delivered, attempts, raw_length, digest = self.send_proven(
            self.destinations["leaf_traffic"], bytes(payload), transaction)
        deadline = time.monotonic() + 24
        while transaction not in self.responses and time.monotonic() < deadline:
            self.response_event.wait(.25); self.response_event.clear()
        response = self.responses.get(transaction)
        expected = 383 if length == 8 else 8
        ok = delivered and response is not None and response["valid"] and response["length"] == expected
        self.emit("traffic", transaction=transaction, plaintext_length=length, request_raw_length=raw_length,
                  request_raw_sha256=digest, proof=delivered, attempts=attempts, response=response,
                  response_dispatches=self.response_counts.get(transaction, 0), ok=ok,
                  path=path_snapshot(self.destinations["leaf_traffic"]))
        return ok

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--modem", required=True); parser.add_argument("--state", type=pathlib.Path, required=True)
    parser.add_argument("--log", type=pathlib.Path, required=True)
    parser.add_argument("--phase", choices=("desktop", "direct-off", "relay-on", "direct-off2"), required=True)
    parser.add_argument("--requests", type=int, default=20); parser.add_argument("--converge-seconds", type=float, default=5)
    parser.add_argument("--relay-only", action="store_true", help="boot-bench diagnostic when the leaf is disconnected")
    args = parser.parse_args(); args.log.parent.mkdir(parents=True, exist_ok=True)
    with args.log.open("x", buffering=1) as output:
        def emit(event, **values):
            record = {"timestamp": time.time(), "event": event, "phase": args.phase, **values}
            line = json.dumps(record, sort_keys=True); print(line, flush=True); print(line, file=output, flush=True)
        local, _ = prepare(args.state, args.modem, "A")
        # prepare() pins the qualification controller identity; assert that the
        # public half sent in diagnostic requests is exactly that identity.
        if local.get_private_key() != CONTROLLER_PRIVATE: raise RuntimeError("unexpected controller identity")
        RNS.Reticulum(configdir=str(args.state), loglevel=RNS.LOG_WARNING)
        interface = next(i for i in RNS.Transport.interfaces if hasattr(i, "modem"))
        replay = ProvenDuplicateReplay(capacity=256, ttl=180); replay.install()
        qualification = Qualification(interface, local, emit)
        time.sleep(args.converge_seconds)
        if args.phase in ("desktop", "relay-on"):
            qualification.query_status("relay", 0x10000001)
        if not args.relay_only: qualification.query_status("leaf", 0x10000002)
        successes = 0
        for request in range(0 if args.relay_only else args.requests):
            successes += qualification.traffic(request + 1, 8 if request % 2 == 0 else 383)
        relay_after = qualification.query_status("relay", 0x10000003) if args.phase in ("desktop", "relay-on") else None
        leaf_after = None if args.relay_only else qualification.query_status("leaf", 0x10000004)
        sources = {}
        for response in qualification.responses.values():
            metadata = response.get("metadata")
            if metadata: sources[metadata["immediate_source_mac"]] = sources.get(metadata["immediate_source_mac"], 0) + 1
        expected_requests = 0 if args.relay_only else args.requests
        summary = {"requests": expected_requests, "successes": successes, "failures": expected_requests-successes,
                   "duplicate_response_dispatch": sum(max(0, count-1) for count in qualification.response_counts.values()),
                   "immediate_sources": sources, "relay_status_after": relay_after, "leaf_status_after": leaf_after,
                   "linux_replay_suppressed": replay.dispatches_suppressed,
                   "modem_inbound_drops": interface.inbound_drops}
        emit("summary", **summary)
        replay.uninstall(); RNS.Transport.detach_interfaces()
        return 0 if successes == expected_requests and summary["duplicate_response_dispatch"] == 0 and relay_after else 2

if __name__ == "__main__": raise SystemExit(main())
