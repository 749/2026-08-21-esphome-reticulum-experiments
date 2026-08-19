#pragma once

#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}
#include <microReticulum.h>

namespace esphome::rns_leaf {

class EspNowInterface final : public RNS::InterfaceImpl {
 public:
  EspNowInterface(const uint8_t peer[6], uint8_t channel)
      : RNS::InterfaceImpl("espnow"), interface_(this), channel_(channel) {
    memcpy(peer_, peer, 6);
    _IN = true;
    _OUT = true;
    _bitrate = 1000000;
    _HW_MTU = 250;
    _FIXED_MTU = true;
  }
  RNS::Interface &interface() { return interface_; }
  bool start() override {
    active_ = this;
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    wifi_station_disconnect();
    if (!wifi_set_channel(channel_) || esp_now_init() != 0) return false;
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(receive_callback);
    esp_now_register_send_cb(send_callback);
    if (esp_now_add_peer(peer_, ESP_NOW_ROLE_COMBO, channel_, nullptr, 0) != 0) return false;
    _online = true;
    return true;
  }
  void poll() {
    uint8_t local[250];
    uint8_t length = 0;
    noInterrupts();
    if (pending_) {
      length = length_;
      memcpy(local, buffer_, length);
      pending_ = false;
    }
    interrupts();
    if (length) handle_incoming(RNS::Bytes(local, length));
  }

 protected:
  bool send_outgoing(const RNS::Bytes &data) override {
    if (!_online || data.size() > 250) return false;
    return esp_now_send(peer_, const_cast<uint8_t *>(data.data()), data.size()) == 0;
  }

 private:
  static void receive_callback(uint8_t *mac, uint8_t *data, uint8_t length) {
    if (!active_ || length == 0 || active_->pending_ || memcmp(mac, active_->peer_, 6)) return;
    memcpy(active_->buffer_, data, length);
    active_->length_ = length;
    active_->pending_ = true;
  }
  static void send_callback(uint8_t *, uint8_t status) {
    if (active_) active_->mac_ack_ = status == 0;
  }
  inline static EspNowInterface *active_ = nullptr;
  RNS::Interface interface_;
  uint8_t peer_[6];
  uint8_t channel_;
  volatile bool pending_{false};
  volatile uint8_t length_{0};
  uint8_t buffer_[250]{};
  volatile bool mac_ack_{false};
};

}  // namespace esphome::rns_leaf
