#include "api_transport_probe.h"

#include "esphome/core/log.h"

#include <cstring>

namespace esphome::api_transport_probe {

static const char *const TAG = "api_transport_probe";
static constexpr uint16_t LIST_ENTITIES_REQUEST_TYPE = 11;
static constexpr uint16_t SUBSCRIBE_STATES_REQUEST_TYPE = 20;

static bool read_varint(const std::vector<uint8_t> &data, size_t &offset, uint64_t &value) {
  value = 0;
  for (uint8_t shift = 0; shift < 64 && offset < data.size(); shift += 7) {
    const uint8_t byte = data[offset++];
    value |= static_cast<uint64_t>(byte & 0x7f) << shift;
    if ((byte & 0x80) == 0)
      return true;
  }
  return false;
}

static bool read_numeric_field(const std::vector<uint8_t> &data, uint32_t wanted_field, uint64_t &result) {
  size_t offset = 0;
  while (offset < data.size()) {
    uint64_t tag;
    if (!read_varint(data, offset, tag))
      return false;
    const uint32_t field = tag >> 3;
    const uint8_t wire = tag & 0x07;
    if (wire == 0) {
      uint64_t value;
      if (!read_varint(data, offset, value))
        return false;
      if (field == wanted_field) {
        result = value;
        return true;
      }
    } else if (wire == 5) {
      if (offset + 4 > data.size())
        return false;
      const uint32_t value = static_cast<uint32_t>(data[offset]) |
                             (static_cast<uint32_t>(data[offset + 1]) << 8) |
                             (static_cast<uint32_t>(data[offset + 2]) << 16) |
                             (static_cast<uint32_t>(data[offset + 3]) << 24);
      offset += 4;
      if (field == wanted_field) {
        result = value;
        return true;
      }
    } else if (wire == 1) {
      if (offset + 8 > data.size())
        return false;
      offset += 8;
    } else if (wire == 2) {
      uint64_t length;
      if (!read_varint(data, offset, length) || length > data.size() - offset)
        return false;
      offset += length;
    } else {
      return false;
    }
  }
  return false;
}

api::APIError FakePacketTransport::init() {
  this->state_ = State::DATA;
  this->set_client_name("in-memory-packet-client", 23);
  return api::APIError::OK;
}

const char *FakePacketTransport::get_peername_to(std::span<char, socket::SOCKADDR_STR_LEN> buf) const {
  static constexpr char NAME[] = "in-memory";
  const size_t count = std::min(buf.size() - 1, sizeof(NAME) - 1);
  memcpy(buf.data(), NAME, count);
  buf[count] = '\0';
  return buf.data();
}

api::APIError FakePacketTransport::read_packet(api::ReadPacketBuffer *buffer) {
  if (this->incoming_.empty())
    return api::APIError::WOULD_BLOCK;
  this->active_read_ = std::move(this->incoming_.front());
  this->incoming_.erase(this->incoming_.begin());
  buffer->type = this->active_read_.type;
  buffer->data_len = this->active_read_.payload.size();
  buffer->data = this->active_read_.payload.data();
  return api::APIError::OK;
}

api::APIError FakePacketTransport::write_protobuf_packet(uint8_t type, api::ProtoWriteBuffer buffer) {
  auto *source = buffer.get_buffer();
  const size_t offset = this->frame_header_padding_;
  Packet packet{type, this->next_batch_++, {}};
  packet.payload.assign(source->data() + offset, source->data() + source->size());
  this->outgoing_.push_back(std::move(packet));
  return api::APIError::OK;
}

api::APIError FakePacketTransport::write_protobuf_messages(api::ProtoWriteBuffer buffer,
                                                            std::span<const api::MessageInfo> messages) {
  auto *source = buffer.get_buffer();
  const uint16_t batch = this->next_batch_++;
  this->multi_write_count_++;
  for (size_t i = 0; i < messages.size(); i++) {
    const auto &message = messages[i];
    const size_t padding = i == 0 ? this->frame_header_padding_ : message.header_size;
    const uint8_t *begin = source->data() + message.offset + padding;
    Packet packet{message.message_type, batch, {}};
    packet.payload.assign(begin, begin + message.payload_size);
    this->outgoing_.push_back(std::move(packet));
  }
  return api::APIError::OK;
}

bool FakePacketTransport::pop(Packet &packet) {
  if (this->outgoing_.empty())
    return false;
  packet = std::move(this->outgoing_.front());
  this->outgoing_.erase(this->outgoing_.begin());
  return true;
}

void FakePacketTransport::enqueue_hello() {
  static constexpr char CLIENT[] = "packet-proof";
  Packet packet{api::HelloRequest::MESSAGE_TYPE, 0, {}};
  packet.payload.push_back(0x0a);  // field 1, length-delimited client_info
  packet.payload.push_back(sizeof(CLIENT) - 1);
  packet.payload.insert(packet.payload.end(), CLIENT, CLIENT + sizeof(CLIENT) - 1);
  packet.payload.push_back(0x10);  // field 2, api_version_major
  packet.payload.push_back(1);
  packet.payload.push_back(0x18);  // field 3, api_version_minor
  packet.payload.push_back(14);
  this->incoming_.push_back(std::move(packet));
}

void FakePacketTransport::enqueue_switch_command(uint32_t key, bool state) {
  Packet packet{api::SwitchCommandRequest::MESSAGE_TYPE, 0, {}};
  packet.payload.push_back(0x0d);  // field 1, fixed32 key
  packet.payload.push_back(key);
  packet.payload.push_back(key >> 8);
  packet.payload.push_back(key >> 16);
  packet.payload.push_back(key >> 24);
  if (state) {
    packet.payload.push_back(0x10);  // field 2, bool state
    packet.payload.push_back(1);
  }
  this->incoming_.push_back(std::move(packet));
}

void APITransportProbe::setup() {
  auto transport = std::make_unique<FakePacketTransport>();
  this->transport_ = transport.get();
  if (!this->server_->add_connection(std::move(transport))) {
    this->fail_("connection injection failed");
    return;
  }

  this->transport_->enqueue_hello();
  ESP_LOGI(TAG, "METRIC,api_transport_max_payload,%u", FakePacketTransport::MAX_PACKET_PAYLOAD);
}

void APITransportProbe::loop() {
  if (this->stage_ == Stage::FAILED || this->stage_ == Stage::COMPLETE)
    return;
  FakePacketTransport::Packet packet;
  while (this->transport_->pop(packet))
    this->process_(packet);
}

void APITransportProbe::process_(const FakePacketTransport::Packet &packet) {
  if (packet.payload.size() > FakePacketTransport::MAX_PACKET_PAYLOAD) {
    this->fail_("transport payload exceeded capability");
    return;
  }

  if (packet.type == api::HelloResponse::MESSAGE_TYPE) {
    if (this->stage_ != Stage::HELLO) {
      this->fail_("unexpected HelloResponse");
      return;
    }
    ESP_LOGI(TAG, "METRIC,api_hello_success,1");
    this->stage_ = Stage::LIST;
    this->transport_->enqueue_empty(LIST_ENTITIES_REQUEST_TYPE);
    return;
  }

  if (packet.type == api::ListEntitiesSensorResponse::MESSAGE_TYPE) {
    uint64_t key;
    if (read_numeric_field(packet.payload, 2, key) && key == this->sensor_->get_object_id_hash()) {
      this->sensor_key_ = key;
      this->saw_sensor_info_ = true;
    }
  } else if (packet.type == api::ListEntitiesBinarySensorResponse::MESSAGE_TYPE) {
    uint64_t key;
    if (read_numeric_field(packet.payload, 2, key) && key == this->binary_sensor_->get_object_id_hash()) {
      this->binary_sensor_key_ = key;
      this->saw_binary_info_ = true;
    }
  } else if (packet.type == api::ListEntitiesSwitchResponse::MESSAGE_TYPE) {
    uint64_t key;
    if (read_numeric_field(packet.payload, 2, key) && key == this->switch_->get_object_id_hash()) {
      this->switch_key_ = key;
      this->saw_switch_info_ = true;
    }
  } else if (packet.type == api::ListEntitiesDoneResponse::MESSAGE_TYPE) {
    this->saw_list_done_ = true;
    if (!this->saw_sensor_info_ || !this->saw_binary_info_ || !this->saw_switch_info_) {
      this->fail_("entity enumeration incomplete");
      return;
    }
    ESP_LOGI(TAG, "METRIC,api_list_entities_success,1");
    this->stage_ = Stage::INITIAL;
    this->transport_->enqueue_empty(SUBSCRIBE_STATES_REQUEST_TYPE);
    return;
  } else if (packet.type == api::SensorStateResponse::MESSAGE_TYPE) {
    uint64_t key;
    if (read_numeric_field(packet.payload, 1, key) && key == this->sensor_key_) {
      if (this->stage_ == Stage::INITIAL)
        this->saw_initial_sensor_ = true;
      else if (this->stage_ == Stage::LIVE) {
        this->live_sensor_count_++;
        this->live_sensor_batch_ = packet.batch;
      }
    }
  } else if (packet.type == api::BinarySensorStateResponse::MESSAGE_TYPE) {
    uint64_t key;
    if (read_numeric_field(packet.payload, 1, key) && key == this->binary_sensor_key_) {
      if (this->stage_ == Stage::INITIAL)
        this->saw_initial_binary_ = true;
      else if (this->stage_ == Stage::LIVE) {
        this->live_binary_count_++;
        this->live_binary_batch_ = packet.batch;
      }
    }
  } else if (packet.type == api::SwitchStateResponse::MESSAGE_TYPE) {
    uint64_t key;
    uint64_t state = 0;
    if (read_numeric_field(packet.payload, 1, key) && key == this->switch_key_) {
      if (this->stage_ == Stage::INITIAL)
        this->saw_initial_switch_ = true;
      else if (this->stage_ == Stage::LIVE && read_numeric_field(packet.payload, 2, state) && state != 0)
        this->live_switch_count_++;
    }
  }

  if (this->stage_ == Stage::INITIAL && this->saw_initial_sensor_ && this->saw_initial_binary_ &&
      this->saw_initial_switch_) {
    ESP_LOGI(TAG, "METRIC,api_initial_state_success,1");
    this->stage_ = Stage::LIVE;
    this->sensor_->publish_state(21.5f);
    this->sensor_->publish_state(22.5f);
    this->binary_sensor_->publish_state(true);
    this->binary_sensor_->publish_state(false);
    this->transport_->enqueue_switch_command(this->switch_key_, true);
    this->live_published_ = true;
  }
  this->maybe_finish_();
}

void APITransportProbe::maybe_finish_() {
  if (!this->live_published_ || this->live_sensor_count_ == 0 || this->live_binary_count_ == 0 ||
      this->live_switch_count_ == 0)
    return;
  if (this->live_sensor_count_ != 1 || this->live_binary_count_ != 1) {
    this->fail_("deferred batch deduplication failed");
    return;
  }
  if (this->live_sensor_batch_ == 0 || this->live_sensor_batch_ != this->live_binary_batch_ ||
      this->transport_->multi_write_count() == 0) {
    this->fail_("multi-message batching failed");
    return;
  }
  ESP_LOGI(TAG, "METRIC,api_sensor_publication_success,1");
  ESP_LOGI(TAG, "METRIC,api_binary_sensor_publication_success,1");
  ESP_LOGI(TAG, "METRIC,api_switch_command_success,1");
  ESP_LOGI(TAG, "METRIC,api_switch_state_response_success,1");
  ESP_LOGI(TAG, "METRIC,api_batch_dedup_success,1");
  ESP_LOGI(TAG, "METRIC,api_message_transport_proof,1");
  this->stage_ = Stage::COMPLETE;
}

void APITransportProbe::fail_(const char *reason) {
  ESP_LOGE(TAG, "PROBE_FAILURE,%s", reason);
  ESP_LOGI(TAG, "METRIC,api_message_transport_proof,0");
  this->stage_ = Stage::FAILED;
}

void APITransportProbe::dump_config() {
  ESP_LOGCONFIG(TAG, "In-memory API message transport proof; max payload=%u",
                FakePacketTransport::MAX_PACKET_PAYLOAD);
}

}  // namespace esphome::api_transport_probe
