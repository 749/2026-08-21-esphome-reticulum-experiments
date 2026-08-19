#include <Arduino.h>
#include <microReticulum.h>
#if defined(BUILD_MIXED_BROADCAST)
#include <microStore/Adapters/NoopFileSystem.h>
#endif
#if defined(ESP32)
#include <esp_heap_caps.h>
#endif

#if defined(BUILD_MIXED_MAC_ROLE)
#include "mac_role_espnow_interface.h"
#else
#include "mixed_fallback_rns_interface.h"
#endif

static const uint8_t NODE_PRIVATE[64] = {
    0x42,0x1d,0xa7,0x63,0x0e,0x95,0xc8,0x34,0xf1,0x56,0x29,0xbb,0x7c,0x08,0xde,0x91,
    0x13,0xe5,0x4a,0x76,0x9f,0x20,0xc3,0x5b,0x88,0x0a,0xd4,0x6e,0xb2,0x37,0x59,0xfc,
    0x6c,0x81,0x25,0xed,0x40,0x97,0x3a,0xb6,0x0d,0xf8,0x52,0x1b,0xa4,0x79,0xce,0x33,
    0x95,0x47,0xe0,0x6a,0x18,0xbd,0x72,0x04,0xdb,0x2f,0x84,0x51,0xaa,0x39,0x67,0xf3};
static const uint8_t NODE_PUBLIC[64] = {
    0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,
    0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,
    0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,
    0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};
static const uint8_t CONTROLLER_PRIVATE[64] = {
    0xe0,0x43,0x62,0x8f,0x26,0x47,0x82,0x0e,0x87,0x46,0x24,0x6e,0x09,0xbc,0xfc,0x17,
    0x1f,0x1c,0x65,0xcf,0xaf,0x85,0x94,0x0c,0xf6,0xb2,0x98,0xee,0xa6,0xb7,0x2d,0x43,
    0xcb,0xb4,0x53,0x37,0x1d,0x86,0xc4,0xfb,0x9c,0x9b,0x61,0xc6,0x6f,0x20,0x7c,0x68,
    0x1a,0x7d,0x45,0xbf,0xa4,0x65,0x53,0x2d,0xc9,0xbf,0xec,0x79,0x33,0xf2,0x59,0x68};
static const uint8_t CONTROLLER_PUBLIC[64] = {
    0xbf,0x9a,0x83,0xa9,0x3e,0x8b,0x7d,0x55,0x71,0x55,0x48,0x58,0x76,0x79,0x9c,0x30,
    0x21,0xef,0x96,0x75,0xc7,0x69,0xfa,0x89,0xf2,0xc7,0x9e,0xf1,0xec,0x21,0x35,0x31,
    0xe1,0xfc,0x43,0x4b,0xfb,0x89,0x48,0x83,0x37,0x7d,0x08,0xa7,0xc0,0xe1,0x4d,0x64,
    0x82,0x80,0x5d,0x3d,0xed,0x8c,0xc2,0x50,0xe9,0x37,0x5c,0x3f,0xc4,0xa5,0xbc,0x02};
static const uint8_t NODE_B_PRIVATE[64] = {
    0x18,0x73,0x4c,0x91,0x55,0xd0,0x2e,0xa8,0x3c,0x76,0xf9,0x14,0xb2,0x40,0x6d,0x8e,
    0x27,0xc1,0x5a,0xe3,0x09,0x84,0x36,0xbf,0x71,0x0c,0xd9,0x42,0x6e,0xf5,0x13,0xa7,
    0x6a,0x2f,0x89,0xc4,0x10,0xed,0x57,0x3b,0x92,0x46,0xb8,0x05,0xdf,0x71,0x2c,0x9e,
    0x34,0xfa,0x68,0x1d,0xa3,0x4b,0xce,0x75,0x08,0x96,0xe2,0x5c,0xb1,0x3f,0xd4,0x70};
static const uint8_t NODE_B_PUBLIC[64] = {
    0x81,0x64,0x91,0xa0,0x44,0xf0,0x14,0x01,0x2f,0x17,0xc0,0xbb,0x59,0x32,0x3f,0x46,
    0x76,0x02,0x4e,0xa2,0x1e,0x0d,0x2b,0xb0,0x00,0xc4,0x3a,0x6f,0x4f,0xed,0xd4,0x1c,
    0x1b,0xf2,0xe6,0xd4,0xcb,0xf9,0x1c,0x7d,0x79,0x18,0xb3,0xc1,0x52,0x28,0x59,0xfb,
    0x68,0x3d,0x29,0x90,0x06,0xd8,0xc9,0x59,0x15,0xb9,0x05,0xc2,0x2e,0x49,0x5f,0x08};

