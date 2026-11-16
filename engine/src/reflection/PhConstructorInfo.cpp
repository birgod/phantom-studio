#include "reflection/PhConstructorInfo.hpp"

#include "reflection/PhVariant.hpp"

#include <utility>

struct PhConstructorInfo::Impl {
  std::function<PhVariant(PhVariant *, size_t)> construct;
};

PhConstructorInfo::PhConstructorInfo() : _impl(std::make_unique<Impl>()) {}
PhConstructorInfo::~PhConstructorInfo() = default;

PhConstructorInfo::PhConstructorInfo(const PhConstructorInfo &other)
    : PhCallableInfo(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhConstructorInfo &
PhConstructorInfo::operator=(const PhConstructorInfo &other) {
  if (this != &other) {
    PhCallableInfo::operator=(other);
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhConstructorInfo::PhConstructorInfo(PhConstructorInfo &&) noexcept = default;
PhConstructorInfo &
PhConstructorInfo::operator=(PhConstructorInfo &&) noexcept = default;

PhVariant PhConstructorInfo::construct(PhVariant *args, size_t argCount) const {
  if (_impl->construct) {
    return _impl->construct(args, argCount);
  }
  return PhVariant();
}

void PhConstructorInfo::setConstruct(
    std::function<PhVariant(PhVariant *, size_t)> func) {
  _impl->construct = std::move(func);
}
