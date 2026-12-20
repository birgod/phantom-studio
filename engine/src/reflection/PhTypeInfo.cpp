#include "reflection/PhTypeInfo.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhSignalInfo.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"

#include <exception>
#include <format>
#include <functional>
#include <memory>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
// What `find` answers on this type or the nearest base that has one, with `obj`
// adjusted to that type.
template <typename Type, typename Find>
auto resolveMember(Type &type, void *obj, void **adjustedObj, const Find &find)
    -> decltype(find(type)) {
  if (auto *member = find(type)) {
    if (adjustedObj)
      *adjustedObj = obj;
    return member;
  }
  for (const PhBaseClassInfo &base : type.baseClasses()) {
    Type *baseType = base.type();
    if (!baseType)
      continue;
    void *basePtr = obj ? base.cast(obj) : nullptr;
    if (auto *member = resolveMember(*baseType, basePtr, adjustedObj, find))
      return member;
  }
  return nullptr;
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
  std::vector<PhConstantInfo> constants;
  PhStringMap<size_t> constantMap;
  // Name -> position, not name -> pointer: appending to the vectors
  // invalidates pointers, and rebuilding the map on every add makes
  // registration quadratic. Indices stay valid.
  PhStringMap<size_t> propertyMap;
  // A method name maps to every overload declared under it, in order.
  PhStringMap<std::vector<size_t>> methodMap;
  PhStringMap<size_t> signalMap;

  std::function<PhVariant()> singletonInstanceGetter;
  PhStringMap<PhEnumInfo *> innerEnums;
  std::unique_ptr<PhEnumInfo> enumInfo;

  std::unique_ptr<PhContainerInfo> containerInfo;

  PhTypeKind kind = PhTypeKind::Class;
  PhModuleInfo *module = nullptr;

  bool isCopyConstructible = false;
  bool isMoveConstructible = false;
  bool isAbstract = false;

  bool scriptable = false;
  // Names only. The signature lives with the method they were declared
  // alongside, and is read from there.
  std::vector<std::pair<std::string, bool>> scriptHooks;

  template <typename T>
  static T *lookup(std::vector<T> &items, const PhStringMap<size_t> &index,
                   std::string_view name) {
    auto it = index.find(name);
    return it != index.end() ? &items[it->second] : nullptr;
  }
};

PhTypeInfo::PhTypeInfo(std::string_view name, const std::type_info &typeInfo)
    : _impl(std::make_unique<Impl>()) {
  _impl->name = name;
  _impl->typeInfo = &typeInfo;
}

PhTypeInfo::~PhTypeInfo() = default;

const std::string &PhTypeInfo::name() const { return _impl->name; }

void PhTypeInfo::setName(std::string_view name) { _impl->name = name; }

void PhTypeInfo::reset() {
  auto fresh = std::make_unique<Impl>();
  fresh->name = _impl->name;
  fresh->typeInfo = _impl->typeInfo;
  _impl = std::move(fresh);
  PhMetadataHolder::operator=(PhMetadataHolder());
}

const PhTypeInfo &PhTypeInfo::statingType(std::string_view metadataName) const {
  const PhTypeInfo *stating = this;
  PhTypeChain::walk(const_cast<PhTypeInfo *>(this), [&](PhTypeInfo *type) {
    if (!type->metadata().contains(metadataName))
      return false;
    stating = type;
    return true;
  });
  return *stating;
}

const std::type_info &PhTypeInfo::typeInfo() const { return *_impl->typeInfo; }

std::type_index PhTypeInfo::typeIndex() const {
  return std::type_index(*_impl->typeInfo);
}

PhTypeKind PhTypeInfo::kind() const { return _impl->kind; }

void PhTypeInfo::setKind(PhTypeKind kind) { _impl->kind = kind; }

PhModuleInfo *PhTypeInfo::module() const { return _impl->module; }

