"""Version 1 COBS/CRC framing shared with the ESP32 modem."""
from __future__ import annotations

from dataclasses import dataclass
from enum import IntEnum

VERSION = 1
MAX_PACKET = 500
MAX_PAYLOAD = 512

class MessageType(IntEnum):
    HELLO = 1; PACKET_TX = 2; PACKET_RX = 3; TX_RESULT = 4
    STATUS = 5; ERROR = 6; CONFIGURE = 7; PACKET_RX_META = 10

@dataclass(frozen=True)
class Frame:
    type: MessageType
    sequence: int = 0
    payload: bytes = b""

def crc16_x25(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8): crc = (crc >> 1) ^ (0x8408 if crc & 1 else 0)
    return (~crc) & 0xFFFF

def cobs_encode(data: bytes) -> bytes:
    out = bytearray(); code_index = 0; out.append(0); code = 1
    for byte in data:
        if byte == 0:
            out[code_index] = code; code_index = len(out); out.append(0); code = 1
        else:
            out.append(byte); code += 1
            if code == 0xFF: out[code_index] = code; code_index = len(out); out.append(0); code = 1
    out[code_index] = code
    return bytes(out)

def cobs_decode(data: bytes) -> bytes:
    if not data: raise ValueError("empty COBS frame")
    out = bytearray(); at = 0
    while at < len(data):
        code = data[at]; at += 1
        if code == 0 or at + code - 1 > len(data): raise ValueError("invalid COBS frame")
        out.extend(data[at:at + code - 1]); at += code - 1
        if code != 0xFF and at < len(data): out.append(0)
    return bytes(out)

def encode(frame: Frame) -> bytes:
    if not 0 <= frame.sequence <= 0xFFFF or len(frame.payload) > MAX_PAYLOAD: raise ValueError("frame bounds")
    if frame.type in (MessageType.PACKET_TX, MessageType.PACKET_RX) and len(frame.payload) > MAX_PACKET:
        raise ValueError("RNS packet bounds")
    raw = bytes((VERSION, int(frame.type))) + len(frame.payload).to_bytes(2, "little") + frame.sequence.to_bytes(2, "little") + frame.payload
    return cobs_encode(raw + crc16_x25(raw).to_bytes(2, "little")) + b"\0"

def decode(encoded: bytes) -> Frame:
    raw = cobs_decode(encoded)
    if len(raw) < 8: raise ValueError("truncated frame")
    if raw[0] != VERSION: raise ValueError("unsupported protocol version")
    length = int.from_bytes(raw[2:4], "little")
    if length > MAX_PAYLOAD or len(raw) != 8 + length: raise ValueError("invalid payload length")
    if crc16_x25(raw[:-2]) != int.from_bytes(raw[-2:], "little"): raise ValueError("CRC mismatch")
    return Frame(MessageType(raw[1]), int.from_bytes(raw[4:6], "little"), raw[6:-2])

class StreamDecoder:
    MAX_ENCODED = 523
    def __init__(self) -> None:
        self._buffer = bytearray(); self.errors = 0; self._discarding = False
    def feed(self, data: bytes) -> list[Frame]:
        frames = []
        for byte in data:
            if byte:
                if self._discarding: continue
                if len(self._buffer) < self.MAX_ENCODED: self._buffer.append(byte)
                else: self._buffer.clear(); self._discarding = True; self.errors += 1
            elif self._discarding:
                self._discarding = False
            elif self._buffer:
                try: frames.append(decode(bytes(self._buffer)))
                except (ValueError, KeyError): self.errors += 1
                self._buffer.clear()
        return frames