#if defined(BUILD_MIXED_NODE_B)
static const uint8_t PEER_MAC[6] = {0xa4,0xcf,0x12,0x24,0x94,0x00};
static const uint8_t *LOCAL_PRIVATE = NODE_B_PRIVATE, *LOCAL_PUBLIC = NODE_B_PUBLIC;
static const uint8_t *REMOTE_PUBLIC = CONTROLLER_PUBLIC;
static constexpr uint32_t SEND_AT_MS = 18000;
#elif defined(ESP32)
static const uint8_t PEER_MAC[6] = {0x3c,0x61,0x05,0xcf,0xd1,0x54};
static const uint8_t *LOCAL_PRIVATE = CONTROLLER_PRIVATE, *LOCAL_PUBLIC = CONTROLLER_PUBLIC;
static const uint8_t *REMOTE_PUBLIC = NODE_PUBLIC;
static constexpr uint32_t SEND_AT_MS = 3000;
#else
static const uint8_t PEER_MAC[6] = {0xa4,0xcf,0x12,0x24,0x94,0x00};
static const uint8_t *LOCAL_PRIVATE = NODE_PRIVATE, *LOCAL_PUBLIC = NODE_PUBLIC;
static const uint8_t *REMOTE_PUBLIC = CONTROLLER_PUBLIC;
static constexpr uint32_t SEND_AT_MS = 12000;
#endif

static RNS::Reticulum rns(RNS::Type::NONE);
static RNS::Identity local(RNS::Type::NONE), remote(RNS::Type::NONE), remote_b(RNS::Type::NONE);
static RNS::Destination incoming(RNS::Type::NONE), outgoing(RNS::Type::NONE), outgoing_b(RNS::Type::NONE);
static RNS::PacketReceipt receipt(RNS::Type::NONE);
static RNS::Packet active_packet(RNS::Type::NONE);
static RNS::Bytes active_raw;
#ifndef BUILD_MIXED_BROADCAST_TX_COPIES
#define BUILD_MIXED_BROADCAST_TX_COPIES 1
#endif
#if defined(BUILD_MIXED_MAC_ROLE)
static MacRoleEspNowInterface radio_link("mixed-mac-role", 1,
#if defined(BUILD_MIXED_BROADCAST)
    BUILD_MIXED_BROADCAST_TX_COPIES
#else
    1
#endif
);
#else
static MixedFallbackRnsInterface radio_link("mixed-fallback", PEER_MAC, 1);
#endif
static uint8_t next_size = 0;
static bool next_target_b = false;
static bool waiting = false;
static uint32_t sent_us = 0, received = 0, valid = 0, proofs = 0;
static uint32_t tx_sequence = 0, active_sequence = 0;
static uint8_t active_origin = 0;
static size_t active_length = 0;
static uint32_t logical_transaction_id = 0;
static uint8_t active_attempt = 0;
static bool retry_pending = false;
static uint32_t retry_at_ms = 0;
#ifndef BUILD_MIXED_MAX_ATTEMPTS
#define BUILD_MIXED_MAX_ATTEMPTS 7
#endif
#ifndef BUILD_MIXED_RETRY_BACKOFF_MS
#define BUILD_MIXED_RETRY_BACKOFF_MS 100
#endif
static uint32_t attempt_success[BUILD_MIXED_MAX_ATTEMPTS]{};
static uint32_t retry_exhaustion = 0;
static uint32_t proof_delivered_at_ms = 0;
static uint32_t physical_attempts = 0, duplicate_application_dispatch = 0;
static constexpr uint8_t DISPATCH_HISTORY_SIZE = 64;
static uint32_t dispatch_sequence_history[3][DISPATCH_HISTORY_SIZE]{};
static uint8_t dispatch_history_count[3]{}, dispatch_history_next[3]{};

static void identity_hash_sha256(const uint8_t *input, std::size_t length,
                                 uint8_t digest[32]) {
  SHA256 hash;
  hash.reset(); hash.update(input, length); hash.finalize(digest, 32);
}

