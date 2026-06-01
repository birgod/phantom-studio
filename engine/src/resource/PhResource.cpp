#include "PhResource.hpp"
#include "PhReflection.hpp"
#include <atomic>

struct PhResource::Impl {
  std::atomic<size_t> size{0};
  std::atomic<uint64_t> version{0};
  std::atomic<bool> dirty{false};
  std::atomic<ResourceState> state{ResourceState::Pending};
};

PhResource::PhResource() : PhObject(), _impl(std::make_unique<Impl>()) {}
PhResource::~PhResource() = default;
PhResource::PhResource(PhResource &&) noexcept = default;
PhResource &PhResource::operator=(PhResource &&) noexcept = default;

void PhResource::enabled() {}
void PhResource::disabled() {}
bool PhResource::shouldAutoEnable() const { return true; }
bool PhResource::needsMainThreadFinalize() const { return false; }
void PhResource::finalizeOnMainThread() {}

ResourceState PhResource::getState() const {
  return _impl->state.load(std::memory_order_acquire);
}

void PhResource::setState(ResourceState state) {
  _impl->state.store(state, std::memory_order_release);
}

bool PhResource::isReady() const {
  return getState() == ResourceState::Ready;
}

bool PhResource::hasFailed() const {
  return getState() == ResourceState::Failed;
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

PH_REGISTRATION {
  PhType<PhResource>("PhResource")
      .constructor<>()
      .base_class<PhObject>()
      .property("size", &PhResource::getSize, &PhResource::setSize)
      .property_meta("editorVisible", false)
      .readonly_property("version", &PhResource::getVersion)
      .property_meta("editorVisible", false)
      .readonly_property("dirty", &PhResource::isDirty)
      .property_meta("editorVisible", false)
      .readonly_property("ready", &PhResource::isReady)
      .property_meta("editorVisible", false)
      .readonly_property("failed", &PhResource::hasFailed)
      .property_meta("editorVisible", false)
      .method("enabled", &PhResource::enabled)
      .method("disabled", &PhResource::disabled)
      .method("finalizeOnMainThread", &PhResource::finalizeOnMainThread)
      .method("markDirty", &PhResource::markDirty)
      .method("clearDirty", &PhResource::clearDirty);
}
