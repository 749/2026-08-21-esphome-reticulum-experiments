"""Operational lifecycle helpers for attached gateway hardware."""
from __future__ import annotations

import time
from dataclasses import asdict

import RNS

from .protocol import MessageType


MODEM_STATUS_FIELDS = (
    "rx_frames", "rx_packets", "rx_fragments", "rx_queue_drops",
    "tx_frames", "tx_packets", "tx_callback_failures", "orphan_continuations",
    "reassembly_timeouts", "reassembly_aborts", "reassembly_oversized",
    "reassembly_reserved", "free_heap", "minimum_free_heap",
)


def _attached_modem():
    interface = next((item for item in RNS.Transport.interfaces
                      if hasattr(item, "modem") and item.modem._serial is not None), None)
    if interface is None:
        raise RuntimeError("no attached ESP-NOW modem interface")
    return interface.modem


def attached_modem_snapshot() -> dict:
    """Return host-client and physical modem counters without opening serial again."""
    modem = _attached_modem()
    payload = modem.request(MessageType.STATUS).payload
    if len(payload) != 4 * len(MODEM_STATUS_FIELDS):
        raise RuntimeError(f"unexpected modem status length {len(payload)}")
    result = dict(zip(MODEM_STATUS_FIELDS,
                      (int.from_bytes(payload[offset:offset + 4], "little")
                       for offset in range(0, len(payload), 4))))
    result["host"] = asdict(modem.metrics)
    return result


def reset_attached_modem(timeout: float = 15.0) -> bool:
    """Reset the configured modem through its existing serial connection.

    Using the existing serial object is important: opening a competing reader
    can consume the modem's one boot HELLO before the gateway sees it.
    """
    modem = _attached_modem()
    modem._configured.clear()
    port = modem._serial
    port.dtr = False
    port.rts = True
    time.sleep(.1)
    port.rts = False
    return modem.wait_ready(timeout)
