#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhVariant.hpp"

struct PhPropertyInfo::Impl {
  std::string name;
  PhTypeInfo *type = nullptr;
  std::function<PhVariant(void *)> getter;
  std::function<void(void *, const PhVariant &)> setter;
  PhVariant metadata;
};

PhPropertyInfo::PhPropertyInfo() : _impl(std::make_unique<Impl>()) {}
PhPropertyInfo::~PhPropertyInfo() = default;

// --- Copy & Move Semantics ---
// Deep copy constructor
PhPropertyInfo::PhPropertyInfo(const PhPropertyInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

// Copy-and-swap assignment operator
PhPropertyInfo &PhPropertyInfo::operator=(const PhPropertyInfo &other) {
  if (this != &other) {
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

// Default move semantics are fine
PhPropertyInfo::PhPropertyInfo(PhPropertyInfo &&) noexcept = default;
PhPropertyInfo &PhPropertyInfo::operator=(PhPropertyInfo &&) noexcept = default;

// --- Public Interface ---
bool PhPropertyInfo::isValid() const noexcept {
  return _impl && !_impl->name.empty() && _impl->type != nullptr &&
         _impl->getter != nullptr;
}

PhVariant PhPropertyInfo::getValue(void *object) const {
  if (!object || !_impl->getter) {
    return PhVariant();
  }
  return _impl->getter(object);
}

bool PhPropertyInfo::setValue(void *object, const PhVariant &value) {
  if (!object || !_impl->setter) {
    return false;
  }
  _impl->setter(object, value);
  return true;
}

// --- Accessors ---
const std::string &PhPropertyInfo::getName() const { return _impl->name; }
void PhPropertyInfo::setName(const std::string &name) { _impl->name = name; }

PhTypeInfo *PhPropertyInfo::getType() const { return _impl->type; }
void PhPropertyInfo::setType(PhTypeInfo *type) { _impl->type = type; }

const std::function<PhVariant(void *)> &PhPropertyInfo::getGetter() const {
  return _impl->getter;
}
void PhPropertyInfo::setGetter(std::function<PhVariant(void *)> func) {
  _impl->getter = std::move(func);
}

const std::function<void(void *, const PhVariant &)> &
PhPropertyInfo::getSetter() const {
  return _impl->setter;
}
void PhPropertyInfo::setSetter(
    std::function<void(void *, const PhVariant &)> func) {
  _impl->setter = std::move(func);
}

bool PhPropertyInfo::isReadOnly() const { return !_impl->setter; }

const PhVariant &PhPropertyInfo::getMetadata() const { return _impl->metadata; }
void PhPropertyInfo::setMetadata(const PhVariant &metadata) {
  _impl->metadata = metadata;
}
