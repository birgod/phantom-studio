#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

template <typename Event> class PhSignal {
public:
  using EventType = Event;
  using Callback = std::function<void(const Event &)>;
  using ConnectionId = uint64_t;

  ConnectionId connect(Callback callback) {
    if (!callback) {
      return 0;
    }

    const auto id = _nextConnectionId.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard lock(_mutex);
    _callbacks.emplace(id, std::move(callback));
    return id;
  }

  void disconnect(ConnectionId id) {
    if (id == 0) {
      return;
    }

    std::lock_guard lock(_mutex);
    _callbacks.erase(id);
  }

  // Whether anyone listens: for a sender that would otherwise work out what to
  // tell for no one.
  bool empty() const {
    std::lock_guard lock(_mutex);
    return _callbacks.empty();
  }

  void notify(const Event &event) {
    std::vector<Callback> callbacks;
    {
      std::lock_guard lock(_mutex);
      callbacks.reserve(_callbacks.size());
      for (const auto &[_, callback] : _callbacks) {
        callbacks.push_back(callback);
      }
    }

    for (const auto &callback : callbacks) {
      callback(event);
    }
  }

private:
  std::atomic<ConnectionId> _nextConnectionId{1};
  mutable std::mutex _mutex;
  std::unordered_map<ConnectionId, Callback> _callbacks;
};
