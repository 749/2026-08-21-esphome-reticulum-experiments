#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>

#include "../../../src/espnow_identity_mac.h"
#include "mac_role_reassembly.h"

// Opaque packet physical interface. It deliberately has no serial or Reticulum
// dependency, so an ESP32 modem and a future microReticulum transport node can
// use exactly the same broadcast medium implementation.
class EspNowInterface {
 public:
  static constexpr uint16_t kMaxPacket = 500;
  inline static constexpr uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  struct Metrics { uint32_t rx_frames = 0, rx_packets = 0, rx_fragments = 0,
    rx_queue_drop = 0, tx_frames = 0, tx_packets = 0, tx_callback_fail = 0,
    mac_fail = 0; };
  struct RxMetadata { uint8_t source[6]{}; int8_t rssi = INT8_MIN;
    uint8_t physical_frames = 0; bool reassembled = false; };
  using PacketHandler = void (*)(const uint8_t *packet, uint16_t length, const RxMetadata &metadata);

  explicit EspNowInterface(PacketHandler handler) : handler_(handler), reassembly_(250000) {}
  bool configure(uint8_t channel, const uint8_t public_identity[64]) {
    if (channel < 1 || channel > 14 || !public_identity) return false;
    if (!EspNowIdentityMac::derive_logical_mac(public_identity, 64, sha256, logical_)) return false;
    channel_ = channel;
    complete_ = EspNowIdentityMac::mac_for_role(logical_, EspNowIdentityMac::EspNowFrameRole::Complete);
    if (online_) esp_now_deinit();
    WiFi.mode(WIFI_STA); WiFi.disconnect(false, false);
    if (esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE) != ESP_OK || !select(complete_) || esp_now_init() != ESP_OK) return false;
    active_ = this; esp_now_register_recv_cb(receive_cb); esp_now_register_send_cb(send_cb);
    esp_now_peer_info_t peer{}; memcpy(peer.peer_addr, kBroadcast, 6); peer.channel = channel_; peer.ifidx = WIFI_IF_STA;
    online_ = esp_now_add_peer(&peer) == ESP_OK || esp_now_is_peer_exist(kBroadcast);
    return online_;
  }
  bool send_packet(const uint8_t *packet, uint16_t length) {
    if (!online_ || busy_ || !packet || length == 0 || length > kMaxPacket) return false;
    memcpy(tx_, packet, length); tx_length_ = length; tx_index_ = 0; tx_count_ = length <= 250 ? 1 : 2;
    tx_copy_ = 0; repeat_at_ = 0; busy_ = true;
    return transmit() || (busy_ = false, restore(), false);
  }
  void loop() {
    service_tx(); reassembly_.expire(micros());
    while (tail_ != head_) {
      RadioFrame frame; noInterrupts(); frame = queue_[tail_]; tail_ = uint8_t((tail_ + 1) % kQueueSlots); interrupts();
      size_t length = 0; const auto result = reassembly_.ingest(frame.source, frame.bytes, frame.length, frame.at, rx_, length);
      if (result == MacRoleReassembly::Result::Accepted) { ++metrics_.rx_fragments; continue; }
      if (result == MacRoleReassembly::Result::Complete) {
        ++metrics_.rx_packets;
        if (handler_) {
          RxMetadata metadata{};
          const auto canonical = EspNowIdentityMac::logical_mac_from_alias(frame.source);
          memcpy(metadata.source, canonical.data(), 6);
          metadata.physical_frames = EspNowIdentityMac::role_from_mac(frame.source) ==
              EspNowIdentityMac::EspNowFrameRole::Complete ? 1 : 2;
          metadata.reassembled = metadata.physical_frames == 2;
          handler_(rx_, length, metadata);
        }
      }
    }
  }
  bool busy() const { return busy_; }
  const Metrics &metrics() const { return metrics_; }
  const MacRoleReassembly::Counters &reassembly_metrics() const { return reassembly_.counters(); }
  const EspNowIdentityMac::MacAddress &complete_mac() const { return complete_; }

 private:
  static constexpr uint8_t kQueueSlots = 8;
  static constexpr uint8_t kTxCopies = 2;
  static constexpr uint32_t kCallbackTimeoutUs = 100000;
  static constexpr uint32_t kCopyGapUs = 20000;
  struct RadioFrame { uint8_t source[6], bytes[250], length; uint32_t at; };
  static void sha256(const uint8_t *input, size_t length, uint8_t digest[32]) {
    mbedtls_sha256_context ctx; mbedtls_sha256_init(&ctx); mbedtls_sha256_starts_ret(&ctx, 0);
    mbedtls_sha256_update_ret(&ctx, input, length); mbedtls_sha256_finish_ret(&ctx, digest); mbedtls_sha256_free(&ctx);
  }
  bool select(const EspNowIdentityMac::MacAddress &mac) {
    uint8_t actual[6]{};
    if (esp_wifi_set_mac(WIFI_IF_STA, mac.data()) != ESP_OK || esp_wifi_get_mac(WIFI_IF_STA, actual) != ESP_OK || memcmp(actual, mac.data(), 6)) { ++metrics_.mac_fail; return false; }
    return true;
  }
  void restore() { select(complete_); }
  bool transmit() {
    const auto role = tx_count_ == 1 ? EspNowIdentityMac::EspNowFrameRole::Complete : tx_index_ ? EspNowIdentityMac::EspNowFrameRole::Continuation : EspNowIdentityMac::EspNowFrameRole::Start;
    if (!select(EspNowIdentityMac::mac_for_role(logical_, role))) return false;
    const uint16_t offset = tx_index_ ? 250 : 0, length = tx_count_ == 1 ? tx_length_ : tx_index_ ? tx_length_ - 250 : 250;
    callback_ = false; started_ = micros(); ++metrics_.tx_frames;
    return esp_now_send(kBroadcast, tx_ + offset, length) == ESP_OK;
  }
  void service_tx() {
    if (!busy_) return;
    if (repeat_at_) {
      if (int32_t(micros() - repeat_at_) < 0) return;
      repeat_at_ = 0;
      if (!transmit()) { ++metrics_.tx_callback_fail; busy_ = false; restore(); }
      return;
    }
    if (!callback_ && uint32_t(micros() - started_) > kCallbackTimeoutUs) { ++metrics_.tx_callback_fail; busy_ = false; restore(); return; }
    if (!callback_) return; callback_ = false;
    if (callback_status_) { ++metrics_.tx_callback_fail; busy_ = false; restore(); return; }
    if (++tx_index_ < tx_count_) { if (!transmit()) { ++metrics_.tx_callback_fail; busy_ = false; restore(); } return; }
    if (++tx_copy_ < kTxCopies) { tx_index_ = 0; repeat_at_ = micros() + kCopyGapUs; return; }
    busy_ = false; ++metrics_.tx_packets; restore();
  }
  // Arduino-ESP32 2.0.x exposes source/data/length only. Newer IDF callback
  // metadata can be added without changing the packet-facing interface.
  static void receive_cb(const uint8_t *source, const uint8_t *data, int length) {
    if (!active_ || !source || !data || length < 1 || length > 250) return;
    const uint8_t next = uint8_t((active_->head_ + 1) % kQueueSlots);
    if (next == active_->tail_) { ++active_->metrics_.rx_queue_drop; return; }
    auto &frame = active_->queue_[active_->head_]; memcpy(frame.source, source, 6); memcpy(frame.bytes, data, length); frame.length = uint8_t(length); frame.at = micros(); active_->head_ = next; ++active_->metrics_.rx_frames;
  }
  static void send_cb(const uint8_t *, esp_now_send_status_t status) { if (active_ && active_->busy_) { active_->callback_status_ = status == ESP_NOW_SEND_SUCCESS ? 0 : 1; active_->callback_ = true; } }
  inline static EspNowInterface *active_ = nullptr;
  PacketHandler handler_; uint8_t channel_ = 1; bool online_ = false, busy_ = false;
  EspNowIdentityMac::MacAddress logical_{}, complete_{};
  RadioFrame queue_[kQueueSlots]{}; volatile uint8_t head_ = 0, tail_ = 0;
  MacRoleReassembly::Reassembler<4> reassembly_; uint8_t rx_[500]{};
  uint8_t tx_[500]{}; uint16_t tx_length_ = 0; uint8_t tx_index_ = 0, tx_count_ = 0, tx_copy_ = 0;
  volatile bool callback_ = false; volatile uint8_t callback_status_ = 1; uint32_t started_ = 0, repeat_at_ = 0;
  Metrics metrics_{};
};
