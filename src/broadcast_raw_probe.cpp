#include <Arduino.h>

#if defined(ESP8266)
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}
#include <SHA256.h>
#else
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>
#endif

#include "espnow_identity_mac.h"
#include "../firmware/esp32-modem/src/mac_role_reassembly.h"

// Three-node MAC_ROLE/BROADCAST hardware harness. The final three patterns are
// deliberately not globally serialized: the ESP32 observes two source-keyed
// START states before either continuation is sent.
namespace {
constexpr uint8_t kBroadcast[6] = {255, 255, 255, 255, 255, 255};
constexpr uint8_t kChannel = 1, kQueueSlots = 8;

#if defined(BUILD_BROADCAST_NODE_A)
constexpr char kNode[] = "ESP8266_A";
constexpr uint8_t kPayloadSalt = 0x11;
const uint8_t kIdentity[64] = {0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};
#elif defined(BUILD_BROADCAST_NODE_B)
constexpr char kNode[] = "ESP8266_B";
constexpr uint8_t kPayloadSalt = 0x61;
const uint8_t kIdentity[64] = {0x07,0xa3,0x7c,0xbc,0x14,0x20,0x93,0xc8,0xb7,0x55,0xdc,0x1b,0x10,0xe8,0x6c,0xb4,0x26,0x37,0x4a,0xd1,0x6a,0xa8,0x53,0xed,0x0b,0xdf,0xc0,0xb2,0xb8,0x6d,0x1c,0x7c,0xe7,0xf1,0x62,0xa1,0x0b,0xec,0x55,0x9a,0xfe,0xa1,0x95,0xe4,0xdc,0xe8,0x4b,0x69,0x56,0x8d,0x5d,0x2c,0xb0,0x96,0x3e,0xb4,0x46,0xc0,0x68,0x5e,0x2b,0x17,0xf2,0xf0};
#elif defined(BUILD_BROADCAST_NODE_ESP32)
constexpr char kNode[] = "ESP32";
constexpr uint8_t kPayloadSalt = 0xa1;
const uint8_t kIdentity[64] = {0x64,0xb1,0x01,0xb1,0xd0,0xbe,0x5a,0x87,0x04,0xbd,0x07,0x8f,0x98,0x95,0x00,0x1f,0xc0,0x3e,0x8e,0x9f,0x95,0x22,0xf1,0x88,0xdd,0x12,0x8d,0x98,0x46,0xd4,0x84,0x66,0x88,0x2d,0x0e,0xa3,0xb2,0x86,0x4e,0x7a,0x58,0x7f,0x3e,0x69,0x8c,0xea,0x44,0x59,0x99,0x83,0x12,0xe6,0x55,0xe0,0x5f,0xa5,0xe8,0xb5,0x11,0x9d,0x8b,0xaa,0xc8,0xcd};
#else
#error "Select one broadcast harness role"
#endif

enum class Kind : uint8_t { RawComplete, Fragment };
struct Scheduled { uint32_t at_ms; Kind kind; uint8_t packet; uint8_t length; EspNowIdentityMac::EspNowFrameRole role; };

// Raw COMPLETE regression, sequential 500-byte regression, then:
// p1 A_START B_START A_CONT B_CONT; p2 reverses completion; p3 inserts an
// ESP32 COMPLETE while A and B are pending.
#if defined(BUILD_BROADCAST_NODE_A)
constexpr Scheduled kSchedule[] = {
  {12000, Kind::RawComplete, 0, 1, EspNowIdentityMac::EspNowFrameRole::Complete}, {12700, Kind::RawComplete, 0, 50, EspNowIdentityMac::EspNowFrameRole::Complete}, {13400, Kind::RawComplete, 0, 250, EspNowIdentityMac::EspNowFrameRole::Complete},
  {24000, Kind::Fragment, 0, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {24100, Kind::Fragment, 0, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
  {30000, Kind::Fragment, 1, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {30100, Kind::Fragment, 1, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
  {34000, Kind::Fragment, 2, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {34150, Kind::Fragment, 2, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
  {38000, Kind::Fragment, 3, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {38150, Kind::Fragment, 3, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
};
#elif defined(BUILD_BROADCAST_NODE_B)
constexpr Scheduled kSchedule[] = {
  {16000, Kind::RawComplete, 0, 1, EspNowIdentityMac::EspNowFrameRole::Complete}, {16700, Kind::RawComplete, 0, 50, EspNowIdentityMac::EspNowFrameRole::Complete}, {17400, Kind::RawComplete, 0, 250, EspNowIdentityMac::EspNowFrameRole::Complete},
  {28000, Kind::Fragment, 0, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {28100, Kind::Fragment, 0, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
  {30050, Kind::Fragment, 1, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {30150, Kind::Fragment, 1, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
  {34050, Kind::Fragment, 2, 250, EspNowIdentityMac::EspNowFrameRole::Start}, {34100, Kind::Fragment, 2, 250, EspNowIdentityMac::EspNowFrameRole::Continuation},
  {38050, Kind::RawComplete, 9, 50, EspNowIdentityMac::EspNowFrameRole::Complete},
};
#else
constexpr Scheduled kSchedule[] = {
  {8000, Kind::RawComplete, 0, 1, EspNowIdentityMac::EspNowFrameRole::Complete}, {8700, Kind::RawComplete, 0, 50, EspNowIdentityMac::EspNowFrameRole::Complete}, {9400, Kind::RawComplete, 0, 250, EspNowIdentityMac::EspNowFrameRole::Complete},
};
#endif

struct Frame { uint8_t source[6], bytes[250], length; };
Frame queue[kQueueSlots]; volatile uint8_t head = 0, tail = 0;
volatile uint32_t queue_drops = 0, callback_count = 0;
volatile bool tx_callback_pending = false, tx_callback_ok = false;
uint32_t rx_count = 0, valid_count = 0, bad_count = 0, tx_callbacks = 0;
uint32_t fragment_ok = 0, complete_while_pending = 0, pending_peak = 0, restoration_failures = 0;
EspNowIdentityMac::MacAddress logical{}; MacRoleReassembly::Reassembler<4> reassembly(250000); uint8_t reassembled[500]{};
size_t schedule_index = 0; bool tx_busy = false;

void sha256(const uint8_t *input, size_t length, uint8_t digest[32]) {
#if defined(ESP8266)
  SHA256 hash; hash.reset(); hash.update(input, length); hash.finalize(digest, 32);
#else
  mbedtls_sha256_context context; mbedtls_sha256_init(&context); mbedtls_sha256_starts_ret(&context, 0); mbedtls_sha256_update_ret(&context, input, length); mbedtls_sha256_finish_ret(&context, digest); mbedtls_sha256_free(&context);
#endif
}
void print_mac(const uint8_t mac[6]) { Serial.printf("%02x:%02x:%02x:%02x:%02x:%02x", mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]); }
bool set_mac(const uint8_t mac[6]) {
#if defined(ESP8266)
  uint8_t actual[6]{}; return wifi_set_macaddr(STATION_IF, const_cast<uint8_t *>(mac)) && wifi_get_macaddr(STATION_IF, actual) && !memcmp(actual, mac, 6);
#else
  uint8_t actual[6]{}; return esp_wifi_set_mac(WIFI_IF_STA, mac) == ESP_OK && esp_wifi_get_mac(WIFI_IF_STA, actual) == ESP_OK && !memcmp(actual, mac, 6);
#endif
}
void enqueue(const uint8_t *source, const uint8_t *bytes, uint8_t length) { const uint8_t next = uint8_t((head + 1) % kQueueSlots); if (next == tail) { ++queue_drops; return; } memcpy(queue[head].source, source, 6); memcpy(queue[head].bytes, bytes, length); queue[head].length = length; head = next; ++callback_count; }
#if defined(ESP8266)
void receive_cb(uint8_t *source, uint8_t *bytes, uint8_t length) { if (source && bytes && length) enqueue(source, bytes, length); }
void send_cb(uint8_t *, uint8_t status) { ++tx_callbacks; tx_callback_ok = status == 0; tx_callback_pending = true; }
#else
void receive_cb(const uint8_t *source, const uint8_t *bytes, int length) { if (source && bytes && length > 0 && length <= 250) enqueue(source, bytes, uint8_t(length)); }
void send_cb(const uint8_t *, esp_now_send_status_t status) { ++tx_callbacks; tx_callback_ok = status == ESP_NOW_SEND_SUCCESS; tx_callback_pending = true; }
#endif
uint8_t fragment_value(uint16_t index, uint8_t packet) { return uint8_t(index * 19u + kPayloadSalt + packet * 7u); }
bool valid_fragment(const uint8_t *bytes, uint16_t length) { const uint8_t salt = bytes[0]; for (uint16_t i = 0; i < length; ++i) if (bytes[i] != uint8_t(i * 19u + salt)) return false; return true; }
bool send(const Scheduled &event) {
  uint8_t bytes[250]{};
  if (event.kind == Kind::RawComplete) for (uint8_t i = 0; i < event.length; ++i) bytes[i] = event.packet == 9 ? uint8_t(0xc3u + i * 7u) : uint8_t(i * 29u + event.length);
  else for (uint16_t i = 0; i < event.length; ++i) bytes[i] = fragment_value(event.role == EspNowIdentityMac::EspNowFrameRole::Continuation ? i + 250 : i, event.packet);
  const auto source = EspNowIdentityMac::mac_for_role(logical, event.role);
  const bool selected = set_mac(source.data());
#if defined(ESP8266)
  const bool sent = esp_now_send(const_cast<uint8_t *>(kBroadcast), bytes, event.length) == 0;
#else
  const bool sent = esp_now_send(kBroadcast, bytes, event.length) == ESP_OK;
#endif
  Serial.printf("EVENT,tx,%s,role=%u,packet=%u,length=%u,selected=%u,sent=%u\n", kNode, uint8_t(event.role), event.packet, event.length, selected, sent);
  tx_busy = selected && sent; if (!tx_busy) { if (!set_mac(EspNowIdentityMac::mac_for_role(logical, EspNowIdentityMac::EspNowFrameRole::Complete).data())) ++restoration_failures; }
  return tx_busy;
}
void service_tx() {
  if (tx_busy && tx_callback_pending) { tx_callback_pending = false; const bool restored = set_mac(EspNowIdentityMac::mac_for_role(logical, EspNowIdentityMac::EspNowFrameRole::Complete).data()); if (!restored) ++restoration_failures; Serial.printf("EVENT,tx_callback,%s,ok=%u,complete_restored=%u\n", kNode, tx_callback_ok, restored); tx_busy = false; }
  if (schedule_index < sizeof(kSchedule) / sizeof(kSchedule[0]) && !tx_busy && millis() >= kSchedule[schedule_index].at_ms) send(kSchedule[schedule_index++]);
}
void drain() {
  while (tail != head) {
    Frame frame; noInterrupts(); frame = queue[tail]; tail = uint8_t((tail + 1) % kQueueSlots); interrupts(); ++rx_count;
    const auto role = EspNowIdentityMac::role_from_mac(frame.source); size_t length = 0;
    const auto result = reassembly.ingest(frame.source, frame.bytes, frame.length, micros(), reassembled, length);
    if (result == MacRoleReassembly::Result::Accepted) { const uint32_t active = reassembly.active(); if (active > pending_peak) pending_peak = active; Serial.printf("EVENT,fragment_pending,%s,source=", kNode); print_mac(frame.source); Serial.printf(",active=%lu\n", (unsigned long)active); continue; }
    if (result != MacRoleReassembly::Result::Complete) { ++bad_count; continue; }
    bool exact = false;
    if (length >= 251) { exact = valid_fragment(reassembled, length); if (exact) ++fragment_ok; }
    else if (length == 50 && reassembled[0] == 0xc3) { exact = true; for (uint8_t i = 0; i < length; ++i) exact &= reassembled[i] == uint8_t(0xc3u + i * 7u); if (exact && reassembly.active()) ++complete_while_pending; }
    else { exact = true; for (uint16_t i = 0; i < length; ++i) exact &= reassembled[i] == uint8_t(i * 29u + length); }
    if (exact) ++valid_count; else ++bad_count;
    Serial.printf("EVENT,rx,%s,role=%u,source=", kNode, uint8_t(role)); print_mac(frame.source); Serial.printf(",length=%u,exact=%u,active=%u\n", unsigned(length), exact, unsigned(reassembly.active()));
  }
}
}  // namespace

void setup() {
  Serial.begin(115200); delay(200); EspNowIdentityMac::derive_logical_mac(kIdentity, sizeof(kIdentity), sha256, logical);
  const auto complete = EspNowIdentityMac::mac_for_role(logical, EspNowIdentityMac::EspNowFrameRole::Complete); WiFi.mode(WIFI_STA);
#if defined(ESP8266)
  WiFi.persistent(false); wifi_station_disconnect(); const bool channel_ok = wifi_set_channel(kChannel); const bool mac_ok = set_mac(complete.data()); const bool init_ok = esp_now_init() == 0; esp_now_set_self_role(ESP_NOW_ROLE_COMBO); esp_now_register_recv_cb(receive_cb); esp_now_register_send_cb(send_cb); const bool peer_ok = esp_now_add_peer(const_cast<uint8_t *>(kBroadcast), ESP_NOW_ROLE_COMBO, kChannel, nullptr, 0) == 0;
#else
  WiFi.disconnect(false, false); const bool channel_ok = esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) == ESP_OK; const bool mac_ok = set_mac(complete.data()); const bool init_ok = esp_now_init() == ESP_OK; esp_now_register_recv_cb(receive_cb); esp_now_register_send_cb(send_cb); esp_now_peer_info_t peer{}; memcpy(peer.peer_addr, kBroadcast, 6); peer.channel = kChannel; peer.ifidx = WIFI_IF_STA; const bool peer_ok = esp_now_add_peer(&peer) == ESP_OK || esp_now_is_peer_exist(kBroadcast);
#endif
  Serial.printf("EVENT,ready,%s,channel=%u,channel_ok=%u,mac_ok=%u,init_ok=%u,peer_ok=%u,complete=", kNode, kChannel, channel_ok, mac_ok, init_ok, peer_ok); print_mac(complete.data()); Serial.println();
}
void loop() {
  drain(); service_tx(); reassembly.expire(micros());
  if (millis() > 70000 && schedule_index == sizeof(kSchedule) / sizeof(kSchedule[0]) && !tx_busy) { static bool reported = false; if (!reported) { reported = true; const auto &r = reassembly.counters(); Serial.printf("METRIC,summary,%s,rx=%lu,valid=%lu,bad=%lu,fragment_ok=%lu,pending_peak=%lu,complete_while_pending=%lu,callback=%lu,queue_drop=%lu,tx_callback=%lu,restore_fail=%lu,orphan=%lu,abort=%lu,timeout=%lu\n", kNode, (unsigned long)rx_count, (unsigned long)valid_count, (unsigned long)bad_count, (unsigned long)fragment_ok, (unsigned long)pending_peak, (unsigned long)complete_while_pending, (unsigned long)callback_count, (unsigned long)queue_drops, (unsigned long)tx_callbacks, (unsigned long)restoration_failures, (unsigned long)r.orphan_continuation, (unsigned long)r.aborted, (unsigned long)r.timeout); } }
  delay(1);
}
