#include "reflection/PhBaseClassInfo.hpp"

#include "reflection/PhTypeInfo.hpp"

struct PhBaseClassInfo::Impl {
  PhTypeInfo *type = nullptr;
  CastFunc *castFunc = nullptr;
};

PhBaseClassInfo::PhBaseClassInfo() : _impl(std::make_unique<Impl>()) {}

PhBaseClassInfo::~PhBaseClassInfo() = default;

PhBaseClassInfo::PhBaseClassInfo(PhBaseClassInfo &&) noexcept = default;

PhBaseClassInfo &
PhBaseClassInfo::operator=(PhBaseClassInfo &&) noexcept = default;

PhBaseClassInfo::PhBaseClassInfo(const PhBaseClassInfo &other)
    : _impl(other._impl ? std::make_unique<Impl>(*other._impl) : nullptr) {}

PhBaseClassInfo &PhBaseClassInfo::operator=(const PhBaseClassInfo &other) {
  if (this != &other) {
    if (other._impl) {
      _impl = std::make_unique<Impl>(*other._impl);
    } else {
      _impl.reset();
    }
  }
  return *this;
}

PhTypeInfo *PhBaseClassInfo::getType() const {
  return _impl ? _impl->type : nullptr;
}

void PhBaseClassInfo::setType(PhTypeInfo *type) {
  if (_impl) {
    _impl->type = type;
  }
}

void PhBaseClassInfo::setCastFunction(CastFunc *func) {
  if (_impl) {
    _impl->castFunc = func;
  }
}

PhBaseClassInfo::CastFunc *PhBaseClassInfo::getCastFunction() const {
  return _impl ? _impl->castFunc : nullptr;
}

bool PhBaseClassInfo::isValid() const noexcept {
  return _impl && _impl->type != nullptr && _impl->castFunc != nullptr;
}

void *PhBaseClassInfo::cast(void *derived) const {
  if (_impl && _impl->castFunc)
    return _impl->castFunc(derived);
  return nullptr;
}
