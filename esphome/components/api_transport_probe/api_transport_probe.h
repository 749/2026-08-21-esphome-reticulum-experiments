#pragma once

#include "esphome/components/api/api_frame_helper.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"

#include <vector>

namespace esphome::api_transport_probe {

class FakePacketTransport final : public api::APIFrameHelper {
 public:
  static constexpr size_t MAX_PACKET_PAYLOAD = 128;

  struct Packet {
    uint16_t type;
    uint16_t batch;
    std::vector<uint8_t> payload;
  };

  FakePacketTransport() = default;

  api::APIError init() override;
  api::APIError loop() override { return api::APIError::OK; }
  api::APIError read_packet(api::ReadPacketBuffer *buffer) override;
  api::APIError write_protobuf_packet(uint8_t type, api::ProtoWriteBuffer buffer) override;
  api::APIError write_protobuf_messages(api::ProtoWriteBuffer buffer,
                                        std::span<const api::MessageInfo> messages) override;

  bool is_ready() const override { return !this->incoming_.empty(); }
  bool requires_network() const override { return false; }
  size_t max_batch_payload_size() const override { return MAX_PACKET_PAYLOAD; }
  size_t max_message_payload_size() const override { return MAX_PACKET_PAYLOAD; }
  uint8_t frame_header_size(uint16_t, uint8_t) const override { return 0; }
  bool can_write_without_blocking() override { return true; }
  void set_nodelay_for_message(bool) override {}
  api::APIError close() override { return api::APIError::OK; }
  api::APIError shutdown(int) override { return api::APIError::OK; }
  const char *get_peername_to(std::span<char, socket::SOCKADDR_STR_LEN> buf) const override;

  template<typename T> void enqueue(const T &message) {
    api::APIBuffer encoded;
    encoded.resize(message.calculate_size());
    api::ProtoWriteBuffer writer(&encoded, 0);
    message.encode(writer);
    Packet packet{T::MESSAGE_TYPE, 0, {}};
    packet.payload.assign(encoded.data(), encoded.data() + encoded.size());
    this->incoming_.push_back(std::move(packet));
  }
  void enqueue_empty(uint16_t type) { this->incoming_.push_back(Packet{type, 0, {}}); }
  void enqueue_hello();
  void enqueue_switch_command(uint32_t key, bool state);

  bool pop(Packet &packet);
  size_t outgoing_size() const { return this->outgoing_.size(); }
  uint16_t multi_write_count() const { return this->multi_write_count_; }

 protected:
  std::vector<Packet> incoming_;
  std::vector<Packet> outgoing_;
  Packet active_read_{};
  uint16_t next_batch_{1};
  uint16_t multi_write_count_{0};
};

class APITransportProbe final : public Component {
 public:
  APITransportProbe(api::APIServer *server, sensor::Sensor *sensor, binary_sensor::BinarySensor *binary_sensor,
                    switch_::Switch *a_switch)
      : server_(server), sensor_(sensor), binary_sensor_(binary_sensor), switch_(a_switch) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI - 1.0f; }

 protected:
  enum class Stage : uint8_t { HELLO, LIST, INITIAL, LIVE, COMPLETE, FAILED };

  void fail_(const char *reason);
  void process_(const FakePacketTransport::Packet &packet);
  void maybe_finish_();

  api::APIServer *server_;
  sensor::Sensor *sensor_;
  binary_sensor::BinarySensor *binary_sensor_;
  switch_::Switch *switch_;
  FakePacketTransport *transport_{nullptr};
  Stage stage_{Stage::HELLO};
  uint32_t sensor_key_{0};
  uint32_t binary_sensor_key_{0};
  uint32_t switch_key_{0};
  uint16_t live_sensor_count_{0};
  uint16_t live_binary_count_{0};
  uint16_t live_switch_count_{0};
  uint16_t live_sensor_batch_{0};
  uint16_t live_binary_batch_{0};
  bool saw_sensor_info_{false};
  bool saw_binary_info_{false};
  bool saw_switch_info_{false};
  bool saw_list_done_{false};
  bool saw_initial_sensor_{false};
  bool saw_initial_binary_{false};
  bool saw_initial_switch_{false};
  bool live_published_{false};
  bool result_reported_{false};
};

}  // namespace esphome::api_transport_probe
