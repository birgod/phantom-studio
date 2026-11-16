#include "reflection/PhMethodInfo.hpp"

#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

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
  const std::type_info *returnTypeId = nullptr;
  PhTypeInfo *returnType = nullptr;
  bool isConst = false;
  bool isStatic = false;
  std::function<PhVariant(void *, PhVariant *, size_t)> invoke;
};

PhMethodInfo::PhMethodInfo() : _impl(std::make_unique<Impl>()) {}
PhMethodInfo::~PhMethodInfo() = default;

PhMethodInfo::PhMethodInfo(const PhMethodInfo &other)
    : PhCallableInfo(other), _impl(std::make_unique<Impl>(*other._impl)) {}

PhMethodInfo &PhMethodInfo::operator=(const PhMethodInfo &other) {
  if (this != &other) {
    PhCallableInfo::operator=(other);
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
  const std::string &name = getName();

  if (!_impl->invoke) {
    return PhInvokeResult::fail(
        std::format("Method '{}' has no invoker", name));
  }

  if (!isStatic() && object == nullptr) {
    return PhInvokeResult::fail(
        std::format("Method '{}' requires an object instance", name));
  }

  const auto &parameterTypes = getParameterTypes();
  const size_t parameterCount = parameterTypes.size();
  const auto &defaultArguments = getDefaultArguments();
  const size_t requiredParams = getRequiredParameterCount();

  if (args.size() < requiredParams || args.size() > parameterCount) {
    return PhInvokeResult::fail(
        std::format("Method '{}' expects {} to {} arguments, got {}", name,
                    requiredParams, parameterCount, args.size()));
  }

  for (size_t i = 0; i < args.size(); ++i) {
    if (parameterTypes[i] && !acceptsArgument(args[i], *parameterTypes[i])) {
      return PhInvokeResult::fail(std::format(
          "Method '{}' argument {} type mismatch: expected {}, got {}", name, i,
          typeName(parameterTypes[i]), args[i].getTypeInfo().name()));
    }
  }

  // Derived objects passed as their base: the pointer the method expects.
  const std::vector<PhVariant> adapted = adaptArguments(args, parameterTypes);
  args = adapted;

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
        std::format("Method '{}' threw: {}", name, e.what()));
  } catch (...) {
    return PhInvokeResult::fail(
        std::format("Method '{}' threw an unknown exception", name));
  }
}

const std::type_info *PhMethodInfo::getReturnTypeId() const {
  return _impl->returnTypeId;
}
void PhMethodInfo::setReturnTypeId(const std::type_info *typeId) {
  _impl->returnTypeId = typeId;
  _impl->returnType = nullptr;
}
PhTypeInfo *PhMethodInfo::getReturnType() const {
  if (!_impl->returnType && _impl->returnTypeId)
    _impl->returnType = PhTypeRegistry::getType(_impl->returnTypeId);
  return _impl->returnType;
}

bool PhMethodInfo::isConst() const { return _impl->isConst; }
void PhMethodInfo::setConst(bool isConst) { _impl->isConst = isConst; }

bool PhMethodInfo::isStatic() const { return _impl->isStatic; }
void PhMethodInfo::setStatic(bool isStatic) { _impl->isStatic = isStatic; }

void PhMethodInfo::setInvoke(
    std::function<PhVariant(void *, PhVariant *, size_t)> func) {
  _impl->invoke = std::move(func);
}

PH_REGISTRATION {
  PhType<PhInvokeResult>("InvokeResult")
      .module("Reflection")
      .constructor<>()
      .property("success", &PhInvokeResult::success)
      .property("value", &PhInvokeResult::value)
      .property("diagnostic", &PhInvokeResult::diagnostic);
}