static bool log_identity_gate() {
  struct ConfiguredNode { const char *name; const uint8_t *public_key; };
  const ConfiguredNode nodes[] = {
      {"A", NODE_PUBLIC}, {"B", NODE_B_PUBLIC}, {"CONTROLLER", CONTROLLER_PUBLIC}};
  RNS::Bytes destinations[3];
  EspNowIdentityMac::MacAddress macs[3];
  bool ok = true;
  for (size_t i = 0; i < 3; ++i) {
    RNS::Identity identity(false);
    identity.load_public_key(RNS::Bytes(nodes[i].public_key, 64));
    ok = static_cast<bool>(identity) && ok;
    destinations[i] = RNS::Destination::hash(identity, "mixed", "rns");
    ok = EspNowIdentityMac::derive_logical_mac(nodes[i].public_key, 64,
        identity_hash_sha256, macs[i]) && ok;
    const auto complete = EspNowIdentityMac::mac_for_role(
        macs[i], EspNowIdentityMac::EspNowFrameRole::Complete);
    Serial.printf("IDENTITY_GATE,node=%s,public=%s,destination=%s,complete_mac=%02x:%02x:%02x:%02x:%02x:%02x\n",
        nodes[i].name, RNS::Bytes(nodes[i].public_key, 64).toHex().c_str(),
        destinations[i].toHex().c_str(), complete[0], complete[1], complete[2],
        complete[3], complete[4], complete[5]);
  }
  const bool identities_unique =
      std::memcmp(NODE_PUBLIC, NODE_B_PUBLIC, 64) != 0 &&
      std::memcmp(NODE_PUBLIC, CONTROLLER_PUBLIC, 64) != 0 &&
      std::memcmp(NODE_B_PUBLIC, CONTROLLER_PUBLIC, 64) != 0;
  const bool destinations_unique = destinations[0] != destinations[1] &&
      destinations[0] != destinations[2] && destinations[1] != destinations[2];
  const bool macs_unique = macs[0] != macs[1] && macs[0] != macs[2] &&
      macs[1] != macs[2];
  Serial.printf("IDENTITY_GATE,assert,identity_A_ne_B=%u,destination_A_ne_B=%u,complete_mac_A_ne_B=%u,all_unique=%u\n",
      std::memcmp(NODE_PUBLIC, NODE_B_PUBLIC, 64) != 0,
      destinations[0] != destinations[1], macs[0] != macs[1],
      identities_unique && destinations_unique && macs_unique);
  return ok && identities_unique && destinations_unique && macs_unique;
}
#if defined(BUILD_MIXED_BROADCAST)
static microStore::Adapters::NoopFileSystem harness_filesystem;
#endif
#if defined(BUILD_MIXED_ENDURANCE)
// One controller-initiated transaction is counted when its standalone proof is
// received. Each accepted controller packet causes the addressed leaf to send
// one independently-proven response, so a 1,000 controller run exercises
// 1,000 packets in each direction without a second ACK protocol.
#ifndef BUILD_MIXED_ENDURANCE_TARGET
#define BUILD_MIXED_ENDURANCE_TARGET 1000
#endif
#ifndef BUILD_MIXED_POST_RESPONSE_GUARD_MS
#define BUILD_MIXED_POST_RESPONSE_GUARD_MS 120
#endif
#ifndef BUILD_MIXED_LEAF_RESPONSE_DELAY_MS
#define BUILD_MIXED_LEAF_RESPONSE_DELAY_MS 25
#endif
#ifndef BUILD_MIXED_LEAF_RESPONSE_TIMEOUT_MS
#define BUILD_MIXED_LEAF_RESPONSE_TIMEOUT_MS 30000
#endif
#if defined(ESP32)
static constexpr uint32_t LOCAL_SEND_TARGET = BUILD_MIXED_ENDURANCE_TARGET;
static constexpr uint32_t LOCAL_RECEIVE_TARGET = BUILD_MIXED_ENDURANCE_TARGET;
#else
static constexpr uint32_t LOCAL_SEND_TARGET = BUILD_MIXED_ENDURANCE_TARGET / 2;
static constexpr uint32_t LOCAL_RECEIVE_TARGET = BUILD_MIXED_ENDURANCE_TARGET / 2;
#endif
static uint32_t sent_count = 0, proof_timeouts = 0, leaf_response_timeouts = 0;
static uint32_t leaf_response_at_ms = 0;
static bool response_pending = false, endurance_started = false;
static uint32_t response_at_ms = 0, minimum_heap = UINT32_MAX;
static size_t response_length = 0;
#if defined(ESP32)
static bool awaiting_leaf_response = false;
static uint32_t controller_next_at_ms = 0, leaf_response_deadline_ms = 0;
#endif
#endif

