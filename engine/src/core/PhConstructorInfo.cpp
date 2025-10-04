#include "PhConstructorInfo.hpp"
#include "PhVariant.hpp"

struct PhConstructorInfo::Impl {
  std::vector<const std::type_info *> parameterTypes;
  std::vector<PhVariant> defaultArguments;
  std::function<PhVariant(PhVariant *, size_t)> construct;
};

// --- Construction & Lifetime ---
PhConstructorInfo::PhConstructorInfo() : _impl(std::make_unique<Impl>()) {}
PhConstructorInfo::~PhConstructorInfo() = default;

// --- Copy & Move Semantics ---
PhConstructorInfo::PhConstructorInfo(const PhConstructorInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhConstructorInfo &
PhConstructorInfo::operator=(const PhConstructorInfo &other) {
  if (this != &other) {
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhConstructorInfo::PhConstructorInfo(PhConstructorInfo &&) noexcept = default;
PhConstructorInfo &
PhConstructorInfo::operator=(PhConstructorInfo &&) noexcept = default;

// --- Public Interface ---
PhVariant PhConstructorInfo::construct(PhVariant *args, size_t argCount) const {
  if (_impl->construct) {
    return _impl->construct(args, argCount);
  }
  return PhVariant();
}

// --- Accessors ---
size_t PhConstructorInfo::getParameterCount() const {
  return _impl->parameterTypes.size();
}

const std::vector<const std::type_info *> &
PhConstructorInfo::getParameterTypes() const {
  return _impl->parameterTypes;
}

void PhConstructorInfo::setParameterTypes(
    const std::vector<const std::type_info *> &types) {
  _impl->parameterTypes = types;
}

const std::vector<PhVariant> &PhConstructorInfo::getDefaultArguments() const {
  return _impl->defaultArguments;
}

void PhConstructorInfo::setDefaultArguments(
    const std::vector<PhVariant> &args) {
  _impl->defaultArguments = args;
}

void PhConstructorInfo::setConstruct(
    std::function<PhVariant(PhVariant *, size_t)> func) {
  _impl->construct = std::move(func);
}
