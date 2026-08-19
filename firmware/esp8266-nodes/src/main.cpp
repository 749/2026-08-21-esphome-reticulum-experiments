#include <Arduino.h>
#include <EEPROM.h>
#include <microReticulum.h>
#include <microStore/Adapters/NoopFileSystem.h>

#include "../../../src/mac_role_espnow_interface.h"

namespace {
constexpr uint8_t kChannel = 1;
constexpr uint8_t kMaxAttempts = 7;
constexpr uint32_t kProofTimeoutSeconds = 3;
constexpr uint32_t kAnnounceIntervalMs = 300000;
constexpr uint32_t kBootMagic = 0x524e5342;
constexpr uint8_t kGatewayPublic[64] = {
  0xbf,0x9a,0x83,0xa9,0x3e,0x8b,0x7d,0x55,0x71,0x55,0x48,0x58,0x76,0x79,0x9c,0x30,
  0x21,0xef,0x96,0x75,0xc7,0x69,0xfa,0x89,0xf2,0xc7,0x9e,0xf1,0xec,0x21,0x35,0x31,
  0xe1,0xfc,0x43,0x4b,0xfb,0x89,0x48,0x83,0x37,0x7d,0x08,0xa7,0xc0,0xe1,0x4d,0x64,
  0x82,0x80,0x5d,0x3d,0xed,0x8c,0xc2,0x50,0xe9,0x37,0x5c,0x3f,0xc4,0xa5,0xbc,0x02};
constexpr uint8_t kLeafAPublic[64] = {
  0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,
  0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,
  0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,
  0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};
constexpr uint8_t kLeafBPublic[64] = {
  0x81,0x64,0x91,0xa0,0x44,0xf0,0x14,0x01,0x2f,0x17,0xc0,0xbb,0x59,0x32,0x3f,0x46,
  0x76,0x02,0x4e,0xa2,0x1e,0x0d,0x2b,0xb0,0x00,0xc4,0x3a,0x6f,0x4f,0xed,0xd4,0x1c,
  0x1b,0xf2,0xe6,0xd4,0xcb,0xf9,0x1c,0x7d,0x79,0x18,0xb3,0xc1,0x52,0x28,0x59,0xfb,
  0x68,0x3d,0x29,0x90,0x06,0xd8,0xc9,0x59,0x15,0xb9,0x05,0xc2,0x2e,0x49,0x5f,0x08};

// Test identities are intentionally stable across reflashes. They are unique
// to these two physical roles and are not gateway credentials.
#if NODE_TRANSPORT_RELAY
constexpr char kRoleName[] = "relay";
constexpr uint8_t kRoleCode = 1;
constexpr uint8_t kPrivate[64] = {
  0xa0,0x2a,0xe0,0x73,0xed,0xf4,0xca,0xc1,0x3a,0x02,0x81,0x9c,0x2d,0xea,0xf7,0x6a,
  0xf2,0x98,0x98,0x43,0x35,0xfe,0x16,0x5c,0xd0,0xe2,0x7c,0xea,0xf4,0x97,0x57,0x67,
  0x6f,0x41,0x9f,0x11,0xfe,0x42,0x49,0x8f,0x32,0x5b,0xa0,0xca,0xf7,0x75,0x4e,0x2f,
  0x95,0xe8,0xd6,0x2c,0xec,0x25,0x3c,0x75,0xbc,0x2e,0xad,0x51,0x50,0x5f,0xba,0x66};
constexpr uint8_t kPublic[64] = {
  0x26,0xeb,0x78,0x0f,0x9c,0x38,0x8c,0x0e,0xce,0x7a,0xb7,0x29,0x2f,0x9e,0x34,0x87,
  0x94,0x46,0xa6,0x12,0xb3,0xc1,0x94,0x82,0x4d,0x82,0xcd,0xac,0x01,0x00,0xdf,0x40,
  0xaf,0xab,0x7c,0xc1,0xe6,0x72,0xf4,0xbf,0x25,0xee,0x4a,0xba,0x5b,0x1f,0xd7,0x4d,
  0x7f,0x02,0x78,0x78,0x95,0x6f,0x87,0x02,0x24,0x66,0xa5,0x43,0x54,0x4e,0xec,0x74};
#else
constexpr char kRoleName[] = "leaf";
constexpr uint8_t kRoleCode = 2;
constexpr uint8_t kPrivate[64] = {
  0x42,0x1d,0xa7,0x63,0x0e,0x95,0xc8,0x34,0xf1,0x56,0x29,0xbb,0x7c,0x08,0xde,0x91,
  0x13,0xe5,0x4a,0x76,0x9f,0x20,0xc3,0x5b,0x88,0x0a,0xd4,0x6e,0xb2,0x37,0x59,0xfc,
  0x6c,0x81,0x25,0xed,0x40,0x97,0x3a,0xb6,0x0d,0xf8,0x52,0x1b,0xa4,0x79,0xce,0x33,
  0x95,0x47,0xe0,0x6a,0x18,0xbd,0x72,0x04,0xdb,0x2f,0x84,0x51,0xaa,0x39,0x67,0xf3};
constexpr uint8_t kPublic[64] = {
  0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,
  0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,
  0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,
  0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};
#endif

struct BootRecord { uint32_t magic; uint32_t count; };
microStore::Adapters::NoopFileSystem filesystem;
RNS::Reticulum reticulum(RNS::Type::NONE);
RNS::Identity identity(RNS::Type::NONE), controller(RNS::Type::NONE);
RNS::Destination diagnostic_in(RNS::Type::NONE), traffic_in(RNS::Type::NONE);
RNS::Destination diagnostic_out(RNS::Type::NONE), traffic_out(RNS::Type::NONE);
RNS::Packet active_packet(RNS::Type::NONE);
RNS::PacketReceipt active_receipt(RNS::Type::NONE);
RNS::Bytes active_raw;
MacRoleEspNowInterface radio("espnow-node", kChannel, 1);

uint32_t boot_count = 0, minimum_heap = UINT32_MAX;
uint32_t application_dispatch = 0, proofs_generated = 0, logical_packets_sent = 0;
uint32_t application_packets_received = 0, retry_exhaustion = 0;
uint32_t duplicate_application_dispatch = 0, allocation_failures = 0;
uint32_t last_announce_ms = 0, active_transaction = 0, retry_at_ms = 0;
uint8_t active_attempt = 0;
bool transport_started = false, espnow_started = false, controller_known = false;
bool response_pending = false, waiting_for_proof = false, retry_pending = false;
uint16_t pending_length = 0;
uint8_t pending_payload[RNS::Type::Packet::ENCRYPTED_MDU]{};
uint32_t recent_transactions[32]{};
uint8_t recent_count = 0, recent_next = 0;

void put_u16(uint8_t *out, uint16_t value) { out[0] = value; out[1] = value >> 8; }
void put_u32(uint8_t *out, uint32_t value) {
  out[0] = value; out[1] = value >> 8; out[2] = value >> 16; out[3] = value >> 24;
}
uint32_t get_u32(const uint8_t *in) {
  return uint32_t(in[0]) | uint32_t(in[1]) << 8 | uint32_t(in[2]) << 16 | uint32_t(in[3]) << 24;
}

uint32_t load_boot_count() {
  EEPROM.begin(sizeof(BootRecord));
  BootRecord record{}; EEPROM.get(0, record);
  if (record.magic != kBootMagic) record = {kBootMagic, 0};
  ++record.count; EEPROM.put(0, record); EEPROM.commit(); EEPROM.end();
  return record.count;
}

bool remember_transaction(uint32_t transaction) {
  for (uint8_t i = 0; i < recent_count; ++i)
    if (recent_transactions[i] == transaction) return false;
  recent_transactions[recent_next] = transaction;
  recent_next = (recent_next + 1) % 32;
  if (recent_count < 32) ++recent_count;
  return true;
}

void arm_receipt(const RNS::PacketReceipt &receipt) {
  active_receipt = receipt; active_receipt.set_timeout(kProofTimeoutSeconds);
  active_receipt.set_delivery_handler([](const RNS::PacketReceipt &) {
    waiting_for_proof = false; retry_pending = false;
  });
  active_receipt.set_timeout_handler([](const RNS::PacketReceipt &) {
    if (active_attempt < kMaxAttempts) {
      retry_at_ms = millis() + 100 + ((active_transaction * 17U + active_attempt * 31U) % 41U);
      retry_pending = true;
    } else {
      waiting_for_proof = false; retry_pending = false; ++retry_exhaustion;
    }
  });
}

bool send_pending() {
  if (!controller_known || !response_pending || waiting_for_proof || radio.busy()) return false;
  const bool traffic = !memcmp(pending_payload, "TRS1", 4);
  active_packet = RNS::Packet(traffic ? traffic_out : diagnostic_out,
                              RNS::Bytes(pending_payload, pending_length));
  active_packet.pack();
  if (!active_packet.raw()) { ++allocation_failures; response_pending = false; return false; }
  active_raw = active_packet.raw(); active_attempt = 1;
  active_transaction = pending_length >= 12 && !traffic ? get_u32(pending_payload + 8) : get_u32(pending_payload + 4);
  const auto receipt = active_packet.receipt_send();
  if (!receipt) { ++allocation_failures; response_pending = false; return false; }
  arm_receipt(receipt); waiting_for_proof = true; response_pending = false; ++logical_packets_sent;
  return true;
}

void queue_status(uint32_t transaction) {
  minimum_heap = std::min(minimum_heap, ESP.getFreeHeap());
  auto diagnostics = radio.diagnostics();
  uint32_t values[] = {
    boot_count, millis(), ESP.getFreeHeap(), minimum_heap, ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation(),
    transport_started, espnow_started, diagnostics.rx_packets, RNS::Transport::packets_considered(),
    RNS::Transport::packets_forwarded(), RNS::Transport::packets_locally_consumed(), diagnostics.tx_packets,
    diagnostics.rx_complete, diagnostics.tx_complete, diagnostics.rx_start, diagnostics.tx_start,
    diagnostics.rx_continuation, diagnostics.tx_continuation, diagnostics.successful_reassemblies,
    diagnostics.reassembly_timeout, diagnostics.orphan_continuations, diagnostics.queue_drops,
    diagnostics.queue_high_water, uint32_t(RNS::Transport::new_path_table().size()),
    uint32_t(RNS::Transport::reverse_table().size()), RNS::Transport::announces_received(),
    application_dispatch, proofs_generated, logical_packets_sent, application_packets_received,
    retry_exhaustion, duplicate_application_dispatch, RNS::Transport::duplicate_packet_suppressed(),
    boot_count, diagnostics.callback_negative + diagnostics.callback_timeout,
    diagnostics.slot_exhausted, allocation_failures
  };
  memcpy(pending_payload, "RDS1", 4); pending_payload[4] = 1; pending_payload[5] = kRoleCode;
  put_u16(pending_payload + 6, sizeof(values) / sizeof(values[0])); put_u32(pending_payload + 8, transaction);
  for (uint16_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) put_u32(pending_payload + 12 + i * 4, values[i]);
  pending_length = 12 + sizeof(values); response_pending = true;
}

void configure_controller(const uint8_t *public_key) {
  controller = RNS::Identity(false);
  controller.load_public_key(RNS::Bytes(public_key, 64));
  controller_known = static_cast<bool>(controller);
  if (controller_known) {
    diagnostic_out = RNS::Destination(controller, RNS::Type::Destination::OUT,
        RNS::Type::Destination::SINGLE, "relay", "diagnostics");
    traffic_out = RNS::Destination(controller, RNS::Type::Destination::OUT,
        RNS::Type::Destination::SINGLE, "relay", "traffic");
  }
}

void diagnostic_received(const RNS::Bytes &data, const RNS::Packet &) {
  ++application_packets_received; ++application_dispatch; ++proofs_generated;
  if (data.size() != 72 || memcmp(data.data(), "RDQ1", 4)) return;
  configure_controller(data.data() + 8);
  if (controller_known) queue_status(get_u32(data.data() + 4));
}

void traffic_received(const RNS::Bytes &data, const RNS::Packet &) {
  ++application_packets_received; ++proofs_generated;
  if (kRoleCode != 2 || (data.size() != 8 && data.size() != 383) || memcmp(data.data(), "TRQ1", 4)) return;
  const uint32_t transaction = get_u32(data.data() + 4);
  if (!remember_transaction(transaction)) { ++duplicate_application_dispatch; return; }
  ++application_dispatch;
  pending_length = data.size() == 8 ? 383 : 8;
  memcpy(pending_payload, "TRS1", 4); put_u32(pending_payload + 4, transaction);
  for (uint16_t i = 8; i < pending_length; ++i) pending_payload[i] = uint8_t(i * 17U + transaction);
  response_pending = true;
}

void announce_destinations() {
  diagnostic_in.announce(RNS::bytesFromString(kRoleName));
  if (kRoleCode == 2) traffic_in.announce(RNS::bytesFromString("leaf"));
  last_announce_ms = millis();
}
}  // namespace

