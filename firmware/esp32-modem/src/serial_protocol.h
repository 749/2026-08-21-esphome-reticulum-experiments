#pragma once

#include <Arduino.h>

namespace ModemProtocol {
constexpr uint8_t kVersion = 1;
constexpr uint16_t kMaxPacket = 500;
constexpr uint16_t kMaxPayload = 512;
constexpr size_t kHeaderSize = 6;
constexpr size_t kCrcSize = 2;
constexpr size_t kMaxDecoded = kHeaderSize + kMaxPayload + kCrcSize;
constexpr size_t kMaxEncoded = kMaxDecoded + (kMaxDecoded / 254) + 2;

enum class Type : uint8_t { Hello = 1, PacketTx = 2, PacketRx = 3, TxResult = 4,
                             Status = 5, Error = 6, Configure = 7, PeerAdd = 8,
                             PeerRemove = 9, PacketRxMeta = 10 };
enum class Error : uint8_t { Malformed = 1, UnsupportedVersion = 2, UnknownType = 3,
                              QueueFull = 4, UnknownPeer = 5, InvalidPeer = 6 };

struct Frame { Type type; uint16_t sequence; uint16_t length; uint8_t payload[kMaxPayload]; };

inline uint16_t crc16_x25(const uint8_t *data, size_t length) {
  uint16_t crc = 0xffff;
  while (length--) { crc ^= *data++; for (uint8_t b = 0; b < 8; ++b)
    crc = (crc & 1) ? uint16_t((crc >> 1) ^ 0x8408) : uint16_t(crc >> 1); }
  return uint16_t(~crc);
}

inline size_t encode(const Frame &frame, uint8_t *encoded) {
  uint8_t raw[kMaxDecoded];
  raw[0] = kVersion; raw[1] = uint8_t(frame.type); raw[2] = uint8_t(frame.length);
  raw[3] = uint8_t(frame.length >> 8); raw[4] = uint8_t(frame.sequence);
  raw[5] = uint8_t(frame.sequence >> 8);
  memcpy(raw + kHeaderSize, frame.payload, frame.length);
  const uint16_t crc = crc16_x25(raw, kHeaderSize + frame.length);
  raw[kHeaderSize + frame.length] = uint8_t(crc);
  raw[kHeaderSize + frame.length + 1] = uint8_t(crc >> 8);
  const size_t raw_length = kHeaderSize + frame.length + kCrcSize;
  uint8_t *start = encoded; uint8_t *code = encoded++; uint8_t value = 1;
  for (size_t i = 0; i < raw_length; ++i) {
    if (!raw[i]) { *code = value; code = encoded++; value = 1; }
    else { *encoded++ = raw[i]; if (++value == 0xff) { *code = value; code = encoded++; value = 1; } }
  }
  *code = value; *encoded++ = 0; return size_t(encoded - start);
}

inline bool decode(const uint8_t *encoded, size_t encoded_length, Frame &frame) {
  if (!encoded_length || encoded_length > kMaxEncoded) return false;
  uint8_t raw[kMaxDecoded]; size_t in = 0, out = 0;
  while (in < encoded_length) {
    const uint8_t code = encoded[in++]; if (!code || in + code - 1 > encoded_length) return false;
    for (uint8_t n = 1; n < code; ++n) { if (out >= sizeof(raw)) return false; raw[out++] = encoded[in++]; }
    if (code != 0xff && in < encoded_length) { if (out >= sizeof(raw)) return false; raw[out++] = 0; }
  }
  if (out < kHeaderSize + kCrcSize || raw[0] != kVersion) return false;
  const uint16_t length = uint16_t(raw[2]) | (uint16_t(raw[3]) << 8);
  if (length > kMaxPayload || out != kHeaderSize + length + kCrcSize) return false;
  const uint16_t expected = uint16_t(raw[out - 2]) | (uint16_t(raw[out - 1]) << 8);
  if (crc16_x25(raw, out - 2) != expected) return false;
  frame.type = Type(raw[1]); frame.sequence = uint16_t(raw[4]) | (uint16_t(raw[5]) << 8);
  frame.length = length; memcpy(frame.payload, raw + kHeaderSize, length); return true;
}
}  // namespace ModemProtocol
