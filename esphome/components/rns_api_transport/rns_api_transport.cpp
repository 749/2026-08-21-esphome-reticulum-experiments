#include "rns_api_transport.h"

#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

namespace esphome::rns_api_transport {

static const char *const TAG = "rns_api_transport";
static constexpr uint32_t ANNOUNCE_INTERVAL_MS = 30000;

// Qualification identity only. Production provisioning must supply a unique
// persisted private identity instead of embedding credentials in firmware.
#if RNS_API_NODE_VARIANT == 2
static const uint8_t NODE_PRIVATE[64] = {
    0x18,0x73,0x4c,0x91,0x55,0xd0,0x2e,0xa8,0x3c,0x76,0xf9,0x14,0xb2,0x40,0x6d,0x8e,
    0x27,0xc1,0x5a,0xe3,0x09,0x84,0x36,0xbf,0x71,0x0c,0xd9,0x42,0x6e,0xf5,0x13,0xa7,
    0x6a,0x2f,0x89,0xc4,0x10,0xed,0x57,0x3b,0x92,0x46,0xb8,0x05,0xdf,0x71,0x2c,0x9e,
    0x34,0xfa,0x68,0x1d,0xa3,0x4b,0xce,0x75,0x08,0x96,0xe2,0x5c,0xb1,0x3f,0xd4,0x70};
static const uint8_t NODE_PUBLIC[64] = {
    0x81,0x64,0x91,0xa0,0x44,0xf0,0x14,0x01,0x2f,0x17,0xc0,0xbb,0x59,0x32,0x3f,0x46,
    0x76,0x02,0x4e,0xa2,0x1e,0x0d,0x2b,0xb0,0x00,0xc4,0x3a,0x6f,0x4f,0xed,0xd4,0x1c,
    0x1b,0xf2,0xe6,0xd4,0xcb,0xf9,0x1c,0x7d,0x79,0x18,0xb3,0xc1,0x52,0x28,0x59,0xfb,
    0x68,0x3d,0x29,0x90,0x06,0xd8,0xc9,0x59,0x15,0xb9,0x05,0xc2,0x2e,0x49,0x5f,0x08};
#else
static const uint8_t NODE_PRIVATE[64] = {
    0x42,0x1d,0xa7,0x63,0x0e,0x95,0xc8,0x34,0xf1,0x56,0x29,0xbb,0x7c,0x08,0xde,0x91,
    0x13,0xe5,0x4a,0x76,0x9f,0x20,0xc3,0x5b,0x88,0x0a,0xd4,0x6e,0xb2,0x37,0x59,0xfc,
    0x6c,0x81,0x25,0xed,0x40,0x97,0x3a,0xb6,0x0d,0xf8,0x52,0x1b,0xa4,0x79,0xce,0x33,
    0x95,0x47,0xe0,0x6a,0x18,0xbd,0x72,0x04,0xdb,0x2f,0x84,0x51,0xaa,0x39,0x67,0xf3};
static const uint8_t NODE_PUBLIC[64] = {
    0xfd,0x48,0xf2,0x3e,0xf4,0x7e,0x1f,0x18,0x5f,0x29,0xf0,0xd1,0x86,0xc2,0xd8,0x97,
    0x02,0xdc,0x4d,0xc6,0x0f,0x96,0x75,0x51,0x39,0x3d,0xe7,0xcf,0x85,0x56,0x07,0x39,
    0x06,0x6e,0x89,0xd8,0xbd,0xd6,0xc0,0xdb,0x8d,0x82,0xe0,0xb2,0x04,0xe6,0xd9,0xdb,
    0x26,0x71,0xf0,0x80,0xd7,0x10,0xfa,0x96,0xc3,0x0c,0xb4,0xcb,0x09,0x36,0xb3,0x3d};
#endif

ReticulumAPIComponent *ReticulumAPIComponent::active_ = nullptr;

static void put_u16(uint8_t *out, uint16_t value) {
  out[0] = value & 0xff;
  out[1] = value >> 8;
}

api::APIError ReticulumAPIFrameHelper::init() {
  this->state_ = State::DATA;
  this->set_client_name("reticulum-buffer", 16);
  return api::APIError::OK;
}

api::APIError ReticulumAPIFrameHelper::loop() {
  return this->owner_->connection_active(this->generation_) ? api::APIError::OK
                                                            : api::APIError::CONNECTION_CLOSED;
}

bool ReticulumAPIFrameHelper::is_ready() const {
  return this->owner_->connection_active(this->generation_) && this->owner_->api_record_ready();
}

bool ReticulumAPIFrameHelper::can_write_without_blocking() {
  return this->owner_->connection_active(this->generation_) && this->owner_->api_tx_available();
}

api::APIError ReticulumAPIFrameHelper::read_packet(api::ReadPacketBuffer *buffer) {
  uint16_t type = 0;
  if (!this->owner_->connection_active(this->generation_)) return api::APIError::CONNECTION_CLOSED;
  if (!this->owner_->dequeue_api_record(type, this->active_read_.data(), this->active_read_size_))
    return api::APIError::WOULD_BLOCK;
  this->active_read_[this->active_read_size_] = 0;
  buffer->type = type;
  buffer->data = this->active_read_.data();
  buffer->data_len = this->active_read_size_;
  ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=api_record_rx,type=%u,body=%u",
           (unsigned long) millis(), (unsigned long) this->generation_, type, this->active_read_size_);
  return api::APIError::OK;
}

