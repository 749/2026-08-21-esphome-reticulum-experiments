#include <Arduino.h>

#include "espnow_interface.h"
#include "serial_protocol.h"

using ModemProtocol::Frame;
using ModemProtocol::Type;

namespace {
constexpr uint32_t kCapabilities = 0x0000000d;  // MAC_ROLE | BROADCAST_MEDIUM | RX_METADATA
uint8_t serial_in[ModemProtocol::kMaxEncoded]; size_t serial_length = 0;
uint32_t serial_errors = 0;

void send_frame(Type type, uint16_t sequence, const uint8_t *payload, uint16_t length) {
  Frame frame{}; frame.type = type; frame.sequence = sequence; frame.length = length;
  if (length) memcpy(frame.payload, payload, length);
  uint8_t encoded[ModemProtocol::kMaxEncoded]; Serial.write(encoded, ModemProtocol::encode(frame, encoded));
}
void send_error(uint16_t sequence, ModemProtocol::Error error) { const uint8_t p[] = {uint8_t(error)}; send_frame(Type::Error, sequence, p, 1); }
void received_packet(const uint8_t *packet, uint16_t length, const EspNowInterface::RxMetadata &metadata) {
  uint8_t payload[ModemProtocol::kMaxPayload]{};
  memcpy(payload, metadata.source, 6); payload[6] = uint8_t(metadata.rssi);
  payload[7] = uint8_t(length); payload[8] = uint8_t(length >> 8);
  payload[9] = metadata.physical_frames; payload[10] = metadata.reassembled ? 0x02 : 0;
  memcpy(payload + 11, packet, length);
  send_frame(Type::PacketRxMeta, 0, payload, length + 11);
}
EspNowInterface radio(received_packet);
void send_hello(uint16_t sequence = 0) {
  uint8_t p[15] = {1, 0, uint8_t(kCapabilities), uint8_t(kCapabilities >> 8), uint8_t(kCapabilities >> 16), uint8_t(kCapabilities >> 24), 0xf4, 0x01, 1};
  memcpy(p + 9, radio.complete_mac().data(), 6); send_frame(Type::Hello, sequence, p, sizeof(p));
}
void send_status(uint16_t sequence) {
  const auto &m = radio.metrics(); const auto &r = radio.reassembly_metrics(); uint8_t p[56]{};
  const uint32_t values[] = {m.rx_frames,m.rx_packets,m.rx_fragments,m.rx_queue_drop,m.tx_frames,m.tx_packets,m.tx_callback_fail,r.orphan_continuation,r.timeout,r.aborted,r.oversized,r.reserved,ESP.getFreeHeap(),ESP.getMinFreeHeap()};
  for (uint8_t i = 0; i < 14; ++i) memcpy(p + 4 * i, &values[i], 4); send_frame(Type::Status, sequence, p, sizeof(p));
}
void handle(const Frame &frame) {
  if (frame.type == Type::Hello) { send_hello(frame.sequence); return; }
  if (frame.type == Type::Configure) {
    if (frame.length != 65 || !radio.configure(frame.payload[0], frame.payload + 1)) { send_error(frame.sequence, ModemProtocol::Error::Malformed); return; }
    const uint8_t accepted[] = {0}; send_frame(Type::TxResult, frame.sequence, accepted, 1); send_hello(frame.sequence); return;
  }
  if (frame.type == Type::Status) { send_status(frame.sequence); return; }
  if (frame.type != Type::PacketTx || frame.length == 0 || frame.length > 500) { send_error(frame.sequence, ModemProtocol::Error::UnknownType); return; }
  if (!radio.send_packet(frame.payload, frame.length)) { send_error(frame.sequence, ModemProtocol::Error::QueueFull); return; }
  const uint8_t accepted[] = {0}; send_frame(Type::TxResult, frame.sequence, accepted, 1);
}
void service_serial() {
  while (Serial.available()) { const uint8_t byte = uint8_t(Serial.read());
    if (!byte) { Frame frame{}; if (!ModemProtocol::decode(serial_in, serial_length, frame)) ++serial_errors; else handle(frame); serial_length = 0; }
    else if (serial_length < sizeof(serial_in)) serial_in[serial_length++] = byte;
    else { serial_length = 0; ++serial_errors; }
  }
}
}  // namespace

void setup() { Serial.begin(921600); send_hello(); }
void loop() { service_serial(); radio.loop(); }
