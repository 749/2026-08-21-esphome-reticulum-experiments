"""Transport-only ESPHome Native API TCP to Reticulum Buffer gateway."""
from __future__ import annotations

import enum
import logging
import socket
import threading
import time
from dataclasses import asdict, dataclass
from typing import Callable

import RNS

CONTROLLER_TO_NODE_STREAM = 7
NODE_TO_CONTROLLER_STREAM = 11
API_MESSAGE_CAPACITY = 2044
API_RECORD_HEADER = 4
DEFAULT_PENDING_BYTES = 8192


class ProtocolError(ValueError):
    pass


def encode_varint(value: int) -> bytes:
    if value < 0:
        raise ValueError("varint cannot be negative")
    out = bytearray()
    while value > 0x7F:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


def _take_varint(data: bytearray, offset: int) -> tuple[int, int] | None:
    value = 0
    for index in range(5):
        position = offset + index
        if position >= len(data):
            return None
        byte = data[position]
        value |= (byte & 0x7F) << (index * 7)
        if not byte & 0x80:
            return value, position + 1
    raise ProtocolError("Native API varint exceeds five bytes")


def encode_tcp_frame(message_type: int, body: bytes) -> bytes:
    """Encode one ordinary plaintext ESPHome Native API frame."""
    return b"\x00" + encode_varint(len(body)) + encode_varint(message_type) + body


def encode_buffer_record(message_type: int, body: bytes) -> bytes:
    if len(body) > API_MESSAGE_CAPACITY or not 0 <= message_type <= 0xFFFF:
        raise ProtocolError("Native API record exceeds Buffer carrier bounds")
    return len(body).to_bytes(2, "little") + message_type.to_bytes(2, "little") + body


class TCPFrameDecoder:
    """Incremental, bounded decoder for plaintext Native API stream frames."""

    def __init__(self, maximum_body: int = API_MESSAGE_CAPACITY,
                 maximum_pending: int = DEFAULT_PENDING_BYTES):
        self.maximum_body = maximum_body
        self.maximum_pending = maximum_pending
        self.buffer = bytearray()

    def feed(self, data: bytes) -> list[tuple[int, bytes]]:
        if len(self.buffer) + len(data) > self.maximum_pending:
            raise ProtocolError("Native API receive buffer limit exceeded")
        self.buffer.extend(data)
        frames = []
        while self.buffer:
            if self.buffer[0] != 0:
                raise ProtocolError("only plaintext ESPHome Native API is supported")
            length_result = _take_varint(self.buffer, 1)
            if length_result is None:
                break
            length, offset = length_result
            if length > self.maximum_body:
                raise ProtocolError(f"Native API body {length} exceeds {self.maximum_body}")
            type_result = _take_varint(self.buffer, offset)
            if type_result is None:
                break
            message_type, offset = type_result
            if message_type > 0xFFFF:
                raise ProtocolError("Native API message type exceeds Buffer record field")
            end = offset + length
            if len(self.buffer) < end:
                break
            frames.append((message_type, bytes(self.buffer[offset:end])))
            del self.buffer[:end]
        return frames


class BufferRecordDecoder:
    """Incremental, bounded decoder for the embedded Buffer record stream."""

    def __init__(self, maximum_body: int = API_MESSAGE_CAPACITY):
        self.maximum_body = maximum_body
        self.buffer = bytearray()

    def feed(self, data: bytes) -> list[tuple[int, bytes]]:
        if len(self.buffer) + len(data) > self.maximum_body + API_RECORD_HEADER:
            raise ProtocolError("Buffer API receive limit exceeded")
        self.buffer.extend(data)
        frames = []
        while len(self.buffer) >= API_RECORD_HEADER:
            length = int.from_bytes(self.buffer[:2], "little")
            message_type = int.from_bytes(self.buffer[2:4], "little")
            if length > self.maximum_body:
                raise ProtocolError(f"Buffer API body {length} exceeds {self.maximum_body}")
            end = API_RECORD_HEADER + length
            if len(self.buffer) < end:
                break
            frames.append((message_type, bytes(self.buffer[4:end])))
            del self.buffer[:end]
        return frames


