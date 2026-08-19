#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}
#include <SHA256.h>
#include "espnow_identity_mac.h"

#if !defined(BUILD_MAC_ROLE_SENDER) && !defined(BUILD_MAC_ROLE_RECEIVER)
#error "select one MAC role probe"
#endif

using Role = EspNowIdentityMac::EspNowFrameRole;

static const char *role_name(Role role) {
  switch (role) {
    case Role::Complete: return "COMPLETE";
    case Role::Start: return "START";
    case Role::Continuation: return "CONT";
    case Role::Reserved: return "RESERVED";
  }
  return "INVALID";
}

static void sha256(const uint8_t *input, std::size_t length,
                   uint8_t digest[32]) {
  SHA256 hash;
  hash.reset(); hash.update(input, length); hash.finalize(digest, 32);
}

static void mac_for_role(const uint8_t logical[6], Role role, uint8_t out[6]) {
  const auto alias = EspNowIdentityMac::mac_for_role(
      EspNowIdentityMac::logical_mac_from_alias(logical), role);
  memcpy(out, alias.data(), alias.size());
}

static bool decode_role_mac(const uint8_t mac[6], uint8_t logical[6], Role &role) {
  role = EspNowIdentityMac::role_from_mac(mac);
  const auto decoded = EspNowIdentityMac::logical_mac_from_alias(mac);
  memcpy(logical, decoded.data(), decoded.size());
  return EspNowIdentityMac::is_locally_administered_unicast(decoded) &&
         role != Role::Reserved;
}

static const uint8_t receiver_public_identity[64] = {
    0xfd, 0x48, 0xf2, 0x3e, 0xf4, 0x7e, 0x1f, 0x18, 0x5f, 0x29, 0xf0,
    0xd1, 0x86, 0xc2, 0xd8, 0x97, 0x02, 0xdc, 0x4d, 0xc6, 0x0f, 0x96,
    0x75, 0x51, 0x39, 0x3d, 0xe7, 0xcf, 0x85, 0x56, 0x07, 0x39,
    0x06, 0x6e, 0x89, 0xd8, 0xbd, 0xd6, 0xc0, 0xdb, 0x8d, 0x82, 0xe0,
    0xb2, 0x04, 0xe6, 0xd9, 0xdb, 0x26, 0x71, 0xf0, 0x80, 0xd7, 0x10,
    0xfa, 0x96, 0xc3, 0x0c, 0xb4, 0xcb, 0x09, 0x36, 0xb3, 0x3d};
static const uint8_t sender_public_identity[64] = {
    0x07, 0xa3, 0x7c, 0xbc, 0x14, 0x20, 0x93, 0xc8, 0xb7, 0x55, 0xdc,
    0x1b, 0x10, 0xe8, 0x6c, 0xb4, 0x26, 0x37, 0x4a, 0xd1, 0x6a, 0xa8,
    0x53, 0xed, 0x0b, 0xdf, 0xc0, 0xb2, 0xb8, 0x6d, 0x1c, 0x7c,
    0xe7, 0xf1, 0x62, 0xa1, 0x0b, 0xec, 0x55, 0x9a, 0xfe, 0xa1, 0x95,
    0xe4, 0xdc, 0xe8, 0x4b, 0x69, 0x56, 0x8d, 0x5d, 0x2c, 0xb0, 0x96,
    0x3e, 0xb4, 0x46, 0xc0, 0x68, 0x5e, 0x2b, 0x17, 0xf2, 0xf0};

static bool derive(const uint8_t identity[64], uint8_t logical[6]) {
  EspNowIdentityMac::MacAddress value{};
  if (!EspNowIdentityMac::derive_logical_mac(identity, 64, sha256, value))
    return false;
  memcpy(logical, value.data(), value.size());
  return true;
}

static void print_mac(const char *label, const uint8_t mac[6]) {
  Serial.printf("%s,%02x:%02x:%02x:%02x:%02x:%02x\n", label, mac[0], mac[1],
                mac[2], mac[3], mac[4], mac[5]);
}

static constexpr uint8_t kChannel = 1;

#if defined(BUILD_MAC_ROLE_SENDER)
static uint8_t destination_mac[6]{};
static uint8_t logical_mac[6]{};
static volatile bool callback_pending = false;
static volatile uint8_t callback_status = 1;
static volatile uint32_t callback_at_us = 0;
static uint32_t send_started_us = 0;
static uint32_t attempts = 0;
static uint32_t successes = 0;
static uint32_t failures = 0;
static uint64_t switch_sum_us = 0;
static uint32_t switch_min_us = UINT32_MAX;
static uint32_t switch_max_us = 0;
static bool waiting = false;
static bool finished = false;
static constexpr uint32_t kAttempts = 3000;

static void send_callback(uint8_t *, uint8_t status) {
  callback_status = status;
  callback_at_us = micros();
  callback_pending = true;
}

