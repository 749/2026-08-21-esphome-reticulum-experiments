"""Reference Reticulum interface backed by one shared ESP-NOW broadcast modem."""
from __future__ import annotations

import pathlib
import queue
import threading
from collections import deque

import RNS
from RNS.Interfaces.Interface import Interface

from .modem import EspNowSerialInterface


class EspNowInterface(Interface):
    """An opaque, shared-medium RNS interface; there is never one instance per peer."""

    DEFAULT_IFAC_SIZE = 8
    HW_MTU = 500
    FIXED_MTU = True

    def __init__(self, owner, configuration):
        super().__init__()
        self.HW_MTU = 500; self.FIXED_MTU = True
        config = Interface.get_config_obj(configuration)
        self.owner = owner
        self.name = config["name"]
        self.device = config.get("port")
        if not self.device: raise ValueError(f"No modem port specified for {self}")
        self.speed = int(config.get("speed", 921600))
        self.channel = int(config.get("channel", 1))
        if not 1 <= self.channel <= 14: raise ValueError("ESP-NOW channel must be 1..14")
        identity_path = config.get("identity_file")
        if not identity_path: raise ValueError("identity_file is required")
        self.identity_path = pathlib.Path(identity_path).expanduser()
        self.identity = self._load_identity(self.identity_path)
        self.public_identity = self.identity.get_public_key()
        if len(self.public_identity) != 64: raise ValueError("identity has no canonical 64-byte public key")

        self.IN = True; self.OUT = True; self.bitrate = 1_000_000
        self.online = False; self.detached = False
        self._lock = threading.Lock()
        self._inbound = queue.Queue(maxsize=32); self.inbound_drops = 0
        self.rx_metadata = deque(maxlen=4096)
        self._worker = threading.Thread(target=self._inbound_loop, daemon=True)
        self.modem = EspNowSerialInterface(
            self.device, self.speed, channel=self.channel,
            public_identity=self.public_identity, packet_callback=self._enqueue_incoming,
            metadata_callback=self.rx_metadata.append,
        )
        self._worker.start(); self.modem.start()
        if not self.modem.wait_ready(float(config.get("connect_timeout", 8))):
            self.modem.close(); raise IOError(f"ESP-NOW modem did not become ready on {self.device}")
        self.online = True
        RNS.log(f"{self} configured as one shared ESP-NOW medium", RNS.LOG_NOTICE)

    @staticmethod
    def _load_identity(path: pathlib.Path):
        if not path.is_file(): raise FileNotFoundError(f"Reticulum identity not found: {path}")
        identity = RNS.Identity.from_file(str(path))
        if identity is None or identity.prv is None:
            raise ValueError(f"Reticulum private identity could not be loaded from {path}")
        return identity

    def process_outgoing(self, data):
        if not self.online or self.detached: return
        if not 1 <= len(data) <= self.HW_MTU:
            raise ValueError(f"RNS packet outside modem MTU: {len(data)}")
        with self._lock:
            response = self.modem.send_packet(bytes(data))
        if response.payload != b"\x00": raise IOError("modem did not accept packet")
        self.txb += len(data)

    def process_incoming(self, data):
        if not self.online or self.detached: return
        if not 1 <= len(data) <= self.HW_MTU: return
        self.rxb += len(data)
        self.owner.inbound(bytes(data), self)

    def _enqueue_incoming(self, data):
        try: self._inbound.put_nowait(bytes(data))
        except queue.Full: self.inbound_drops += 1

    def _inbound_loop(self):
        while not self.detached:
            try: data = self._inbound.get(timeout=.2)
            except queue.Empty: continue
            self.process_incoming(data)

    def detach(self):
        self.detached = True; self.online = False; self.modem.close(); self._worker.join(1)

    def __str__(self): return f"ESP-NOW Serial Interface[{self.name}/{self.device}]"
