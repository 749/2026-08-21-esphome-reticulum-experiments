#include <Arduino.h>
#include <microReticulum.h>

// This is intentionally the exact packet-radio implementation used by the
// opaque modem profile. Only this thin owner adapter knows microReticulum.
#include "../../esp32-modem/src/espnow_interface.h"

namespace {
// Compile/boot qualification identity only. Production provisioning must
// replace it with a device-unique persistent identity.
constexpr uint8_t kPrivate[64] = {
  0xe0,0x43,0x62,0x8f,0x26,0x47,0x82,0x0e,0x87,0x46,0x24,0x6e,0x09,0xbc,0xfc,0x17,
  0x1f,0x1c,0x65,0xcf,0xaf,0x85,0x94,0x0c,0xf6,0xb2,0x98,0xee,0xa6,0xb7,0x2d,0x43,
  0xcb,0xb4,0x53,0x37,0x1d,0x86,0xc4,0xfb,0x9c,0x9b,0x61,0xc6,0x6f,0x20,0x7c,0x68,
  0x1a,0x7d,0x45,0xbf,0xa4,0x65,0x53,0x2d,0xc9,0xbf,0xec,0x79,0x33,0xf2,0x59,0x68};
constexpr uint8_t kPublic[64] = {
  0xbf,0x9a,0x83,0xa9,0x3e,0x8b,0x7d,0x55,0x71,0x55,0x48,0x58,0x76,0x79,0x9c,0x30,
  0x21,0xef,0x96,0x75,0xc7,0x69,0xfa,0x89,0xf2,0xc7,0x9e,0xf1,0xec,0x21,0x35,0x31,
  0xe1,0xfc,0x43,0x4b,0xfb,0x89,0x48,0x83,0x37,0x7d,0x08,0xa7,0xc0,0xe1,0x4d,0x64,
  0x82,0x80,0x5d,0x3d,0xed,0x8c,0xc2,0x50,0xe9,0x37,0x5c,0x3f,0xc4,0xa5,0xbc,0x02};

class EmbeddedOwner final : public RNS::InterfaceImpl {
 public:
  EmbeddedOwner() : RNS::InterfaceImpl("espnow-transport"), interface_(this), radio_(incoming) {
    _IN = true; _OUT = true; _bitrate = 1000000; _HW_MTU = 500; _FIXED_MTU = true;
    active_ = this;
  }
  RNS::Interface &interface() { return interface_; }
  bool configure(const uint8_t public_identity[64]) {
    const bool result = radio_.configure(1, public_identity); _online = result; return result;
  }
  void loop() { radio_.loop(); }
  const EspNowInterface::Metrics &metrics() const { return radio_.metrics(); }
 protected:
  bool send_outgoing(const RNS::Bytes &data) override {
    return _online && data.size() >= 1 && data.size() <= 500 && radio_.send_packet(data.data(), data.size());
  }
 private:
  static void incoming(const uint8_t *data, uint16_t length, const EspNowInterface::RxMetadata &) {
    if (active_) active_->handle_incoming(RNS::Bytes(data, length));
  }
  inline static EmbeddedOwner *active_ = nullptr;
  RNS::Interface interface_; EspNowInterface radio_;
};

RNS::Reticulum rns(RNS::Type::NONE); RNS::Identity identity(RNS::Type::NONE);
EmbeddedOwner radio;
}

void setup() {
  Serial.begin(115200); delay(100);
  rns = RNS::Reticulum(); rns.start();
  identity = RNS::Identity(false);
  const bool identity_ok = identity.load_private_key(RNS::Bytes(kPrivate, 64), RNS::Bytes(kPublic, 64));
  RNS::Transport::identity(identity); RNS::Transport::register_interface(radio.interface());
  RNS::Reticulum::transport_enabled(true);
  const bool radio_ok = radio.configure(identity.get_public_key().data());
  Serial.printf("METRIC,esp32_transport_boot,%u\n", identity_ok && radio_ok);
  Serial.printf("METRIC,esp32_transport_free_heap,%u\n", ESP.getFreeHeap());
  Serial.printf("METRIC,esp32_transport_identity,%s\n", identity.hexhash().c_str());
}

void loop() { radio.loop(); rns.loop(); delay(1); }
