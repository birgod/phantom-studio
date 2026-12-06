#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>

// Base class for the socket family. Owns a native socket handle (stored as an
// opaque intptr_t so platform headers stay out of the public interface) and the
// common option/lifecycle surface shared by TCP/UDP sockets.
class PH_API PhSocket {
public:
  using Handle = intptr_t;
  static constexpr Handle InvalidHandle = -1;

  enum class Error {
    None,
    WouldBlock,
    Closed,
    Refused,
    TimedOut,
    InUse,
    Unreachable,
    Unknown,
  };

  PhSocket();
  virtual ~PhSocket();

  PhSocket(const PhSocket &) = delete;
  PhSocket &operator=(const PhSocket &) = delete;
  PhSocket(PhSocket &&other) noexcept;
  PhSocket &operator=(PhSocket &&other) noexcept;

  bool isOpen() const { return _handle != InvalidHandle; }
  Handle handle() const { return _handle; }
  void close();

  bool setBlocking(bool blocking);
  bool setReuseAddress(bool enable);
  bool setNoDelay(bool enable); // TCP_NODELAY

  // Whether it can be read (data, or the peer closed) / written within
  // `timeout`, without reading or writing. A negative timeout waits for good.
  bool waitReadable(std::chrono::milliseconds timeout);
  bool waitWritable(std::chrono::milliseconds timeout);

  // Disable further send/receive. Unblocks another thread blocked in recv()/
  // accept() on this socket (used to interrupt blocking I/O on shutdown).
  void shutdown();

  Error lastError() const { return _lastError; }

protected:
  void adopt(Handle handle); // take ownership, closing any current handle
  void setLastErrorFromSystem();

  Handle _handle = InvalidHandle;
  Error _lastError = Error::None;

  friend class PhTcpListener; // needs adopt() for accepted sockets
};