static void received_packet(const RNS::Bytes &payload, const RNS::Packet &) {
  const bool sized = payload.size() == 8 || payload.size() == 383;
  const uint8_t origin = sized ? payload[0] : 0;
  const uint32_t sequence = sized ? uint32_t(payload[1]) |
      (uint32_t(payload[2]) << 8) | (uint32_t(payload[3]) << 16) |
      (uint32_t(payload[4]) << 24) : 0;
  bool exact = sized && (origin == 0xc0 || origin == 0xa1 || origin == 0xb1);
  for (size_t i = 5; exact && i < payload.size(); ++i)
    exact = payload[i] == uint8_t(i * 17U + payload.size() + origin + sequence);
  const uint8_t origin_index = origin == 0xc0 ? 0 : origin == 0xa1 ? 1 : 2;
  if (exact) {
    bool duplicate = false;
    for (uint8_t i = 0; i < dispatch_history_count[origin_index]; ++i)
      duplicate = duplicate || dispatch_sequence_history[origin_index][i] == sequence;
    if (duplicate) {
      ++duplicate_application_dispatch;
    }
    else {
      dispatch_sequence_history[origin_index][dispatch_history_next[origin_index]] = sequence;
      dispatch_history_next[origin_index] =
          (dispatch_history_next[origin_index] + 1) % DISPATCH_HISTORY_SIZE;
      if (dispatch_history_count[origin_index] < DISPATCH_HISTORY_SIZE)
        ++dispatch_history_count[origin_index];
    }
  }
  ++received; valid += exact;
  Serial.printf("MIXED_RNS,rx,origin=%02x,sequence=%lu,length=%u,exact=%u,duplicate_application=%lu\n",
                origin, (unsigned long)sequence, unsigned(payload.size()), exact,
                (unsigned long)duplicate_application_dispatch);
#if defined(BUILD_MIXED_ENDURANCE)
 #if !defined(ESP32)
  // Only the addressed leaf reaches this callback. Its reply uses the opposite
  // size, yielding the A-small/B-large/A-large/B-small mixed workload.
  if (origin == 0xc0 && sent_count < LOCAL_SEND_TARGET) {
    response_pending = true;
    response_at_ms = millis() + BUILD_MIXED_LEAF_RESPONSE_DELAY_MS;
    response_length = payload.size() == 8 ? 383 : 8;
    Serial.printf("EVENT,leaf_response_scheduled,at=%lu,origin=%02x,sequence=%lu,send_at=%lu,delay=%u\n",
                  (unsigned long)millis(), origin, (unsigned long)sequence,
                  (unsigned long)response_at_ms,
                  unsigned(BUILD_MIXED_LEAF_RESPONSE_DELAY_MS));
  }
 #else
  // This is an ordinary encrypted application packet from the addressed leaf,
  // not a harness ACK. Serialising the next controller request behind it keeps
  // receipt/proof accounting unambiguous while the leaves remain independent
  // broadcast transmitters.
  if ((origin == 0xa1 || origin == 0xb1) && exact)
    awaiting_leaf_response = false, leaf_response_at_ms = millis(),
        controller_next_at_ms = leaf_response_at_ms + BUILD_MIXED_POST_RESPONSE_GUARD_MS,
        Serial.printf("EVENT,controller_leaf_response,%lu,origin=%02x,sequence=%u,next_at=%lu\n",
                      (unsigned long)leaf_response_at_ms, origin, sequence,
                      (unsigned long)controller_next_at_ms);
 #endif
#endif
}

