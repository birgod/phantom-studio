#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// An IP address (IPv4 or IPv6) stored as network-order bytes. The socket layer
// converts to/from sockaddr; public headers never expose platform socket types.
class PH_API PhIpAddress {
public:
  enum class Family { Unknown, IPv4, IPv6 };

  PhIpAddress();

  static std::optional<PhIpAddress> fromString(const std::string &text);
  static std::vector<PhIpAddress> resolve(const std::string &host,
                                          Family family = Family::Unknown);
  static PhIpAddress loopback(Family family = Family::IPv4);
  static PhIpAddress any(Family family = Family::IPv4);

  // Build from raw network-order bytes (4 for IPv4, 16 for IPv6).
  static PhIpAddress fromBytes(Family family, const uint8_t *bytes,
                               uint32_t scopeId = 0);

  Family family() const { return _family; }
  bool isValid() const { return _family != Family::Unknown; }
  // 127.0.0.0/8, ::1, or an IPv4 loopback mapped into IPv6.
  bool isLoopback() const;
  // Whether `host` names this machine only: "localhost" or a loopback
  // address. A name that resolves to one is not looked up.
  static bool isLoopbackHost(std::string_view host);
  std::string toString() const;

  const std::array<uint8_t, 16> &bytes() const { return _bytes; }
  uint32_t scopeId() const { return _scopeId; }

  bool operator==(const PhIpAddress &other) const;
  bool operator!=(const PhIpAddress &other) const { return !(*this == other); }

private:
  Family _family = Family::Unknown;
  uint32_t _scopeId = 0; // IPv6 scope id (link-local)
  std::array<uint8_t, 16> _bytes{};
};