class NodeState(enum.Enum):
    OFFLINE = "offline"
    LISTENING = "listening"
    LINK_CONNECTING = "link_connecting"
    ACTIVE = "active"
    CLOSING = "closing"


@dataclass(frozen=True)
class GatewayNodeConfig:
    name: str
    public_key: bytes
    listen_host: str
    listen_port: int
    link_timeout: float = 45.0
    write_stall_timeout: float = 30.0
    pending_bytes: int = DEFAULT_PENDING_BYTES

    @classmethod
    def from_dict(cls, value: dict) -> "GatewayNodeConfig":
        allowed = {"name", "public_key", "listen_host", "listen_port", "link_timeout",
                   "write_stall_timeout", "pending_bytes"}
        unknown = set(value) - allowed
        if unknown:
            raise ValueError(f"unknown node configuration keys: {sorted(unknown)}")
        key = bytes.fromhex(value["public_key"])
        if len(key) != 64:
            raise ValueError("node public_key must be exactly 64 bytes (128 hex characters)")
        port = int(value["listen_port"])
        pending = int(value.get("pending_bytes", DEFAULT_PENDING_BYTES))
        if not 1 <= port <= 65535 or not API_MESSAGE_CAPACITY + 4 <= pending <= 1 << 20:
            raise ValueError("node listen_port or pending_bytes is outside allowed bounds")
        return cls(str(value["name"]), key, str(value.get("listen_host", "0.0.0.0")), port,
                   float(value.get("link_timeout", 45)), float(value.get("write_stall_timeout", 30)), pending)


@dataclass
class NodeMetrics:
    tcp_connections_accepted: int = 0
    tcp_connections_rejected: int = 0
    active_sessions: int = 0
    link_establishments: int = 0
    link_failures: int = 0
    bytes_ha_to_reticulum: int = 0
    bytes_reticulum_to_ha: int = 0
    buffer_writes: int = 0
    buffer_reads: int = 0
    reconnects: int = 0
    backpressure_events: int = 0
    bounded_buffer_overflows: int = 0
    last_error: str = ""


class _ByteQueue:
    """A bounded byte-counted queue which closes the session on overflow."""

    def __init__(self, limit: int):
        self.limit = limit
        self.items: list[bytes] = []
        self.size = 0
        self.closed = False
        self.condition = threading.Condition()

    def put(self, data: bytes) -> bool:
        with self.condition:
            if self.closed or self.size + len(data) > self.limit:
                return False
            self.items.append(data)
            self.size += len(data)
            self.condition.notify()
            return True

    def get(self) -> bytes | None:
        with self.condition:
            while not self.items and not self.closed:
                self.condition.wait(.5)
            if not self.items:
                return None
            data = self.items.pop(0)
            self.size -= len(data)
            return data

    def close(self) -> None:
        with self.condition:
            self.closed = True
            self.condition.notify_all()


