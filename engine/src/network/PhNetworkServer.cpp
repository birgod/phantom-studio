#include "PhNetworkServer.hpp"
#include "PhLogger.hpp"
#include "PhSocketPlatform.hpp"
#include "PhSocketPoller.hpp"
#include "PhThread.hpp"

#include <condition_variable>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

struct PhNetworkServer::Impl {
  struct Entry {
    uint32_t events;
    ReadyCallback callback;
  };

  std::mutex mutex;
  std::condition_variable cv;
  std::unordered_map<PhSocket::Handle, Entry> entries;
  PhThread thread;
  bool running = false;

  void run() {
    while (true) {
      std::vector<std::pair<PhSocket::Handle, Entry>> snapshot;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [this] { return !running || !entries.empty(); });
        if (!running) {
          return;
        }
        snapshot.assign(entries.begin(), entries.end());
      }

      PhSocketPoller poller;
      for (const auto &[handle, entry] : snapshot) {
        poller.add(handle, entry.events);
      }
      std::vector<PhSocketPoller::Entry> ready;
      if (poller.poll(200, ready) <= 0) {
        continue;
      }

      for (const auto &r : ready) {
        for (const auto &[handle, entry] : snapshot) {
          if (handle == r.handle) {
            if (entry.callback) {
              entry.callback(r.events);
            }
            break;
          }
        }
      }
    }
  }
};

PhNetworkServer::PhNetworkServer() : _impl(std::make_unique<Impl>()) {}
PhNetworkServer::~PhNetworkServer() { finalize(); }

bool PhNetworkServer::initialize() {
  phnet::ensureInit();
  _impl->running = true;
  _impl->thread.start([this] { _impl->run(); });
  PH_LOG_INFO("PhNetworkServer initialized");
  return true;
}

void PhNetworkServer::finalize() {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    if (!_impl->running) {
      return;
    }
    _impl->running = false;
    _impl->cv.notify_all();
  }
  if (_impl->thread.joinable()) {
    _impl->thread.join();
  }
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->entries.clear();
  PH_LOG_INFO("PhNetworkServer finalized");
}

void PhNetworkServer::watch(PhSocket::Handle handle, uint32_t events,
                            ReadyCallback callback) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->entries[handle] = {events, std::move(callback)};
  _impl->cv.notify_all();
}

void PhNetworkServer::unwatch(PhSocket::Handle handle) {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->entries.erase(handle);
}
