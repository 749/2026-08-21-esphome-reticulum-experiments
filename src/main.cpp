#include <Arduino.h>

#if defined(BUILD_RNS_LINKED) || defined(BUILD_RNS_ENDPOINT)
#include <microReticulum.h>
#endif
#if defined(BUILD_ESPNOW)
#if defined(BUILD_MAC_ROLE_FRAMING)
#include "mac_role_espnow_interface.h"
#else
#include "espnow_interface.h"
#endif
#endif
#if defined(BUILD_ESPNOW_PEER)
#include "espnow_peer.h"
#endif

static uint32_t minimum_free_heap = UINT32_MAX;
static uint32_t boot_us;
#if defined(BUILD_RNS_ENDPOINT)
static RNS::Reticulum reticulum({RNS::Type::NONE});
static RNS::Identity identity({RNS::Type::NONE});
static RNS::Destination destination({RNS::Type::NONE});
static RNS::PacketReceipt packet_receipt({RNS::Type::NONE});
static uint32_t packet_sent_us = 0;
#if defined(BUILD_ENDURANCE)
static constexpr uint32_t endurance_target = 1000;
static uint32_t endurance_started_us = 0;
static uint32_t endurance_sent = 0;
static uint32_t endurance_proved = 0;
static uint32_t endurance_failed = 0;
static uint32_t endurance_latency_min_us = UINT32_MAX;
static uint32_t endurance_latency_max_us = 0;
static uint64_t endurance_latency_sum_us = 0;
static bool endurance_send_pending = false;
static bool endurance_done = false;
#endif
// Test-only provisioned key material. Production firmware must inject a unique
// per-device 64-byte private key and protect the source/provisioning artifact.
static const uint8_t provisioned_private_key[64] = {
    0x42, 0x1d, 0xa7, 0x63, 0x0e, 0x95, 0xc8, 0x34,
    0xf1, 0x56, 0x29, 0xbb, 0x7c, 0x08, 0xde, 0x91,
    0x13, 0xe5, 0x4a, 0x76, 0x9f, 0x20, 0xc3, 0x5b,
    0x88, 0x0a, 0xd4, 0x6e, 0xb2, 0x37, 0x59, 0xfc,
    0x6c, 0x81, 0x25, 0xed, 0x40, 0x97, 0x3a, 0xb6,
    0x0d, 0xf8, 0x52, 0x1b, 0xa4, 0x79, 0xce, 0x33,
    0x95, 0x47, 0xe0, 0x6a, 0x18, 0xbd, 0x72, 0x04,
    0xdb, 0x2f, 0x84, 0x51, 0xaa, 0x39, 0x67, 0xf3};
static const uint8_t cached_public_key[64] = {
    0xfd, 0x48, 0xf2, 0x3e, 0xf4, 0x7e, 0x1f, 0x18,
    0x5f, 0x29, 0xf0, 0xd1, 0x86, 0xc2, 0xd8, 0x97,
    0x02, 0xdc, 0x4d, 0xc6, 0x0f, 0x96, 0x75, 0x51,
    0x39, 0x3d, 0xe7, 0xcf, 0x85, 0x56, 0x07, 0x39,
    0x06, 0x6e, 0x89, 0xd8, 0xbd, 0xd6, 0xc0, 0xdb,
    0x8d, 0x82, 0xe0, 0xb2, 0x04, 0xe6, 0xd9, 0xdb,
    0x26, 0x71, 0xf0, 0x80, 0xd7, 0x10, 0xfa, 0x96,
    0xc3, 0x0c, 0xb4, 0xcb, 0x09, 0x36, 0xb3, 0x3d};
