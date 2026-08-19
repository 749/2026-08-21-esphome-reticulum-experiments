#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "../../../src/espnow_identity_mac.h"

// Fixed storage is deliberate: radio callbacks enqueue frames and this class is
// only called later from loop() context.  It never allocates or parses RNS.
namespace MacRoleReassembly {
enum class Result : uint8_t { Accepted, Complete, Rejected, Reserved };

struct Counters {
  uint32_t orphan_continuation = 0;
  uint32_t timeout = 0;
  uint32_t aborted = 0;
  uint32_t oversized = 0;
  uint32_t reserved = 0;
  uint32_t slot_exhausted = 0;
};

template <size_t Slots> class Reassembler {
 public:
  explicit Reassembler(uint32_t timeout_us) : timeout_us_(timeout_us) {}

  void expire(uint32_t now) {
    for (auto &slot : slots_) {
      if (slot.used && uint32_t(now - slot.started_at) > timeout_us_) {
        slot.used = false;
        ++counters_.timeout;
      }
    }
  }

  Result ingest(const uint8_t source[6], const uint8_t *data, size_t length,
                uint32_t now, uint8_t output[500], size_t &output_length) {
    using namespace EspNowIdentityMac;
    output_length = 0;
    if (!source || !data || length == 0 || length > 250) return Result::Rejected;
    const auto role = role_from_mac(source);
    if (role == EspNowFrameRole::Reserved) { ++counters_.reserved; return Result::Reserved; }
    const auto canonical = logical_mac_from_alias(source);
    if (role == EspNowFrameRole::Complete) {
      std::memcpy(output, data, length); output_length = length;
      return Result::Complete;
    }
    if (role == EspNowFrameRole::Start) {
      if (length != 250) { ++counters_.oversized; return Result::Rejected; }
      Slot *slot = find(canonical);
      if (slot) { ++counters_.aborted; }
      else slot = available();
      if (!slot) { ++counters_.slot_exhausted; return Result::Rejected; }
      slot->used = true; slot->source = canonical; slot->started_at = now;
      std::memcpy(slot->bytes, data, 250); slot->length = 250;
      return Result::Accepted;
    }
    Slot *slot = find(canonical);
    if (!slot) { ++counters_.orphan_continuation; return Result::Rejected; }
    if (length > 250 || slot->length + length > 500) {
      slot->used = false; ++counters_.oversized; return Result::Rejected;
    }
    std::memcpy(slot->bytes + slot->length, data, length);
    output_length = slot->length + length;
    std::memcpy(output, slot->bytes, output_length);
    slot->used = false;
    return Result::Complete;
  }

  const Counters &counters() const { return counters_; }
  size_t active() const { size_t count = 0; for (const auto &slot : slots_) count += slot.used; return count; }

 private:
  struct Slot { bool used = false; EspNowIdentityMac::MacAddress source{}; uint32_t started_at = 0; uint16_t length = 0; uint8_t bytes[500]{}; };
  Slot *find(const EspNowIdentityMac::MacAddress &source) { for (auto &slot : slots_) if (slot.used && slot.source == source) return &slot; return nullptr; }
  Slot *available() { for (auto &slot : slots_) if (!slot.used) return &slot; return nullptr; }
  Slot slots_[Slots]{};
  uint32_t timeout_us_;
  Counters counters_{};
};
}  // namespace MacRoleReassembly
