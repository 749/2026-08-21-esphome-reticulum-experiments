#ifndef ESPHOME_RETICULUM_ESPNOW_IDENTITY_MAC_H
#define ESPHOME_RETICULUM_ESPNOW_IDENTITY_MAC_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace EspNowIdentityMac {

constexpr std::size_t kPublicIdentitySize = 64;
constexpr std::size_t kMacSize = 6;
constexpr char kDomain[] = "esphome-reticulum/espnow-mac/v1";
constexpr std::size_t kDomainSize = sizeof(kDomain) - 1;

enum class EspNowFrameRole : uint8_t {
  Complete = 0,
  Start = 1,
  Continuation = 2,
  Reserved = 3,
};

using MacAddress = std::array<uint8_t, kMacSize>;
using PublicIdentity = std::array<uint8_t, kPublicIdentitySize>;
using Sha256Function = void (*)(const uint8_t *, std::size_t, uint8_t[32]);

inline bool derive_logical_mac(const uint8_t *public_identity,
                               std::size_t length, Sha256Function sha256,
                               MacAddress &logical) {
  if (!public_identity || length != kPublicIdentitySize || !sha256) return false;
  std::array<uint8_t, kDomainSize + kPublicIdentitySize> input{};
  std::memcpy(input.data(), kDomain, kDomainSize);
  std::memcpy(input.data() + kDomainSize, public_identity, length);
  uint8_t digest[32]{};
  sha256(input.data(), input.size(), digest);
  std::memcpy(logical.data(), digest, logical.size());
  logical[0] = static_cast<uint8_t>((logical[0] & 0xfcU) | 0x02U);
  logical[5] &= 0xfcU;
  return true;
}

inline MacAddress mac_for_role(const MacAddress &logical,
                               EspNowFrameRole role) {
  MacAddress alias = logical;
  alias[5] = static_cast<uint8_t>((alias[5] & 0xfcU) |
                                  static_cast<uint8_t>(role));
  return alias;
}

inline EspNowFrameRole role_from_mac(const uint8_t mac[kMacSize]) {
  return static_cast<EspNowFrameRole>(mac[5] & 0x03U);
}

inline MacAddress logical_mac_from_alias(const uint8_t mac[kMacSize]) {
  MacAddress logical{};
  std::memcpy(logical.data(), mac, logical.size());
  logical[5] &= 0xfcU;
  return logical;
}

inline bool same_logical_peer(const uint8_t a[kMacSize],
                              const uint8_t b[kMacSize]) {
  return logical_mac_from_alias(a) == logical_mac_from_alias(b);
}

inline bool is_locally_administered_unicast(const MacAddress &mac) {
  return (mac[0] & 0x03U) == 0x02U;
}

enum class RegisterResult { Added, AlreadyRegistered, Collision, Full };

template <std::size_t Capacity> class PeerRegistry {
 public:
  RegisterResult register_peer(const PublicIdentity &identity,
                               const MacAddress &logical) {
    for (const Entry &entry : entries_) {
      if (!entry.used || entry.logical != logical) continue;
      return entry.identity == identity ? RegisterResult::AlreadyRegistered
                                        : RegisterResult::Collision;
    }
    for (Entry &entry : entries_) {
      if (entry.used) continue;
      entry.used = true;
      entry.identity = identity;
      entry.logical = logical;
      return RegisterResult::Added;
    }
    return RegisterResult::Full;
  }

 private:
  struct Entry {
    bool used = false;
    PublicIdentity identity{};
    MacAddress logical{};
  };
  std::array<Entry, Capacity> entries_{};
};

}  // namespace EspNowIdentityMac

#endif  // ESPHOME_RETICULUM_ESPNOW_IDENTITY_MAC_H
