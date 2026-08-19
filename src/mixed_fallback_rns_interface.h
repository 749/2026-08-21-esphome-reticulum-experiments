#pragma once

#include <microReticulum.h>

#include "mixed_fallback_espnow.h"

// Adapts complete, byte-identical Reticulum packets to the portable 2-byte
// ESP-NOW framing fallback. Framing remains hop-local and is equally usable by
// locally-originated or Reticulum-forwarded packets.
class MixedFallbackRnsInterface final : public RNS::InterfaceImpl {
 public:
  MixedFallbackRnsInterface(const char *name, const uint8_t peer[6], uint8_t channel = 1)
      : RNS::InterfaceImpl(name), interface_(this), radio_(peer, channel) {
    _IN = _OUT = true;
    _bitrate = 1000000;
    _HW_MTU = RNS::Type::Reticulum::MTU;
    _FIXED_MTU = true;
    radio_.set_packet_handler(receive_packet_, this);
  }

  RNS::Interface &interface() { return interface_; }
  bool start() override { return radio_.start(); }
  void poll() { radio_.poll(); }
  const MixedFallbackEspNow &radio() const { return radio_; }

 protected:
  bool send_outgoing(const RNS::Bytes &packet) override {
    return radio_.send(packet.data(), packet.size());
  }

 private:
  static void receive_packet_(const uint8_t *data, size_t length, void *context) {
    static_cast<MixedFallbackRnsInterface *>(context)->handle_incoming(RNS::Bytes(data, length));
  }

  RNS::Interface interface_;
  MixedFallbackEspNow radio_;
};
