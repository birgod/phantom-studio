#include "network/PhTcpListener.hpp"

#include "network/PhSocketPlatform.hpp"
#include "network/PhTcpSocket.hpp"

PhTcpListener::PhTcpListener() = default;

bool PhTcpListener::listen(const PhEndpoint &endpoint, int backlog) {
  if (!endpoint.isValid()) {
    return false;
  }
  phnet::ensureInit();
  const int af = endpoint.address().family() == PhIpAddress::Family::IPv6
                     ? AF_INET6
                     : AF_INET;
  const phnet::native_t s = ::socket(af, SOCK_STREAM, IPPROTO_TCP);
  if (s == phnet::kInvalid) {
    setLastErrorFromSystem();
    return false;
  }
  adopt(phnet::fromNative(s));
  setReuseAddress(true);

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
  if (::listen(phnet::toNative(_handle), backlog) != 0) {
    setLastErrorFromSystem();
    return false;
  }
  _lastError = Error::None;
  return true;
}

std::unique_ptr<PhTcpSocket> PhTcpListener::accept() {
  if (!isOpen()) {
    return nullptr;
  }
  sockaddr_storage ss;
  socklen_t len = sizeof(ss);
  const phnet::native_t c = ::accept(phnet::toNative(_handle),
                                     reinterpret_cast<sockaddr *>(&ss), &len);
  if (c == phnet::kInvalid) {
    setLastErrorFromSystem();
    return nullptr;
  }
  auto sock = std::make_unique<PhTcpSocket>();
  sock->adopt(phnet::fromNative(c));
  return sock;
}

void PhTcpListener::wake() {
  const PhEndpoint local = localEndpoint();
  if (!local.isValid())
    return;
  // A wildcard address is reached at the loopback of its family.
  const PhIpAddress any = PhIpAddress::any(local.address().family());
  PhTcpSocket waker;
  waker.connect(PhEndpoint(local.address() == any
                               ? PhIpAddress::loopback(any.family())
                               : local.address(),
                           local.port()));
}

PhEndpoint PhTcpListener::localEndpoint() const {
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