static Role role_for_attempt(uint32_t attempt) {
  return static_cast<Role>(attempt % 3U);
}

static uint8_t length_for_attempt(uint32_t attempt, Role role) {
  static const uint8_t continuation_lengths[] = {1, 2, 10, 50, 100, 187, 249, 250};
  if (role == Role::Continuation)
    return continuation_lengths[(attempt / 3U) %
                                (sizeof(continuation_lengths) /
                                 sizeof(continuation_lengths[0]))];
  return role == Role::Complete ? 250 : 250;
}

static void begin_send() {
  const Role role = role_for_attempt(attempts);
  uint8_t role_mac[6];
  mac_for_role(logical_mac, role, role_mac);
  const uint32_t switch_started = micros();
  const bool switched = wifi_set_macaddr(STATION_IF, role_mac);
  const uint32_t switch_us = micros() - switch_started;
  uint8_t observed[6]{};
  const bool read_ok = wifi_get_macaddr(STATION_IF, observed);
  const bool exact = read_ok && memcmp(role_mac, observed, 6) == 0;
  switch_sum_us += switch_us;
  if (switch_us < switch_min_us) switch_min_us = switch_us;
  if (switch_us > switch_max_us) switch_max_us = switch_us;

  const uint8_t length = length_for_attempt(attempts, role);
  static uint8_t payload[250];
  memset(payload, role == Role::Complete ? 0x11 :
                  role == Role::Start ? 0x22 : 0x33, length);
  send_started_us = micros();
  const int result = switched && exact
                         ? esp_now_send(destination_mac, payload, length)
                         : -999;
  const uint32_t enqueue_us = micros() - send_started_us;
  Serial.printf("TX,%lu,%s,%u,%u,%u,%lu,%lu\n",
                static_cast<unsigned long>(attempts), role_name(role), length,
                switched && exact ? 1 : 0, result == 0 ? 1 : 0,
                static_cast<unsigned long>(switch_us),
                static_cast<unsigned long>(enqueue_us));
  if (result != 0) {
    ++failures;
    ++attempts;
    waiting = false;
  } else {
    waiting = true;
  }
}

static void sender_setup() {
  uint8_t factory[6]{};
  uint8_t softap[6]{};
  wifi_get_macaddr(STATION_IF, factory);
  wifi_get_macaddr(SOFTAP_IF, softap);
  if (!derive(sender_public_identity, logical_mac) ||
      !derive(receiver_public_identity, destination_mac)) {
    Serial.println("ERROR,identity_mac_derivation"); return;
  }
  uint8_t complete[6];
  mac_for_role(logical_mac, Role::Complete, complete);
  wifi_set_macaddr(STATION_IF, complete);
  print_mac("DATA,factory_or_current_mac", factory);
  print_mac("DATA,softap_mac", softap);
  print_mac("DATA,logical_complete_mac", complete);
  print_mac("DATA,destination_mac", destination_mac);
  if (esp_now_init() != 0) {
    Serial.println("ERROR,espnow_init");
    return;
  }
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_send_cb(send_callback);
  const int peer = esp_now_add_peer(destination_mac, ESP_NOW_ROLE_COMBO,
                                    kChannel, nullptr, 0);
  Serial.printf("METRIC,peer_add_ok,%u\n", peer == 0 ? 1 : 0);
}

static void sender_loop() {
  if (finished) return;
  if (callback_pending) {
    noInterrupts();
    const uint8_t status = callback_status;
    const uint32_t callback_time = callback_at_us;
    callback_pending = false;
    interrupts();
    const uint32_t callback_us = callback_time - send_started_us;
    if (status == 0) ++successes; else ++failures;
    Serial.printf("ACK,%lu,%u,%lu\n", static_cast<unsigned long>(attempts),
                  status == 0 ? 1 : 0,
                  static_cast<unsigned long>(callback_us));
    ++attempts;
    waiting = false;
  }
  if (!waiting && attempts < kAttempts) begin_send();
  if (attempts >= kAttempts && !waiting) {
    finished = true;
    Serial.printf("METRIC,attempts,%lu\n", static_cast<unsigned long>(attempts));
    Serial.printf("METRIC,successful_sends,%lu\n",
                  static_cast<unsigned long>(successes));
    Serial.printf("METRIC,failed_sends,%lu\n", static_cast<unsigned long>(failures));
    Serial.printf("METRIC,mac_switch_min_us,%lu\n",
                  static_cast<unsigned long>(switch_min_us));
    Serial.printf("METRIC,mac_switch_mean_us,%lu\n",
                  static_cast<unsigned long>(switch_sum_us / attempts));
    Serial.printf("METRIC,mac_switch_max_us,%lu\n",
                  static_cast<unsigned long>(switch_max_us));
    Serial.printf("METRIC,free_heap,%u\n", ESP.getFreeHeap());
    Serial.println("METRIC,probe_complete,1");
  }
}
#endif

