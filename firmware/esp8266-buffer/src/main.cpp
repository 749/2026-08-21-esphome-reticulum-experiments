#include <Arduino.h>
#include <microReticulum.h>
#include <microStore/Adapters/NoopFileSystem.h>

#include "../../../src/mac_role_espnow_interface.h"

#include <algorithm>
#include <memory>

namespace {
constexpr uint16_t LINUX_TO_NODE = 7;
constexpr uint16_t NODE_TO_LINUX = 11;
constexpr size_t IO_CHUNK = 192;
constexpr size_t READER_CAPACITY = 8192;
constexpr uint32_t ANNOUNCE_INTERVAL_MS = 3000;

#if BUFFER_NODE_VARIANT == 2
constexpr uint8_t NODE_PRIVATE[64] = {
    0x18,0x73,0x4c,0x91,0x55,0xd0,0x2e,0xa8,0x3c,0x76,0xf9,0x14,0xb2,0x40,0x6d,0x8e,
    0x27,0xc1,0x5a,0xe3,0x09,0x84,0x36,0xbf,0x71,0x0c,0xd9,0x42,0x6e,0xf5,0x13,0xa7,
    0x6a,0x2f,0x89,0xc4,0x10,0xed,0x57,0x3b,0x92,0x46,0xb8,0x05,0xdf,0x71,0x2c,0x9e,
    0x34,0xfa,0x68,0x1d,0xa3,0x4b,0xce,0x75,0x08,0x96,0xe2,0x5c,0xb1,0x3f,0xd4,0x70};
constexpr uint8_t NODE_PUBLIC[64] = {
    0x81,0x64,0x91,0xa0,0x44,0xf0,0x14,0x01,0x2f,0x17,0xc0,0xbb,0x59,0x32,0x3f,0x46,
    0x76,0x02,0x4e,0xa2,0x1e,0x0d,0x2b,0xb0,0x00,0xc4,0x3a,0x6f,0x4f,0xed,0xd4,0x1c,
    0x1b,0xf2,0xe6,0xd4,0xcb,0xf9,0x1c,0x7d,0x79,0x18,0xb3,0xc1,0x52,0x28,0x59,0xfb,
    0x68,0x3d,0x29,0x90,0x06,0xd8,0xc9,0x59,0x15,0xb9,0x05,0xc2,0x2e,0x49,0x5f,0x08};
#else
constexpr uint8_t NODE_PRIVATE[64] = {
    0x42,0x1d,0xa7,0x63,0x0e,0x95,0xc8,0x34,0xf1,0x56,0x29,0xbb,0x7c,0x08,0xde,0x91,
    0x13,0xe5,0x4a,0x76,0x9f,0x20,0xc3,0x5b,0x88,0x0a,0xd4,0x6e,0xb2,0x37,0x59,0xfc,
    0x6c,0x81,0x25,0xed,0x40,0x97,0x3a,0xb6,0x0d,0xf8,0x52,0x1b,0xa4,0x79,0xce,0x33,
    0x95,0x47,0xe0,0x6a,0x18,0xbd,0x72,0x04,0xdb,0x2f,0x84,0x51,0xaa,0x39,0x67,0xf3};
constexpr uint8_t NODE_PUBLIC[64] = {
    0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,
    0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,
    0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,
    0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};
#endif

microStore::Adapters::NoopFileSystem filesystem;
RNS::Reticulum reticulum(RNS::Type::NONE);
RNS::Identity identity(RNS::Type::NONE);
RNS::Destination destination(RNS::Type::NONE);
RNS::Link active_link(RNS::Type::NONE);
RNS::Channel channel(RNS::Type::NONE);
std::unique_ptr<RNS::RawChannelReader> reader;
std::unique_ptr<RNS::RawChannelWriter> writer;
MacRoleEspNowInterface radio("espnow-buffer", 1, 1);

uint8_t pending[IO_CHUNK]{};
size_t pending_size = 0;
size_t pending_offset = 0;
uint32_t minimum_heap = UINT32_MAX;
uint32_t bytes_received = 0;
uint32_t bytes_sent = 0;
uint32_t link_count = 0;
uint32_t disconnect_count = 0;
uint32_t last_announce_ms = 0;

void print_heap(const char *phase) {
  minimum_heap = std::min(minimum_heap, ESP.getFreeHeap());
  Serial.printf("METRIC,buffer_heap,phase=%s,free=%u,min=%u,largest=%u,fragmentation=%u\n",
                phase, ESP.getFreeHeap(), minimum_heap, ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation());
}

void link_closed(RNS::Link &) {
  reader.reset();
  writer.reset();
  channel = RNS::Channel(RNS::Type::NONE);
  active_link = RNS::Link(RNS::Type::NONE);
  pending_size = pending_offset = 0;
  ++disconnect_count;
  Serial.printf("EVENT,buffer_link_closed,count=%lu\n", (unsigned long) disconnect_count);
  print_heap("link_closed");
}

void link_established(RNS::Link &link) {
  if (active_link) active_link.teardown();
  active_link = link;
  active_link.set_link_closed_callback(link_closed);
  channel = active_link.get_channel();
  reader = RNS::Buffer::create_reader(LINUX_TO_NODE, channel, {}, READER_CAPACITY);
  writer = RNS::Buffer::create_writer(NODE_TO_LINUX, channel);
  ++link_count;
  Serial.printf("EVENT,buffer_link_established,count=%lu,mdu=%u\n",
                (unsigned long) link_count, writer->mdu());
  print_heap("buffer_ready");
}

void pump_echo() {
  if (!reader || !writer) return;
  if (pending_offset == pending_size && reader->available()) {
    pending_size = reader->read(pending, std::min(IO_CHUNK, reader->available()));
    pending_offset = 0;
    bytes_received += pending_size;
  }
  // Channel readiness describes its Link/window, while this cooperative
  // ESP-NOW interface can still be completing the proof for the inbound
  // Channel packet. Wait for that physical send before offering the echo.
  if (pending_offset < pending_size && !radio.busy()) {
    const size_t accepted = writer->write(pending + pending_offset, pending_size - pending_offset);
    pending_offset += accepted;
    bytes_sent += accepted;
  }
  if (reader->closed() && reader->error() != RNS::RawChannelReader::NONE) {
    Serial.printf("EVENT,buffer_reader_error,error=%u\n", unsigned(reader->error()));
    active_link.teardown();
  }
}
}  // namespace

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println();
  minimum_heap = ESP.getFreeHeap();
  RNS::Utilities::OS::register_filesystem(filesystem);
  reticulum = RNS::Reticulum();
  identity = RNS::Identity(false);
  const bool identity_ok = identity.load_private_key(RNS::Bytes(NODE_PRIVATE, 64), RNS::Bytes(NODE_PUBLIC, 64));
  const bool radio_ok = identity_ok && radio.configure_broadcast(identity.get_public_key()) && radio.start();
  RNS::Transport::identity(identity);
  RNS::Transport::register_interface(radio.interface());
  RNS::Reticulum::transport_enabled(false);
  reticulum.start();
  destination = RNS::Destination(identity, RNS::Type::Destination::IN,
                                 RNS::Type::Destination::SINGLE, "esphome", "buffer");
  destination.set_link_established_callback(link_established);
  destination.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
  Serial.printf("IDENTITY,buffer,public=%s,destination=%s\n",
                identity.get_public_key().toHex().c_str(), destination.hash().toHex().c_str());
  Serial.printf("METRIC,buffer_boot,%u\n", identity_ok && radio_ok);
  print_heap("boot");
  last_announce_ms = millis() - ANNOUNCE_INTERVAL_MS;
}

void loop() {
  radio.poll();
  reticulum.loop();
  pump_echo();
  minimum_heap = std::min(minimum_heap, ESP.getFreeHeap());
  if (!active_link && uint32_t(millis() - last_announce_ms) >= ANNOUNCE_INTERVAL_MS) {
    destination.announce(RNS::bytesFromString("buffer"));
    last_announce_ms = millis();
  }
  static uint32_t last_metric_ms = 0;
  if (active_link && uint32_t(millis() - last_metric_ms) >= 5000) {
    Serial.printf("METRIC,buffer_traffic,rx=%lu,tx=%lu,pending=%u,channel_pending=%u\n",
                  (unsigned long) bytes_received, (unsigned long) bytes_sent,
                  unsigned(pending_size - pending_offset), unsigned(channel.pending()));
    print_heap("traffic");
    last_metric_ms = millis();
  }
  delay(1);
}
