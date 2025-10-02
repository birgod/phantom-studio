#include "PhResource.hpp"
#include "PhReflection.hpp"
#include <atomic>

struct PhResource::Impl {
  std::atomic<bool> started{false};
  std::atomic<bool> enabled{true};
  std::atomic<size_t> size{0};

  std::atomic<uint64_t> version{0};
  std::atomic<bool> dirty{false};

  UpdatePolicy updatePolicy = UpdatePolicy::OnDemand;

  std::atomic<double> lastUpdateTime{0.0};
  std::atomic<uint64_t> updateCount{0};
};

PhResource::PhResource() : PhObject(), _impl(std::make_unique<Impl>()) {}
PhResource::~PhResource() = default;
PhResource::PhResource(PhResource &&) noexcept = default;
PhResource &PhResource::operator=(PhResource &&) noexcept = default;

void PhResource::start() { setStarted(true); }
void PhResource::stop() { setStarted(false); }
void PhResource::enabled() {}
void PhResource::disabled() {}

void PhResource::update(double deltaTime) {
  if (!isStarted() || !isEnabled() || !needsUpdate()) {
    return;
  }

  if (isDirty()) {
    incrementVersion();
    clearDirty();
  }

  _impl->lastUpdateTime.store(deltaTime, std::memory_order_relaxed);
  _impl->updateCount.fetch_add(1, std::memory_order_relaxed);
}

bool PhResource::isStarted() const {
  return _impl->started.load(std::memory_order_acquire);
}

bool PhResource::isEnabled() const {
  return _impl->enabled.load(std::memory_order_acquire);
}

void PhResource::setStarted(bool started) {
  _impl->started.store(started, std::memory_order_release);
}

void PhResource::setEnabled(bool enable) {
  bool oldEnabled = _impl->enabled.exchange(enable, std::memory_order_acq_rel);

  if (oldEnabled != enable) {
    if (enable) {
      enabled();
    } else {
      disabled();
    }
    markDirty();
  }
}

size_t PhResource::getSize() const {
  return _impl->size.load(std::memory_order_acquire);
}

void PhResource::setSize(size_t size) {
  _impl->size.store(size, std::memory_order_release);
}

uint64_t PhResource::getVersion() const {
  return _impl->version.load(std::memory_order_acquire);
}

void PhResource::incrementVersion() {
  _impl->version.fetch_add(1, std::memory_order_release);
}

void PhResource::markDirty() {
  _impl->dirty.store(true, std::memory_order_release);
}

bool PhResource::isDirty() const {
  return _impl->dirty.load(std::memory_order_acquire);
}

void PhResource::clearDirty() {
  _impl->dirty.store(false, std::memory_order_release);
}

void PhResource::setUpdatePolicy(UpdatePolicy policy) {
  _impl->updatePolicy = policy;
}

PhResource::UpdatePolicy PhResource::getUpdatePolicy() const {
  return _impl->updatePolicy;
}

bool PhResource::needsUpdate() const {
  switch (_impl->updatePolicy) {
  case UpdatePolicy::Static:
    return false;
  case UpdatePolicy::OnDemand:
    return isDirty();
  case UpdatePolicy::PerFrame:
    return true;
  case UpdatePolicy::Streamed:
    return true;
  default:
    return false;
  }
}

PH_REGISTRATION {
  PhType<PhResource>("PhResource")
      .constructor<>()
      .base_class<PhObject>()
      .enum_<PhResource::UpdatePolicy>("UpdatePolicy")
      .value("Static", PhResource::UpdatePolicy::Static)
      .value("OnDemand", PhResource::UpdatePolicy::OnDemand)
      .value("PerFrame", PhResource::UpdatePolicy::PerFrame)
      .value("Streamed", PhResource::UpdatePolicy::Streamed)
      .end_enum();
  /*.property("started", &PhResource::isStarted)
  .property("enabled", &PhResource::isEnabled, &PhResource::setEnabled)
  .property("size", &PhResource::getSize, &PhResource::setSize)
  .property("version", &PhResource::getVersion)
  .property("dirty", &PhResource::isDirty)
  .property("updatePolicy", &PhResource::getUpdatePolicy,
            &PhResource::setUpdatePolicy)
  .method("start", &PhResource::start)
  .method("stop", &PhResource::stop)
  .method("update", &PhResource::update)
  .method("markDirty", &PhResource::markDirty)
  .method("clearDirty", &PhResource::clearDirty);*/
}