api::APIError ReticulumAPIFrameHelper::write_protobuf_packet(uint8_t type, api::ProtoWriteBuffer buffer) {
  if (!this->owner_->connection_active(this->generation_)) return api::APIError::CONNECTION_CLOSED;
  auto *source = buffer.get_buffer();
  const size_t body_size = source->size() - this->frame_header_padding_;
  if (body_size > API_MESSAGE_CAPACITY) return api::APIError::BAD_ARG;
  const bool accepted = this->owner_->enqueue_api_record(
      type, source->data() + this->frame_header_padding_, body_size);
  ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=api_record_tx,type=%u,body=%u,accepted=%u",
           (unsigned long) millis(), (unsigned long) this->generation_, type,
           unsigned(body_size), unsigned(accepted));
  return accepted ? api::APIError::OK : api::APIError::WOULD_BLOCK;
}

api::APIError ReticulumAPIFrameHelper::write_protobuf_messages(
    api::ProtoWriteBuffer buffer, std::span<const api::MessageInfo> messages) {
  if (!this->owner_->connection_active(this->generation_)) return api::APIError::CONNECTION_CLOSED;
  auto *source = buffer.get_buffer();
  size_t required = 0;
  for (const auto &message : messages) required += API_RECORD_HEADER + message.payload_size;
  if (required > STREAM_CAPACITY) return api::APIError::BAD_ARG;
  if (required > this->owner_->api_tx_free()) {
    ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=api_batch_tx,records=%u,bytes=%u,accepted=0",
             (unsigned long) millis(), (unsigned long) this->generation_, unsigned(messages.size()),
             unsigned(required));
    return api::APIError::WOULD_BLOCK;
  }
  for (const auto &message : messages) {
    if (!this->owner_->enqueue_api_record(
            message.message_type, source->data() + message.offset + message.header_size,
            message.payload_size)) return api::APIError::WOULD_BLOCK;
  }
  ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=api_batch_tx,records=%u,bytes=%u,accepted=1",
           (unsigned long) millis(), (unsigned long) this->generation_, unsigned(messages.size()),
           unsigned(required));
  return api::APIError::OK;
}

api::APIError ReticulumAPIFrameHelper::close() {
  this->state_ = State::CLOSED;
  this->owner_->close_api(this->generation_);
  return api::APIError::OK;
}

const char *ReticulumAPIFrameHelper::get_peername_to(std::span<char, socket::SOCKADDR_STR_LEN> buf) const {
  static constexpr char NAME[] = "reticulum-buffer";
  const size_t count = std::min(buf.size() - 1, sizeof(NAME) - 1);
  memcpy(buf.data(), NAME, count);
  buf[count] = 0;
  return buf.data();
}