void PhTypeInfo::setModuleInternal(PhModuleInfo *module) {
  _impl->module = module;
}

std::string PhTypeInfo::qualifiedName() const {
  if (!_impl->module || _impl->module->name().empty())
    return _impl->name;
  return _impl->module->name() + "." + _impl->name;
}
size_t PhTypeInfo::size() const { return _impl->size; }

size_t PhTypeInfo::alignment() const { return _impl->alignment; }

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

PhContainerInfo *PhTypeInfo::containerInfo() const {
  return _impl->containerInfo.get();
}

bool PhTypeInfo::isContainer() const {
  return _impl->kind == PhTypeKind::Container;
}

void PhTypeInfo::addConstructor(PhConstructorInfo &&ctor) {
  _impl->constructors.push_back(std::move(ctor));
}

size_t PhTypeInfo::constructorCount() const {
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

const std::vector<PhConstructorInfo> &PhTypeInfo::constructors() const {
  return _impl->constructors;
}

PhConstructorInfo *
PhTypeInfo::findConstructor(std::span<const PhVariant> args) {
  for (auto &ctor : _impl->constructors) {
    if (args.size() < ctor.requiredParameterCount() ||
        args.size() > ctor.parameterCount())
      continue;

    bool matches = true;
    size_t i = 0;
    for (const auto &arg : args) {
      if (ctor.parameterTypes()[i] &&
          !arg.canConvertTo(*ctor.parameterTypes()[i])) {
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
PhVariant PhTypeInfo::instance() const {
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
PhEnumInfo *PhTypeInfo::enumInfo() const { return _impl->enumInfo.get(); }
bool PhTypeInfo::isEnum() const { return _impl->kind == PhTypeKind::Enum; }

void PhTypeInfo::addInnerEnum(std::string_view name, PhEnumInfo *enumInfo) {
  _impl->innerEnums[std::string(name)] = enumInfo;
  enumInfo->setParentType(this);
}
PhEnumInfo *PhTypeInfo::findInnerEnum(std::string_view name) const {
  auto it = _impl->innerEnums.find(name);
  return it != _impl->innerEnums.end() ? it->second : nullptr;
}
std::vector<PhEnumInfo *> PhTypeInfo::innerEnums() const {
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
          "Type '{}' is a singleton and expects 0 arguments, got {}", name(),
          args.size()));
    }
    PhVariant value = instance();
    if (!value.isValid()) {
      return PhCreateResult::fail(
          std::format("Type '{}' singleton instance is unavailable", name()));
    }
    return PhCreateResult::ok(std::move(value));
  }
  if (_impl->isAbstract) {
    return PhCreateResult::fail(
        std::format("Type '{}' is abstract and cannot be created", name()));
  }

  if (_impl->constructors.empty()) {
    return PhCreateResult::fail(
        std::format("Type '{}' has no registered constructors", name()));
  }

  PhConstructorInfo *ctor = nullptr;
  std::string mismatchDiagnostic;

  for (auto &candidate : _impl->constructors) {
    const size_t parameterCount = candidate.parameterCount();
    const auto &defaultArguments = candidate.defaultArguments();
    const size_t requiredParams = defaultArguments.size() <= parameterCount
                                      ? parameterCount - defaultArguments.size()
                                      : parameterCount;

    if (args.size() < requiredParams || args.size() > parameterCount)
      continue;

    bool matches = true;
    const auto &parameterTypes = candidate.parameterTypes();
    for (size_t i = 0; i < args.size(); ++i) {
      if (parameterTypes[i] &&
          !PhCallableInfo::acceptsArgument(args[i], *parameterTypes[i])) {
        if (mismatchDiagnostic.empty()) {
          mismatchDiagnostic = std::format(
              "Type '{}' constructor argument {} type mismatch: expected {}, "
              "got {}",
              name(), i, PhVariantCast::describe(*parameterTypes[i]),
              PhVariantCast::describe(args[i]));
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
                    name(), args.size()));
  }

  std::vector<PhVariant> finalArgs(args.begin(), args.end());
  if (args.size() < ctor->parameterCount()) {
    size_t missingArgs = ctor->parameterCount() - args.size();
    finalArgs.insert(finalArgs.end(),
                     ctor->defaultArguments().end() - missingArgs,
                     ctor->defaultArguments().end());
  }

  try {
    PhVariant instance = ctor->construct(finalArgs.data(), finalArgs.size());
    if (!instance.isValid()) {
      return PhCreateResult::fail(std::format(
          "Type '{}' constructor returned an invalid instance", name()));
    }
    return PhCreateResult::ok(std::move(instance));
  } catch (const std::exception &e) {
    return PhCreateResult::fail(
        std::format("Type '{}' constructor threw: {}", name(), e.what()));
  } catch (...) {
    return PhCreateResult::fail(std::format(
        "Type '{}' constructor threw an unknown exception", name()));
  }
}

void PhTypeInfo::addConstant(PhConstantInfo &&constant) {
  _impl->constants.push_back(std::move(constant));
  _impl->constantMap[_impl->constants.back().name()] =
      _impl->constants.size() - 1;
}

PhConstantInfo *PhTypeInfo::findConstant(std::string_view name) const {
  auto it = _impl->constantMap.find(name);
  return it != _impl->constantMap.end() ? &_impl->constants[it->second]
                                        : nullptr;
}

const std::vector<PhConstantInfo> &PhTypeInfo::constants() const {
  return _impl->constants;
}

void PhTypeInfo::addProperty(PhPropertyInfo &&prop) {
  _impl->properties.push_back(std::move(prop));
  _impl->propertyMap[_impl->properties.back().name()] =
      _impl->properties.size() - 1;
}

PhPropertyInfo *
PhTypeInfo::addProperty(std::string_view name, PhTypeInfo *type,
                        const std::type_info *typeId,
                        std::function<PhVariant(void *)> &&getter,
                        PhPropertyInfo::Setter &&setter, bool reference) {
  PhPropertyInfo info;
  info.setName(std::string(name));
  info.setType(type);
  info.setTypeId(typeId);
  info.setReference(reference);
  info.setGetter(std::move(getter));
  if (setter)
    info.setSetter(std::move(setter));
  addProperty(std::move(info));
  return &_impl->properties.back();
}

void PhTypeInfo::clearProperties() {
  _impl->properties.clear();
  _impl->propertyMap.clear();
}

void PhTypeInfo::clearMethods() {
  _impl->methods.clear();
  _impl->methodMap.clear();
}

PhPropertyInfo *PhTypeInfo::findProperty(std::string_view name) {
  return Impl::lookup(_impl->properties, _impl->propertyMap, name);
}

PhPropertyInfo *PhTypeInfo::resolveProperty(std::string_view name, void *obj,
                                            void **adjustedObj) {
  return resolveMember(*this, obj, adjustedObj, [name](PhTypeInfo &type) {
    return type.findProperty(name);
  });
}

size_t PhTypeInfo::propertyCount() const { return _impl->properties.size(); }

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

const std::vector<PhPropertyInfo> &PhTypeInfo::properties() const {
  return _impl->properties;
}

PhVariant PhTypeInfo::getPropertyValue(void *obj, std::string_view name) {
  return tryGetPropertyValue(obj, name).value;
}

PhPropertyResult PhTypeInfo::tryGetPropertyValue(void *obj,
                                                 std::string_view name) {
  if (auto *prop = findProperty(name)) {
    return prop->tryGetValue(obj);
  }
  return PhPropertyResult::fail(
      std::format("Type '{}' has no property '{}'", this->name(), name));
}

void PhTypeInfo::addMethod(PhMethodInfo &&method) {
  _impl->methods.push_back(std::move(method));
  _impl->methodMap[_impl->methods.back().name()].push_back(
      _impl->methods.size() - 1);
}

PhMethodInfo *PhTypeInfo::findMethod(std::string_view name) {
  auto it = _impl->methodMap.find(name);
  return it != _impl->methodMap.end() && !it->second.empty()
             ? &_impl->methods[it->second.front()]
             : nullptr;
}

PhMethodInfo *PhTypeInfo::findMethod(std::string_view name,
                                     std::span<const PhVariant> args) {
  auto it = _impl->methodMap.find(name);
  if (it == _impl->methodMap.end() || it->second.empty())
    return nullptr;

  PhMethodInfo *arityMatch = nullptr;
  for (size_t index : it->second) {
    PhMethodInfo &method = _impl->methods[index];
    if (args.size() < method.requiredParameterCount() ||
        args.size() > method.parameterCount())
      continue;

    // Remember the first candidate that at least accepts this many arguments,
    // so a mismatch still reports a real signature rather than "no method".
    if (!arityMatch)
      arityMatch = &method;

    const auto &types = method.parameterTypes();
    bool converts = true;
    for (size_t i = 0; i < args.size() && converts; ++i)
      converts = !types[i] || args[i].canConvertTo(*types[i]);
    if (converts)
      return &method;
  }
  return arityMatch ? arityMatch : &_impl->methods[it->second.front()];
}

std::vector<PhMethodInfo *>
PhTypeInfo::getMethodOverloads(std::string_view name) {
  std::vector<PhMethodInfo *> overloads;
  auto it = _impl->methodMap.find(name);
  if (it == _impl->methodMap.end())
    return overloads;
  overloads.reserve(it->second.size());
  for (size_t index : it->second)
    overloads.push_back(&_impl->methods[index]);
  return overloads;
}

size_t PhTypeInfo::methodCount() const { return _impl->methods.size(); }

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

const std::vector<PhMethodInfo> &PhTypeInfo::methods() const {
  return _impl->methods;
}

bool PhTypeInfo::hasMethod(std::string_view name) const {
  return _impl->methodMap.contains(name);
}

PhMethodInfo *PhTypeInfo::resolveMethod(std::string_view name, void *obj,
                                        void **adjustedObj) {
  return resolveMember(*this, obj, adjustedObj, [name](PhTypeInfo &type) {
    return type.findMethod(name);
  });
}

PhMethodInfo *PhTypeInfo::resolveMethod(std::string_view name,
                                        std::span<const PhVariant> args,
                                        void *obj, void **adjustedObj) {
  return resolveMember(*this, obj, adjustedObj, [name, args](PhTypeInfo &type) {
    return type.findMethod(name, args);
  });
}

PhInvokeResult PhTypeInfo::tryInvoke(std::string_view methodName, void *obj,
                                     std::span<const PhVariant> args) {
  if (auto *method = findMethod(methodName, args))
    return method->tryCall(obj, args);
  return PhInvokeResult::fail(
      std::format("Type '{}' has no method '{}'", _impl->name, methodName));
}

void PhTypeInfo::addBaseClass(PhBaseClassInfo &&base) {
  _impl->baseClasses.push_back(std::move(base));
}

namespace {

template <typename Names>
void collectNames(const PhTypeInfo *type, std::unordered_set<std::string> &seen,
                  std::vector<std::string> &names, Names own) {
  if (!type)
    return;
  for (size_t i = 0; i < type->baseClassCount(); ++i)
    if (auto *base = type->getBaseClassAt(i))
      collectNames(base->type(), seen, names, own);
  own(*type, [&](const std::string &name) {
    if (seen.insert(name).second)
      names.push_back(name);
  });
}

} // namespace

std::vector<std::string> PhTypeInfo::allPropertyNames() const {
  std::vector<std::string> names;
  std::unordered_set<std::string> seen;
  collectNames(this, seen, names, [](const PhTypeInfo &type, auto add) {
    for (size_t i = 0; i < type.propertyCount(); ++i)
      if (auto *property = type.getPropertyAt(i))
        add(property->name());
  });
  return names;
}

std::vector<std::string> PhTypeInfo::allMethodNames() const {
  std::vector<std::string> names;
  std::unordered_set<std::string> seen;
  collectNames(this, seen, names, [](const PhTypeInfo &type, auto add) {
    for (size_t i = 0; i < type.methodCount(); ++i)
      if (auto *method = type.getMethodAt(i))
        add(method->name());
  });
  return names;
}

size_t PhTypeInfo::baseClassCount() const { return _impl->baseClasses.size(); }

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

const std::vector<PhBaseClassInfo> &PhTypeInfo::baseClasses() const {
  return _impl->baseClasses;
}

bool PhTypeInfo::isDerivedFrom(const PhTypeInfo *base) const {
  if (this == base)
    return true;
  for (const auto &baseInfo : _impl->baseClasses) {
    if (baseInfo.type() == base ||
        (baseInfo.type() && baseInfo.type()->isDerivedFrom(base))) {
      return true;
    }
  }
  return false;
}

void *PhTypeInfo::castTo(void *obj, const PhTypeInfo *targetType) const {
  if (this == targetType)
    return obj;
  for (const auto &baseInfo : _impl->baseClasses) {
    if (baseInfo.type() == targetType && baseInfo.castFunction()) {
      return baseInfo.cast(obj);
    }
    if (baseInfo.type()) {
      void *basePart = baseInfo.castFunction() ? baseInfo.cast(obj) : obj;
      if (void *result = baseInfo.type()->castTo(basePart, targetType)) {
        return result;
      }
    }
  }
  return nullptr;
}

void PhTypeInfo::setScriptable(bool scriptable) {
  _impl->scriptable = scriptable;
}

bool PhTypeInfo::isScriptable() const { return _impl->scriptable; }

void PhTypeInfo::addScriptHook(std::string name, bool required) {
  _impl->scriptHooks.emplace_back(std::move(name), required);
}

std::vector<PhScriptHookInfo> PhTypeInfo::scriptHooks() const {
  std::vector<PhScriptHookInfo> hooks;
  hooks.reserve(_impl->scriptHooks.size());
  for (const auto &[name, required] : _impl->scriptHooks) {
    // A hook is always the mark on a method, so one with nothing to read is a
    // registration that lost its method rather than a hook without a signature.
    if (const PhMethodInfo *method =
            const_cast<PhTypeInfo *>(this)->findMethod(name))
      hooks.push_back({*method, required});
  }
  return hooks;
}

void PhTypeInfo::addSignal(PhSignalInfo &&signal) {
  _impl->signals.push_back(std::move(signal));
  _impl->signalMap[_impl->signals.back().name()] = _impl->signals.size() - 1;
}

PhSignalInfo *PhTypeInfo::findSignal(std::string_view name) {
  return Impl::lookup(_impl->signals, _impl->signalMap, name);
}

const PhSignalInfo *PhTypeInfo::findSignal(std::string_view name) const {
  return Impl::lookup(_impl->signals, _impl->signalMap, name);
}

const PhSignalInfo *PhTypeInfo::resolveSignal(std::string_view name, void *obj,
                                              void **adjustedObj) const {
  return resolveMember(*this, obj, adjustedObj, [name](const PhTypeInfo &type) {
    return type.findSignal(name);
  });
}

size_t PhTypeInfo::signalCount() const { return _impl->signals.size(); }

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

const std::vector<PhSignalInfo> &PhTypeInfo::signalInfos() const {
  return _impl->signals;
}

PH_REGISTRATION {
  PhType<PhCreateResult>("CreateResult")
      .module("Reflection")
      .constructor<>()
      .property("success", &PhCreateResult::success)
      .property("value", &PhCreateResult::value)
      .property("diagnostic", &PhCreateResult::diagnostic);
}
