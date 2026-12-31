#pragma once

#include <atomic>
#include <cstddef>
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
    _count.store(_callbacks.size(), std::memory_order_release);
    return id;
  }

  void disconnect(ConnectionId id) {
    if (id == 0) {
      return;
    }

    std::lock_guard lock(_mutex);
    _callbacks.erase(id);
    _count.store(_callbacks.size(), std::memory_order_release);
  }

  // Whether anyone listens: for a sender that would otherwise work out what to
  // tell for no one.
  bool empty() const { return _count.load(std::memory_order_acquire) == 0; }

  void notify(const Event &event) {
    // Nearly always there is one, or none.
    Callback first;
    std::vector<Callback> callbacks;
    {
      std::lock_guard lock(_mutex);
      if (_callbacks.empty())
        return;
      auto next = _callbacks.begin();
      first = next->second;
      callbacks.reserve(_callbacks.size() - 1);
      while (++next != _callbacks.end())
        callbacks.push_back(next->second);
    }

    first(event);
    for (const auto &callback : callbacks) {
      callback(event);
    }
  }

private:
  // Of the callbacks, for who only asks that. It comes first, beside what the
  // sender goes to for each change.
  std::atomic<size_t> _count{0};
  std::atomic<ConnectionId> _nextConnectionId{1};
  mutable std::mutex _mutex;
  std::unordered_map<ConnectionId, Callback> _callbacks;
};