#if defined(BUILD_MAC_ROLE_FRAMING)
// Distinct canonical public Reticulum identity for the sender as a physical
// ESP-NOW node. This is not private material and is not the remote Destination.
static const uint8_t sender_transport_public_key[64] = {
    0x07, 0xa3, 0x7c, 0xbc, 0x14, 0x20, 0x93, 0xc8,
    0xb7, 0x55, 0xdc, 0x1b, 0x10, 0xe8, 0x6c, 0xb4,
    0x26, 0x37, 0x4a, 0xd1, 0x6a, 0xa8, 0x53, 0xed,
    0x0b, 0xdf, 0xc0, 0xb2, 0xb8, 0x6d, 0x1c, 0x7c,
    0xe7, 0xf1, 0x62, 0xa1, 0x0b, 0xec, 0x55, 0x9a,
    0xfe, 0xa1, 0x95, 0xe4, 0xdc, 0xe8, 0x4b, 0x69,
    0x56, 0x8d, 0x5d, 0x2c, 0xb0, 0x96, 0x3e, 0xb4,
    0x46, 0xc0, 0x68, 0x5e, 0x2b, 0x17, 0xf2, 0xf0};
#endif
#if defined(BUILD_ESPNOW)
#if defined(BUILD_MAC_ROLE_FRAMING)
static MacRoleEspNowInterface espnow("espnow-mac-role", 1);
#else
#if defined(BUILD_RNS_COMMAND_SENDER)
static const uint8_t gateway_mac[6] = {0x8c, 0xaa, 0xb5, 0x7b, 0xdb, 0x35};
#else
static const uint8_t gateway_mac[6] = {0x3c, 0x61, 0x05, 0xcf, 0xd1, 0x54};
#endif
static EspNowInterface espnow("espnow", gateway_mac, 1);
#endif
#endif
#endif

#if defined(BUILD_RNS_ENDPOINT)
static void metric(const char *name);
static void packet_received(const RNS::Bytes &plaintext,
                            const RNS::Packet &) {
#if defined(BUILD_MAC_ROLE_FRAMING)
  bool matches = plaintext.size() == 383;
  for (size_t i = 0; matches && i < plaintext.size(); ++i)
    matches = plaintext[i] == static_cast<uint8_t>(i);
#else
  static const uint8_t expected[] = {1, 2, 3, 4, 5, 6, 7, 8};
  const bool matches = plaintext.size() == sizeof(expected) &&
                       memcmp(plaintext.data(), expected, sizeof(expected)) == 0;
#endif
  Serial.printf("METRIC,rns_rx_plaintext_bytes,%u\n", plaintext.size());
  Serial.printf("METRIC,rx_success,%u\n", matches ? 1 : 0);
  Serial.printf("DATA,rx_plaintext_hex,%s\n", plaintext.toHex().c_str());
  metric("rns_rx_free_heap");
}

static void proof_received(const RNS::PacketReceipt &receipt) {
  const uint32_t now = micros();
#if defined(BUILD_ENDURANCE)
  const uint32_t latency = now - packet_sent_us;
  ++endurance_proved;
  endurance_latency_sum_us += latency;
  if (latency < endurance_latency_min_us) endurance_latency_min_us = latency;
  if (latency > endurance_latency_max_us) endurance_latency_max_us = latency;
  if ((endurance_proved % 100) == 0 || endurance_proved == endurance_target) {
    Serial.printf("ENDURANCE,progress,%lu,%lu,%lu,%u,%u,%u\n",
                  static_cast<unsigned long>(endurance_proved),
                  static_cast<unsigned long>(endurance_failed),
                  static_cast<unsigned long>(latency), ESP.getFreeHeap(),
                  ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation());
  }
  endurance_send_pending = true;
#else
  Serial.println("METRIC,rns_proof_success,1");
  Serial.printf("METRIC,rns_proof_us,%lu\n",
                static_cast<unsigned long>(now - packet_sent_us));
  Serial.printf("METRIC,total_send_to_proof_us,%lu\n",
                static_cast<unsigned long>(now - packet_sent_us));
  Serial.printf("METRIC,rns_proof_rtt_us,%lu\n",
                static_cast<unsigned long>(receipt.get_rtt() * 1000000.0));
  metric("rns_proof_free_heap");
#if defined(BUILD_MAC_ROLE_FRAMING)
  static uint8_t synthetic[500];
  for (uint16_t i = 0; i < sizeof(synthetic); ++i)
    synthetic[i] = static_cast<uint8_t>(i * 29U + 7U);
  Serial.printf("METRIC,synthetic_500_send,%u\n",
                espnow.send_test_raw(synthetic, sizeof(synthetic)) ? 1 : 0);
#endif
#endif
}