class GatewaySession:
    def __init__(self, node: "GatewayNode", client: socket.socket, session_id: int):
        self.node, self.client = node, client
        self.session_id = session_id
        self.started_at = time.monotonic()
        self.stop = threading.Event()
        self.established = threading.Event()
        self.link = self.reader = self.writer = None
        self.channel = None
        self.buffer_decoder = BufferRecordDecoder()
        self.outbound = _ByteQueue(node.config.pending_bytes)
        self.close_lock = threading.Lock()

    def _trace(self, event: str, **values) -> None:
        fields = " ".join(f"{key}={value}" for key, value in values.items())
        self.node.log.info("TRACE session=%d elapsed_ms=%.3f event=%s%s",
                           self.session_id, (time.monotonic() - self.started_at) * 1000,
                           event, f" {fields}" if fields else "")

    def run(self) -> None:
        sender = None
        try:
            self._trace("link_create_begin")
            identity = RNS.Identity(False)
            identity.load_public_key(self.node.config.public_key)
            if identity.pub is None:
                raise RuntimeError("could not load configured node public key")
            destination = RNS.Destination(identity, RNS.Destination.OUT, RNS.Destination.SINGLE,
                                          "esphome", "api")
            self.link = RNS.Link(destination, established_callback=self._established,
                                 closed_callback=self._link_closed)
            self._trace("link_request_created")
            if not self.established.wait(self.node.config.link_timeout):
                self.node.metrics.link_failures += 1
                raise TimeoutError("Reticulum Link establishment timed out")
            sender = threading.Thread(target=self._tcp_sender, name=f"gateway-{self.node.config.name}-tx",
                                      daemon=True)
            sender.start()
            self._tcp_reader()
        except Exception as error:
            self.node._record_error(error)
        finally:
            self.close()
            if sender is not None:
                sender.join(2)

    def _established(self, link) -> None:
        if self.stop.is_set() or link is not self.link:
            link.teardown()
            return
        self.channel = link.get_channel()
        self.reader = RNS.RawChannelReader(NODE_TO_CONTROLLER_STREAM, self.channel)
        self.writer = RNS.RawChannelWriter(CONTROLLER_TO_NODE_STREAM, self.channel)
        self.reader.add_ready_callback(self._buffer_ready)
        self._trace("link_active_buffer_open", rtt_ms=f"{link.rtt * 1000:.3f}",
                    channel_mdu=self.channel.mdu, writer_mdu=self.writer._mdu)
        self.node.metrics.link_establishments += 1
        if self.node.metrics.link_establishments > 1:
            self.node.metrics.reconnects += 1
        self.node._set_state(NodeState.ACTIVE)
        self.established.set()

    def _link_closed(self, link) -> None:
        if link is self.link and not self.stop.is_set():
            self._trace("link_closed", status=getattr(link, "status", "unknown"))
            self.node.metrics.link_failures += 1
            self.node._record_error(ConnectionError("Reticulum Link closed"))
            self.stop.set()
            self.outbound.close()
            try:
                self.client.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def _buffer_ready(self, _count: int) -> None:
        try:
            while not self.stop.is_set():
                block = bytearray(512)
                count = self.reader.readinto(block)
                if not count:
                    break
                self.node.metrics.buffer_reads += 1
                self._trace("buffer_read", bytes=count, channel_pending=len(self.channel._tx_ring),
                            channel_window=self.channel.window)
                for message_type, body in self.buffer_decoder.feed(block[:count]):
                    self._trace("buffer_record_rx", type=message_type, body=len(body))
                    frame = encode_tcp_frame(message_type, body)
                    if not self.outbound.put(frame):
                        self.node.metrics.bounded_buffer_overflows += 1
                        raise BufferError("Reticulum-to-TCP pending buffer overflow")
        except Exception as error:
            self.node._record_error(error)
            self.stop.set()
            self.outbound.close()
            try:
                self.client.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def _tcp_sender(self) -> None:
        try:
            while not self.stop.is_set():
                data = self.outbound.get()
                if data is None:
                    return
                self.client.sendall(data)
                self.node.metrics.bytes_reticulum_to_ha += len(data)
                self._trace("tcp_frame_tx", bytes=len(data))
        except OSError as error:
            if not self.stop.is_set():
                self.node._record_error(error)
            self.stop.set()

    def _write_buffer(self, data: bytes) -> None:
        offset = 0
        deadline = time.monotonic() + self.node.config.write_stall_timeout
        while offset < len(data) and not self.stop.is_set():
            accepted = self.writer.write(data[offset:])
            if accepted:
                self._trace("buffer_write", accepted=accepted, remaining=len(data) - offset - accepted,
                            channel_pending=len(self.channel._tx_ring), channel_window=self.channel.window)
                offset += accepted
                self.node.metrics.buffer_writes += 1
                deadline = time.monotonic() + self.node.config.write_stall_timeout
            else:
                self.node.metrics.backpressure_events += 1
                if time.monotonic() >= deadline:
                    self._trace("buffer_write_timeout", remaining=len(data) - offset,
                                channel_pending=len(self.channel._tx_ring), channel_window=self.channel.window)
                    raise TimeoutError("Reticulum Buffer write stalled")
                time.sleep(.01)
        if offset != len(data):
            raise ConnectionError("session closed during Buffer write")

    def _tcp_reader(self) -> None:
        decoder = TCPFrameDecoder(maximum_pending=self.node.config.pending_bytes)
        self.client.settimeout(.5)
        while not self.stop.is_set():
            try:
                data = self.client.recv(4096)
            except socket.timeout:
                continue
            if not data:
                return
            self.node.metrics.bytes_ha_to_reticulum += len(data)
            for message_type, body in decoder.feed(data):
                self._trace("tcp_record_rx", type=message_type, body=len(body))
                self._write_buffer(encode_buffer_record(message_type, body))

    def close(self) -> None:
        with self.close_lock:
            if self.stop.is_set() and self.client.fileno() < 0:
                return
            self.stop.set()
            self._trace("session_close")
            self.outbound.close()
            self.node._set_state(NodeState.CLOSING)
            try:
                self.client.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.client.close()
            link, self.link = self.link, None
            if link is not None and getattr(link, "status", None) != RNS.Link.CLOSED:
                try:
                    link.teardown()
                except Exception:
                    pass


