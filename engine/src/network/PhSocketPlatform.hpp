#pragma once

// Internal-only header: pulls in platform socket APIs and shared helpers.
// Included exclusively by network/*.cpp so winsock/posix headers never leak
// into the public engine interface.

#include "reflection/PhApi.hpp"

#ifdef PH_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"

#include <cstdint>
#include <cstring>
#include <mutex>

namespace phnet {

#ifdef PH_PLATFORM_WINDOWS
using native_t = SOCKET;
inline const native_t kInvalid = INVALID_SOCKET;
#else
using native_t = int;
inline constexpr native_t kInvalid = -1;
#endif

inline void ensureInit() {
#ifdef PH_PLATFORM_WINDOWS
  static std::once_flag flag;
  std::call_once(flag, [] {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
  });
#endif
}

inline native_t toNative(intptr_t handle) {
  return static_cast<native_t>(handle);
}
inline intptr_t fromNative(native_t s) { return static_cast<intptr_t>(s); }

inline void closeNative(native_t s) {
  if (s == kInvalid) {
    return;
  }
#ifdef PH_PLATFORM_WINDOWS
  ::closesocket(s);
#else
  ::close(s);
#endif
}

inline bool wouldBlock() {
#ifdef PH_PLATFORM_WINDOWS
  const int e = WSAGetLastError();
  return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS;
#else
  return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS;
#endif
}

inline bool toSockaddr(const PhEndpoint &ep, sockaddr_storage &out,
                       socklen_t &len) {
  std::memset(&out, 0, sizeof(out));
  const PhIpAddress &a = ep.address();
  if (a.family() == PhIpAddress::Family::IPv4) {
    auto *sa = reinterpret_cast<sockaddr_in *>(&out);
    sa->sin_family = AF_INET;
    sa->sin_port = htons(ep.port());
    std::memcpy(&sa->sin_addr, a.bytes().data(), 4);
    len = sizeof(sockaddr_in);
    return true;
  }
  if (a.family() == PhIpAddress::Family::IPv6) {
    auto *sa = reinterpret_cast<sockaddr_in6 *>(&out);
    sa->sin6_family = AF_INET6;
    sa->sin6_port = htons(ep.port());
    sa->sin6_scope_id = a.scopeId();
    std::memcpy(&sa->sin6_addr, a.bytes().data(), 16);
    len = sizeof(sockaddr_in6);
    return true;
  }
  return false;
}

inline PhEndpoint fromSockaddr(const sockaddr *sa) {
  if (sa->sa_family == AF_INET) {
    const auto *s = reinterpret_cast<const sockaddr_in *>(sa);
    PhIpAddress a =
        PhIpAddress::fromBytes(PhIpAddress::Family::IPv4,
                               reinterpret_cast<const uint8_t *>(&s->sin_addr));
    return PhEndpoint(a, ntohs(s->sin_port));
  }
  if (sa->sa_family == AF_INET6) {
    const auto *s = reinterpret_cast<const sockaddr_in6 *>(sa);
    PhIpAddress a = PhIpAddress::fromBytes(
        PhIpAddress::Family::IPv6,
        reinterpret_cast<const uint8_t *>(&s->sin6_addr), s->sin6_scope_id);
    return PhEndpoint(a, ntohs(s->sin6_port));
  }
  return {};
}

} // namespace phnet
