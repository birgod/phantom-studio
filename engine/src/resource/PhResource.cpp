#include "PhResource.hpp"
#include "PhReflection.hpp"
#include <atomic>

struct PhResource::Impl {
  std::string uuid;

  std::atomic<size_t> size{0};
  std::atomic<uint64_t> version{0};
  std::atomic<bool> dirty{false};
};

PhResource::PhResource() : PhObject(), _impl(std::make_unique<Impl>()) {}
PhResource::~PhResource() = default;
PhResource::PhResource(PhResource &&) noexcept = default;
PhResource &PhResource::operator=(PhResource &&) noexcept = default;

void PhResource::enabled() {}
void PhResource::disabled() {}

std::string PhResource::getUuid() const { return _impl->uuid; }
void PhResource::setUuid(std::string uuid) { _impl->uuid = std::move(uuid); }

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
      .property("uuid", &PhResource::getUuid, &PhResource::setUuid)
      .property("size", &PhResource::getSize, &PhResource::setSize)
      .readonly_property("version", &PhResource::getVersion)
      .readonly_property("dirty", &PhResource::isDirty)
      .method("enabled", &PhResource::enabled)
      .method("disabled", &PhResource::disabled)
      .method("markDirty", &PhResource::markDirty)
      .method("clearDirty", &PhResource::clearDirty);
}
