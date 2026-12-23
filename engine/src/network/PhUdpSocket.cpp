#include "network/PhUdpSocket.hpp"

#include "network/PhSocketPlatform.hpp"

#include <cstring>

#ifndef PH_PLATFORM_WINDOWS
#include <ifaddrs.h>
#include <net/if.h>
#endif

namespace {

bool setMembership(PhSocket::Handle handle, int option,
                   const PhIpAddress &group, const PhIpAddress &local) {
  ip_mreq request{};
  std::memcpy(&request.imr_multiaddr, group.bytes().data(),
              sizeof(request.imr_multiaddr));
  if (local.family() == PhIpAddress::Family::IPv4)
    std::memcpy(&request.imr_interface, local.bytes().data(),
                sizeof(request.imr_interface));
  return setsockopt(phnet::toNative(handle), IPPROTO_IP, option,
                    reinterpret_cast<const char *>(&request),
                    sizeof(request)) == 0;
}

bool isMulticast(const PhIpAddress &group) {
  return group.family() == PhIpAddress::Family::IPv4 &&
         (group.bytes()[0] & 0xF0) == 0xE0;
}

} // namespace

PhUdpSocket::PhUdpSocket() = default;

bool PhUdpSocket::open(PhIpAddress::Family family) {
  phnet::ensureInit();
  const int af = family == PhIpAddress::Family::IPv6 ? AF_INET6 : AF_INET;
  const phnet::native_t s = ::socket(af, SOCK_DGRAM, IPPROTO_UDP);
  if (s == phnet::kInvalid) {
    setLastErrorFromSystem();
    return false;
  }
  adopt(phnet::fromNative(s));
  return true;
}

bool PhUdpSocket::bind(const PhEndpoint &endpoint) {
  if (!endpoint.isValid()) {
    return false;
  }
  if (!isOpen() && !open(endpoint.address().family())) {
    return false;
  }
  setReuseAddress(true);
#ifdef __APPLE__
  // What SO_REUSEADDR alone does for UDP on Linux and Windows: share the port
  // with the others that allow it. A BSD socket also needs this, and so do
  // they.
  const int on = 1;
  setsockopt(phnet::toNative(_handle), SOL_SOCKET, SO_REUSEPORT, &on,
             sizeof(on));
#endif

  sockaddr_storage ss;
  socklen_t len = 0;
  if (!phnet::toSockaddr(endpoint, ss, len)) {
    return false;
  }
  if (::bind(phnet::toNative(_handle), reinterpret_cast<sockaddr *>(&ss),
             len) != 0) {
    setLastErrorFromSystem();
    return false;
  }
  _lastError = Error::None;
  return true;
}

long PhUdpSocket::sendTo(const void *data, size_t size, const PhEndpoint &to) {
  if (!isOpen() && !open(to.address().family())) {
    return -1;
  }
  sockaddr_storage ss;
  socklen_t len = 0;
  if (!phnet::toSockaddr(to, ss, len)) {
    return -1;
  }
#ifdef PH_PLATFORM_WINDOWS
  const int n = ::sendto(
      phnet::toNative(_handle), reinterpret_cast<const char *>(data),
      static_cast<int>(size), 0, reinterpret_cast<sockaddr *>(&ss), len);
#else
  const ssize_t n = ::sendto(phnet::toNative(_handle), data, size, 0,
                             reinterpret_cast<sockaddr *>(&ss), len);
#endif
  if (n < 0) {
    setLastErrorFromSystem();
    return -1;
  }
  _lastError = Error::None;
  return static_cast<long>(n);
}

long PhUdpSocket::receiveFrom(void *buffer, size_t size, PhEndpoint &from) {
  if (!isOpen()) {
    return -1;
  }
  sockaddr_storage ss;
  socklen_t len = sizeof(ss);
#ifdef PH_PLATFORM_WINDOWS
  const int n = ::recvfrom(
      phnet::toNative(_handle), reinterpret_cast<char *>(buffer),
      static_cast<int>(size), 0, reinterpret_cast<sockaddr *>(&ss), &len);
#else
  const ssize_t n = ::recvfrom(phnet::toNative(_handle), buffer, size, 0,
                               reinterpret_cast<sockaddr *>(&ss), &len);
#endif
  if (n < 0) {
    setLastErrorFromSystem();
    return -1;
  }
  from = phnet::fromSockaddr(reinterpret_cast<sockaddr *>(&ss));
  _lastError = Error::None;
  return static_cast<long>(n);
}

bool PhUdpSocket::setBroadcast(bool enable) {
  if (!isOpen()) {
    return false;
  }
  const int v = enable ? 1 : 0;
  return setsockopt(phnet::toNative(_handle), SOL_SOCKET, SO_BROADCAST,
                    reinterpret_cast<const char *>(&v), sizeof(v)) == 0;
}

