#pragma once

#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}
#include <microReticulum.h>

#include "espnow_framing.h"

static_assert(EspNowFraming::kPhysicalMtu == 250,
              "ESP-NOW v1 framing must retain the physical MTU");
static_assert(EspNowFraming::kReticulumMtu == RNS::Type::Reticulum::MTU,
              "framing buffer must track the upstream Reticulum MTU");

#if defined(RNS_DIAG_INBOUND)
extern "C" volatile int rns_diag_inbound_stage;
extern "C" volatile int rns_diag_inbound_value;
#endif

class EspNowInterface final : public RNS::InterfaceImpl {
 public:
  EspNowInterface(const char *name, const uint8_t gateway[6], uint8_t channel)
      : RNS::InterfaceImpl(name), _interface(this), _channel(channel) {
    memcpy(_gateway, gateway, sizeof(_gateway));
    _IN = true;
    _OUT = true;
    _online = false;
    _bitrate = 1000000;
    _HW_MTU = 250;
    _FIXED_MTU = true;
  }

  RNS::Interface &interface() { return _interface; }
  void set_wake_started_us(uint32_t value) { _wake_started_us = value; }
  uint32_t rx_arrived_us() const { return _rx_arrived_us; }

  void poll() {
    uint8_t local[250];
    uint8_t length = 0;
    noInterrupts();
    if (_rx_pending) {
      length = _rx_length;
      memcpy(local, _rx_buffer, length);
      _rx_pending = false;
    }
    interrupts();
    if (length != 0) {
      const uint32_t process_started = micros();
      Serial.printf("METRIC,rx_raw_bytes,%u\n", length);
      Serial.printf("METRIC,rx_queue_us,%lu\n",
                    static_cast<unsigned long>(process_started - _rx_arrived_us));
      handle_incoming(RNS::Bytes(local, length));
#if defined(RNS_DIAG_INBOUND)
      Serial.printf("DIAG,inbound_stage,%d\n", rns_diag_inbound_stage);
      Serial.printf("DIAG,inbound_value,%d\n", rns_diag_inbound_value);
#endif
      Serial.printf("METRIC,rx_parse_crypto_us,%lu\n",
                    static_cast<unsigned long>(micros() - process_started));
      Serial.printf("METRIC,rx_total_us,%lu\n",
                    static_cast<unsigned long>(micros() - _rx_arrived_us));
      Serial.printf("METRIC,rx_min_heap,%u\n", ESP.getFreeHeap());
      Serial.printf("METRIC,rx_largest_block,%u\n", ESP.getMaxFreeBlockSize());
    }
  }

  bool start() override {
    active_ = this;
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    wifi_station_disconnect();
    if (!wifi_set_channel(_channel)) return false;
    if (esp_now_init() != 0) return false;
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(&EspNowInterface::receive_callback);
    esp_now_register_send_cb(&EspNowInterface::send_callback);
    if (esp_now_add_peer(_gateway, ESP_NOW_ROLE_COMBO, _channel, nullptr, 0) != 0)
      return false;
    _online = true;
    return true;
  }

  void stop() override {
    _online = false;
    esp_now_deinit();
    if (active_ == this) active_ = nullptr;
  }

 protected:
  bool send_outgoing(const RNS::Bytes &data) override {
    if (!_online || data.size() > 250) return false;
    _send_started_us = micros();
    const int result = esp_now_send(
        _gateway, const_cast<uint8_t *>(data.data()), data.size());
    Serial.printf("METRIC,espnow_send_us,%lu\n", micros() - _send_started_us);
    return result == 0;
  }

 private:
  static void receive_callback(uint8_t *mac, uint8_t *data, uint8_t len) {
    if (!active_ || memcmp(mac, active_->_gateway, 6) != 0) return;
    if (len == 0 || active_->_rx_pending) return;
    memcpy(active_->_rx_buffer, data, len);
    active_->_rx_length = len;
    active_->_rx_arrived_us = micros();
    active_->_rx_pending = true;
  }

  static void send_callback(uint8_t *, uint8_t status) {
    Serial.printf("METRIC,espnow_mac_ack,%u\n", status == 0 ? 1 : 0);
    const uint32_t now = micros();
    Serial.printf("METRIC,espnow_ack_us,%lu\n",
                  static_cast<unsigned long>(now - active_->_send_started_us));
    Serial.printf("METRIC,total_wake_to_ack_us,%lu\n",
                  static_cast<unsigned long>(now - active_->_wake_started_us));
  }

  inline static EspNowInterface *active_ = nullptr;
  RNS::Interface _interface;
  uint8_t _gateway[6];
  uint8_t _channel;
  uint32_t _send_started_us = 0;
  uint32_t _wake_started_us = 0;
  volatile uint32_t _rx_arrived_us = 0;
  volatile bool _rx_pending = false;
  volatile uint8_t _rx_length = 0;
  uint8_t _rx_buffer[250] = {};
};
