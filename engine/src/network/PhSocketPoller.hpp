#pragma once

#include "network/PhSocket.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

// Readiness multiplexer over a set of sockets (poll/WSAPoll). Designed to be
// pumped from an engine loop without imposing a callback framework.
class PH_API PhSocketPoller {
public:
  enum Event : uint32_t {
    Read = 1 << 0,
    Write = 1 << 1,
    Error = 1 << 2,
  };

  struct Entry {
    PhSocket::Handle handle;
    uint32_t events;
  };

  PhSocketPoller();
  ~PhSocketPoller();

  PhSocketPoller(const PhSocketPoller &) = delete;
  PhSocketPoller &operator=(const PhSocketPoller &) = delete;

  void add(PhSocket::Handle handle, uint32_t events);
  void add(const PhSocket &socket, uint32_t events) {
    add(socket.handle(), events);
  }
  void modify(PhSocket::Handle handle, uint32_t events);
  void remove(PhSocket::Handle handle);
  void remove(const PhSocket &socket) { remove(socket.handle()); }
  void clear();
  size_t count() const;

  // Wait up to timeoutMs (<0 = infinite). Fills 'ready' with signaled entries.
  // Returns the number ready, 0 on timeout, or -1 on error.
  int poll(int timeoutMs, std::vector<Entry> &ready);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
