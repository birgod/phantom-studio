#pragma once

#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhMethodInfo.hpp"
#include "PhPropertyInfo.hpp"
#include "PhVariant.hpp"
#include <algorithm>
#include <concepts>
#include <ranges>
#include <span>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

template <typename T>
concept PhVariantContainer = requires(T t) {
  requires std::ranges::contiguous_range<T>;
  requires std::convertible_to<std::ranges::range_value_t<T>, PhVariant>;
};

class PhTypeInfo {
private:
  std::string _name;
  std::type_index _typeIndex;
  size_t _size = 0;
  size_t _alignment = 0;

  std::vector<PhConstructorInfo> _constructors;
  std::vector<PhPropertyInfo> _properties;
  std::vector<PhMethodInfo> _methods;
  std::vector<PhBaseClassInfo> _baseClasses;
  std::unordered_map<std::string, PhVariant> _metadata;

  std::unordered_map<std::string, PhPropertyInfo *> _propertyMap;
  std::unordered_map<std::string, PhMethodInfo *> _methodMap;

  std::function<PhVariant()> _singletonInstanceGetter;

  std::unordered_map<std::string, PhEnumInfo *> _innerEnums;
  PhEnumInfo *_enumInfo = nullptr; // If this type itself is an enum

  bool _isCopyConstructible = false;
  bool _isMoveConstructible = false;
  bool _isAbstract = false;

  void rebuildPropertyMap() {
    _propertyMap.clear();
    for (auto &prop : _properties) {
      _propertyMap[prop.name] = &prop;
    }
  }

  void rebuildMethodMap() {
    _methodMap.clear();
    for (auto &method : _methods) {
      _methodMap[method.name] = &method;
    }
  }

  PhVariant createImpl(std::span<const PhVariant> args) {
    if (isSingleton()) {
      if (!args.empty()) {
        return PhVariant();
      }
      return getInstance();
    }

    if (_isAbstract) {
      return PhVariant();
    }

    auto *ctor = getConstructor(args);
    if (!ctor) {
      return PhVariant();
    }

    std::vector<PhVariant> finalArgs(args.begin(), args.end());
    if (args.size() < ctor->parameterCount) {
      size_t missingArgs = ctor->parameterCount - args.size();
      finalArgs.insert(finalArgs.end(),
                       ctor->defaultArguments.end() - missingArgs,
                       ctor->defaultArguments.end());
    }

    return ctor->construct(finalArgs.data(), finalArgs.size());
  }

public:
  PhTypeInfo(std::string_view name, std::type_index typeIndex)
      : _name(name), _typeIndex(typeIndex) {}

  const std::string &getName() const { return _name; }
  std::type_index getTypeIndex() const { return _typeIndex; }
  size_t getSize() const { return _size; }
  size_t getAlignment() const { return _alignment; }

  void setSize(size_t size) { _size = size; }
  void setAlignment(size_t alignment) { _alignment = alignment; }

  bool isCopyConstructible() const { return _isCopyConstructible; }
  bool isMoveConstructible() const { return _isMoveConstructible; }
  bool isAbstract() const { return _isAbstract; }

  void setCopyConstructible(bool value) { _isCopyConstructible = value; }
  void setMoveConstructible(bool value) { _isMoveConstructible = value; }
  void setAbstract(bool value) { _isAbstract = value; }

  void addConstructor(PhConstructorInfo &&ctor) {
    _constructors.push_back(std::move(ctor));
  }

  std::span<const PhConstructorInfo> getConstructors() const {
    return _constructors;
  }

  PhConstructorInfo *getConstructor(std::span<const PhVariant> args) {
    auto argTypeIndicesView =
        args | std::views::transform(
                   [](const PhVariant &v) { return v.getTypeIndex(); });

    for (auto &ctor : _constructors) {
      size_t requiredParams =
          ctor.parameterCount - ctor.defaultArguments.size();
      if (args.size() < requiredParams || args.size() > ctor.parameterCount) {
        continue;
      }

      if (std::ranges::equal(argTypeIndicesView,
                             ctor.parameterTypes |
                                 std::views::take(args.size()))) {
        return &ctor;
      }
    }
    return nullptr;
  }

  void setSingletonInstanceGetter(std::function<PhVariant()> func) {
    _singletonInstanceGetter = std::move(func);
  }

  PhVariant getInstance() const {
    if (_singletonInstanceGetter)
      return _singletonInstanceGetter();
    return PhVariant();
  }

  bool isSingleton() const { return _singletonInstanceGetter != nullptr; }

  void setEnumInfo(PhEnumInfo *enumInfo) { _enumInfo = enumInfo; }
  PhEnumInfo *getEnumInfo() const { return _enumInfo; }
  bool isEnum() const { return _enumInfo != nullptr; }

  void addInnerEnum(std::string_view name, PhEnumInfo *enumInfo) {
    _innerEnums[std::string(name)] = enumInfo;
    enumInfo->setParentType(this);
  }

  PhEnumInfo *getInnerEnum(std::string_view name) const {
    auto it = _innerEnums.find(std::string(name));
    return it != _innerEnums.end() ? it->second : nullptr;
  }

