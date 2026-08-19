#include <openssl/sha.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>

#include "../../src/espnow_identity_mac.h"

using namespace EspNowIdentityMac;

static void sha256(const uint8_t *input, std::size_t length,
                   uint8_t digest[32]) {
  SHA256(input, length, digest);
}

static uint8_t nibble(char value) {
  if (value >= '0' && value <= '9') return static_cast<uint8_t>(value - '0');
  if (value >= 'a' && value <= 'f') return static_cast<uint8_t>(value - 'a' + 10);
  return static_cast<uint8_t>(value - 'A' + 10);
}

template <std::size_t N> static std::array<uint8_t, N> hex(const char *value) {
  assert(std::strlen(value) == N * 2);
  std::array<uint8_t, N> result{};
  for (std::size_t i = 0; i < N; ++i)
    result[i] = static_cast<uint8_t>((nibble(value[i * 2]) << 4) |
                                     nibble(value[i * 2 + 1]));
  return result;
}

struct Vector {
  PublicIdentity identity;
  MacAddress logical;
};

int main() {
  const std::array<Vector, 3> vectors{{
      {hex<64>("fd48f23ef47e1f185f29f0d186c2d89702dc4dc60f967551393de7cf85560739066e89d8bdd6c0db8d82e0b204e6d9db2671f080d710fa96c30cb4cb0936b33d"),
       hex<6>("966bec65f32c")},
      {hex<64>("07a37cbc142093c8b755dc1b10e86cb426374ad16aa853ed0bdfc0b2b86d1c7ce7f162a10bec559afea195e4dce84b69568d5d2cb0963eb446c0685e2b17f2f0"),
       hex<6>("a25fb39cbea4")},
      {hex<64>("64b101b1d0be5a8704bd078f9895001fc03e8e9f9522f188dd128d9846d48466882d0ea3b2864e7a587f3e698cea4459998312e655e05fa5e8b5119d8baac8cd"),
       hex<6>("5a22eb6dff08")},
  }};

  for (const Vector &vector : vectors) {
    MacAddress first{};
    MacAddress second{};
    assert(derive_logical_mac(vector.identity.data(), vector.identity.size(),
                              sha256, first));
    assert(derive_logical_mac(vector.identity.data(), vector.identity.size(),
                              sha256, second));
    assert(first == vector.logical);
    assert(first == second);
    assert((first[0] & 0x01U) == 0);
    assert((first[0] & 0x02U) == 0x02U);
    assert(is_locally_administered_unicast(first));

    const auto complete = mac_for_role(first, EspNowFrameRole::Complete);
    const auto start = mac_for_role(first, EspNowFrameRole::Start);
    const auto continuation =
        mac_for_role(first, EspNowFrameRole::Continuation);
    assert(role_from_mac(complete.data()) == EspNowFrameRole::Complete);
    assert(role_from_mac(start.data()) == EspNowFrameRole::Start);
    assert(role_from_mac(continuation.data()) ==
           EspNowFrameRole::Continuation);
    assert(logical_mac_from_alias(complete.data()) == first);
    assert(logical_mac_from_alias(start.data()) == first);
    assert(logical_mac_from_alias(continuation.data()) == first);
    assert(same_logical_peer(complete.data(), start.data()));
    assert(same_logical_peer(start.data(), continuation.data()));
    assert(role_from_mac(
               mac_for_role(first, EspNowFrameRole::Reserved).data()) ==
           EspNowFrameRole::Reserved);
  }

  assert(vectors[0].logical != vectors[1].logical);
  assert(!same_logical_peer(vectors[0].logical.data(),
                            vectors[1].logical.data()));
  MacAddress invalid{};
  assert(!derive_logical_mac(vectors[0].identity.data(), 63, sha256, invalid));

  PeerRegistry<2> registry;
  assert(registry.register_peer(vectors[0].identity, vectors[0].logical) ==
         RegisterResult::Added);
  assert(registry.register_peer(vectors[0].identity, vectors[0].logical) ==
         RegisterResult::AlreadyRegistered);
  assert(registry.register_peer(vectors[1].identity, vectors[0].logical) ==
         RegisterResult::Collision);
  assert(registry.register_peer(vectors[1].identity, vectors[1].logical) ==
         RegisterResult::Added);
  assert(registry.register_peer(vectors[2].identity, vectors[2].logical) ==
         RegisterResult::Full);

  std::cout << "PASS identity-derived ESP-NOW MAC V1 vectors/roles/collisions\n";
}
