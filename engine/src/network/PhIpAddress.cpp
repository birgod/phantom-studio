#include "network/PhIpAddress.hpp"

#include "network/PhSocketPlatform.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

PhIpAddress::PhIpAddress() = default;

std::optional<PhIpAddress> PhIpAddress::fromString(const std::string &text) {
  phnet::ensureInit();
  in_addr v4{};
  if (inet_pton(AF_INET, text.c_str(), &v4) == 1) {
    return fromBytes(Family::IPv4, reinterpret_cast<const uint8_t *>(&v4));
  }
  in6_addr v6{};
  if (inet_pton(AF_INET6, text.c_str(), &v6) == 1) {
    return fromBytes(Family::IPv6, reinterpret_cast<const uint8_t *>(&v6));
  }
  return std::nullopt;
}

PhIpAddress PhIpAddress::fromBytes(Family family, const uint8_t *bytes,
                                   uint32_t scopeId) {
  PhIpAddress a;
  a._family = family;
  a._scopeId = scopeId;
  std::memcpy(a._bytes.data(), bytes, family == Family::IPv6 ? 16 : 4);
  return a;
}

std::string PhIpAddress::toString() const {
  if (!isValid()) {
    return {};
  }
  char buf[INET6_ADDRSTRLEN] = {};
  const int af = _family == Family::IPv6 ? AF_INET6 : AF_INET;
  inet_ntop(af, _bytes.data(), buf, sizeof(buf));
  return buf;
}

std::vector<PhIpAddress> PhIpAddress::resolve(const std::string &host,
                                              Family family) {
  phnet::ensureInit();
  addrinfo hints{};
  hints.ai_family = family == Family::IPv4   ? AF_INET
                    : family == Family::IPv6 ? AF_INET6
                                             : AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  addrinfo *res = nullptr;
  std::vector<PhIpAddress> out;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0) {
    return out;
  }
  for (addrinfo *p = res; p; p = p->ai_next) {
    if (p->ai_family == AF_INET) {
      auto *sa = reinterpret_cast<sockaddr_in *>(p->ai_addr);
      out.push_back(
          fromBytes(Family::IPv4, reinterpret_cast<uint8_t *>(&sa->sin_addr)));
    } else if (p->ai_family == AF_INET6) {
      auto *sa = reinterpret_cast<sockaddr_in6 *>(p->ai_addr);
      out.push_back(fromBytes(Family::IPv6,
                              reinterpret_cast<uint8_t *>(&sa->sin6_addr),
                              sa->sin6_scope_id));
    }
  }
  freeaddrinfo(res);
  return out;
}

PhIpAddress PhIpAddress::loopback(Family family) {
  if (family == Family::IPv6) {
    uint8_t v6[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    return fromBytes(Family::IPv6, v6);
  }
  uint8_t v4[4] = {127, 0, 0, 1};
  return fromBytes(Family::IPv4, v4);
}

PhIpAddress PhIpAddress::any(Family family) {
  uint8_t zero[16] = {};
  return fromBytes(family == Family::IPv6 ? Family::IPv6 : Family::IPv4, zero);
}

bool PhIpAddress::isLoopback() const {
  if (_family == Family::IPv4)
    return _bytes[0] == 127;
  if (_family != Family::IPv6)
    return false;
  // ::1
  if (std::all_of(_bytes.begin(), _bytes.begin() + 15,
                  [](uint8_t b) { return b == 0; }) &&
      _bytes[15] == 1)
    return true;
  // ::ffff:127.x.x.x
  return std::all_of(_bytes.begin(), _bytes.begin() + 10,
                     [](uint8_t b) { return b == 0; }) &&
         _bytes[10] == 0xFF && _bytes[11] == 0xFF && _bytes[12] == 127;
}

bool PhIpAddress::isLoopbackHost(std::string_view host) {
  std::string name(host);
  for (auto &c : name)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (name.size() > 2 && name.front() == '[' && name.back() == ']')
    name = name.substr(1, name.size() - 2);
  if (name == "localhost" || name.ends_with(".localhost"))
    return true;
  const auto address = fromString(name);
  return address && address->isLoopback();
}

bool PhIpAddress::operator==(const PhIpAddress &other) const {
  return _family == other._family && _scopeId == other._scopeId &&
         _bytes == other._bytes;
}
