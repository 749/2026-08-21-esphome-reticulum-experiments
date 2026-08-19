#pragma once

#include <Arduino.h>
#include "espnow_framing.h"

#if defined(ESP8266)
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}
#else
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#endif

class MixedFallbackEspNow {
 public:
  using PacketHandler = void (*)(const uint8_t *, size_t, void *);
  static constexpr uint8_t QUEUE_SLOTS = 8;
  explicit MixedFallbackEspNow(const uint8_t peer[6], uint8_t channel = 1)
      : reassembler_(250000), channel_(channel) { memcpy(peer_, peer, 6); }

  bool start() {
    active_ = this;
    WiFi.mode(WIFI_STA);
#if defined(ESP8266)
    WiFi.persistent(false);
    wifi_station_disconnect();
    if (!wifi_set_channel(channel_) || esp_now_init() != 0) return false;
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(recv_cb_8266);
    esp_now_register_send_cb(send_cb_8266);
    if (esp_now_add_peer(peer_, ESP_NOW_ROLE_COMBO, channel_, nullptr, 0) != 0) return false;
#else
    WiFi.disconnect(false, false);
    const esp_err_t channel_result = esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
    const esp_err_t init_result = channel_result == ESP_OK ? esp_now_init() : ESP_FAIL;
    Serial.printf("MIXED_RAW,esp32_init,%ld,%ld\n", long(channel_result), long(init_result));
    if (channel_result != ESP_OK || init_result != ESP_OK) return false;
    esp_now_register_recv_cb(recv_cb_32);
    esp_now_register_send_cb(send_cb_32);
    esp_now_peer_info_t peer{};
    memcpy(peer.peer_addr, peer_, 6);
    peer.channel = channel_;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    const esp_err_t peer_result = esp_now_add_peer(&peer);
    Serial.printf("MIXED_RAW,esp32_add_peer,%ld\n", long(peer_result));
    if (peer_result != ESP_OK) return false;
#endif
    online_ = true;
    return true;
  }

  bool send(const uint8_t *data, size_t length) {
    if (!online_ || busy_ || !EspNowFraming::encode_robust(data, length, encoded_)) return false;
    tx_index_ = 0;
    busy_ = true;
    tx_started_us_ = micros();
    return send_frame_();
  }

  void set_packet_handler(PacketHandler handler, void *context) {
    packet_handler_ = handler;
    packet_context_ = context;
  }

  void poll() {
    service_tx_();
    while (tail_ != head_) {
      Rx frame;
      noInterrupts();
      frame = queue_[tail_];
      tail_ = (tail_ + 1) % QUEUE_SLOTS;
      interrupts();
      size_t completed_length = 0;
      const uint32_t before = micros();
      const auto result = reassembler_.ingest(frame.mac, frame.data, frame.length, frame.at,
                                               completed_, sizeof(completed_), completed_length);
      if (result == EspNowFraming::IngestResult::kComplete) {
        ++rx_packets_;
        last_rx_length_ = completed_length;
        if (packet_handler_) {
          packet_handler_(completed_, completed_length, packet_context_);
        } else {
          bool exact = true;
          for (size_t i = 0; i < completed_length; ++i)
            exact &= completed_[i] == uint8_t(i * 29U + completed_length);
          if (!exact) ++bad_payloads_;
          Serial.printf("MIXED_RAW,rx,%u,%u,%u,%lu\n", unsigned(completed_length), exact,
                        frame_count_for_(completed_length), (unsigned long) (micros() - before));
        }
      } else if (result == EspNowFraming::IngestResult::kRejected) {
        ++reassembly_errors_;
      }
    }
  }

  bool busy() const { return busy_; }
  uint32_t sent_packets() const { return sent_packets_; }
  uint32_t rx_packets() const { return rx_packets_; }
  uint32_t send_failures() const { return send_failures_; }
  uint32_t callback_failures() const { return callback_failures_; }
  uint32_t queue_drops() const { return queue_drops_; }
  uint32_t reassembly_errors() const { return reassembly_errors_; }
  uint32_t bad_payloads() const { return bad_payloads_; }

