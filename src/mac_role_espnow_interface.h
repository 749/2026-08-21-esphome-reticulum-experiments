#pragma once
#include <Arduino.h>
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
#include <microReticulum.h>
#include <SHA256.h>
#include "espnow_identity_mac.h"
#include "mac_role_reassembly.h"
#include <algorithm>

class MacRoleEspNowInterface final : public RNS::InterfaceImpl {
 public:
  struct Diagnostics {
    uint32_t tx_complete = 0;
    uint32_t tx_start = 0;
    uint32_t tx_continuation = 0;
    uint32_t rx_complete = 0;
    uint32_t rx_start = 0;
    uint32_t rx_continuation = 0;
    uint32_t tx_packets = 0;
    uint32_t rx_packets = 0;
    uint32_t successful_reassemblies = 0;
    uint32_t callback_positive = 0;
    uint32_t callback_negative = 0;
    uint32_t callback_timeout = 0;
    uint32_t role_switches = 0;
    uint32_t restore_failures = 0;
    uint32_t queue_drops = 0;
    uint8_t queue_high_water = 0;
    uint32_t orphan_continuations = 0;
    uint32_t reassembly_timeout = 0;
    uint32_t reassembly_abort = 0;
    uint32_t reassembly_oversized = 0;
    uint32_t reserved = 0;
    uint32_t slot_exhausted = 0;
    uint8_t active_reassembly_slots = 0;
    uint32_t injected_data_drops = 0;
    uint32_t injected_proof_drops = 0;
  };

  MacRoleEspNowInterface(const char *name, uint8_t channel, uint8_t tx_copies = 1)
      : RNS::InterfaceImpl(name), _interface(this), _channel(channel), _tx_copies(tx_copies ? tx_copies : 1) {
    _IN = _OUT = true; _bitrate = 1000000;
    _HW_MTU = RNS::Type::Reticulum::MTU; _FIXED_MTU = true;
  }
  bool configure(const RNS::Bytes &local_public_identity,
                 const RNS::Bytes &peer_public_identity) {
    using namespace EspNowIdentityMac;
    if (local_public_identity.size() != kPublicIdentitySize ||
        peer_public_identity.size() != kPublicIdentitySize) return false;
    std::memcpy(_local_identity.data(), local_public_identity.data(),
                kPublicIdentitySize);
    std::memcpy(_peer_identity.data(), peer_public_identity.data(),
                kPublicIdentitySize);
    if (!derive_logical_mac(_local_identity.data(), _local_identity.size(),
                            hash_sha256, _local) ||
        !derive_logical_mac(_peer_identity.data(), _peer_identity.size(),
                            hash_sha256, _peer)) return false;
    PeerRegistry<2> registry;
    if (registry.register_peer(_local_identity, _local) != RegisterResult::Added)
      return false;
    const RegisterResult peer_result = registry.register_peer(_peer_identity, _peer);
    if (peer_result == RegisterResult::Collision) {
      Serial.println("ERROR,espnow_identity_mac_collision,1");
      return false;
    }
    if (peer_result != RegisterResult::Added) {
      Serial.println("ERROR,espnow_local_peer_identity_conflict,1");
      return false;
    }
    _complete = mac_for_role(_local, EspNowFrameRole::Complete);
    _start = mac_for_role(_local, EspNowFrameRole::Start);
    _continuation = mac_for_role(_local, EspNowFrameRole::Continuation);
    _peer_complete = mac_for_role(_peer, EspNowFrameRole::Complete);
    _configured = true;
    return true;
  }
  bool configure_broadcast(const RNS::Bytes &local_public_identity) {
    using namespace EspNowIdentityMac;
    if (local_public_identity.size() != kPublicIdentitySize) return false;
    std::memcpy(_local_identity.data(), local_public_identity.data(), kPublicIdentitySize);
    if (!derive_logical_mac(_local_identity.data(), _local_identity.size(), hash_sha256, _local)) return false;
    _complete = mac_for_role(_local, EspNowFrameRole::Complete);
    _start = mac_for_role(_local, EspNowFrameRole::Start);
    _continuation = mac_for_role(_local, EspNowFrameRole::Continuation);
    _broadcast = true; _configured = true;
    return true;
  }
  RNS::Interface &interface() { return _interface; }
  void set_wake_started_us(uint32_t value) { _wake_us = value; }
  void inject_data_tx_drops(uint8_t count, uint8_t skip = 0) {
    _inject_data_drops_remaining = count; _inject_data_drops_skip = skip;
  }
  void inject_proof_tx_drops(uint8_t count, uint8_t skip = 0) {
    _inject_proof_drops_remaining = count; _inject_proof_drops_skip = skip;
  }
  bool send_test_raw(const uint8_t *data, size_t length) {
    return send_outgoing(RNS::Bytes(data, length));
  }
  uint32_t queue_drops() const { return _drops; }
  uint32_t orphan_continuations() const { return _orphan_continuations; }
  bool busy() const { return _busy || _tx_queue_count != 0; }
  uint32_t last_tx_complete_us() const { return _last_tx_complete; }
  Diagnostics diagnostics() const {
    Diagnostics result{};
    result.tx_complete = _tx_complete;
    result.tx_start = _tx_start;
    result.tx_continuation = _tx_continuation;
    result.rx_complete = _rx_complete;
    result.rx_start = _rx_start;
    result.rx_continuation = _rx_continuation;
    result.tx_packets = _tx_packets;
    result.rx_packets = _rx_packets;
    result.successful_reassemblies = _successful_reassemblies;
    result.callback_positive = _callback_positive;
    result.callback_negative = _callback_negative;
    result.callback_timeout = _callback_timeout;
    result.role_switches = _role_switches;
    result.restore_failures = _restore_failures;
    result.queue_drops = _drops;
    result.queue_high_water = _queue_high_water;
    result.orphan_continuations = _orphan_continuations;
    if (_broadcast) {
      const auto &counters = _reassembly.counters();
      result.reassembly_timeout = counters.timeout;
      result.reassembly_abort = counters.aborted;
      result.reassembly_oversized = counters.oversized;
      result.reserved = counters.reserved + _reserved_drops;
      result.slot_exhausted = counters.slot_exhausted;
      result.active_reassembly_slots = _reassembly.active();
    } else {
      result.reserved = _reserved_drops;
    }
    result.injected_data_drops = _injected_data_drops;
    result.injected_proof_drops = _injected_proof_drops;
    return result;
  }

