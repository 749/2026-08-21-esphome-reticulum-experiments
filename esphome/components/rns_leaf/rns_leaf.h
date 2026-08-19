#pragma once

#include "esphome/core/component.h"
#include "espnow_interface.h"

namespace esphome::rns_leaf {

class RnsLeaf : public Component {
 public:
  RnsLeaf();
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 private:
  RNS::Reticulum reticulum_{RNS::Type::NONE};
  RNS::Identity identity_{RNS::Type::NONE};
  RNS::Destination destination_{RNS::Type::NONE};
  EspNowInterface espnow_;
};

}  // namespace esphome::rns_leaf