  std::vector<PhEnumInfo *> getInnerEnums() const {
    std::vector<PhEnumInfo *> result;
    for (const auto &[name, info] : _innerEnums) {
      result.push_back(info);
    }
    return result;
  }

  template <PhVariantContainer Container>
  PhVariant create(const Container &args) {
    if (_isAbstract) {
      return PhVariant();
    }

    std::vector<PhVariant> vec;
    if constexpr (std::ranges::sized_range<Container>) {
      vec.reserve(std::ranges::size(args));
    }
    std::ranges::copy(args, std::back_inserter(vec));

    return createImpl(std::span<const PhVariant>(vec));
  }

  PhVariant create(std::initializer_list<PhVariant> args) {
    if (_isAbstract) {
      return PhVariant();
    }
    return createImpl(std::span<const PhVariant>(args.begin(), args.end()));
  }

  PhVariant create() { return createImpl(std::span<const PhVariant>{}); }

  void addProperty(PhPropertyInfo &&prop) {
    _properties.push_back(std::move(prop));
    rebuildPropertyMap();
  }

  PhPropertyInfo *getProperty(std::string_view name) {
    if (auto it = _propertyMap.find(std::string(name));
        it != _propertyMap.end()) {
      return it->second;
    }
    return nullptr;
  }

  std::span<const PhPropertyInfo> getProperties() const { return _properties; }

  PhVariant getPropertyValue(void *obj, std::string_view name) {
    if (auto *prop = getProperty(name)) {
      return prop->getValue(obj);
    }
    return PhVariant();
  }

  template <typename T>
    requires std::convertible_to<T, PhVariant>
  bool setPropertyValue(void *obj, std::string_view name, T &&value) {
    if (auto *prop = getProperty(name)) {
      return prop->setValue(obj, PhVariant(std::forward<T>(value)));
    }
    return false;
  }

  void addMethod(PhMethodInfo &&method) {
    _methods.push_back(std::move(method));
    rebuildMethodMap();
  }

  PhMethodInfo *getMethod(std::string_view name) {
    if (auto it = _methodMap.find(std::string(name)); it != _methodMap.end()) {
      return it->second;
    }
    return nullptr;
  }

  std::span<const PhMethodInfo> getMethods() const { return _methods; }

  template <PhVariantContainer Container>
  PhVariant invoke(std::string_view methodName, void *obj,
                   const Container &args) {
    if (auto *method = getMethod(methodName)) {
      std::vector<PhVariant> vec;
      if constexpr (std::ranges::sized_range<Container>) {
        vec.reserve(std::ranges::size(args));
      }
      std::ranges::copy(args, std::back_inserter(vec));
      return method->call(obj, std::span<const PhVariant>(vec));
    }
    return PhVariant();
  }

  PhVariant invoke(std::string_view methodName, void *obj,
                   std::initializer_list<PhVariant> args) {
    if (auto *method = getMethod(methodName)) {
      return method->call(obj,
                          std::span<const PhVariant>(args.begin(), args.end()));
    }
    return PhVariant();
  }

  PhVariant invoke(std::string_view methodName, void *obj) {
    if (auto *method = getMethod(methodName)) {
      return method->call(obj, std::span<const PhVariant>{});
    }
    return PhVariant();
  }

  bool hasMethod(std::string_view name) const {
    return _methodMap.find(std::string(name)) != _methodMap.end();
  }

  void addBaseClass(PhBaseClassInfo &&base) {
    _baseClasses.push_back(std::move(base));
  }

  std::span<const PhBaseClassInfo> getBaseClasses() const {
    return _baseClasses;
  }

  bool isDerivedFrom(const PhTypeInfo *base) const {
    if (this == base)
      return true;

    for (const auto &baseInfo : _baseClasses) {
      if (baseInfo.type == base)
        return true;
      if (baseInfo.type && baseInfo.type->isDerivedFrom(base)) {
        return true;
      }
    }
    return false;
  }

  void *castTo(void *obj, const PhTypeInfo *targetType) const {
    if (this == targetType)
      return obj;

    for (const auto &baseInfo : _baseClasses) {
      if (baseInfo.type == targetType && baseInfo.castFunc) {
        return baseInfo.castFunc(obj);
      }
      if (baseInfo.type) {
        void *basePart = baseInfo.castFunc ? baseInfo.castFunc(obj) : obj;
        if (void *result = baseInfo.type->castTo(basePart, targetType)) {
          return result;
        }
      }
    }
    return nullptr;
  }

  void addMetadata(std::string_view key, PhVariant value) {
    _metadata[std::string(key)] = std::move(value);
  }

  PhVariant getMetadata(std::string_view key) const {
    if (auto it = _metadata.find(std::string(key)); it != _metadata.end()) {
      return it->second;
    }
    return PhVariant();
  }

  bool hasMetadata(std::string_view key) const {
    return _metadata.find(std::string(key)) != _metadata.end();
  }

  const std::unordered_map<std::string, PhVariant> &getAllMetadata() const {
    return _metadata;
  }
};
