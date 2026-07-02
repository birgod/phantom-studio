#include "PhConstructorInfo.hpp"
#include "PhVariant.hpp"
#include <utility>

struct PhConstructorInfo::Impl {
  std::vector<PhParameterInfo> parameters;
  std::vector<const std::type_info *> parameterTypes;
  std::vector<PhVariant> defaultArguments;
  std::function<PhVariant(PhVariant *, size_t)> construct;

  void rebuildParameterTypes() {
    parameterTypes.clear();
    parameterTypes.reserve(parameters.size());
    for (const auto &parameter : parameters)
      parameterTypes.push_back(parameter.getType());
  }

  void applyDefaultArguments() {
    for (auto &parameter : parameters)
      parameter.clearDefaultValue();

    if (defaultArguments.empty() || defaultArguments.size() > parameters.size())
      return;

    const size_t start = parameters.size() - defaultArguments.size();
    for (size_t i = 0; i < defaultArguments.size(); ++i)
      parameters[start + i].setDefaultValue(defaultArguments[i]);
  }
};

PhConstructorInfo::PhConstructorInfo() : _impl(std::make_unique<Impl>()) {}
PhConstructorInfo::~PhConstructorInfo() = default;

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

PhVariant PhConstructorInfo::construct(PhVariant *args, size_t argCount) const {
  if (_impl->construct) {
    return _impl->construct(args, argCount);
  }
  return PhVariant();
}

size_t PhConstructorInfo::getParameterCount() const {
  return _impl->parameters.size();
}

const std::vector<PhParameterInfo> &PhConstructorInfo::getParameters() const {
  return _impl->parameters;
}

void PhConstructorInfo::setParameters(std::vector<PhParameterInfo> parameters) {
  _impl->parameters = std::move(parameters);
  _impl->rebuildParameterTypes();
  _impl->applyDefaultArguments();
}

const std::vector<const std::type_info *> &
PhConstructorInfo::getParameterTypes() const {
  return _impl->parameterTypes;
}

void PhConstructorInfo::setParameterTypes(
    const std::vector<const std::type_info *> &types) {
  _impl->parameterTypes = types;
  _impl->parameters.resize(types.size());
  for (size_t i = 0; i < types.size(); ++i)
    _impl->parameters[i].setType(types[i]);
  _impl->applyDefaultArguments();
}

const std::vector<PhVariant> &PhConstructorInfo::getDefaultArguments() const {
  return _impl->defaultArguments;
}

void PhConstructorInfo::setDefaultArguments(
    const std::vector<PhVariant> &args) {
  _impl->defaultArguments = args;
  _impl->applyDefaultArguments();
}

void PhConstructorInfo::setConstruct(
    std::function<PhVariant(PhVariant *, size_t)> func) {
  _impl->construct = std::move(func);
}