class GatewayNode:
    def __init__(self, config: GatewayNodeConfig, *, socket_factory: Callable = socket.socket):
        self.config = config
        self.metrics = NodeMetrics()
        self.state = NodeState.OFFLINE
        self.socket_factory = socket_factory
        self.listener = None
        self.session: GatewaySession | None = None
        self.stop_event = threading.Event()
        self.lock = threading.Lock()
        self.thread = None
        self.next_session_id = 1
        self.log = logging.getLogger(f"gateway.node.{config.name}")

    def _set_state(self, state: NodeState) -> None:
        with self.lock:
            self.state = state

    def _record_error(self, error: Exception) -> None:
        self.metrics.last_error = f"{type(error).__name__}: {error}"
        self.log.warning("%s", self.metrics.last_error)

    def start(self) -> None:
        self.listener = self.socket_factory(socket.AF_INET, socket.SOCK_STREAM)
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind((self.config.listen_host, self.config.listen_port))
        self.listener.listen(4)
        self.listener.settimeout(.5)
        self.thread = threading.Thread(target=self._accept_loop, name=f"gateway-{self.config.name}", daemon=True)
        self.thread.start()
        self._set_state(NodeState.LISTENING)
        self.log.info("listening on %s:%d", self.config.listen_host, self.config.listen_port)

    def _accept_loop(self) -> None:
        while not self.stop_event.is_set():
            try:
                client, peer = self.listener.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            with self.lock:
                if self.session is not None:
                    self.metrics.tcp_connections_rejected += 1
                    client.close()
                    continue
                self.metrics.tcp_connections_accepted += 1
                self.metrics.active_sessions = 1
                self.state = NodeState.LINK_CONNECTING
                session_id = self.next_session_id
                self.next_session_id += 1
                self.session = GatewaySession(self, client, session_id)
            self.log.info("accepted Native API client %s", peer)
            self.session.run()
            with self.lock:
                self.session = None
                self.metrics.active_sessions = 0
                if not self.stop_event.is_set():
                    self.state = NodeState.LISTENING

    def stop(self) -> None:
        self.stop_event.set()
        session = self.session
        if session is not None:
            session.close()
        if self.listener is not None:
            self.listener.close()
        if self.thread is not None:
            self.thread.join(3)
        self._set_state(NodeState.OFFLINE)

    def snapshot(self) -> dict:
        result = asdict(self.metrics)
        result["name"] = self.config.name
        result["state"] = self.state.value
        return result


class NativeAPIGateway:
    def __init__(self, nodes: list[GatewayNodeConfig]):
        if not nodes:
            raise ValueError("at least one gateway node is required")
        endpoints = {(node.listen_host, node.listen_port) for node in nodes}
        if len(endpoints) != len(nodes) or len({node.name for node in nodes}) != len(nodes):
            raise ValueError("node names and listen endpoints must be unique")
        self.nodes = [GatewayNode(node) for node in nodes]

    def start(self) -> None:
        RNS.RawChannelWriter.COMPRESSION_TRIES = 1
        started = []
        try:
            for node in self.nodes:
                node.start()
                started.append(node)
        except Exception:
            for node in reversed(started):
                node.stop()
            raise

    def stop(self) -> None:
        for node in self.nodes:
            node.stop()

    def snapshots(self) -> list[dict]:
        return [node.snapshot() for node in self.nodes]