static void arm_receipt(const RNS::PacketReceipt &next_receipt) {
  receipt = next_receipt;
  receipt.set_timeout(3);
  receipt.set_delivery_handler([](const RNS::PacketReceipt &) {
    ++proofs; waiting = false; retry_pending = false;
    if (active_attempt && active_attempt <= BUILD_MIXED_MAX_ATTEMPTS)
      ++attempt_success[active_attempt - 1];
    proof_delivered_at_ms = millis();
    Serial.printf("METRIC,rns_proof_us,%lu,transaction=%lu,attempt=%u,target=%c,origin=%02x,sequence=%lu,length=%u\n",
                  (unsigned long)(micros()-sent_us), (unsigned long)logical_transaction_id,
                  active_attempt, next_target_b ? 'B' : 'A', active_origin,
                  (unsigned long)active_sequence, unsigned(active_length));
  });
  receipt.set_timeout_handler([](const RNS::PacketReceipt &) {
#if defined(BUILD_MIXED_ENDURANCE)
    ++proof_timeouts;
#endif
    Serial.printf("METRIC,rns_proof_timeout,transaction=%lu,attempt=%u\n",
                  (unsigned long)logical_transaction_id, active_attempt);
    if (active_attempt < BUILD_MIXED_MAX_ATTEMPTS) {
      // Deterministic transaction-derived jitter keeps tests reproducible.
      retry_at_ms = millis() + BUILD_MIXED_RETRY_BACKOFF_MS +
                    ((logical_transaction_id * 17U + active_attempt * 31U) % 41U);
      retry_pending = true;
    } else {
      ++retry_exhaustion; retry_pending = false; waiting = false;
      Serial.printf("METRIC,rns_retry_exhausted,transaction=%lu,attempts=%u\n",
                    (unsigned long)logical_transaction_id, active_attempt);
    }
  });
}

static void log_packet_identity(const char *event) {
  SHA256 hash; uint8_t digest[32];
  hash.reset(); hash.update(active_packet.raw().data(), active_packet.raw().size());
  hash.finalize(digest, sizeof(digest));
  Serial.printf("METRIC,%s,transaction=%lu,packet_hash=%s,raw_length=%u,raw_sha256=%02x%02x%02x%02x%02x%02x%02x%02x,attempt=%u,identical=%u\n",
                event, (unsigned long)logical_transaction_id,
                active_packet.packet_hash().toHex().c_str(), unsigned(active_packet.raw().size()),
                digest[0], digest[1], digest[2], digest[3], digest[4], digest[5], digest[6], digest[7],
                active_attempt, active_packet.raw() == active_raw ? 1 : 0);
}

static bool retry_active_packet() {
  ++active_attempt;
  ++physical_attempts;
#if defined(BUILD_MIXED_ENDURANCE) && defined(ESP32)
  leaf_response_deadline_ms = millis() + BUILD_MIXED_LEAF_RESPONSE_TIMEOUT_MS;
#endif
  sent_us = micros();
  log_packet_identity("rns_retry");
  const auto next_receipt = active_packet.receipt_resend();
  if (!next_receipt) return false;
  arm_receipt(next_receipt);
  retry_pending = false;
  return true;
}

static bool send_payload(size_t length, bool target_b = false) {
  uint8_t payload[383];
  active_origin =
#if defined(ESP32)
      0xc0;
#elif defined(BUILD_MIXED_NODE_B)
      0xb1;
#else
      0xa1;
#endif
  active_sequence = tx_sequence++;
  active_length = length;
  payload[0] = active_origin;
  payload[1] = uint8_t(active_sequence);
  payload[2] = uint8_t(active_sequence >> 8);
  payload[3] = uint8_t(active_sequence >> 16);
  payload[4] = uint8_t(active_sequence >> 24);
  for (size_t i = 5; i < length; ++i)
    payload[i] = uint8_t(i * 17U + length + active_origin + active_sequence);
  const uint32_t crypto_start = micros();
  active_packet = RNS::Packet(
#if defined(ESP32) && defined(BUILD_MIXED_BROADCAST)
      target_b ? outgoing_b : outgoing,
#else
      outgoing,
#endif
      RNS::Bytes(payload, length));
  active_packet.pack();
  active_raw = active_packet.raw();
  ++logical_transaction_id; active_attempt = 1; retry_pending = false;
  ++physical_attempts;
  Serial.printf("METRIC,rns_pack_us,%lu,%u,%u\n", (unsigned long)(micros()-crypto_start),
                unsigned(length), unsigned(active_packet.raw().size()));
  log_packet_identity("rns_send");
  sent_us = micros();
  const auto next_receipt = active_packet.receipt_send();
  if (!next_receipt) return false;
  arm_receipt(next_receipt);
  waiting = true;
  return true;
}