#if defined(BUILD_ENDURANCE)
static void send_endurance_packet() {
  if (endurance_sent >= endurance_target) {
    endurance_done = true;
    Serial.printf("METRIC,endurance_transactions,%lu\n",
                  static_cast<unsigned long>(endurance_proved));
    Serial.printf("METRIC,endurance_failures,%lu\n",
                  static_cast<unsigned long>(endurance_failed));
    Serial.printf("METRIC,endurance_latency_min_us,%lu\n",
                  static_cast<unsigned long>(endurance_latency_min_us));
    Serial.printf("METRIC,endurance_latency_mean_us,%lu\n",
                  static_cast<unsigned long>(endurance_latency_sum_us /
                                             (endurance_proved ? endurance_proved : 1)));
    Serial.printf("METRIC,endurance_latency_max_us,%lu\n",
                  static_cast<unsigned long>(endurance_latency_max_us));
    Serial.printf("METRIC,endurance_total_us,%lu\n",
                  static_cast<unsigned long>(micros() - endurance_started_us));
    metric("endurance_final_free_heap");
    Serial.printf("METRIC,minimum_free_heap,%u\n", minimum_free_heap);
    return;
  }
#if defined(BUILD_MAC_ROLE_FRAMING)
  uint8_t payload_raw[383];
  for (uint16_t i = 0; i < sizeof(payload_raw); ++i)
    payload_raw[i] = static_cast<uint8_t>(i);
#else
  const uint32_t sequence = endurance_sent;
  uint8_t payload_raw[8] = {1, 2, 3, 4,
                            static_cast<uint8_t>(sequence >> 24),
                            static_cast<uint8_t>(sequence >> 16),
                            static_cast<uint8_t>(sequence >> 8),
                            static_cast<uint8_t>(sequence)};
#endif
  RNS::Packet packet(destination, RNS::Bytes(payload_raw, sizeof(payload_raw)));
  packet.pack();
  packet_sent_us = micros();
  packet_receipt = packet.receipt_send();
  if (packet_receipt) packet_receipt.set_delivery_callback(proof_received);
  ++endurance_sent;
  const uint32_t free_heap = ESP.getFreeHeap();
  if (free_heap < minimum_free_heap) minimum_free_heap = free_heap;
}
#endif
#endif

static void metric(const char *name) {
  const uint32_t free_heap = ESP.getFreeHeap();
  if (free_heap < minimum_free_heap) minimum_free_heap = free_heap;
  Serial.printf("METRIC,%s,%u\n", name, free_heap);
  Serial.printf("METRIC,%s_max_block,%u\n", name, ESP.getMaxFreeBlockSize());
  Serial.printf("METRIC,%s_fragmentation_pct,%u\n", name, ESP.getHeapFragmentation());
}

