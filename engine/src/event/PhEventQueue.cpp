#include "PhEventQueue.hpp"
#include <mutex>
#include <vector>

struct PhEventQueue::Impl {
  std::mutex mutex;
  std::vector<PhEvent> pending;
  std::vector<PhEvent> processing;
};

PhEventQueue::PhEventQueue() : _impl(std::make_unique<Impl>()) {}
PhEventQueue::~PhEventQueue() = default;

void PhEventQueue::enqueue(const PhEvent &event) {
  std::lock_guard lock(_impl->mutex);
  _impl->pending.push_back(event);
}

void PhEventQueue::drain(const std::function<void(const PhEvent &)> &callback) {
  {
    std::lock_guard lock(_impl->mutex);
    std::swap(_impl->pending, _impl->processing);
  }
  for (const auto &e : _impl->processing)
    callback(e);
  _impl->processing.clear();
}