void setup() {
  Serial.begin(115200); delay(20); Serial.println();
#if defined(ESP32)
  Serial.println("MIXED_RNS,platform,ESP32");
#else
  Serial.println("MIXED_RNS,platform,ESP8266");
#endif
#if defined(BUILD_MIXED_MAC_ROLE)
  Serial.println("MIXED_RNS,framing,MAC_ROLE");
#else
  Serial.println("MIXED_RNS,framing,FALLBACK_HEADER");
#endif
  Serial.printf("METRIC,cpu_freq_mhz,%u\n", ESP.getCpuFreqMHz());
 #if defined(BUILD_MIXED_BROADCAST)
  // The harness has provisioned identities and intentionally no persistent
  // state. Register a no-op filesystem so Reticulum startup never attempts an
  // unregistered ESP32 storage backend.
  RNS::Utilities::OS::register_filesystem(harness_filesystem);
 #endif
  rns = RNS::Reticulum();
  local = RNS::Identity(false); remote = RNS::Identity(false);
  const bool keys = LOCAL_PUBLIC ? local.load_private_key(RNS::Bytes(LOCAL_PRIVATE,64), RNS::Bytes(LOCAL_PUBLIC,64)) : local.load_private_key(RNS::Bytes(LOCAL_PRIVATE,64));
  if (!LOCAL_PUBLIC) Serial.printf("MIXED_RNS,derived_public,%s\n", local.get_public_key().toHex().c_str());
  remote.load_public_key(RNS::Bytes(REMOTE_PUBLIC,64));
  const bool radio =
#if defined(BUILD_MIXED_MAC_ROLE) && defined(BUILD_MIXED_BROADCAST)
      radio_link.configure_broadcast(local.get_public_key()) &&
#elif defined(BUILD_MIXED_MAC_ROLE)
      radio_link.configure(local.get_public_key(), remote.get_public_key()) &&
#endif
      radio_link.start();
#if defined(BUILD_MIXED_INJECT_DATA_DROPS)
  radio_link.inject_data_tx_drops(BUILD_MIXED_INJECT_DATA_DROPS,
#if defined(BUILD_MIXED_INJECT_DATA_DROP_SKIP)
      BUILD_MIXED_INJECT_DATA_DROP_SKIP
#else
      0
#endif
  );
#endif
#if defined(BUILD_MIXED_INJECT_PROOF_DROPS)
  radio_link.inject_proof_tx_drops(BUILD_MIXED_INJECT_PROOF_DROPS,
#if defined(BUILD_MIXED_INJECT_PROOF_DROP_SKIP)
      BUILD_MIXED_INJECT_PROOF_DROP_SKIP
#else
      0
#endif
  );
#endif
  RNS::Transport::register_interface(radio_link.interface()); RNS::Transport::identity(local);
  rns.start();
  incoming = RNS::Destination(local, RNS::Type::Destination::IN,
      RNS::Type::Destination::SINGLE, "mixed", "rns");
  outgoing = RNS::Destination(remote, RNS::Type::Destination::OUT,
      RNS::Type::Destination::SINGLE, "mixed", "rns");
#if defined(ESP32) && defined(BUILD_MIXED_BROADCAST)
  remote_b = RNS::Identity(false); remote_b.load_public_key(RNS::Bytes(NODE_B_PUBLIC,64));
  outgoing_b = RNS::Destination(remote_b, RNS::Type::Destination::OUT,
      RNS::Type::Destination::SINGLE, "mixed", "rns");
#endif
  incoming.set_packet_callback(received_packet);
  incoming.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
  const bool identity_gate = log_identity_gate();
  Serial.printf("IDENTITY_GATE,local,public=%s,destination=%s\n",
      local.get_public_key().toHex().c_str(), incoming.hash().toHex().c_str());
  Serial.printf("METRIC,mixed_rns_ready,%u\n", keys && radio && identity_gate);
#if defined(ESP32)
  Serial.printf("METRIC,free_heap_setup,%u\n", ESP.getFreeHeap());
#else
  Serial.printf("METRIC,free_heap_setup,%u\n", ESP.getFreeHeap());
#endif
}

