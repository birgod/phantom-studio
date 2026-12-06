#include "network/PhSocket.hpp"

#include "network/PhSocketPlatform.hpp"

PhSocket::PhSocket() { phnet::ensureInit(); }

PhSocket::~PhSocket() { close(); }

PhSocket::PhSocket(PhSocket &&other) noexcept
    : _handle(other._handle), _lastError(other._lastError) {
  other._handle = InvalidHandle;
}

PhSocket &PhSocket::operator=(PhSocket &&other) noexcept {
  if (this != &other) {
    close();
    _handle = other._handle;
    _lastError = other._lastError;
    other._handle = InvalidHandle;
  }
  return *this;
}

void PhSocket::close() {
  if (_handle != InvalidHandle) {
    phnet::closeNative(phnet::toNative(_handle));
    _handle = InvalidHandle;
  }
}

void PhSocket::adopt(Handle handle) {
  close();
  _handle = handle;
}

void PhSocket::setLastErrorFromSystem() {
  if (phnet::wouldBlock()) {
    _lastError = Error::WouldBlock;
    return;
  }
#ifdef PH_PLATFORM_WINDOWS
  switch (WSAGetLastError()) {
  case WSAECONNREFUSED:
    _lastError = Error::Refused;
    break;
  case WSAETIMEDOUT:
    _lastError = Error::TimedOut;
    break;
  case WSAEADDRINUSE:
    _lastError = Error::InUse;
    break;
  case WSAEHOSTUNREACH:
  case WSAENETUNREACH:
    _lastError = Error::Unreachable;
    break;
  default:
    _lastError = Error::Unknown;
    break;
  }
#else
  switch (errno) {
  case ECONNREFUSED:
    _lastError = Error::Refused;
    break;
  case ETIMEDOUT:
    _lastError = Error::TimedOut;
    break;
  case EADDRINUSE:
    _lastError = Error::InUse;
    break;
  case EHOSTUNREACH:
  case ENETUNREACH:
    _lastError = Error::Unreachable;
    break;
  default:
    _lastError = Error::Unknown;
    break;
  }
#endif
}

bool PhSocket::setBlocking(bool blocking) {
  if (_handle == InvalidHandle) {
    return false;
  }
  const phnet::native_t s = phnet::toNative(_handle);
#ifdef PH_PLATFORM_WINDOWS
  u_long mode = blocking ? 0 : 1;
  return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
  int flags = fcntl(s, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  flags = blocking ? (flags & ~O_NONBLOCK) : (flags | O_NONBLOCK);
  return fcntl(s, F_SETFL, flags) == 0;
#endif
}

bool PhSocket::setReuseAddress(bool enable) {
  if (_handle == InvalidHandle) {
    return false;
  }
  const int v = enable ? 1 : 0;
  return setsockopt(phnet::toNative(_handle), SOL_SOCKET, SO_REUSEADDR,
                    reinterpret_cast<const char *>(&v), sizeof(v)) == 0;
}

void PhSocket::shutdown() {
  if (_handle == InvalidHandle) {
    return;
  }
#ifdef PH_PLATFORM_WINDOWS
  ::shutdown(phnet::toNative(_handle), SD_BOTH);
  // Winsock's shutdown does not wake a recv() blocked on another thread (it
  // waits for the peer to close); cancelling the socket's pending I/O does.
  ::CancelIoEx(reinterpret_cast<HANDLE>(phnet::toNative(_handle)), nullptr);
#else
  ::shutdown(phnet::toNative(_handle), SHUT_RDWR);
#endif
}

namespace {

bool waitFor(intptr_t handle, short events, std::chrono::milliseconds timeout) {
  if (handle == PhSocket::InvalidHandle)
    return false;
  pollfd fd{};
  fd.fd = phnet::toNative(handle);
  fd.events = events;
  const int ms = timeout.count() < 0 ? -1 : static_cast<int>(timeout.count());
#ifdef PH_PLATFORM_WINDOWS
  return ::WSAPoll(&fd, 1, ms) > 0;
#else
  int n;
  do {
    n = ::poll(&fd, 1, ms);
  } while (n < 0 && errno == EINTR);
  return n > 0;
#endif
}

} // namespace

bool PhSocket::waitReadable(std::chrono::milliseconds timeout) {
  return waitFor(_handle, POLLIN, timeout);
}

bool PhSocket::waitWritable(std::chrono::milliseconds timeout) {
  return waitFor(_handle, POLLOUT, timeout);
}

bool PhSocket::setNoDelay(bool enable) {
  if (_handle == InvalidHandle) {
    return false;
  }
  const int v = enable ? 1 : 0;
  return setsockopt(phnet::toNative(_handle), IPPROTO_TCP, TCP_NODELAY,
                    reinterpret_cast<const char *>(&v), sizeof(v)) == 0;
}