void ReticulumAPIComponent::setup() {
  active_ = this;
  reticulum_ = RNS::Reticulum();
  reticulum_.start();
  local_identity_ = RNS::Identity(false);
  const bool identity_ok = local_identity_.load_private_key(
      RNS::Bytes(NODE_PRIVATE, sizeof(NODE_PRIVATE)), RNS::Bytes(NODE_PUBLIC, sizeof(NODE_PUBLIC)));
  if (!identity_ok || !espnow_.configure_broadcast(local_identity_.get_public_key()) || !espnow_.start()) {
    ESP_LOGE(TAG, "Reticulum identity/ESP-NOW initialization failed");
    this->mark_failed();
    return;
  }
  RNS::Transport::register_interface(espnow_.interface());
  RNS::Transport::identity(local_identity_);
  incoming_ = RNS::Destination(local_identity_, RNS::Type::Destination::IN,
                               RNS::Type::Destination::SINGLE, "esphome", "api");
  incoming_.set_link_established_callback(link_established_);
  incoming_.set_proof_strategy(RNS::Type::Destination::PROVE_ALL);
  rns_ready_ = true;
  last_announce_ms_ = millis() - ANNOUNCE_INTERVAL_MS;
  update_heap_metrics_();
  ESP_LOGI(TAG, "METRIC,rns_buffer_setup_success,1");
}

void ReticulumAPIComponent::loop() {
  if (!rns_ready_) return;
  const uint32_t loop_started = micros();
  espnow_.poll();
  const uint32_t rns_started = micros();
  reticulum_.loop();
  maximum_rns_loop_us_ = std::max(maximum_rns_loop_us_, uint32_t(micros() - rns_started));
  pump_reader_();
  pump_writer_();
  if (!active_link_ && uint32_t(millis() - last_announce_ms_) >= ANNOUNCE_INTERVAL_MS) {
    incoming_.announce(RNS::bytesFromString("buffer"));
    last_announce_ms_ = millis();
  }
  maximum_component_loop_us_ = std::max(maximum_component_loop_us_, uint32_t(micros() - loop_started));
  update_heap_metrics_();
}

void ReticulumAPIComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Reticulum Buffer API carrier:");
  ESP_LOGCONFIG(TAG, "  layering: Buffer -> Channel -> Link -> Reticulum -> ESP-NOW");
  ESP_LOGCONFIG(TAG, "  stream capacity: %u", STREAM_CAPACITY);
  ESP_LOGCONFIG(TAG, "  maximum API protobuf body: %u", API_MESSAGE_CAPACITY);
  ESP_LOGCONFIG(TAG, "  record framing: uint16-le length + uint16-le message type");
}

bool ReticulumAPIComponent::connection_active(uint32_t generation) const {
  return generation == generation_ && active_link_ && reader_ && writer_ && !reader_->closed() && !channel_.closed();
}

void ReticulumAPIComponent::link_established_(RNS::Link &link) {
  if (active_) active_->on_link_established_(link);
}

void ReticulumAPIComponent::link_closed_(RNS::Link &link) {
  if (active_) active_->on_link_closed_(link);
}

void ReticulumAPIComponent::on_link_established_(RNS::Link &link) {
  if (active_link_) active_link_.teardown();
  active_link_ = link;
  active_link_.set_link_closed_callback(link_closed_);
  channel_ = active_link_.get_channel();
  reader_ = RNS::Buffer::create_reader(CONTROLLER_TO_NODE_STREAM, channel_, {}, STREAM_CAPACITY);
  writer_ = RNS::Buffer::create_writer(NODE_TO_CONTROLLER_STREAM, channel_);
  tx_head_ = tx_tail_ = tx_count_ = rx_head_ = rx_tail_ = rx_count_ = 0;
  link_started_ms_ = last_startup_metric_ms_ = millis();
  maximum_component_loop_us_ = maximum_rns_loop_us_ = 0;
  writer_blocked_ = false;
  ++generation_;
  ++link_count_;
  auto helper = std::make_unique<ReticulumAPIFrameHelper>(this, generation_);
  if (!server_->add_connection(std::move(helper))) {
    ESP_LOGE(TAG, "Could not create Buffer-backed API connection");
    active_link_.teardown();
    return;
  }
  ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=link_active_buffer_open,count=%lu,mdu=%u,window=%u,heap=%u,largest=%u,fragmentation=%u",
           (unsigned long) millis(), (unsigned long) generation_, (unsigned long) link_count_,
           writer_->mdu(), channel_.window(), ESP.getFreeHeap(), ESP.getMaxFreeBlockSize(),
           ESP.getHeapFragmentation());
  update_heap_metrics_();
}

