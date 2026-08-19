#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace EspNowFraming {

constexpr std::size_t kPhysicalMtu = 250;
constexpr std::size_t kReticulumMtu = 500;
constexpr std::size_t kHeaderSize = 2;
constexpr std::size_t kFramedPayload = kPhysicalMtu - kHeaderSize;
constexpr std::size_t kMaxFrames = 3;

constexpr std::size_t physical_mtu() { return kPhysicalMtu; }

struct Frame {
  std::array<uint8_t, kPhysicalMtu> bytes{};
  uint16_t size = 0;
};

struct EncodedFrames {
  std::array<Frame, kMaxFrames> frames{};
  uint8_t count = 0;
};

// Strategy C experiment: packets through 249 bytes remain raw. Larger packets
// put the original length only in frame zero, which carries 248 RNS bytes;
// later frames carry 250 RNS bytes. This maps at most 498 RNS bytes into two
// frames, but continuations are not independently identifiable after loss.
inline bool encode_first_header_only(const uint8_t *packet, std::size_t length,
                                     EncodedFrames &out) {
  out = {};
  if (!packet || length == 0 || length > kReticulumMtu) return false;
  if (length <= 249) {
    out.count = 1;
    out.frames[0].size = static_cast<uint16_t>(length);
    std::memcpy(out.frames[0].bytes.data(), packet, length);
    return true;
  }

  // Seven-bit marker plus the nine-bit standard Reticulum packet length.
  const uint16_t header = static_cast<uint16_t>(0x5bU << 9) |
                          static_cast<uint16_t>(length);
  out.frames[0].bytes[0] = static_cast<uint8_t>(header >> 8);
  out.frames[0].bytes[1] = static_cast<uint8_t>(header);
  std::memcpy(out.frames[0].bytes.data() + 2, packet, kFramedPayload);
  out.frames[0].size = kPhysicalMtu;
  out.count = 1;

  std::size_t offset = kFramedPayload;
  while (offset < length) {
    if (out.count >= out.frames.size()) return false;
    const std::size_t chunk =
        (length - offset < kPhysicalMtu) ? length - offset : kPhysicalMtu;
    Frame &frame = out.frames[out.count++];
    std::memcpy(frame.bytes.data(), packet + offset, chunk);
    frame.size = static_cast<uint16_t>(chunk);
    offset += chunk;
  }
  return true;
}

// Strategy D: every frame has a self-describing two-byte header:
//   3-bit magic | 9-bit original length | 2-bit index | 2-bit (count-1)
// This costs two bytes per frame but is self-synchronising and fail-closed.
inline uint16_t make_header(std::size_t length, uint8_t index, uint8_t count) {
  return static_cast<uint16_t>((0x5U << 13) | ((length & 0x1ffU) << 4) |
                               ((index & 0x3U) << 2) |
                               ((count - 1U) & 0x3U));
}

inline bool parse_header(const uint8_t *data, std::size_t frame_length,
                         uint16_t &packet_length, uint8_t &index,
                         uint8_t &count) {
  if (!data || frame_length < kHeaderSize) return false;
  const uint16_t header = static_cast<uint16_t>(data[0] << 8) | data[1];
  if ((header >> 13) != 0x5U) return false;
  packet_length = static_cast<uint16_t>((header >> 4) & 0x1ffU);
  index = static_cast<uint8_t>((header >> 2) & 0x3U);
  count = static_cast<uint8_t>((header & 0x3U) + 1U);
  if (packet_length == 0 || packet_length > kReticulumMtu || count > kMaxFrames ||
      index >= count) return false;
  const uint8_t required = static_cast<uint8_t>(
      (packet_length + kFramedPayload - 1) / kFramedPayload);
  if (count != required) return false;
  const std::size_t offset = static_cast<std::size_t>(index) * kFramedPayload;
  const std::size_t expected =
      ((packet_length - offset) < kFramedPayload)
          ? packet_length - offset
          : kFramedPayload;
  return frame_length == expected + kHeaderSize;
}

