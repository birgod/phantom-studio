#include "PhTypeInfo.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhContainerInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhMethodInfo.hpp"
#include "PhPropertyInfo.hpp"
#include "PhReflection.hpp"
#include "PhSignalInfo.hpp"
#include "PhVariant.hpp"
#include <exception>
#include <format>
#include <functional>
#include <memory>
#include <ranges>
#include <unordered_map>
#include <vector>

namespace {
std::string typeName(const std::type_info *type) {
  return type ? type->name() : "<unknown>";
}
} // namespace

PhCreateResult PhCreateResult::ok(PhVariant value) {
  PhCreateResult result;
  result.success = true;
  result.value = std::move(value);
  return result;
}

PhCreateResult PhCreateResult::fail(std::string diagnostic) {
  PhCreateResult result;
  result.success = false;
  result.diagnostic = std::move(diagnostic);
  return result;
}

struct PhTypeInfo::Impl {
  std::string name;
  const std::type_info *typeInfo = &typeid(std::nullptr_t);
  size_t size = 0;
  size_t alignment = 0;

  std::vector<PhConstructorInfo> constructors;
  std::vector<PhPropertyInfo> properties;
  std::vector<PhMethodInfo> methods;
  std::vector<PhSignalInfo> signals;
  std::vector<PhBaseClassInfo> baseClasses;
  std::unordered_map<std::string, PhVariant> metadata;

  std::unordered_map<std::string, PhPropertyInfo *> propertyMap;
  std::unordered_map<std::string, PhMethodInfo *> methodMap;
  std::unordered_map<std::string, PhSignalInfo *> signalMap;

  void rebuildSignalMap() {
    signalMap.clear();
    for (auto &sig : signals) {
      signalMap[sig.getName()] = &sig;
    }
  }

  std::function<PhVariant()> singletonInstanceGetter;
  std::unordered_map<std::string, PhEnumInfo *> innerEnums;
  std::unique_ptr<PhEnumInfo> enumInfo;

  std::unique_ptr<PhContainerInfo> containerInfo;

  PhTypeKind kind = PhTypeKind::Class;

  bool isCopyConstructible = false;
  bool isMoveConstructible = false;
  bool isAbstract = false;

  void rebuildPropertyMap() {
    propertyMap.clear();
    for (auto &prop : properties) {
      propertyMap[prop.getName()] = &prop;
    }
  }

  void rebuildMethodMap() {
    methodMap.clear();
    for (auto &method : methods) {
      methodMap[method.getName()] = &method;
    }
  }
};

PhTypeInfo::PhTypeInfo(std::string_view name, const std::type_info &typeInfo)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  _impl->typeInfo = &typeInfo;
}

PhTypeInfo::~PhTypeInfo() = default;

const std::string &PhTypeInfo::getName() const { return _impl->name; }

const std::type_info &PhTypeInfo::getTypeInfo() const {
  return *_impl->typeInfo;
}

std::type_index PhTypeInfo::getTypeIndex() const {
  return std::type_index(*_impl->typeInfo);
}

PhTypeKind PhTypeInfo::getKind() const { return _impl->kind; }

void PhTypeInfo::setKind(PhTypeKind kind) { _impl->kind = kind; }
size_t PhTypeInfo::getSize() const { return _impl->size; }

size_t PhTypeInfo::getAlignment() const { return _impl->alignment; }

void PhTypeInfo::setSize(size_t size) { _impl->size = size; }

void PhTypeInfo::setAlignment(size_t alignment) {
  _impl->alignment = alignment;
}

bool PhTypeInfo::isCopyConstructible() const {
  return _impl->isCopyConstructible;
}
bool PhTypeInfo::isMoveConstructible() const {
  return _impl->isMoveConstructible;
}
bool PhTypeInfo::isAbstract() const { return _impl->isAbstract; }
void PhTypeInfo::setCopyConstructible(bool value) {
  _impl->isCopyConstructible = value;
}
void PhTypeInfo::setMoveConstructible(bool value) {
  _impl->isMoveConstructible = value;
}
void PhTypeInfo::setAbstract(bool value) { _impl->isAbstract = value; }

void PhTypeInfo::setContainerInfo(PhContainerInfo &&info) {
  _impl->containerInfo = std::make_unique<PhContainerInfo>(std::move(info));
  _impl->kind = PhTypeKind::Container;
}

PhContainerInfo *PhTypeInfo::getContainerInfo() const {
  return _impl->containerInfo.get();
}

bool PhTypeInfo::isContainer() const {
  return _impl->kind == PhTypeKind::Container;
}

void PhTypeInfo::addConstructor(PhConstructorInfo &&ctor) {
  _impl->constructors.push_back(std::move(ctor));
}

