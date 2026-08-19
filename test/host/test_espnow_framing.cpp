#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

#include "../../src/espnow_framing.h"

using namespace EspNowFraming;

static std::vector<uint8_t> packet(std::size_t length, uint8_t salt = 0) {
  std::vector<uint8_t> value(length);
  for (std::size_t i = 0; i < length; ++i)
    value[i] = static_cast<uint8_t>((i * 37U + salt) & 0xffU);
  return value;
}

static void round_trip(std::size_t length) {
  auto input = packet(length);
  EncodedFrames encoded;
  assert(encode_robust(input.data(), input.size(), encoded));
  Reassembler<4> rx(10000);
  const uint8_t mac[6] = {1, 2, 3, 4, 5, 6};
  uint8_t output[kReticulumMtu]{};
  std::size_t output_length = 0;
  for (uint8_t i = 0; i < encoded.count; ++i) {
    const auto result = rx.ingest(mac, encoded.frames[i].bytes.data(),
                                  encoded.frames[i].size, 100 + i, output,
                                  sizeof(output), output_length);
    assert(result == (i + 1 == encoded.count ? IngestResult::kComplete
                                             : IngestResult::kAccepted));
  }
  assert(output_length == input.size());
  assert(std::memcmp(output, input.data(), input.size()) == 0);
}

int main() {
  const std::size_t boundaries[] = {1,   50,  100, 200, 240, 248, 249, 250,
                                    251, 252, 300, 400, 497, 498, 499, 500};
  for (const auto length : boundaries) round_trip(length);

  // Strategy C capacity measurement.
  for (const auto length : boundaries) {
    auto input = packet(length);
    EncodedFrames encoded;
    assert(encode_first_header_only(input.data(), input.size(), encoded));
    const uint8_t expected = length <= 249 ? 1 : (length <= 498 ? 2 : 3);
    assert(encoded.count == expected);
  }

  const uint8_t a[6] = {1, 1, 1, 1, 1, 1};
  const uint8_t b[6] = {2, 2, 2, 2, 2, 2};
  uint8_t output[kReticulumMtu]{};
  std::size_t output_length = 0;
  Reassembler<2> rx(1000);
  auto large_a = packet(500, 1);
  auto large_b = packet(400, 2);
  EncodedFrames ea, eb;
  assert(encode_robust(large_a.data(), large_a.size(), ea));
  assert(encode_robust(large_b.data(), large_b.size(), eb));

  // Missing first and unexpected continuation while idle fail closed.
  assert(rx.ingest(a, ea.frames[1].bytes.data(), ea.frames[1].size, 1, output,
                   sizeof(output), output_length) == IngestResult::kRejected);
  assert(rx.active() == 0);

  // Two peers can reassemble independently.
  assert(rx.ingest(a, ea.frames[0].bytes.data(), ea.frames[0].size, 10, output,
                   sizeof(output), output_length) == IngestResult::kAccepted);
  assert(rx.ingest(b, eb.frames[0].bytes.data(), eb.frames[0].size, 11, output,
                   sizeof(output), output_length) == IngestResult::kAccepted);
  assert(rx.active() == 2);

  // Duplicate continuation clears only that peer's state.
  assert(rx.ingest(a, ea.frames[1].bytes.data(), ea.frames[1].size, 12, output,
                   sizeof(output), output_length) == IngestResult::kAccepted);
  assert(rx.ingest(a, ea.frames[1].bytes.data(), ea.frames[1].size, 13, output,
                   sizeof(output), output_length) == IngestResult::kRejected);
  assert(rx.active() == 1);

  // A duplicate/new START cleanly restarts a peer.
  assert(rx.ingest(b, eb.frames[0].bytes.data(), eb.frames[0].size, 14, output,
                   sizeof(output), output_length) == IngestResult::kAccepted);
  assert(rx.ingest(b, eb.frames[1].bytes.data(), eb.frames[1].size, 15, output,
                   sizeof(output), output_length) == IngestResult::kComplete);
  assert(output_length == large_b.size());
  assert(std::memcmp(output, large_b.data(), large_b.size()) == 0);

  // Timeout releases bounded state; a late continuation remains invalid.
  assert(rx.ingest(a, ea.frames[0].bytes.data(), ea.frames[0].size, 100, output,
                   sizeof(output), output_length) == IngestResult::kAccepted);
  rx.expire(1100);
  assert(rx.active() == 0);
  assert(rx.ingest(a, ea.frames[1].bytes.data(), ea.frames[1].size, 1101, output,
                   sizeof(output), output_length) == IngestResult::kRejected);

  // Malformed continuation length is rejected and clears state.
  assert(rx.ingest(a, ea.frames[0].bytes.data(), ea.frames[0].size, 2000, output,
                   sizeof(output), output_length) == IngestResult::kAccepted);
  assert(rx.ingest(a, ea.frames[1].bytes.data(), ea.frames[1].size - 1, 2001,
                   output, sizeof(output), output_length) ==
         IngestResult::kRejected);
  assert(rx.active() == 0);

  // Repeated direct/large alternation verifies completion resets peer state.
  Reassembler<1> alternating(10000);
  const auto small = packet(100, 9);
  const auto large = packet(500, 10);
  uint32_t now = 3000;
  for (unsigned transaction = 0; transaction < 1000; ++transaction) {
    const auto &input = (transaction & 1U) ? large : small;
    EncodedFrames frames;
    assert(encode_robust(input.data(), input.size(), frames));
    for (uint8_t i = 0; i < frames.count; ++i) {
      const auto result = alternating.ingest(
          a, frames.frames[i].bytes.data(), frames.frames[i].size, now++, output,
          sizeof(output), output_length);
      assert(result == (i + 1 == frames.count ? IngestResult::kComplete
                                              : IngestResult::kAccepted));
    }
    assert(output_length == input.size());
    assert(std::memcmp(output, input.data(), input.size()) == 0);
    assert(alternating.active() == 0);
  }

  std::cout << "PASS espnow framing boundaries/error handling\n";
}