void setup() {
  boot_us = micros();
  Serial.begin(115200);
  Serial.println();
  Serial.printf("METRIC,boot_us,%lu\n", static_cast<unsigned long>(boot_us));
  Serial.printf("METRIC,cpu_freq_mhz,%u\n", ESP.getCpuFreqMHz());
  metric("boot_free_heap");

#if defined(BUILD_ESPNOW_PEER)
  const uint32_t peer_start = micros();
  const bool peer_ok = EspNowPeer::start();
  Serial.printf("METRIC,peer_ready,%u\n", peer_ok ? 1 : 0);
  Serial.printf("METRIC,peer_init_us,%lu\n", micros() - peer_start);
  metric("peer_ready_free_heap");
#elif defined(BUILD_RNS_LINKED)
  // A real reference forces the library archive to be considered while still
  // allowing section GC to demonstrate what an unused application retains.
  volatile auto identity_hash_length = RNS::Type::Identity::TRUNCATED_HASHLENGTH;
  (void)identity_hash_length;
  metric("rns_linked_free_heap");
#elif defined(BUILD_RNS_ENDPOINT)
  const uint32_t rns_start = micros();
  reticulum = RNS::Reticulum();
  reticulum.start();
  metric("rns_initialized_free_heap");
  Serial.printf("METRIC,rns_init_us,%lu\n", micros() - rns_start);

  const uint32_t identity_start = micros();
  identity = RNS::Identity(false);
#if defined(BUILD_RNS_COMMAND_SENDER)
  identity.load_public_key(RNS::Bytes(cached_public_key, sizeof(cached_public_key)));
  const bool identity_restored = true;
  Serial.println("METRIC,identity_public_only,1");
#else
  const RNS::Bytes private_bytes(provisioned_private_key,
                                 sizeof(provisioned_private_key));
#if defined(BUILD_CACHED_PUBLIC_KEY)
  const bool identity_restored = identity.load_private_key(
      private_bytes, RNS::Bytes(cached_public_key, sizeof(cached_public_key)));
  Serial.println("METRIC,identity_public_cache,1");
#else
  const bool identity_restored = identity.load_private_key(private_bytes);
  Serial.println("METRIC,identity_public_cache,0");
#endif
  metric("identity_restored_free_heap");
  Serial.printf("METRIC,identity_restore_ok,%u\n", identity_restored ? 1 : 0);
  Serial.printf("METRIC,identity_restore_us,%lu\n", micros() - identity_start);
  Serial.printf("DATA,identity_public_key,%s\n",
                identity.get_public_key().toHex().c_str());
  const uint8_t self_test_raw[] = {0x52, 0x4e, 0x53, 0x01};
  const RNS::Bytes self_test(self_test_raw, sizeof(self_test_raw));
  const RNS::Bytes self_test_signature = identity.sign(self_test);
  Serial.printf("METRIC,identity_signature_self_test,%u\n",
                identity.validate(self_test_signature, self_test) ? 1 : 0);
#endif

#if defined(BUILD_MAC_ROLE_FRAMING)
  const RNS::Bytes sender_transport_public(
      sender_transport_public_key, sizeof(sender_transport_public_key));
#if defined(BUILD_RNS_COMMAND_SENDER)
  const RNS::Bytes local_transport_public(sender_transport_public);
  const RNS::Bytes peer_transport_public(identity.get_public_key());
#else
  const RNS::Bytes local_transport_public(identity.get_public_key());
  const RNS::Bytes peer_transport_public(sender_transport_public);
#endif
  Serial.printf("DATA,transport_identity_public_key,%s\n",
                local_transport_public.toHex().c_str());
#endif

#if defined(BUILD_ESPNOW)
  const uint32_t espnow_start = micros();
  espnow.set_wake_started_us(boot_us);
#if defined(BUILD_MAC_ROLE_FRAMING)
  const bool espnow_configured =
      espnow.configure(local_transport_public, peer_transport_public);
  Serial.printf("METRIC,espnow_identity_mac_configured,%u\n",
                espnow_configured ? 1 : 0);
#else
  const bool espnow_configured = true;
#endif
  if (!espnow_configured || !espnow.start())
    Serial.println("ERROR,espnow_start_failed");
  else
    RNS::Transport::register_interface(espnow.interface());
  metric("espnow_ready_free_heap");
  Serial.printf("METRIC,espnow_init_us,%lu\n", micros() - espnow_start);
#endif

  // A filesystem-free Reticulum::start() currently leaves the upstream
  // transport-instance identity unset after its storage probe throws. Inbound
  // processing requires this identity even in non-transport mode. Reuse the
  // provisioned node identity for the leaf instance; no transport mode is
  // enabled and this does not alter destination or packet wire formats.
  RNS::Transport::identity(identity);
  Serial.println("METRIC,transport_identity_ready,1");

  destination = RNS::Destination(identity,
#if defined(BUILD_RNS_COMMAND_SENDER)
      RNS::Type::Destination::OUT,
#else
      RNS::Type::Destination::IN,
#endif
      RNS::Type::Destination::SINGLE, "home", "automation");
  Serial.printf("DATA,destination_hash,%s\n", destination.hash().toHex().c_str());
#if !defined(BUILD_RNS_COMMAND_SENDER)
  destination.set_packet_callback(packet_received);
#if defined(BUILD_RNS_PROOFS)
  destination.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
#endif
#endif
  metric("destination_created_free_heap");

#if defined(BUILD_PAYLOAD_SWEEP)
  static const uint16_t payload_sizes[] = {
      0, 1, 8, 16, 32, 64, 96, 112, 127, 128, 129,
      140, 141, 142, 143, 144, 145, 160};
  for (const uint16_t payload_size : payload_sizes) {
    RNS::Bytes sweep_payload;
    if (payload_size != 0) {
      memset(sweep_payload.writable(payload_size), 0x5a, payload_size);
    }
    const uint32_t sweep_started = micros();
    RNS::Packet sweep_packet(destination, sweep_payload);
    sweep_packet.pack();
    const size_t raw_size = sweep_packet.raw().size();
    const uint32_t sweep_free = ESP.getFreeHeap();
    if (sweep_free < minimum_free_heap) minimum_free_heap = sweep_free;
    Serial.printf("SWEEP,payload_raw,%u,%u,%u,%lu,%u,%u\n", payload_size,
                  static_cast<unsigned>(raw_size), raw_size <= 250 ? 1 : 0,
                  static_cast<unsigned long>(micros() - sweep_started),
                  sweep_free, ESP.getMaxFreeBlockSize());
    delay(0);
  }
  metric("payload_sweep_complete_free_heap");
#endif

#if defined(BUILD_ENDURANCE)
  endurance_started_us = micros();
  send_endurance_packet();
#elif !defined(BUILD_RNS_RECEIVER_ONLY)
  const uint32_t packet_build_start = micros();
#if defined(BUILD_MAC_ROLE_FRAMING)
  static uint8_t payload_raw[383];
  for (uint16_t i = 0; i < sizeof(payload_raw); ++i)
    payload_raw[i] = static_cast<uint8_t>(i);
#else
  const uint8_t payload_raw[] = {1, 2, 3, 4, 5, 6, 7, 8};
#endif
  RNS::Bytes payload(payload_raw, sizeof(payload_raw));
  RNS::Packet packet(destination, payload);
  Serial.printf("METRIC,packet_build_us,%lu\n", micros() - packet_build_start);
  metric("packet_created_free_heap");
  const uint32_t crypto_start = micros();
  packet.pack();
  Serial.printf("METRIC,crypto_us,%lu\n", micros() - crypto_start);
  metric("packet_packed_free_heap");
#if defined(BUILD_ESPNOW)
#if !defined(BUILD_RNS_RECEIVER_ONLY)
  packet_sent_us = micros();
  packet_receipt = packet.receipt_send();
  if (packet_receipt) packet_receipt.set_delivery_callback(proof_received);
#endif
  metric("packet_send_returned_free_heap");
#endif
  Serial.printf("METRIC,packet_raw_bytes,%u\n", packet.raw().size());
  Serial.printf("METRIC,boot_to_packet_us,%lu\n", micros() - boot_us);
#endif
#endif

  Serial.printf("METRIC,minimum_free_heap,%u\n", minimum_free_heap);
}

void loop() {
#if defined(BUILD_RNS_ENDPOINT)
#if defined(BUILD_ESPNOW)
  espnow.poll();
#endif
  reticulum.loop();
#if defined(BUILD_ENDURANCE)
  if (!endurance_done && endurance_send_pending) {
    endurance_send_pending = false;
    send_endurance_packet();
  }
  if (!endurance_done && packet_sent_us != 0 &&
      static_cast<uint32_t>(micros() - packet_sent_us) > 2000000UL &&
      !endurance_send_pending) {
    ++endurance_failed;
    endurance_send_pending = true;
  }
#endif
#endif
  delay(10);
}