size_t PhTypeInfo::getConstructorCount() const {
  return _impl->constructors.size();
}

const PhConstructorInfo *PhTypeInfo::getConstructorAt(size_t index) const {
  if (index >= _impl->constructors.size()) {
    return nullptr;
  }
  return &_impl->constructors[index];
}

PhConstructorInfo *PhTypeInfo::getConstructorAt(size_t index) {
  if (index >= _impl->constructors.size()) {
    return nullptr;
  }
  return &_impl->constructors[index];
}

#ifndef PH_PLATFORM_WINDOWS
std::span<const PhConstructorInfo> PhTypeInfo::getConstructors() const {
  return _impl->constructors;
}
#endif

PhConstructorInfo *PhTypeInfo::getConstructor(std::span<const PhVariant> args) {
  for (auto &ctor : _impl->constructors) {
    size_t requiredParams =
        ctor.getParameterCount() - ctor.getDefaultArguments().size();
    if (args.size() < requiredParams || args.size() > ctor.getParameterCount())
      continue;

    bool matches = true;
    size_t i = 0;
    for (const auto &arg : args) {
      if (ctor.getParameterTypes()[i] &&
          !arg.canConvertTo(*ctor.getParameterTypes()[i])) {
        matches = false;
        break;
      }
      ++i;
    }

    if (matches) {
      return &ctor;
    }
  }
  return nullptr;
}

void PhTypeInfo::setSingletonInstanceGetter(std::function<PhVariant()> func) {
  _impl->singletonInstanceGetter = std::move(func);
}
PhVariant PhTypeInfo::getInstance() const {
  if (_impl->singletonInstanceGetter)
    return _impl->singletonInstanceGetter();
  return PhVariant();
}
bool PhTypeInfo::isSingleton() const {
  return _impl->singletonInstanceGetter != nullptr;
}

void PhTypeInfo::setEnumInfo(PhEnumInfo &&enumInfo) {
  _impl->enumInfo = std::make_unique<PhEnumInfo>(std::move(enumInfo));
  _impl->kind = PhTypeKind::Enum;
}
PhEnumInfo *PhTypeInfo::getEnumInfo() const { return _impl->enumInfo.get(); }
bool PhTypeInfo::isEnum() const { return _impl->kind == PhTypeKind::Enum; }

void PhTypeInfo::addInnerEnum(std::string_view name, PhEnumInfo *enumInfo) {
  _impl->innerEnums[std::string(name)] = enumInfo;
  enumInfo->setParentType(this);
}
PhEnumInfo *PhTypeInfo::getInnerEnum(std::string_view name) const {
  auto it = _impl->innerEnums.find(std::string(name));
  return it != _impl->innerEnums.end() ? it->second : nullptr;
}
std::vector<PhEnumInfo *> PhTypeInfo::getInnerEnums() const {
  std::vector<PhEnumInfo *> result;
  for (const auto &[name, info] : _impl->innerEnums) {
    result.push_back(info);
  }
  return result;
}

PhVariant PhTypeInfo::createImpl(std::span<const PhVariant> args) {
  return tryCreateImpl(args).value;
}