void ReticulumAPIComponent::on_link_closed_(RNS::Link &link) {
  // Link teardown callbacks can arrive after a replacement Link is already
  // active. Never let the stale callback destroy the new API session.
  if (!active_link_ || link < active_link_ || active_link_ < link) return;
  ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=link_close_cleanup_begin,heap=%u,largest=%u,fragmentation=%u",
           (unsigned long) millis(), (unsigned long) generation_,
           ESP.getFreeHeap(), ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation());
  reader_.reset();
  writer_.reset();
  channel_ = RNS::Channel(RNS::Type::NONE);
  active_link_ = RNS::Link(RNS::Type::NONE);
  tx_head_ = tx_tail_ = tx_count_ = rx_head_ = rx_tail_ = rx_count_ = 0;
  ++generation_;
  ++disconnect_count_;
  ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=link_close_cleanup_end,heap=%u,largest=%u,fragmentation=%u",
           (unsigned long) millis(), (unsigned long) generation_,
           ESP.getFreeHeap(), ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation());
  ESP_LOGW(TAG, "EVENT,rns_buffer_link_closed,count=%lu", (unsigned long) disconnect_count_);
}

bool ReticulumAPIComponent::ring_push_(std::array<uint8_t, STREAM_CAPACITY> &ring,
                                        uint16_t &head, uint16_t &count,
                                        const uint8_t *data, uint16_t length) {
  if (length > STREAM_CAPACITY - count) return false;
  for (uint16_t i = 0; i < length; ++i) {
    ring[head] = data[i];
    head = (head + 1) % STREAM_CAPACITY;
  }
  count += length;
  return true;
}

uint8_t ReticulumAPIComponent::ring_peek_(const std::array<uint8_t, STREAM_CAPACITY> &ring,
                                           uint16_t tail, uint16_t offset) const {
  return ring[(tail + offset) % STREAM_CAPACITY];
}

bool ReticulumAPIComponent::enqueue_api_record(uint16_t type, const uint8_t *body, uint16_t body_length) {
  if (!writer_ || body_length > API_MESSAGE_CAPACITY || tx_count_ + API_RECORD_HEADER + body_length > STREAM_CAPACITY) {
    ++queue_drops_;
    return false;
  }
  uint8_t header[API_RECORD_HEADER];
  put_u16(header, body_length);
  put_u16(header + 2, type);
  return ring_push_(tx_stream_, tx_head_, tx_count_, header, sizeof(header)) &&
         ring_push_(tx_stream_, tx_head_, tx_count_, body, body_length);
}

bool ReticulumAPIComponent::api_record_ready() const {
  if (rx_count_ < API_RECORD_HEADER) return false;
  const uint16_t length = uint16_t(ring_peek_(rx_stream_, rx_tail_, 0)) |
                          (uint16_t(ring_peek_(rx_stream_, rx_tail_, 1)) << 8);
  return length <= API_MESSAGE_CAPACITY && rx_count_ >= API_RECORD_HEADER + length;
}

bool ReticulumAPIComponent::dequeue_api_record(uint16_t &type, uint8_t *body, uint16_t &body_length) {
  if (!api_record_ready()) return false;
  body_length = uint16_t(ring_peek_(rx_stream_, rx_tail_, 0)) |
                (uint16_t(ring_peek_(rx_stream_, rx_tail_, 1)) << 8);
  type = uint16_t(ring_peek_(rx_stream_, rx_tail_, 2)) |
         (uint16_t(ring_peek_(rx_stream_, rx_tail_, 3)) << 8);
  rx_tail_ = (rx_tail_ + API_RECORD_HEADER) % STREAM_CAPACITY;
  rx_count_ -= API_RECORD_HEADER;
  for (uint16_t i = 0; i < body_length; ++i) {
    body[i] = rx_stream_[rx_tail_];
    rx_tail_ = (rx_tail_ + 1) % STREAM_CAPACITY;
  }
  rx_count_ -= body_length;
  return true;
}

