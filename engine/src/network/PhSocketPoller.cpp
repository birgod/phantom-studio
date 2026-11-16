#include "network/PhSocketPoller.hpp"

#include "network/PhSocketPlatform.hpp"

#include <unordered_map>
#include <vector>

struct PhSocketPoller::Impl {
  std::unordered_map<PhSocket::Handle, uint32_t> entries;
};

PhSocketPoller::PhSocketPoller() : _impl(std::make_unique<Impl>()) {}
PhSocketPoller::~PhSocketPoller() = default;

void PhSocketPoller::add(PhSocket::Handle handle, uint32_t events) {
  if (handle != PhSocket::InvalidHandle) {
    _impl->entries[handle] = events;
  }
}

void PhSocketPoller::modify(PhSocket::Handle handle, uint32_t events) {
  auto it = _impl->entries.find(handle);
  if (it != _impl->entries.end()) {
    it->second = events;
  }
}

void PhSocketPoller::remove(PhSocket::Handle handle) {
  _impl->entries.erase(handle);
}

void PhSocketPoller::clear() { _impl->entries.clear(); }

size_t PhSocketPoller::count() const { return _impl->entries.size(); }

int PhSocketPoller::poll(int timeoutMs, std::vector<Entry> &ready) {
  ready.clear();
  if (_impl->entries.empty()) {
    return 0;
  }

  std::vector<pollfd> fds;
  fds.reserve(_impl->entries.size());
  for (const auto &[handle, events] : _impl->entries) {
    pollfd p{};
    p.fd = phnet::toNative(handle);
    short e = 0;
    if (events & Read) {
      e |= POLLIN;
    }
    if (events & Write) {
      e |= POLLOUT;
    }
    p.events = e;
    fds.push_back(p);
  }

#ifdef PH_PLATFORM_WINDOWS
  const int r =
      ::WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), timeoutMs);
#else
  const int r = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeoutMs);
#endif
  if (r <= 0) {
    return r;
  }

  for (const auto &p : fds) {
    if (p.revents == 0) {
      continue;
    }
    uint32_t ev = 0;
    if (p.revents & POLLIN) {
      ev |= Read;
    }
    if (p.revents & POLLOUT) {
      ev |= Write;
    }
    if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) {
      ev |= Error;
    }
    ready.push_back({phnet::fromNative(p.fd), ev});
  }
  return static_cast<int>(ready.size());
}