PhCreateResult PhTypeInfo::tryCreateImpl(std::span<const PhVariant> args) {
  if (isSingleton()) {
    if (!args.empty()) {
      return PhCreateResult::fail(std::format(
          "Type '{}' is a singleton and expects 0 arguments, got {}", getName(),
          args.size()));
    }
    PhVariant instance = getInstance();
    if (!instance.isValid()) {
      return PhCreateResult::fail(std::format(
          "Type '{}' singleton instance is unavailable", getName()));
    }
    return PhCreateResult::ok(std::move(instance));
  }
  if (_impl->isAbstract) {
    return PhCreateResult::fail(
        std::format("Type '{}' is abstract and cannot be created", getName()));
  }

  if (_impl->constructors.empty()) {
    return PhCreateResult::fail(
        std::format("Type '{}' has no registered constructors", getName()));
  }

  PhConstructorInfo *ctor = nullptr;
  std::string mismatchDiagnostic;

  for (auto &candidate : _impl->constructors) {
    const size_t parameterCount = candidate.getParameterCount();
    const auto &defaultArguments = candidate.getDefaultArguments();
    const size_t requiredParams = defaultArguments.size() <= parameterCount
                                      ? parameterCount - defaultArguments.size()
                                      : parameterCount;

    if (args.size() < requiredParams || args.size() > parameterCount)
      continue;

    bool matches = true;
    const auto &parameterTypes = candidate.getParameterTypes();
    for (size_t i = 0; i < args.size(); ++i) {
      if (parameterTypes[i] && !args[i].canConvertTo(*parameterTypes[i])) {
        if (mismatchDiagnostic.empty()) {
          mismatchDiagnostic = std::format(
              "Type '{}' constructor argument {} type mismatch: expected {}, "
              "got {}",
              getName(), i, typeName(parameterTypes[i]),
              args[i].getTypeInfo().name());
        }
        matches = false;
        break;
      }
    }

    if (matches) {
      ctor = &candidate;
      break;
    }
  }

  if (!ctor) {
    if (!mismatchDiagnostic.empty())
      return PhCreateResult::fail(std::move(mismatchDiagnostic));

    return PhCreateResult::fail(
        std::format("Type '{}' has no constructor that expects {} arguments",
                    getName(), args.size()));
  }

  std::vector<PhVariant> finalArgs(args.begin(), args.end());
  if (args.size() < ctor->getParameterCount()) {
    size_t missingArgs = ctor->getParameterCount() - args.size();
    finalArgs.insert(finalArgs.end(),
                     ctor->getDefaultArguments().end() - missingArgs,
                     ctor->getDefaultArguments().end());
  }

  try {
    PhVariant instance = ctor->construct(finalArgs.data(), finalArgs.size());
    if (!instance.isValid()) {
      return PhCreateResult::fail(std::format(
          "Type '{}' constructor returned an invalid instance", getName()));
    }
    return PhCreateResult::ok(std::move(instance));
  } catch (const std::exception &e) {
    return PhCreateResult::fail(
        std::format("Type '{}' constructor threw: {}", getName(), e.what()));
  } catch (...) {
    return PhCreateResult::fail(std::format(
        "Type '{}' constructor threw an unknown exception", getName()));
  }
}

void PhTypeInfo::addProperty(PhPropertyInfo &&prop) {
  _impl->properties.push_back(std::move(prop));
  _impl->rebuildPropertyMap();
}

PhPropertyInfo *PhTypeInfo::getProperty(std::string_view name) {
  if (auto it = _impl->propertyMap.find(std::string(name));
      it != _impl->propertyMap.end()) {
    return it->second;
  }
  return nullptr;
}

PhPropertyInfo *PhTypeInfo::findProperty(std::string_view name, void *obj,
                                         void **adjustedObj) {
  if (auto *prop = getProperty(name)) {
    if (adjustedObj)
      *adjustedObj = obj;
    return prop;
  }
  for (auto &base : _impl->baseClasses) {
    PhTypeInfo *baseType = base.getType();
    if (!baseType)
      continue;
    void *basePtr = obj ? base.cast(obj) : nullptr;
    if (auto *prop = baseType->findProperty(name, basePtr, adjustedObj))
      return prop;
  }
  return nullptr;
}

size_t PhTypeInfo::getPropertyCount() const { return _impl->properties.size(); }

const PhPropertyInfo *PhTypeInfo::getPropertyAt(size_t index) const {
  if (index >= _impl->properties.size()) {
    return nullptr;
  }
  return &_impl->properties[index];
}

PhPropertyInfo *PhTypeInfo::getPropertyAt(size_t index) {
  if (index >= _impl->properties.size()) {
    return nullptr;
  }
  return &_impl->properties[index];
}

#ifndef PH_PLATFORM_WINDOWS
std::span<const PhPropertyInfo> PhTypeInfo::getProperties() const {
  return _impl->properties;
}
#endif

PhVariant PhTypeInfo::getPropertyValue(void *obj, std::string_view name) {
  return tryGetPropertyValue(obj, name).value;
}

PhPropertyResult PhTypeInfo::tryGetPropertyValue(void *obj,
                                                 std::string_view name) {
  if (auto *prop = getProperty(name)) {
    return prop->tryGetValue(obj);
  }
  return PhPropertyResult::fail(
      std::format("Type '{}' has no property '{}'", getName(), name));
}

void PhTypeInfo::addMethod(PhMethodInfo &&method) {
  _impl->methods.push_back(std::move(method));
  _impl->rebuildMethodMap();
}

PhMethodInfo *PhTypeInfo::getMethod(std::string_view name) {
  if (auto it = _impl->methodMap.find(std::string(name));
      it != _impl->methodMap.end()) {
    return it->second;
  }
  return nullptr;
}

size_t PhTypeInfo::getMethodCount() const { return _impl->methods.size(); }

const PhMethodInfo *PhTypeInfo::getMethodAt(size_t index) const {
  if (index >= _impl->methods.size()) {
    return nullptr;
  }
  return &_impl->methods[index];
}

PhMethodInfo *PhTypeInfo::getMethodAt(size_t index) {
  if (index >= _impl->methods.size()) {
    return nullptr;
  }
  return &_impl->methods[index];
}

