"""Threaded, reconnecting serial client. Reticulum packets remain opaque here."""
from __future__ import annotations
from dataclasses import dataclass
import hashlib, queue, threading, time
from typing import Callable
from .protocol import Frame, MessageType, StreamDecoder, encode

@dataclass(frozen=True)
class RxMetadata:
    source_mac: bytes
    rssi: int | None
    raw_length: int
    physical_frames: int
    reassembled: bool
    received_at: float = 0.0
    raw_sha256: str = ""

@dataclass
class ModemMetrics:
    reconnects: int = 0
    reconfigurations: int = 0
    protocol_errors: int = 0
    inbound_drops: int = 0
    unsolicited_responses: int = 0
    busy_retries: int = 0


class ModemError(IOError):
    def __init__(self, code: int):
        self.code = code
        super().__init__(f"modem error {code:02x}")

class EspNowSerialInterface:
    def __init__(self, device: str, baud: int = 921600, *, channel: int | None = None,
                 public_identity: bytes | None = None,
                 packet_callback: Callable[[bytes], None] | None = None,
                 metadata_callback: Callable[[RxMetadata], None] | None = None):
        if public_identity is not None and len(public_identity) != 64:
            raise ValueError("canonical public identity must be 64 bytes")
        self.device, self.baud = device, baud; self.inbound = queue.Queue(maxsize=32)
        self.channel, self.public_identity = channel, public_identity
        self.packet_callback = packet_callback
        self.metadata_callback = metadata_callback
        self._pending: dict[int, queue.Queue[Frame]] = {}; self._sequence = 0; self._lock = threading.Lock()
        self._write_lock = threading.Lock(); self._reconfigure_lock = threading.Lock(); self._stop = threading.Event()
        self._connected = threading.Event(); self._configured = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True); self._serial = None
        self.metrics = ModemMetrics(); self.hello: bytes | None = None
    def start(self):
        if not self._thread.is_alive(): self._thread.start()
    def close(self):
        self._stop.set(); self._thread.join(2); self._fail_pending(ConnectionError("modem closed"))
    def wait_ready(self, timeout: float = 5) -> bool: return self._configured.wait(timeout)
    def _next(self):
        with self._lock: self._sequence = (self._sequence + 1) & 0xffff; return self._sequence
    def request(self, kind: MessageType, payload: bytes=b"", timeout: float=3) -> Frame:
        if not self._connected.wait(timeout): raise ConnectionError("modem is disconnected")
        sequence = self._next(); response = queue.Queue(maxsize=2)
        with self._lock: self._pending[sequence] = response
        try:
            self._write(Frame(kind, sequence, payload)); result = response.get(timeout=timeout)
            if isinstance(result, BaseException): raise result
            if result.type == MessageType.ERROR:
                raise ModemError(result.payload[0] if len(result.payload) == 1 else 0)
            return result
        finally:
            with self._lock: self._pending.pop(sequence, None)
    def configure(self, channel: int, local_public_identity: bytes):
        if len(local_public_identity) != 64: raise ValueError("canonical public identity must be 64 bytes")
        return self.request(MessageType.CONFIGURE, bytes((channel,)) + local_public_identity)
    def send_packet(self, packet: bytes, *, busy_timeout: float = 1.0):
        if not 1 <= len(packet) <= 500: raise ValueError("RNS packet must be 1..500 bytes")
        deadline = time.monotonic() + busy_timeout
        while True:
            try:
                return self.request(MessageType.PACKET_TX, packet)
            except ModemError as error:
                if error.code != 4 or time.monotonic() >= deadline:
                    raise
                self.metrics.busy_retries += 1
                time.sleep(.01)
    def _write(self, frame):
        if not self._serial: raise ConnectionError("modem is disconnected")
        wire = encode(frame)
        with self._write_lock:
            written = self._serial.write(wire); self._serial.flush()
        if written != len(wire): raise IOError(f"short serial write {written}/{len(wire)}")
    def _deliver(self, frame):
        if frame.type == MessageType.PACKET_RX_META:
            if len(frame.payload) < 12:
                self.metrics.protocol_errors += 1; return
            raw_length = int.from_bytes(frame.payload[7:9], "little")
            if not 1 <= raw_length <= 500 or len(frame.payload) != raw_length + 11:
                self.metrics.protocol_errors += 1; return
            rssi_raw = int.from_bytes(frame.payload[6:7], "little", signed=True)
            packet = frame.payload[11:]
            metadata = RxMetadata(frame.payload[:6], None if rssi_raw == -128 else rssi_raw,
                                  raw_length, frame.payload[9], bool(frame.payload[10] & 0x02),
                                  time.time(), hashlib.sha256(packet).hexdigest())
            if metadata.physical_frames not in (1, 2):
                self.metrics.protocol_errors += 1; return
            if self.metadata_callback is not None:
                try: self.metadata_callback(metadata)
                except Exception: self.metrics.inbound_drops += 1
            frame = Frame(MessageType.PACKET_RX, frame.sequence, packet)
        if frame.type == MessageType.PACKET_RX:
            if not 1 <= len(frame.payload) <= 500:
                self.metrics.protocol_errors += 1; return
            if self.packet_callback is not None:
                try: self.packet_callback(frame.payload)
                except Exception: self.metrics.inbound_drops += 1
            else:
                try: self.inbound.put_nowait(frame.payload)
                except queue.Full: self.metrics.inbound_drops += 1
            return
        with self._lock: response = self._pending.get(frame.sequence)
        if response:
            try: response.put_nowait(frame)
            except queue.Full: pass
        elif frame.type == MessageType.HELLO:
            self.hello = frame.payload
            if frame.sequence == 0 and self.channel is not None and self.public_identity is not None:
                self._configured.clear()
                threading.Thread(target=self._recover_configuration, daemon=True).start()
        else: self.metrics.unsolicited_responses += 1
    def _fail_pending(self, error: BaseException):
        with self._lock: pending = list(self._pending.values())
        for response in pending:
            try: response.put_nowait(error)
            except queue.Full: pass
    def _configure_connection(self):
        hello = self.request(MessageType.HELLO, timeout=2)
        if hello.type != MessageType.HELLO or len(hello.payload) != 15:
            raise IOError("invalid modem HELLO")
        major, capabilities = hello.payload[0], int.from_bytes(hello.payload[2:6], "little")
        maximum = int.from_bytes(hello.payload[6:8], "little")
        if major != 1 or maximum != 500 or capabilities & 0x05 != 0x05:
            raise IOError("incompatible modem capabilities")
        self.hello = hello.payload
        if self.channel is not None and self.public_identity is not None:
            result = self.configure(self.channel, self.public_identity)
            if result.type != MessageType.TX_RESULT: raise IOError("modem rejected configuration")
        self._configured.set()
    def _recover_configuration(self):
        with self._reconfigure_lock:
            if self._stop.is_set() or not self._connected.is_set(): return
            try:
                result = self.configure(self.channel, self.public_identity)
                if result.type != MessageType.TX_RESULT: raise IOError("modem rejected recovery configuration")
                self.metrics.reconfigurations += 1; self._configured.set()
            except Exception:
                self._configured.clear()
    def _run(self):
        import serial
        while not self._stop.is_set():
            try:
                with serial.Serial(self.device, self.baud, timeout=.2) as port:
                    self._serial = port; self._connected.set(); self._configured.clear(); decoder = StreamDecoder()
                    reader = threading.Thread(target=self._read_port, args=(port, decoder), daemon=True)
                    reader.start(); self._configure_connection(); self.metrics.reconnects += 1
                    while not self._stop.is_set():
                        if not reader.is_alive(): raise ConnectionError("serial reader stopped")
                        time.sleep(.1)
            except Exception as error:
                self._fail_pending(ConnectionError(str(error)))
                self._serial = None; self._connected.clear(); self._configured.clear()
                if not self._stop.wait(1): continue
            finally:
                self._serial = None; self._connected.clear(); self._configured.clear()
    def _read_port(self, port, decoder):
        try:
            while not self._stop.is_set() and port.is_open:
                data = port.read(512)
                for frame in decoder.feed(data): self._deliver(frame)
                self.metrics.protocol_errors = decoder.errors
        except Exception:
            return
