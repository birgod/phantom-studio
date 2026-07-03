#include "PhMethodInfo.hpp"
#include "PhReflection.hpp"
#include "PhVariant.hpp"
#include <exception>
#include <format>
#include <unordered_map>
#include <utility>

namespace {
std::string typeName(const std::type_info *type) {
  return type ? type->name() : "<unknown>";
}
} // namespace

struct PhMethodInfo::Impl {
  std::string name;
  const std::type_info *returnType = nullptr;
  bool isConst = false;
  bool isStatic = false;
  std::vector<PhParameterInfo> parameters;
  std::vector<const std::type_info *> parameterTypes;
  std::vector<PhVariant> defaultArguments;
  std::function<PhVariant(void *, PhVariant *, size_t)> invoke;
  std::unordered_map<std::string, PhVariant> metadata;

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

PhMethodInfo::PhMethodInfo() : _impl(std::make_unique<Impl>()) {}
PhMethodInfo::~PhMethodInfo() = default;

PhMethodInfo::PhMethodInfo(const PhMethodInfo &other)
    : _impl(std::make_unique<Impl>(*other._impl)) {}

PhMethodInfo &PhMethodInfo::operator=(const PhMethodInfo &other) {
  if (this != &other) {
    _impl = std::make_unique<Impl>(*other._impl);
  }
  return *this;
}

PhMethodInfo::PhMethodInfo(PhMethodInfo &&) noexcept = default;
PhMethodInfo &PhMethodInfo::operator=(PhMethodInfo &&) noexcept = default;

PhInvokeResult PhInvokeResult::ok(PhVariant value) {
  PhInvokeResult result;
  result.success = true;
  result.value = std::move(value);
  return result;
}

PhInvokeResult PhInvokeResult::fail(std::string diagnostic) {
  PhInvokeResult result;
  result.success = false;
  result.diagnostic = std::move(diagnostic);
  return result;
}

PhVariant PhMethodInfo::call(void *object,
                             std::span<const PhVariant> args) const {
  return tryCall(object, args).value;
}

PhInvokeResult PhMethodInfo::tryCall(void *object,
                                     std::span<const PhVariant> args) const {
  if (!_impl->invoke) {
    return PhInvokeResult::fail(
        std::format("Method '{}' has no invoker", _impl->name));
  }

  if (!isStatic() && object == nullptr) {
    return PhInvokeResult::fail(
        std::format("Method '{}' requires an object instance", _impl->name));
  }

  const size_t parameterCount = _impl->parameterTypes.size();
  const auto &defaultArguments = _impl->defaultArguments;
  const size_t requiredParams = parameterCount - defaultArguments.size();

  if (args.size() < requiredParams || args.size() > parameterCount) {
    return PhInvokeResult::fail(
        std::format("Method '{}' expects {} to {} arguments, got {}",
                    _impl->name, requiredParams, parameterCount, args.size()));
  }

  for (size_t i = 0; i < args.size(); ++i) {
    if (_impl->parameterTypes[i] &&
        args[i].getTypeInfo() != *_impl->parameterTypes[i]) {
      return PhInvokeResult::fail(std::format(
          "Method '{}' argument {} type mismatch: expected {}, got {}",
          _impl->name, i, typeName(_impl->parameterTypes[i]),
          args[i].getTypeInfo().name()));
    }
  }

  try {
    if (args.size() < parameterCount) {
      std::vector<PhVariant> finalArgs(args.begin(), args.end());
      size_t missingArgs = parameterCount - args.size();
      finalArgs.insert(finalArgs.end(), defaultArguments.end() - missingArgs,
                       defaultArguments.end());
      return PhInvokeResult::ok(
          _impl->invoke(object, finalArgs.data(), finalArgs.size()));
    }

    return PhInvokeResult::ok(_impl->invoke(
        object, const_cast<PhVariant *>(args.data()), args.size()));
  } catch (const std::exception &e) {
    return PhInvokeResult::fail(
        std::format("Method '{}' threw: {}", _impl->name, e.what()));
  } catch (...) {
    return PhInvokeResult::fail(
        std::format("Method '{}' threw an unknown exception", _impl->name));
  }
}

const std::string &PhMethodInfo::getName() const { return _impl->name; }
void PhMethodInfo::setName(const std::string &name) { _impl->name = name; }

const std::type_info *PhMethodInfo::getReturnType() const {
  return _impl->returnType;
}
void PhMethodInfo::setReturnType(const std::type_info *type) {
  _impl->returnType = type;
}

bool PhMethodInfo::isConst() const { return _impl->isConst; }
void PhMethodInfo::setConst(bool isConst) { _impl->isConst = isConst; }

bool PhMethodInfo::isStatic() const { return _impl->isStatic; }
void PhMethodInfo::setStatic(bool isStatic) { _impl->isStatic = isStatic; }

size_t PhMethodInfo::getParameterCount() const {
  return _impl->parameters.size();
}

const std::vector<PhParameterInfo> &PhMethodInfo::getParameters() const {
  return _impl->parameters;
}

void PhMethodInfo::setParameters(std::vector<PhParameterInfo> parameters) {
  _impl->parameters = std::move(parameters);
  _impl->rebuildParameterTypes();
  _impl->applyDefaultArguments();
}

const std::vector<const std::type_info *> &
PhMethodInfo::getParameterTypes() const {
  return _impl->parameterTypes;
}
void PhMethodInfo::setParameterTypes(
    const std::vector<const std::type_info *> &types) {
  _impl->parameterTypes = types;
  _impl->parameters.resize(types.size());
  for (size_t i = 0; i < types.size(); ++i)
    _impl->parameters[i].setType(types[i]);
  _impl->applyDefaultArguments();
}

const std::vector<PhVariant> &PhMethodInfo::getDefaultArguments() const {
  return _impl->defaultArguments;
}
void PhMethodInfo::setDefaultArguments(const std::vector<PhVariant> &args) {
  _impl->defaultArguments = args;
  _impl->applyDefaultArguments();
}

void PhMethodInfo::setInvoke(
    std::function<PhVariant(void *, PhVariant *, size_t)> func) {
  _impl->invoke = std::move(func);
}

void PhMethodInfo::addMetadata(std::string_view key, const PhVariant &value) {
  _impl->metadata[std::string(key)] = value;
}

PhVariant PhMethodInfo::getMetadata(std::string_view key) const {
  auto it = _impl->metadata.find(std::string(key));
  return it != _impl->metadata.end() ? it->second : PhVariant();
}

bool PhMethodInfo::hasMetadata(std::string_view key) const {
  return _impl->metadata.contains(std::string(key));
}

std::vector<std::string> PhMethodInfo::getMetadataKeys() const {
  std::vector<std::string> keys;
  keys.reserve(_impl->metadata.size());
  for (const auto &[k, _] : _impl->metadata)
    keys.push_back(k);
  return keys;
}

PH_REGISTRATION {
  PhType<PhInvokeResult>("PhInvokeResult")
      .constructor<>()
      .property("success", &PhInvokeResult::success)
      .property("value", &PhInvokeResult::value)
      .property("diagnostic", &PhInvokeResult::diagnostic);
}