 private:
  struct Rx { uint8_t mac[6]; uint8_t data[250]; uint8_t length; uint32_t at; };
  static uint8_t frame_count_for_(size_t length) { return (length + 247) / 248; }
  bool send_frame_() {
    const auto &frame = encoded_.frames[tx_index_];
    callback_pending_ = false;
    frame_started_us_ = micros();
#if defined(ESP8266)
    const bool ok = esp_now_send(peer_, const_cast<uint8_t *>(frame.bytes.data()), frame.size) == 0;
#else
    const bool ok = esp_now_send(peer_, frame.bytes.data(), frame.size) == ESP_OK;
#endif
    Serial.printf("MIXED_RAW,tx_frame,%u,%u,%u\n", tx_index_, frame.size, ok);
    if (!ok) { ++send_failures_; busy_ = false; }
    return ok;
  }
  void service_tx_() {
    if (!busy_ || !callback_pending_) return;
    noInterrupts(); const bool ok = callback_ok_; callback_pending_ = false; interrupts();
    Serial.printf("MIXED_RAW,tx_callback,%u,%u,%lu\n", tx_index_, ok,
                  (unsigned long) (callback_at_us_ - frame_started_us_));
    if (!ok) { ++callback_failures_; busy_ = false; return; }
    if (++tx_index_ < encoded_.count) { send_frame_(); return; }
    ++sent_packets_;
    busy_ = false;
    Serial.printf("MIXED_RAW,tx_complete,%u,%lu\n", encoded_.count,
                  (unsigned long) (micros() - tx_started_us_));
  }
  static void receive_(const uint8_t *mac, const uint8_t *data, int length) {
    if (!active_ || length <= 0 || length > 250 || memcmp(mac, active_->peer_, 6)) return;
    const uint8_t next = (active_->head_ + 1) % QUEUE_SLOTS;
    if (next == active_->tail_) { ++active_->queue_drops_; return; }
    auto &slot = active_->queue_[active_->head_];
    memcpy(slot.mac, mac, 6); memcpy(slot.data, data, length);
    slot.length = length; slot.at = micros(); active_->head_ = next;
  }
  static void sent_(bool ok) {
    if (!active_ || !active_->busy_) return;
    active_->callback_ok_ = ok; active_->callback_at_us_ = micros(); active_->callback_pending_ = true;
  }
#if defined(ESP8266)
  static void recv_cb_8266(uint8_t *mac, uint8_t *data, uint8_t length) { receive_(mac, data, length); }
  static void send_cb_8266(uint8_t *, uint8_t status) { sent_(status == 0); }
#else
  static void recv_cb_32(const uint8_t *mac, const uint8_t *data, int length) { receive_(mac, data, length); }
  static void send_cb_32(const uint8_t *, esp_now_send_status_t status) { sent_(status == ESP_NOW_SEND_SUCCESS); }
#endif

  inline static MixedFallbackEspNow *active_{nullptr};
  uint8_t peer_[6]{}, channel_{1};
  bool online_{false}, busy_{false};
  EspNowFraming::EncodedFrames encoded_{};
  uint8_t tx_index_{0};
  volatile bool callback_pending_{false}, callback_ok_{false};
  volatile uint32_t callback_at_us_{0};
  uint32_t frame_started_us_{0}, tx_started_us_{0};
  Rx queue_[QUEUE_SLOTS]{};
  volatile uint8_t head_{0}, tail_{0};
  EspNowFraming::Reassembler<1> reassembler_;
  uint8_t completed_[500]{};
  uint16_t last_rx_length_{0};
  uint32_t sent_packets_{0}, rx_packets_{0}, send_failures_{0}, callback_failures_{0};
  volatile uint32_t queue_drops_{0};
  uint32_t reassembly_errors_{0}, bad_payloads_{0};
  PacketHandler packet_handler_{nullptr};
  void *packet_context_{nullptr};
};