#ifndef PH_PLATFORM_WINDOWS
std::span<const PhMethodInfo> PhTypeInfo::getMethods() const {
  return _impl->methods;
}
#endif

bool PhTypeInfo::hasMethod(std::string_view name) const {
  return _impl->methodMap.contains(std::string(name));
}

PhInvokeResult PhTypeInfo::tryInvoke(std::string_view methodName, void *obj,
                                     std::span<const PhVariant> args) {
  if (auto *method = getMethod(methodName))
    return method->tryCall(obj, args);
  return PhInvokeResult::fail(
      std::format("Type '{}' has no method '{}'", _impl->name, methodName));
}

void PhTypeInfo::addBaseClass(PhBaseClassInfo &&base) {
  _impl->baseClasses.push_back(std::move(base));
}

size_t PhTypeInfo::getBaseClassCount() const {
  return _impl->baseClasses.size();
}

const PhBaseClassInfo *PhTypeInfo::getBaseClassAt(size_t index) const {
  if (index >= _impl->baseClasses.size()) {
    return nullptr;
  }
  return &_impl->baseClasses[index];
}

PhBaseClassInfo *PhTypeInfo::getBaseClassAt(size_t index) {
  if (index >= _impl->baseClasses.size()) {
    return nullptr;
  }
  return &_impl->baseClasses[index];
}

#ifndef PH_PLATFORM_WINDOWS
std::span<const PhBaseClassInfo> PhTypeInfo::getBaseClasses() const {
  return _impl->baseClasses;
}
#endif

bool PhTypeInfo::isDerivedFrom(const PhTypeInfo *base) const {
  if (this == base)
    return true;
  for (const auto &baseInfo : _impl->baseClasses) {
    if (baseInfo.getType() == base ||
        (baseInfo.getType() && baseInfo.getType()->isDerivedFrom(base))) {
      return true;
    }
  }
  return false;
}

void *PhTypeInfo::castTo(void *obj, const PhTypeInfo *targetType) const {
  if (this == targetType)
    return obj;
  for (const auto &baseInfo : _impl->baseClasses) {
    if (baseInfo.getType() == targetType && baseInfo.getCastFunction()) {
      return baseInfo.cast(obj);
    }
    if (baseInfo.getType()) {
      void *basePart = baseInfo.getCastFunction() ? baseInfo.cast(obj) : obj;
      if (void *result = baseInfo.getType()->castTo(basePart, targetType)) {
        return result;
      }
    }
  }
  return nullptr;
}

void PhTypeInfo::addSignal(PhSignalInfo &&signal) {
  _impl->signals.push_back(std::move(signal));
  _impl->rebuildSignalMap();
}

PhSignalInfo *PhTypeInfo::getSignal(std::string_view name) {
  if (auto it = _impl->signalMap.find(std::string(name));
      it != _impl->signalMap.end()) {
    return it->second;
  }
  return nullptr;
}

const PhSignalInfo *PhTypeInfo::getSignal(std::string_view name) const {
  if (auto it = _impl->signalMap.find(std::string(name));
      it != _impl->signalMap.end()) {
    return it->second;
  }
  return nullptr;
}

size_t PhTypeInfo::getSignalCount() const { return _impl->signals.size(); }

const PhSignalInfo *PhTypeInfo::getSignalAt(size_t index) const {
  if (index >= _impl->signals.size())
    return nullptr;
  return &_impl->signals[index];
}

PhSignalInfo *PhTypeInfo::getSignalAt(size_t index) {
  if (index >= _impl->signals.size())
    return nullptr;
  return &_impl->signals[index];
}

#ifndef PH_PLATFORM_WINDOWS
std::span<const PhSignalInfo> PhTypeInfo::getSignals() const {
  return _impl->signals;
}
#endif

void PhTypeInfo::addMetadata(std::string_view key, PhVariant value) {
  _impl->metadata[std::string(key)] = std::move(value);
}
PhVariant PhTypeInfo::getMetadata(std::string_view key) const {
  if (auto it = _impl->metadata.find(std::string(key));
      it != _impl->metadata.end()) {
    return it->second;
  }
  return PhVariant();
}
bool PhTypeInfo::hasMetadata(std::string_view key) const {
  return _impl->metadata.contains(std::string(key));
}
const std::unordered_map<std::string, PhVariant> &
PhTypeInfo::getAllMetadata() const {
  return _impl->metadata;
}

PH_REGISTRATION {
  PhType<PhCreateResult>("PhCreateResult")
      .constructor<>()
      .property("success", &PhCreateResult::success)
      .property("value", &PhCreateResult::value)
      .property("diagnostic", &PhCreateResult::diagnostic);
}