#if defined(BUILD_MAC_ROLE_RECEIVER)
struct RxFrame {
  uint8_t mac[6];
  uint8_t data[250];
  uint8_t length;
};
static RxFrame rx_queue[8];
static volatile uint8_t rx_head = 0;
static volatile uint8_t rx_tail = 0;
static volatile uint32_t rx_dropped = 0;
static uint32_t rx_total = 0;
static uint32_t rx_wrong_mac = 0;
static uint32_t rx_wrong_payload = 0;
static uint32_t rx_wrong_length = 0;
static uint8_t receiver_logical[6]{};

static void receive_callback(uint8_t *mac, uint8_t *data, uint8_t len) {
  const uint8_t next = static_cast<uint8_t>((rx_head + 1U) % 8U);
  if (next == rx_tail) {
    ++rx_dropped;
    return;
  }
  RxFrame &frame = rx_queue[rx_head];
  memcpy(frame.mac, mac, 6);
  memcpy(frame.data, data, len);
  frame.length = len;
  rx_head = next;
}

static void receiver_setup() {
  uint8_t factory[6]{};
  uint8_t softap[6]{};
  wifi_get_macaddr(STATION_IF, factory);
  wifi_get_macaddr(SOFTAP_IF, softap);
  uint8_t own_logical[6]{};
  if (!derive(sender_public_identity, receiver_logical) ||
      !derive(receiver_public_identity, own_logical)) {
    Serial.println("ERROR,identity_mac_derivation"); return;
  }
  uint8_t complete[6];
  mac_for_role(own_logical, Role::Complete, complete);
  const bool set_ok = wifi_set_macaddr(STATION_IF, complete);
  print_mac("DATA,factory_or_current_mac", factory);
  print_mac("DATA,softap_mac", softap);
  print_mac("DATA,receiver_complete_mac", complete);
  Serial.printf("METRIC,receiver_mac_set_ok,%u\n", set_ok ? 1 : 0);
  if (esp_now_init() != 0) {
    Serial.println("ERROR,espnow_init");
    return;
  }
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_recv_cb(receive_callback);
  Serial.println("METRIC,receiver_ready,1");
}

static void receiver_loop() {
  while (rx_tail != rx_head) {
    RxFrame frame;
    noInterrupts();
    frame = rx_queue[rx_tail];
    rx_tail = static_cast<uint8_t>((rx_tail + 1U) % 8U);
    interrupts();
    uint8_t logical[6]{};
    Role role = Role::Complete;
    const bool mac_ok = decode_role_mac(frame.mac, logical, role);
    const bool payload_ok = frame.length >= 1 &&
        [&]() {
          const uint8_t expected = role == Role::Complete ? 0x11 :
                                   role == Role::Start ? 0x22 : 0x33;
          for (uint8_t i = 0; i < frame.length; ++i)
            if (frame.data[i] != expected) return false;
          return true;
        }();
    const bool length_ok =
        role != Role::Continuation || frame.length == 1 || frame.length == 2 ||
        frame.length == 10 || frame.length == 50 || frame.length == 100 ||
        frame.length == 187 || frame.length == 249 || frame.length == 250;
    ++rx_total;
    if (!mac_ok) ++rx_wrong_mac;
    if (!payload_ok) ++rx_wrong_payload;
    if (!length_ok) ++rx_wrong_length;
    Serial.printf("RX,%lu,%s,%02x:%02x:%02x:%02x:%02x:%02x,%u,%u,%u\n",
                  static_cast<unsigned long>(rx_total), role_name(role),
                  frame.mac[0], frame.mac[1], frame.mac[2], frame.mac[3],
                  frame.mac[4], frame.mac[5], frame.length, mac_ok ? 1 : 0,
                  payload_ok && length_ok ? 1 : 0);
    if ((rx_total % 100U) == 0) {
      Serial.printf("METRIC,received_frames,%lu\n",
                    static_cast<unsigned long>(rx_total));
      Serial.printf("METRIC,wrong_source_mac,%lu\n",
                    static_cast<unsigned long>(rx_wrong_mac));
      Serial.printf("METRIC,wrong_payload,%lu\n",
                    static_cast<unsigned long>(rx_wrong_payload));
      Serial.printf("METRIC,wrong_length,%lu\n",
                    static_cast<unsigned long>(rx_wrong_length));
      Serial.printf("METRIC,rx_queue_dropped,%lu\n",
                    static_cast<unsigned long>(rx_dropped));
    }
  }
}
#endif

void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.printf("METRIC,cpu_freq_mhz,%u\n", ESP.getCpuFreqMHz());
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  wifi_station_disconnect();
  wifi_set_channel(kChannel);
#if defined(BUILD_MAC_ROLE_SENDER)
  sender_setup();
#else
  receiver_setup();
#endif
}

void loop() {
#if defined(BUILD_MAC_ROLE_SENDER)
  sender_loop();
#else
  receiver_loop();
#endif
  yield();
}