void loop() {
  radio_link.poll(); rns.loop();
  if (retry_pending && millis() >= retry_at_ms && !radio_link.busy()) {
    if (!retry_active_packet()) {
      retry_pending = false; waiting = false; ++retry_exhaustion;
      Serial.printf("METRIC,rns_retry_enqueue_failed,transaction=%lu,attempt=%u\n",
                    (unsigned long)logical_transaction_id, active_attempt);
    }
  }
#if defined(BUILD_MIXED_ENDURANCE)
  minimum_heap = std::min(minimum_heap, ESP.getFreeHeap());
#if defined(ESP32)
  if (!endurance_started && millis() >= SEND_AT_MS) {
    endurance_started = true;
  }
#else
  endurance_started = true;
#endif
 #if defined(ESP32)
  if (endurance_started && millis() >= controller_next_at_ms && !waiting && !awaiting_leaf_response && !radio_link.busy() && sent_count < LOCAL_SEND_TARGET) {
    const bool target_b = (sent_count & 1U) != 0;
    const size_t length = target_b ? 383 : 8;
    next_target_b = target_b;
    if (send_payload(length, target_b)) {
      ++sent_count;
      awaiting_leaf_response = true;
      leaf_response_deadline_ms = millis() + BUILD_MIXED_LEAF_RESPONSE_TIMEOUT_MS;
      const auto radio = radio_link.diagnostics();
      Serial.printf("ENDURANCE,controller_send,%lu,target=%c,length=%u,at=%lu,prev_proof=%lu,leaf_response=%lu,last_radio_tx=%lu,queue=%lu,slots=%u\n",
                    (unsigned long)sent_count, target_b ? 'B' : 'A', unsigned(length),
                    (unsigned long)millis(), (unsigned long)proof_delivered_at_ms,
                    (unsigned long)leaf_response_at_ms,
                    (unsigned long)radio_link.last_tx_complete_us(),
                    (unsigned long)radio.queue_drops, radio.active_reassembly_slots);
    }
  }
  if (awaiting_leaf_response && !waiting && millis() >= leaf_response_deadline_ms) {
    ++leaf_response_timeouts;
    awaiting_leaf_response = false;
    controller_next_at_ms = millis() + BUILD_MIXED_POST_RESPONSE_GUARD_MS;
    Serial.printf("ERROR,leaf_response_timeout,transaction=%lu,target=%c,length=%u,at=%lu,next_at=%lu\n",
                  (unsigned long)sent_count, next_target_b ? 'B' : 'A',
                  unsigned(active_length), (unsigned long)millis(),
                  (unsigned long)controller_next_at_ms);
  }
 #else
  if (endurance_started && response_pending && millis() >= response_at_ms && !waiting &&
      !radio_link.busy() && sent_count < LOCAL_SEND_TARGET) {
    response_pending = false;
    if (send_payload(response_length)) {
      ++sent_count;
      Serial.printf("ENDURANCE,leaf_send,%lu,length=%u\n",
                    (unsigned long)sent_count, unsigned(response_length));
    }
  }
 #endif
  if ((sent_count || received) && ((sent_count + received) % 100 == 0)) {
    static uint32_t last_checkpoint = UINT32_MAX;
    if (last_checkpoint != sent_count + received) {
      last_checkpoint = sent_count + received;
#if defined(ESP32)
      const uint32_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
      const uint32_t fragmentation = 0;
#else
      const uint32_t largest = ESP.getMaxFreeBlockSize();
      const uint32_t fragmentation = ESP.getHeapFragmentation();
#endif
      Serial.printf("ENDURANCE,mixed,%lu,%lu,%lu,%lu,%lu,%u,%u,%u\n",
          (unsigned long)sent_count,(unsigned long)received,(unsigned long)proofs,
          (unsigned long)proof_timeouts,(unsigned long)(received-valid),ESP.getFreeHeap(),
          largest,fragmentation);
    }
  }
  if (sent_count == LOCAL_SEND_TARGET && proofs + retry_exhaustion == LOCAL_SEND_TARGET &&
      !waiting &&
#if defined(ESP32)
      !awaiting_leaf_response &&
#endif
      true) {
    static bool endurance_done = false;
    if (!endurance_done) {
      endurance_done = true;
      Serial.printf("ENDURANCE,mixed_summary,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%u\n",
          (unsigned long)sent_count,(unsigned long)received,(unsigned long)valid,
          (unsigned long)proofs,(unsigned long)proof_timeouts,
          (unsigned long)radio_link.queue_drops(),
          (unsigned long)radio_link.orphan_continuations(),
          (unsigned long)leaf_response_timeouts, minimum_heap);
      const auto radio = radio_link.diagnostics();
      Serial.printf("ENDURANCE,radio_summary,tx_complete=%lu,tx_start=%lu,tx_cont=%lu,rx_complete=%lu,rx_start=%lu,rx_cont=%lu,callback_ok=%lu,callback_fail=%lu,callback_timeout=%lu,role_switches=%lu,restore_failures=%lu,queue_drops=%lu,queue_high_water=%u,orphan_cont=%lu,reassembly_timeout=%lu,reassembly_abort=%lu,reassembly_oversized=%lu,reserved=%lu,slot_exhausted=%lu,active_slots=%u,final_heap=%u\n",
          (unsigned long)radio.tx_complete, (unsigned long)radio.tx_start,
          (unsigned long)radio.tx_continuation, (unsigned long)radio.rx_complete,
          (unsigned long)radio.rx_start, (unsigned long)radio.rx_continuation,
          (unsigned long)radio.callback_positive, (unsigned long)radio.callback_negative,
          (unsigned long)radio.callback_timeout, (unsigned long)radio.role_switches,
          (unsigned long)radio.restore_failures, (unsigned long)radio.queue_drops,
          radio.queue_high_water,
          (unsigned long)radio.orphan_continuations,
          (unsigned long)radio.reassembly_timeout, (unsigned long)radio.reassembly_abort,
          (unsigned long)radio.reassembly_oversized, (unsigned long)radio.reserved,
          (unsigned long)radio.slot_exhausted, radio.active_reassembly_slots,
          ESP.getFreeHeap());
      Serial.printf("ENDURANCE,retry_summary,logical=%lu,physical_attempts=%lu,attempt1=%lu,attempt2=%lu,attempt3=%lu,attempt4=%lu,attempt5=%lu,attempt6=%lu,attempt7=%lu,proof_timeouts=%lu,retry_exhaustion=%lu,application_dispatch=%lu,duplicate_application_dispatch=%lu,duplicate_rns_seen=%lu,duplicate_rns_suppressed=%lu,duplicate_proof_replayed=%lu,injected_data_drops=%lu,injected_proof_drops=%lu\n",
          (unsigned long)sent_count, (unsigned long)physical_attempts,
          (unsigned long)attempt_success[0],
          (unsigned long)(BUILD_MIXED_MAX_ATTEMPTS > 1 ? attempt_success[1] : 0),
          (unsigned long)(BUILD_MIXED_MAX_ATTEMPTS > 2 ? attempt_success[2] : 0),
          (unsigned long)(BUILD_MIXED_MAX_ATTEMPTS > 3 ? attempt_success[3] : 0),
          (unsigned long)(BUILD_MIXED_MAX_ATTEMPTS > 4 ? attempt_success[4] : 0),
          (unsigned long)(BUILD_MIXED_MAX_ATTEMPTS > 5 ? attempt_success[5] : 0),
          (unsigned long)(BUILD_MIXED_MAX_ATTEMPTS > 6 ? attempt_success[6] : 0),
          (unsigned long)proof_timeouts, (unsigned long)retry_exhaustion,
          (unsigned long)received, (unsigned long)duplicate_application_dispatch,
          (unsigned long)RNS::Transport::duplicate_packet_seen(),
          (unsigned long)RNS::Transport::duplicate_packet_suppressed(),
          (unsigned long)RNS::Transport::duplicate_proof_replayed(),
          (unsigned long)radio.injected_data_drops,
          (unsigned long)radio.injected_proof_drops);
    }
  }
#else
  if (millis() >= SEND_AT_MS && !waiting && next_size <
#if defined(ESP32) && defined(BUILD_MIXED_BROADCAST)
      4
#else
      2
#endif
      ) {
#if defined(ESP32) && defined(BUILD_MIXED_BROADCAST)
    const size_t length = next_size < 2 ? 8 : 383;
    next_target_b = (next_size & 1U) != 0;
    Serial.printf("MIXED_RNS,send,target=%c,length=%u,ok=%u\n", next_target_b ? 'B' : 'A', unsigned(length), send_payload(length, next_target_b));
    ++next_size;
#else
    const size_t length = next_size++ == 0 ? 8 : 383;
    Serial.printf("MIXED_RNS,send,%u,%u\n", unsigned(length), send_payload(length));
#endif
  }
  if (millis() > 27000 && next_size ==
#if defined(ESP32) && defined(BUILD_MIXED_BROADCAST)
      4
#else
      2
#endif
      && !waiting) {
    static bool done = false;
    if (!done) {
      done = true;
      Serial.printf("MIXED_RNS,summary,%lu,%lu,%lu,%lu,%lu,%lu\n",
          (unsigned long)next_size,(unsigned long)proofs,(unsigned long)received,
          (unsigned long)valid,
#if defined(BUILD_MIXED_MAC_ROLE)
          0UL, 0UL);
#else
          (unsigned long)radio_link.radio().queue_drops(),
          (unsigned long)radio_link.radio().reassembly_errors());
#endif
      Serial.printf("METRIC,free_heap_final,%u\n", ESP.getFreeHeap());
    }
  }
#endif
  delay(1);
}