void setup() {
  Serial.begin(115200); delay(100); Serial.println();
  boot_count = load_boot_count(); minimum_heap = ESP.getFreeHeap();
  RNS::Utilities::OS::register_filesystem(filesystem);
  reticulum = RNS::Reticulum();
  identity = RNS::Identity(false);
  const bool identity_ok = identity.load_private_key(RNS::Bytes(kPrivate, 64), RNS::Bytes(kPublic, 64));
  const bool identities_unique = kRoleCode == 2 ||
      (memcmp(kPublic, kGatewayPublic, 64) && memcmp(kPublic, kLeafAPublic, 64) &&
       memcmp(kPublic, kLeafBPublic, 64));
  espnow_started = identity_ok && radio.configure_broadcast(identity.get_public_key()) && radio.start();
  RNS::Transport::identity(identity); RNS::Transport::register_interface(radio.interface());
  RNS::Reticulum::transport_enabled(kRoleCode == 1); reticulum.start();
  transport_started = identity_ok && espnow_started &&
      (RNS::Reticulum::transport_enabled() == (kRoleCode == 1));
  diagnostic_in = RNS::Destination(identity, RNS::Type::Destination::IN,
      RNS::Type::Destination::SINGLE, "relay", "diagnostics");
  diagnostic_in.set_packet_callback(diagnostic_received); diagnostic_in.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
  traffic_in = RNS::Destination(identity, RNS::Type::Destination::IN,
      RNS::Type::Destination::SINGLE, "relay", "traffic");
  traffic_in.set_packet_callback(traffic_received); traffic_in.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
  minimum_heap = std::min(minimum_heap, ESP.getFreeHeap());
  Serial.printf("IDENTITY,node=%s,public=%s,destination=%s,unique=%u\n", kRoleName,
      identity.get_public_key().toHex().c_str(), diagnostic_in.hash().toHex().c_str(), identities_unique);
  Serial.printf("METRIC,esp8266_%s_boot,%u\n", kRoleName, transport_started);
  Serial.printf("METRIC,esp8266_%s_transport_enabled,%u\n", kRoleName, RNS::Reticulum::transport_enabled());
  Serial.printf("METRIC,esp8266_%s_free_heap,%u\n", kRoleName, ESP.getFreeHeap());
  Serial.printf("METRIC,esp8266_%s_min_heap,%u\n", kRoleName, minimum_heap);
  Serial.printf("METRIC,esp8266_%s_largest_block,%u\n", kRoleName, ESP.getMaxFreeBlockSize());
  Serial.printf("METRIC,esp8266_%s_fragmentation_pct,%u\n", kRoleName, ESP.getHeapFragmentation());
  last_announce_ms = millis() - kAnnounceIntervalMs + 3000;
}

void loop() {
  radio.poll(); reticulum.loop(); minimum_heap = std::min(minimum_heap, ESP.getFreeHeap());
  if (retry_pending && !radio.busy() && int32_t(millis() - retry_at_ms) >= 0) {
    ++active_attempt;
    if (active_packet.raw() != active_raw) { ++allocation_failures; retry_pending = false; waiting_for_proof = false; }
    else {
      const auto receipt = active_packet.receipt_resend();
      if (receipt) { arm_receipt(receipt); retry_pending = false; }
      else { ++retry_exhaustion; retry_pending = false; waiting_for_proof = false; }
    }
  }
  if (response_pending && !waiting_for_proof) send_pending();
  if (!radio.busy() && uint32_t(millis() - last_announce_ms) >= kAnnounceIntervalMs) announce_destinations();
  delay(1);
}