bool ReticulumAPIComponent::api_tx_available() const {
  return writer_ && tx_count_ < STREAM_CAPACITY - API_RECORD_HEADER;
}

void ReticulumAPIComponent::pump_reader_() {
  if (!reader_) return;
  uint8_t block[192];
  while (reader_->available() && rx_count_ < STREAM_CAPACITY) {
    const size_t count = reader_->read(block, std::min<size_t>(sizeof(block), STREAM_CAPACITY - rx_count_));
    if (!count) break;
    ring_push_(rx_stream_, rx_head_, rx_count_, block, count);
    bytes_received_ += count;
    ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=buffer_read,bytes=%u,rx_pending=%u,channel_pending=%u,window=%u",
             (unsigned long) millis(), (unsigned long) generation_, unsigned(count), rx_count_,
             unsigned(channel_.pending()), channel_.window());
  }
  if (reader_->error() != RNS::RawChannelReader::NONE) {
    ++queue_drops_;
    active_link_.teardown();
  } else if (rx_count_ >= API_RECORD_HEADER) {
    const uint16_t length = uint16_t(ring_peek_(rx_stream_, rx_tail_, 0)) |
                            (uint16_t(ring_peek_(rx_stream_, rx_tail_, 1)) << 8);
    if (length > API_MESSAGE_CAPACITY) {
      ++decode_failures_;
      active_link_.teardown();
    }
  }
}

void ReticulumAPIComponent::pump_writer_() {
  if (!writer_ || !tx_count_) return;
  const uint16_t contiguous = std::min<uint16_t>(tx_count_, STREAM_CAPACITY - tx_tail_);
  const size_t accepted = writer_->write(tx_stream_.data() + tx_tail_, contiguous);
  if (accepted || !writer_blocked_) {
    ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=buffer_write,accepted=%u,pending_before=%u,channel_pending=%u,window=%u",
             (unsigned long) millis(), (unsigned long) generation_, unsigned(accepted), tx_count_,
             unsigned(channel_.pending()), channel_.window());
  }
  writer_blocked_ = accepted == 0;
  tx_tail_ = (tx_tail_ + accepted) % STREAM_CAPACITY;
  tx_count_ -= accepted;
  bytes_sent_ += accepted;
}

void ReticulumAPIComponent::close_api(uint32_t generation) {
  if (generation == generation_ && active_link_) active_link_.teardown();
}

void ReticulumAPIComponent::update_heap_metrics_() {
  const uint32_t heap = ESP.getFreeHeap();
  minimum_heap_ = std::min(minimum_heap_, heap);
  static uint32_t last = 0;
  if (active_link_ && uint32_t(millis() - last) >= 5000) {
    ESP_LOGI(TAG, "METRIC,rns_buffer,rx=%lu,tx=%lu,tx_pending=%u,rx_pending=%u,channel_pending=%u,free=%u,min=%u,largest=%u,fragmentation=%u",
             (unsigned long) bytes_received_, (unsigned long) bytes_sent_, tx_count_, rx_count_,
             unsigned(channel_.pending()), heap, minimum_heap_, ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation());
    last = millis();
  }
  if (active_link_ && uint32_t(millis() - link_started_ms_) < 30000 &&
      uint32_t(millis() - last_startup_metric_ms_) >= 1000) {
    ESP_LOGI(TAG, "TRACE,t=%lu,generation=%lu,event=startup_resource,active_links=1,channel_window=%u,channel_pending=%u,tx_pending=%u,rx_pending=%u,free=%u,min=%u,largest=%u,fragmentation=%u,max_component_loop_us=%lu,max_rns_loop_us=%lu",
             (unsigned long) millis(), (unsigned long) generation_, channel_.window(),
             unsigned(channel_.pending()), tx_count_, rx_count_, heap, minimum_heap_,
             ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation(),
             (unsigned long) maximum_component_loop_us_, (unsigned long) maximum_rns_loop_us_);
    last_startup_metric_ms_ = millis();
  }
}

}  // namespace esphome::rns_api_transport