bool PhUdpSocket::setReceiveBuffer(int bytes) {
  return isOpen() &&
         setsockopt(phnet::toNative(_handle), SOL_SOCKET, SO_RCVBUF,
                    reinterpret_cast<const char *>(&bytes), sizeof(bytes)) == 0;
}

bool PhUdpSocket::setMulticastInterface(const PhIpAddress &local) {
  if (!isOpen() || local.family() != PhIpAddress::Family::IPv4) {
    return false;
  }
  in_addr address{};
  std::memcpy(&address, local.bytes().data(), sizeof(address));
  if (setsockopt(phnet::toNative(_handle), IPPROTO_IP, IP_MULTICAST_IF,
                 reinterpret_cast<const char *>(&address),
                 sizeof(address)) != 0) {
    setLastErrorFromSystem();
    return false;
  }
  return true;
}

bool PhUdpSocket::setMulticastHops(int hops) {
  // ⚠️One byte on the BSDs, which refuse an int; Linux and Windows take both.
#ifdef PH_PLATFORM_WINDOWS
  const DWORD value = static_cast<DWORD>(hops);
#else
  const unsigned char value = static_cast<unsigned char>(hops);
#endif
  return isOpen() && hops >= 1 && hops <= 255 &&
         setsockopt(phnet::toNative(_handle), IPPROTO_IP, IP_MULTICAST_TTL,
                    reinterpret_cast<const char *>(&value), sizeof(value)) == 0;
}

std::vector<PhIpAddress> PhUdpSocket::multicastInterfaces() {
  std::vector<PhIpAddress> found;
  const auto add = [&](const sockaddr *address) {
    const PhIpAddress ip = phnet::fromSockaddr(address).address();
    if (ip.family() == PhIpAddress::Family::IPv4 && !ip.isLoopback() &&
        ip != PhIpAddress::any())
      found.push_back(ip);
  };
#ifdef PH_PLATFORM_WINDOWS
  PhUdpSocket socket;
  if (!socket.open())
    return found;
  std::vector<INTERFACE_INFO> all(64);
  DWORD bytes = 0;
  if (WSAIoctl(phnet::toNative(socket._handle), SIO_GET_INTERFACE_LIST, nullptr,
               0, all.data(),
               static_cast<DWORD>(all.size() * sizeof(INTERFACE_INFO)), &bytes,
               nullptr, nullptr) != 0)
    return found;
  all.resize(bytes / sizeof(INTERFACE_INFO));
  constexpr u_long kWanted = IFF_UP | IFF_MULTICAST;
  for (const INTERFACE_INFO &each : all)
    if ((each.iiFlags & kWanted) == kWanted && !(each.iiFlags & IFF_LOOPBACK))
      add(&each.iiAddress.Address);
#else
  ifaddrs *all = nullptr;
  if (getifaddrs(&all) != 0)
    return found;
  constexpr unsigned kWanted = IFF_UP | IFF_MULTICAST;
  for (const ifaddrs *each = all; each; each = each->ifa_next)
    if (each->ifa_addr && (each->ifa_flags & kWanted) == kWanted &&
        !(each->ifa_flags & IFF_LOOPBACK))
      add(each->ifa_addr);
  freeifaddrs(all);
#endif
  return found;
}

bool PhUdpSocket::joinMulticast(const PhIpAddress &group,
                                const PhIpAddress &local) {
  if (!isMulticast(group) || (!isOpen() && !open())) {
    return false;
  }
  if (!setMembership(_handle, IP_ADD_MEMBERSHIP, group, local)) {
    setLastErrorFromSystem();
    return false;
  }
  return true;
}

bool PhUdpSocket::leaveMulticast(const PhIpAddress &group,
                                 const PhIpAddress &local) {
  return isOpen() && isMulticast(group) &&
         setMembership(_handle, IP_DROP_MEMBERSHIP, group, local);
}

PhIpAddress PhUdpSocket::localAddressTo(const PhIpAddress &to) {
  PhUdpSocket socket;
  sockaddr_storage ss;
  socklen_t len = 0;
  // Any port: connecting a UDP socket only looks up the route.
  if (!to.isValid() || !socket.open(to.family()) ||
      !phnet::toSockaddr(PhEndpoint(to, 9), ss, len) ||
      ::connect(phnet::toNative(socket._handle),
                reinterpret_cast<sockaddr *>(&ss), len) != 0) {
    return {};
  }
  return socket.localEndpoint().address();
}

PhEndpoint PhUdpSocket::localEndpoint() const {
  if (!isOpen()) {
    return {};
  }
  sockaddr_storage ss;
  socklen_t len = sizeof(ss);
  if (getsockname(phnet::toNative(_handle), reinterpret_cast<sockaddr *>(&ss),
                  &len) != 0) {
    return {};
  }
  return phnet::fromSockaddr(reinterpret_cast<sockaddr *>(&ss));
}
