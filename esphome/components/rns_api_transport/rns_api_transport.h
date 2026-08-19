#pragma once

#include "esphome/components/api/api_frame_helper.h"
#include "esphome/components/api/api_server.h"
#include "esphome/core/component.h"

#include <microReticulum.h>
#include "mac_role_espnow_interface.h"

#include <array>
#include <memory>

namespace esphome::rns_api_transport {

// Buffer is a byte stream, so Native API records retain only the smallest
// framing needed to recover protobuf body boundaries and message types.
static constexpr uint8_t API_RECORD_HEADER = 4;
static constexpr uint16_t STREAM_CAPACITY = 2048;
static constexpr uint16_t API_MESSAGE_CAPACITY = STREAM_CAPACITY - API_RECORD_HEADER;
static constexpr uint16_t CONTROLLER_TO_NODE_STREAM = 7;
static constexpr uint16_t NODE_TO_CONTROLLER_STREAM = 11;

class ReticulumAPIComponent;

class ReticulumAPIFrameHelper final : public api::APIFrameHelper {
 public:
  ReticulumAPIFrameHelper(ReticulumAPIComponent *owner, uint32_t generation)
      : owner_(owner), generation_(generation) { this->frame_header_padding_ = API_RECORD_HEADER; }

  api::APIError init() override;
  api::APIError loop() override;
  api::APIError read_packet(api::ReadPacketBuffer *buffer) override;
  api::APIError write_protobuf_packet(uint8_t type, api::ProtoWriteBuffer buffer) override;
  api::APIError write_protobuf_messages(api::ProtoWriteBuffer buffer,
                                        std::span<const api::MessageInfo> messages) override;
  bool is_ready() const override;
  bool requires_network() const override { return false; }
  size_t max_message_payload_size() const override { return API_MESSAGE_CAPACITY; }
  size_t max_batch_payload_size() const override { return STREAM_CAPACITY; }
  uint8_t frame_header_size(uint16_t, uint8_t) const override { return API_RECORD_HEADER; }
  bool can_write_without_blocking() override;
  void set_nodelay_for_message(bool) override {}
  api::APIError close() override;
  api::APIError shutdown(int) override { return this->close(); }
  const char *get_peername_to(std::span<char, socket::SOCKADDR_STR_LEN> buf) const override;

 private:
  ReticulumAPIComponent *owner_;
  uint32_t generation_;
  std::array<uint8_t, API_MESSAGE_CAPACITY + api::RX_BUF_NULL_TERMINATOR> active_read_{};
  uint16_t active_read_size_{0};
};

class ReticulumAPIComponent final : public Component {
 public:
  explicit ReticulumAPIComponent(api::APIServer *server) : server_(server), espnow_("espnow-api", 1) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI - 1.0f; }

  bool connection_active(uint32_t generation) const;
  bool enqueue_api_record(uint16_t type, const uint8_t *body, uint16_t body_length);
  bool dequeue_api_record(uint16_t &type, uint8_t *body, uint16_t &body_length);
  bool api_record_ready() const;
  bool api_tx_available() const;
  uint16_t api_tx_free() const { return STREAM_CAPACITY - tx_count_; }
  void close_api(uint32_t generation);

 private:
  static ReticulumAPIComponent *active_;
  static void link_established_(RNS::Link &link);
  static void link_closed_(RNS::Link &link);
  void on_link_established_(RNS::Link &link);
  void on_link_closed_(RNS::Link &link);
  void pump_reader_();
  void pump_writer_();
  void update_heap_metrics_();
  bool ring_push_(std::array<uint8_t, STREAM_CAPACITY> &ring, uint16_t &head,
                  uint16_t &count, const uint8_t *data, uint16_t length);
  uint8_t ring_peek_(const std::array<uint8_t, STREAM_CAPACITY> &ring,
                     uint16_t tail, uint16_t offset) const;

  api::APIServer *server_;
  MacRoleEspNowInterface espnow_;
  RNS::Reticulum reticulum_{RNS::Type::NONE};
  RNS::Identity local_identity_{RNS::Type::NONE};
  RNS::Destination incoming_{RNS::Type::NONE};
  RNS::Link active_link_{RNS::Type::NONE};
  RNS::Channel channel_{RNS::Type::NONE};
  std::unique_ptr<RNS::RawChannelReader> reader_;
  std::unique_ptr<RNS::RawChannelWriter> writer_;
  std::array<uint8_t, STREAM_CAPACITY> tx_stream_{};
  std::array<uint8_t, STREAM_CAPACITY> rx_stream_{};
  uint16_t tx_head_{0}, tx_tail_{0}, tx_count_{0};
  uint16_t rx_head_{0}, rx_tail_{0}, rx_count_{0};
  uint32_t generation_{0};
  uint32_t link_count_{0}, disconnect_count_{0};
  uint32_t bytes_sent_{0}, bytes_received_{0}, decode_failures_{0}, queue_drops_{0};
  uint32_t minimum_heap_{UINT32_MAX}, last_announce_ms_{0};
  uint32_t link_started_ms_{0}, last_startup_metric_ms_{0};
  uint32_t maximum_component_loop_us_{0}, maximum_rns_loop_us_{0};
  bool writer_blocked_{false};
  bool rns_ready_{false};
};

}  // namespace esphome::rns_api_transport
