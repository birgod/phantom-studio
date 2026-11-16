#include "event/PhEventQueue.hpp"

#include <mutex>
#include <utility>
#include <vector>

struct PhEventQueue::Impl {
  std::mutex mutex;
  std::vector<PhEventEnvelope> pending;
  std::vector<PhEventEnvelope> processing;
};

PhEventQueue::PhEventQueue() : _impl(std::make_unique<Impl>()) {}
PhEventQueue::~PhEventQueue() = default;

void PhEventQueue::enqueue(PhEventEnvelope event) {
  std::lock_guard lock(_impl->mutex);
  _impl->pending.push_back(std::move(event));
}

std::vector<PhEventEnvelope> PhEventQueue::take() {
  std::lock_guard lock(_impl->mutex);
  return std::exchange(_impl->pending, {});
}

void PhEventQueue::drain(
    const std::function<void(const PhEventEnvelope &)> &callback) {
  {
    std::lock_guard lock(_impl->mutex);
    std::swap(_impl->pending, _impl->processing);
  }
  for (const auto &e : _impl->processing)
    callback(e);
  _impl->processing.clear();
}