  bool start() override {
    using namespace EspNowIdentityMac;
    if (!_configured) return false;
    active_ = this; WiFi.mode(WIFI_STA);
#if defined(ESP8266)
    WiFi.persistent(false); wifi_station_disconnect();
    if (!wifi_set_channel(_channel)) return false;
#else
    WiFi.disconnect(false, false);
    if (esp_wifi_set_channel(_channel, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
#endif
    uint8_t factory[6]{}, softap[6]{};
#if defined(ESP8266)
    if (!wifi_get_macaddr(STATION_IF, factory) ||
        !wifi_get_macaddr(SOFTAP_IF, softap)) return false;
#else
    if (esp_wifi_get_mac(WIFI_IF_STA, factory) != ESP_OK ||
        esp_wifi_get_mac(WIFI_IF_AP, softap) != ESP_OK) return false;
#endif
    if (same_logical_peer(softap, _local.data())) {
      Serial.println("ERROR,espnow_softap_mac_collision,1");
      return false;
    }
    print_mac("DATA,factory_mac", factory);
    print_mac("DATA,softap_mac", softap);
    print_mac("DATA,espnow_logical_mac", _local.data());
    print_mac("DATA,espnow_complete_mac", _complete.data());
    print_mac("DATA,espnow_start_mac", _start.data());
    print_mac("DATA,espnow_continuation_mac", _continuation.data());
    if (!_broadcast) print_mac("DATA,espnow_peer_complete_mac", _peer_complete.data());
    if (!select_role(EspNowFrameRole::Complete) || esp_now_init() != 0)
      return false;
#if defined(ESP8266)
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(receive_cb); esp_now_register_send_cb(send_cb);
    uint8_t broadcast[6] = {255,255,255,255,255,255}; uint8_t *peer = _broadcast ? broadcast : _peer_complete.data();
    if (esp_now_add_peer(peer, ESP_NOW_ROLE_COMBO, _channel,
                         nullptr, 0) != 0)
      return false;
#else
    esp_now_register_recv_cb(receive_cb); esp_now_register_send_cb(send_cb);
    esp_now_peer_info_t peer{};
    const uint8_t broadcast[6] = {255,255,255,255,255,255}; memcpy(peer.peer_addr, _broadcast ? broadcast : _peer_complete.data(), 6);
    peer.channel = _channel; peer.ifidx = WIFI_IF_STA; peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK) return false;
#endif
    _online = true; return true;
  }
  void stop() override {
    _online = false;
    if (_configured) restore_complete();
    esp_now_deinit(); active_ = nullptr;
  }

  void poll() {
    service_tx();
    if (_broadcast) _reassembly.expire(micros());
    if (_reserved_reported != _reserved_drops) {
      _reserved_reported = _reserved_drops;
      Serial.printf("METRIC,reserved_role_dropped,%lu\n",
                    (unsigned long)_reserved_reported);
    }
    if (_partial && uint32_t(micros() - _partial_us) >= kTimeoutUs) {
      _partial = false; Serial.println("METRIC,reassembly_timeout,1");
    }
    while (_tail != _head) {
      Rx frame;
      noInterrupts(); frame = _queue[_tail]; _tail = (_tail + 1) % kSlots;
      interrupts(); process(frame);
    }
  }

 protected:
  bool send_outgoing(const RNS::Bytes &data) override {
    if (!_online || data.size() == 0 || data.size() > 500) return false;
    const uint8_t packet_type = data[0] & 0x03;
    if (packet_type == RNS::Type::Packet::DATA) {
      if (_inject_data_drops_skip) --_inject_data_drops_skip;
      else if (_inject_data_drops_remaining) {
        --_inject_data_drops_remaining; ++_injected_data_drops;
        Serial.printf("METRIC,injected_data_tx_drop,%lu\n", (unsigned long)_injected_data_drops);
        return true;
      }
    }
    if (packet_type == RNS::Type::Packet::PROOF) {
      if (_inject_proof_drops_skip) --_inject_proof_drops_skip;
      else if (_inject_proof_drops_remaining) {
        --_inject_proof_drops_remaining; ++_injected_proof_drops;
        Serial.printf("METRIC,injected_proof_tx_drop,%lu\n", (unsigned long)_injected_proof_drops);
        return true;
      }
    }
    if (_busy) {
      if (_tx_queue_count == kTxQueueSlots) {
        ++_tx_queue_drops;
        Serial.printf("METRIC,transport_tx_queue_drop,%lu\n", (unsigned long) _tx_queue_drops);
        return false;
      }
      TxPacket &slot = _tx_queue[_tx_queue_head];
      slot.length = data.size();
      memcpy(slot.data, data.data(), data.size());
      _tx_queue_head = (_tx_queue_head + 1) % kTxQueueSlots;
      ++_tx_queue_count;
      _tx_queue_high_water = std::max(_tx_queue_high_water, _tx_queue_count);
      return true;
    }
    return begin_send(data.data(), data.size());
  }

 private:
  bool begin_send(const uint8_t *data, uint16_t length) {
    memcpy(_tx, data, length); _tx_len = length;
    _tx_count = length <= 250 ? 1 : 2; _tx_index = 0; _tx_copy = 0; _repeat_at = 0;
    _ack_pending = false; _busy = true;
    _tx_started = micros();
    if (!send_frame()) { _busy = false; restore_complete(); return false; }
    return true;
  }
  // Four entries are insufficient for a three-node broadcast burst while loop
  // context is authenticating/decrypting an earlier packet. This remains a
  // fixed, callback-safe bound and costs about 3 KiB on ESP8266.
  static constexpr uint8_t kSlots = 16;
  static constexpr uint8_t kTxQueueSlots = 8;
  static constexpr uint32_t kTimeoutUs = 100000;
  static constexpr uint32_t kSendCallbackTimeoutUs = 100000;
  struct Rx { uint8_t mac[6], data[250], length; uint32_t at; };
  struct TxPacket { uint8_t data[500]; uint16_t length; };
  static void hash_sha256(const uint8_t *input, std::size_t length,
                          uint8_t digest[32]) {
    SHA256 hash;
    hash.reset(); hash.update(input, length); hash.finalize(digest, 32);
  }
  static void print_mac(const char *label, const uint8_t mac[6]) {
    Serial.printf("%s,%02x:%02x:%02x:%02x:%02x:%02x\n", label, mac[0],
                  mac[1], mac[2], mac[3], mac[4], mac[5]);
  }
  bool select_role(EspNowIdentityMac::EspNowFrameRole role) {
    using namespace EspNowIdentityMac;
    MacAddress wanted = role == EspNowFrameRole::Complete ? _complete :
        role == EspNowFrameRole::Start ? _start : _continuation;
    uint8_t got[6]{};
    const uint32_t before = micros();
#if defined(ESP8266)
    const bool api = wifi_set_macaddr(STATION_IF, wanted.data());
#else
    const bool api = esp_wifi_set_mac(WIFI_IF_STA, wanted.data()) == ESP_OK;
#endif
    const uint32_t elapsed = micros() - before;
#if defined(ESP8266)
    const bool read = wifi_get_macaddr(STATION_IF, got);
#else
    const bool read = esp_wifi_get_mac(WIFI_IF_STA, got) == ESP_OK;
#endif
    const bool exact = read && !memcmp(wanted.data(), got, 6);
    ++_role_switches;
    Serial.printf("METRIC,mac_switch,%u,%lu,%u,%u\n",
                  static_cast<unsigned>(role),
                  (unsigned long)elapsed, api ? 1 : 0, exact ? 1 : 0);
    return exact;
  }
  void restore_complete() {
    if (!select_role(EspNowIdentityMac::EspNowFrameRole::Complete)) {
      ++_restore_failures;
      Serial.println("ERROR,espnow_complete_restore_failed,1");
    }
  }
  bool send_frame() {
    using EspNowIdentityMac::EspNowFrameRole;
    const EspNowFrameRole role = _tx_count == 1 ? EspNowFrameRole::Complete :
        (_tx_index == 0 ? EspNowFrameRole::Start :
                          EspNowFrameRole::Continuation);
    if (!select_role(role)) return false;
    const uint16_t offset = _tx_index ? 250 : 0;
    const uint16_t len = _tx_count == 1 ? _tx_len : (_tx_index ? _tx_len - 250 : 250);
    if (role == EspNowFrameRole::Complete) ++_tx_complete;
    else if (role == EspNowFrameRole::Start) ++_tx_start;
    else ++_tx_continuation;
    uint8_t broadcast[6] = {255,255,255,255,255,255}; uint8_t *destination = _broadcast ? broadcast : _peer_complete.data();
    _frame_started = micros();
#if defined(ESP8266)
    const bool result = esp_now_send(destination, _tx + offset, len) == 0;
#else
    const bool result = esp_now_send(destination, _tx + offset, len) == ESP_OK;
#endif
    Serial.printf("METRIC,tx_frame,%u,%u,%u\n", _tx_index, len, result);
    return result;
  }
  void service_tx() {
    if (!_busy && _tx_queue_count) {
      TxPacket &slot = _tx_queue[_tx_queue_tail];
      const uint16_t length = slot.length;
      _tx_queue_tail = (_tx_queue_tail + 1) % kTxQueueSlots;
      --_tx_queue_count;
      if (!begin_send(slot.data, length)) {
        ++_tx_queue_send_failures;
        Serial.printf("METRIC,transport_tx_queue_send_failure,%lu\n",
                      (unsigned long) _tx_queue_send_failures);
      }
      return;
    }
    if (_busy && _repeat_at && static_cast<int32_t>(micros() - _repeat_at) >= 0) {
      _repeat_at = 0;
      if (!send_frame()) { _busy = false; restore_complete(); }
      return;
    }
    if (_busy && !_ack_pending &&
        static_cast<uint32_t>(micros() - _frame_started) >=
            kSendCallbackTimeoutUs) {
      _busy = false; restore_complete();
      ++_callback_timeout;
      Serial.println("METRIC,tx_callback_timeout,1");
      return;
    }
    if (!_ack_pending) return;
    noInterrupts(); const uint8_t status = _ack_status; const uint32_t at = _ack_at;
    _ack_pending = false; interrupts();
    Serial.printf("METRIC,tx_ack,%u,%u,%lu\n", _tx_index, status == 0,
                  (unsigned long)(at - _frame_started));
    if (status != 0) {
      ++_callback_negative;
      _busy = false; restore_complete(); return;
    }
    ++_callback_positive;
    if (++_tx_index < _tx_count) {
      if (!send_frame()) { _busy = false; restore_complete(); }
      return;
    }
    if (++_tx_copy < _tx_copies) {
      _tx_index = 0; _repeat_at = micros() + 20000;
      Serial.printf("METRIC,transport_copy,%u\n", _tx_copy);
      return;
    }
    _busy = false; restore_complete();
    ++_tx_packets;
    _last_tx_complete = micros();
    Serial.printf("METRIC,transport_send_us,%lu\n", (unsigned long)(micros() - _tx_started));
  }
  static void receive_common(const uint8_t *mac, const uint8_t *data, uint8_t len) {
    using namespace EspNowIdentityMac;
    if (!active_ || !len) return;
    const EspNowFrameRole role = role_from_mac(mac);
    if (role == EspNowFrameRole::Reserved) {
      ++active_->_reserved_drops; return;
    }
    const MacAddress logical = logical_mac_from_alias(mac);
    if (!active_->_broadcast && logical != active_->_peer) return;
    if (role == EspNowFrameRole::Complete) ++active_->_rx_complete;
    else if (role == EspNowFrameRole::Start) ++active_->_rx_start;
    else ++active_->_rx_continuation;
    const uint8_t next = (active_->_head + 1) % kSlots;
    if (next == active_->_tail) { ++active_->_drops; return; }
    Rx &f = active_->_queue[active_->_head]; memcpy(f.mac, mac, 6);
    memcpy(f.data, data, len); f.length = len; f.at = micros(); active_->_head = next;
    const uint8_t depth = active_->_head >= active_->_tail
        ? active_->_head - active_->_tail
        : kSlots - active_->_tail + active_->_head;
    if (depth > active_->_queue_high_water) active_->_queue_high_water = depth;
  }
  static void send_common(uint8_t status) {
    if (!active_ || !active_->_busy) return;
    active_->_ack_status = status;
    active_->_ack_at = micros(); active_->_ack_pending = true;
  }
#if defined(ESP8266)
  static void receive_cb(uint8_t *mac, uint8_t *data, uint8_t len) {
    receive_common(mac, data, len);
  }
  static void send_cb(uint8_t *, uint8_t status) { send_common(status); }
#else
  static void receive_cb(const uint8_t *mac, const uint8_t *data, int len) {
    if (len > 0 && len <= 250) receive_common(mac, data, uint8_t(len));
  }
  static void send_cb(const uint8_t *, esp_now_send_status_t status) {
    send_common(status == ESP_NOW_SEND_SUCCESS ? 0 : 1);
  }
#endif
  void process(const Rx &f) {
    using namespace EspNowIdentityMac;
    const EspNowFrameRole role = role_from_mac(f.mac);
    if (role == EspNowFrameRole::Reserved) {
      Serial.println("METRIC,reserved_role_dropped,1"); return;
    }
    if (_broadcast) {
      size_t length = 0;
      const auto result = _reassembly.ingest(f.mac, f.data, f.length, f.at, _rns, length);
      if (result == MacRoleReassembly::Result::Complete) {
        ++_rx_packets;
        if (role != EspNowFrameRole::Complete) ++_successful_reassemblies;
        Serial.printf("METRIC,rx_complete_bytes,%u\n", unsigned(length));
        handle_incoming(RNS::Bytes(_rns, length));
      }
      return;
    }
    if (role == EspNowFrameRole::Complete) { _partial = false; ++_rx_packets; Serial.printf("METRIC,rx_complete_bytes,%u\n", f.length);
      handle_incoming(RNS::Bytes(f.data, f.length)); return; }
    if (role == EspNowFrameRole::Start) { if (f.length != 250) return; memcpy(_rns, f.data, 250);
      _partial = true; _partial_us = f.at; return; }
    if (!_partial) { ++_orphan_continuations; Serial.println("METRIC,orphan_continuation,1"); return; }
    const uint16_t total = 250 + f.length; if (total > 500) { _partial = false; return; }
    memcpy(_rns + 250, f.data, f.length); _partial = false;
    ++_rx_packets; ++_successful_reassemblies;
    Serial.printf("METRIC,inter_fragment_us,%lu\n", (unsigned long)(f.at - _partial_us));
    Serial.printf("METRIC,reassembled_bytes,%u\n", total);
    if (total == 500) {
      bool exact = true;
      for (uint16_t i = 0; i < total; ++i)
        exact = exact && _rns[i] == static_cast<uint8_t>(i * 29U + 7U);
      Serial.printf("METRIC,synthetic_500_byte_exact,%u\n", exact ? 1 : 0);
      return;
    }
    const uint32_t before = micros(); handle_incoming(RNS::Bytes(_rns, total));
    Serial.printf("METRIC,reassembly_rns_us,%lu\n", (unsigned long)(micros() - before));
  }

  inline static MacRoleEspNowInterface *active_ = nullptr;
  RNS::Interface _interface; uint8_t _channel, _tx_copies;
  EspNowIdentityMac::PublicIdentity _local_identity{}, _peer_identity{};
  EspNowIdentityMac::MacAddress _local{}, _peer{}, _complete{}, _start{},
      _continuation{}, _peer_complete{};
  bool _configured = false, _broadcast = false;
  uint8_t _tx[500]{}; uint16_t _tx_len = 0; uint8_t _tx_count = 0, _tx_index = 0, _tx_copy = 0;
  TxPacket _tx_queue[kTxQueueSlots]{};
  uint8_t _tx_queue_head = 0, _tx_queue_tail = 0, _tx_queue_count = 0, _tx_queue_high_water = 0;
  uint32_t _tx_queue_drops = 0, _tx_queue_send_failures = 0;
  bool _busy = false; volatile bool _ack_pending = false; volatile uint8_t _ack_status = 1;
  volatile uint32_t _ack_at = 0; uint32_t _tx_started = 0, _frame_started = 0, _wake_us = 0;
  Rx _queue[kSlots]{}; volatile uint8_t _head = 0, _tail = 0; volatile uint32_t _drops = 0;
  volatile uint8_t _queue_high_water = 0;
  volatile uint32_t _reserved_drops = 0;
  uint32_t _orphan_continuations = 0, _repeat_at = 0;
  uint32_t _reserved_reported = 0;
  volatile uint32_t _rx_complete = 0, _rx_start = 0, _rx_continuation = 0;
  uint32_t _tx_complete = 0, _tx_start = 0, _tx_continuation = 0;
  uint32_t _tx_packets = 0, _rx_packets = 0, _successful_reassemblies = 0;
  uint32_t _callback_positive = 0, _callback_negative = 0, _callback_timeout = 0;
  uint8_t _inject_data_drops_remaining = 0, _inject_proof_drops_remaining = 0;
  uint8_t _inject_data_drops_skip = 0, _inject_proof_drops_skip = 0;
  uint32_t _injected_data_drops = 0, _injected_proof_drops = 0;
  uint32_t _role_switches = 0, _restore_failures = 0, _last_tx_complete = 0;
  uint8_t _rns[500]{}; bool _partial = false; uint32_t _partial_us = 0;
  MacRoleReassembly::Reassembler<4> _reassembly{100000};
};