inline bool encode_robust(const uint8_t *packet, std::size_t length,
                          EncodedFrames &out) {
  out = {};
  if (!packet || length == 0 || length > kReticulumMtu) return false;
  out.count = static_cast<uint8_t>((length + kFramedPayload - 1) /
                                   kFramedPayload);
  for (uint8_t index = 0; index < out.count; ++index) {
    const std::size_t offset = static_cast<std::size_t>(index) * kFramedPayload;
    const std::size_t chunk =
        (length - offset < kFramedPayload) ? length - offset : kFramedPayload;
    const uint16_t header = make_header(length, index, out.count);
    Frame &frame = out.frames[index];
    frame.bytes[0] = static_cast<uint8_t>(header >> 8);
    frame.bytes[1] = static_cast<uint8_t>(header);
    std::memcpy(frame.bytes.data() + kHeaderSize, packet + offset, chunk);
    frame.size = static_cast<uint16_t>(chunk + kHeaderSize);
  }
  return true;
}

enum class IngestResult { kRejected, kAccepted, kComplete };

template <std::size_t PeerSlots = 4> class Reassembler {
 public:
  explicit Reassembler(uint32_t timeout_us) : timeout_us_(timeout_us) {}

  IngestResult ingest(const uint8_t mac[6], const uint8_t *frame,
                      std::size_t frame_length, uint32_t now_us,
                      uint8_t *completed, std::size_t completed_capacity,
                      std::size_t &completed_length) {
    completed_length = 0;
    expire(now_us);
    uint16_t total = 0;
    uint8_t index = 0;
    uint8_t count = 0;
    if (!parse_header(frame, frame_length, total, index, count)) {
      if (Slot *existing = find(mac)) reset(*existing);
      return IngestResult::kRejected;
    }

    Slot *slot = find(mac);
    if (index == 0) {
      if (!slot) slot = allocate(mac, now_us);
      if (!slot) return IngestResult::kRejected;
      reset(*slot);
      slot->used = true;
      std::memcpy(slot->mac.data(), mac, 6);
      slot->total = total;
      slot->count = count;
    } else if (!slot || slot->next_index != index || slot->total != total ||
               slot->count != count) {
      if (slot) reset(*slot);
      return IngestResult::kRejected;
    }

    const std::size_t payload_length = frame_length - kHeaderSize;
    std::memcpy(slot->packet.data() + slot->received,
                frame + kHeaderSize, payload_length);
    slot->received += payload_length;
    slot->next_index = static_cast<uint8_t>(index + 1);
    slot->updated_us = now_us;

    if (slot->next_index != slot->count) return IngestResult::kAccepted;
    if (slot->received != slot->total || completed_capacity < slot->total) {
      reset(*slot);
      return IngestResult::kRejected;
    }
    std::memcpy(completed, slot->packet.data(), slot->total);
    completed_length = slot->total;
    reset(*slot);
    return IngestResult::kComplete;
  }

  void expire(uint32_t now_us) {
    for (Slot &slot : slots_) {
      if (slot.used && static_cast<uint32_t>(now_us - slot.updated_us) >= timeout_us_)
        reset(slot);
    }
  }

  std::size_t active() const {
    std::size_t count = 0;
    for (const Slot &slot : slots_) count += slot.used ? 1 : 0;
    return count;
  }

 private:
  struct Slot {
    bool used = false;
    std::array<uint8_t, 6> mac{};
    std::array<uint8_t, kReticulumMtu> packet{};
    uint16_t total = 0;
    uint16_t received = 0;
    uint32_t updated_us = 0;
    uint8_t count = 0;
    uint8_t next_index = 0;
  };

  Slot *find(const uint8_t mac[6]) {
    for (Slot &slot : slots_)
      if (slot.used && std::memcmp(slot.mac.data(), mac, 6) == 0) return &slot;
    return nullptr;
  }

  Slot *allocate(const uint8_t mac[6], uint32_t now_us) {
    (void)mac;
    (void)now_us;
    for (Slot &slot : slots_)
      if (!slot.used) return &slot;
    return nullptr;
  }

  static void reset(Slot &slot) {
    slot.used = false;
    slot.total = 0;
    slot.received = 0;
    slot.count = 0;
    slot.next_index = 0;
    slot.updated_us = 0;
  }

  std::array<Slot, PeerSlots> slots_{};
  uint32_t timeout_us_;
};

}  // namespace EspNowFraming
