#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

#include "../../firmware/esp32-modem/src/mac_role_reassembly.h"

using EspNowIdentityMac::EspNowFrameRole;
using EspNowIdentityMac::MacAddress;
using EspNowIdentityMac::mac_for_role;
using MacRoleReassembly::Result;

static std::array<uint8_t, 500> bytes(uint8_t salt) {
  std::array<uint8_t, 500> value{};
  for (size_t i = 0; i < value.size(); ++i) value[i] = uint8_t(i * 19 + salt);
  return value;
}

int main() {
  const MacAddress a = {0x02, 1, 2, 3, 4, 0}, b = {0x02, 5, 6, 7, 8, 0}, c = {0x02, 9, 10, 11, 12, 0};
  const auto a_start = mac_for_role(a, EspNowFrameRole::Start), a_cont = mac_for_role(a, EspNowFrameRole::Continuation);
  const auto b_start = mac_for_role(b, EspNowFrameRole::Start), b_cont = mac_for_role(b, EspNowFrameRole::Continuation);
  const auto c_complete = mac_for_role(c, EspNowFrameRole::Complete);
  auto aa = bytes(1), bb = bytes(2), cc = bytes(3); uint8_t out[500]{}; size_t out_len = 0;
  MacRoleReassembly::Reassembler<2> rx(100);
  assert(rx.ingest(a_start.data(), aa.data(), 250, 1, out, out_len) == Result::Accepted);
  assert(rx.ingest(b_start.data(), bb.data(), 250, 2, out, out_len) == Result::Accepted);
  assert(rx.active() == 2);
  assert(rx.ingest(a_cont.data(), aa.data() + 250, 250, 3, out, out_len) == Result::Complete);
  assert(out_len == 500 && !std::memcmp(out, aa.data(), 500));
  assert(rx.ingest(b_cont.data(), bb.data() + 250, 249, 4, out, out_len) == Result::Complete);
  assert(out_len == 499 && !std::memcmp(out, bb.data(), 499));
  assert(rx.ingest(a_start.data(), aa.data(), 250, 5, out, out_len) == Result::Accepted);
  assert(rx.ingest(c_complete.data(), cc.data(), 50, 6, out, out_len) == Result::Complete);
  assert(out_len == 50 && !std::memcmp(out, cc.data(), 50));
  assert(rx.ingest(a_cont.data(), aa.data() + 250, 1, 7, out, out_len) == Result::Complete);
  assert(out_len == 251 && !std::memcmp(out, aa.data(), 251));
  assert(rx.ingest(a_cont.data(), aa.data() + 250, 1, 8, out, out_len) == Result::Rejected);
  assert(rx.ingest(a_start.data(), aa.data(), 250, 9, out, out_len) == Result::Accepted);
  assert(rx.ingest(a_start.data(), aa.data(), 250, 10, out, out_len) == Result::Accepted);
  assert(rx.counters().aborted == 1);
  rx.expire(111);
  assert(rx.active() == 0);
  assert(rx.ingest(a_cont.data(), aa.data() + 250, 1, 112, out, out_len) == Result::Rejected);
  const auto reserved = mac_for_role(a, EspNowFrameRole::Reserved);
  assert(rx.ingest(reserved.data(), aa.data(), 1, 113, out, out_len) == Result::Reserved);
  assert(rx.counters().orphan_continuation == 2 && rx.counters().timeout == 1 && rx.counters().reserved == 1);
  std::cout << "PASS MAC_ROLE broadcast multi-source reassembly\n";
}
