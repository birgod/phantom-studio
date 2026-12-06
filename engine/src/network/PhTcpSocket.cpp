#include "network/PhTcpSocket.hpp"

#include "network/PhSocketPlatform.hpp"

#ifndef PH_PLATFORM_WINDOWS
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#endif

PhTcpSocket::PhTcpSocket() = default;

bool PhTcpSocket::createFor(PhIpAddress::Family family) {
  phnet::ensureInit();
  const int af = family == PhIpAddress::Family::IPv6 ? AF_INET6 : AF_INET;
  const phnet::native_t s = ::socket(af, SOCK_STREAM, IPPROTO_TCP);
  if (s == phnet::kInvalid) {
    setLastErrorFromSystem();
    return false;
  }
#ifdef PH_PLATFORM_MACOS
  const int on = 1;
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  adopt(phnet::fromNative(s));
  return true;
}

bool PhTcpSocket::connect(const PhEndpoint &endpoint) {
  if (!endpoint.isValid()) {
    return false;
  }
  if (!isOpen() && !createFor(endpoint.address().family())) {
    return false;
  }
  sockaddr_storage ss;
  socklen_t len = 0;
  if (!phnet::toSockaddr(endpoint, ss, len)) {
    return false;
  }
  if (::connect(phnet::toNative(_handle), reinterpret_cast<sockaddr *>(&ss),
                len) != 0) {
    setLastErrorFromSystem();
    return _lastError == Error::WouldBlock; // non-blocking connect in progress
  }
  _lastError = Error::None;
  return true;
}

bool PhTcpSocket::startConnect(const PhEndpoint &endpoint) {
  if (!endpoint.isValid() ||
      (!isOpen() && !createFor(endpoint.address().family())))
    return false;
  setBlocking(false);
  return connect(endpoint);
}

bool PhTcpSocket::finishConnect() {
  int error = 0;
  socklen_t length = sizeof(error);
  if (getsockopt(phnet::toNative(_handle), SOL_SOCKET, SO_ERROR,
                 reinterpret_cast<char *>(&error), &length) != 0) {
    setLastErrorFromSystem();
    return false;
  }
  if (error != 0) {
#ifdef PH_PLATFORM_WINDOWS
    WSASetLastError(error);
#else
    errno = error;
#endif
    setLastErrorFromSystem();
    return false;
  }
  _lastError = Error::None;
  return true;
}

long PhTcpSocket::send(const void *data, size_t size) {
  if (!isOpen()) {
    return -1;
  }
#ifdef PH_PLATFORM_WINDOWS
  const int n =
      ::send(phnet::toNative(_handle), reinterpret_cast<const char *>(data),
             static_cast<int>(size), 0);
#else
  const ssize_t n = ::send(phnet::toNative(_handle), data, size, MSG_NOSIGNAL);
#endif
  if (n < 0) {
    setLastErrorFromSystem();
    return -1;
  }
  _lastError = Error::None;
  return static_cast<long>(n);
}

long PhTcpSocket::receive(void *buffer, size_t size) {
  if (!isOpen()) {
    return -1;
  }
#ifdef PH_PLATFORM_WINDOWS
  const int n =
      ::recv(phnet::toNative(_handle), reinterpret_cast<char *>(buffer),
             static_cast<int>(size), 0);
#else
  const ssize_t n = ::recv(phnet::toNative(_handle), buffer, size, 0);
#endif
  if (n < 0) {
    setLastErrorFromSystem();
    return -1;
  }
  if (n == 0) {
    _lastError = Error::Closed;
    return 0;
  }
  _lastError = Error::None;
  return static_cast<long>(n);
}

bool PhTcpSocket::sendAll(const void *data, size_t size) {
  const auto *p = reinterpret_cast<const char *>(data);
  size_t sent = 0;
  while (sent < size) {
    const long n = send(p + sent, size - sent);
    if (n < 0) {
      if (_lastError == Error::WouldBlock) {
        continue;
      }
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
}

PhEndpoint PhTcpSocket::localEndpoint() const {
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

PhEndpoint PhTcpSocket::remoteEndpoint() const {
  if (!isOpen()) {
    return {};
  }
  sockaddr_storage ss;
  socklen_t len = sizeof(ss);
  if (getpeername(phnet::toNative(_handle), reinterpret_cast<sockaddr *>(&ss),
                  &len) != 0) {
    return {};
  }
  return phnet::fromSockaddr(reinterpret_cast<sockaddr *>(&ss));
}
