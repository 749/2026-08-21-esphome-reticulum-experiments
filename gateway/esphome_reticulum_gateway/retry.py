"""Reticulum-level exact-wire retransmission primitives.

RNS 1.4.2 Packet.resend() deliberately repacks encrypted packets. This module
keeps retries above the modem while transmitting the original packed bytes.
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import time

import RNS


@dataclass(frozen=True)
class RetryAttempt:
    transaction: int
    attempt: int
    packet_hash: bytes
    raw_length: int
    raw_sha256: str


def retry_exact(packet, *, transaction: int, attempt: int):
    """Transmit an already-sent Packet without packing or changing its hash."""
    if not packet.sent or not packet.packed or not packet.raw:
        raise ValueError("packet must already be packed and sent")
    before = bytes(packet.raw); packet_hash = bytes(packet.packet_hash)
    if not RNS.Transport.outbound(packet): raise IOError("no RNS interface accepted exact retry")
    after = bytes(packet.raw)
    if after != before or bytes(packet.packet_hash) != packet_hash:
        raise RuntimeError("reference RNS mutated an exact-wire retry")
    return packet.receipt, RetryAttempt(transaction, attempt, packet_hash, len(before), hashlib.sha256(before).hexdigest()[:16])


class ProvenDuplicateReplay:
    """Bounded proof replay for locally authenticated identical DATA packets.

    Install before creating local destinations. It patches the pinned RNS 1.4.2
    packet filter narrowly: only a remembered, locally proven DATA hash is
    admitted. The destination callback is suppressed for that one duplicate and
    the original packet is proved again.
    """

    def __init__(self, capacity: int = 128, ttl: float = 120.0):
        if capacity < 1 or ttl <= 0: raise ValueError("invalid replay bounds")
        self.capacity, self.ttl = capacity, ttl
        self._proven: dict[bytes, tuple[float, object]] = {}
        self._original_filter = None; self._original_prove = None
        self.duplicates_seen = self.dispatches_suppressed = self.proofs_replayed = 0

    def remember(self, packet, destination):
        now = time.monotonic(); self._expire(now)
        self._proven[bytes(packet.packet_hash)] = (now, destination)
        while len(self._proven) > self.capacity: self._proven.pop(next(iter(self._proven)))

    def _expire(self, now=None):
        now = time.monotonic() if now is None else now
        for key, (created, _) in list(self._proven.items()):
            if now-created > self.ttl: self._proven.pop(key, None)

    def install(self):
        if self._original_filter is not None: return
        self._original_filter = RNS.Transport.packet_filter
        self._original_prove = RNS.Packet.prove
        original = self._original_filter
        original_prove = self._original_prove
        def prove(packet, destination=None):
            if packet.packet_type == RNS.Packet.DATA and getattr(packet, "destination", None) is not None:
                self.remember(packet, packet.destination)
            return original_prove(packet, destination)
        def packet_filter(packet):
            accepted = original(packet)
            if accepted: return True
            self._expire(); entry = self._proven.get(bytes(packet.packet_hash))
            if entry is None or packet.packet_type != RNS.Packet.DATA: return False
            destination = entry[1]
            if packet.destination_hash != destination.hash or packet.destination_type != destination.type: return False
            packet.destination = destination
            packet.prove()
            self.duplicates_seen += 1; self.dispatches_suppressed += 1; self.proofs_replayed += 1
            return False
        RNS.Transport.packet_filter = staticmethod(packet_filter)
        RNS.Packet.prove = prove

    def uninstall(self):
        if self._original_filter is not None:
            RNS.Transport.packet_filter = staticmethod(self._original_filter)
            RNS.Packet.prove = self._original_prove
            self._original_filter = None; self._original_prove = None
