#include "PhObject.hpp"
#include "PhReflection.hpp"
#include <atomic>
#include <string>

struct PhObject::Impl {
  int64_t id = -1;
  std::string name;
  std::atomic<bool> enabled{true};
};

PhObject::PhObject(int64_t id) : _impl(std::make_unique<Impl>()) {
  _impl->id = id;
}

PhObject::~PhObject() = default;
PhObject::PhObject(PhObject &&) noexcept = default;
PhObject &PhObject::operator=(PhObject &&) noexcept = default;

int64_t PhObject::getId() const { return _impl->id; }

const std::string &PhObject::getName() const { return _impl->name; }

void PhObject::setName(const std::string &name) { _impl->name = name; }

bool PhObject::isEnabled() const {
  return _impl->enabled.load(std::memory_order_acquire);
}

void PhObject::setEnabled(bool enabled) {
  _impl->enabled.store(enabled, std::memory_order_release);
}

PH_REGISTRATION {
  PhType<PhObject>("PhObject")
      .constructor<int64_t>()
      .defaults({-1})
      .readonly_property("id", &PhObject::getId)
      .property("name", &PhObject::getName, &PhObject::setName)
      .property("enabled", &PhObject::isEnabled, &PhObject::setEnabled);
}
