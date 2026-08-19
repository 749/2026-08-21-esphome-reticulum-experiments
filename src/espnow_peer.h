#pragma once

#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}

namespace EspNowPeer {

static uint8_t endpoint_mac[6] = {0x8c, 0xaa, 0xb5, 0x7b, 0xdb, 0x35};
static constexpr uint8_t channel = 1;

static void send_callback(uint8_t *, uint8_t status) {
  Serial.printf("METRIC,peer_echo_ack,%u\n", status == 0 ? 1 : 0);
}

static void receive_callback(uint8_t *mac, uint8_t *data, uint8_t len) {
  if (memcmp(mac, endpoint_mac, sizeof(endpoint_mac)) != 0) return;
  Serial.printf("METRIC,peer_rx_bytes,%u\n", len);
  const uint32_t started = micros();
  const int result = esp_now_send(endpoint_mac, data, len);
  Serial.printf("METRIC,peer_echo_enqueue_ok,%u\n", result == 0 ? 1 : 0);
  Serial.printf("METRIC,peer_echo_enqueue_us,%lu\n", micros() - started);
}

static bool start() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  wifi_station_disconnect();
  if (!wifi_set_channel(channel)) return false;
  if (esp_now_init() != 0) return false;
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_recv_cb(receive_callback);
  esp_now_register_send_cb(send_callback);
  return esp_now_add_peer(endpoint_mac, ESP_NOW_ROLE_COMBO, channel, nullptr, 0) == 0;
}

}  // namespace EspNowPeer
