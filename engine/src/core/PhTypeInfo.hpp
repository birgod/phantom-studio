#pragma once

#include "PhApi.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhMethodInfo.hpp"
#include "PhPropertyInfo.hpp"
#include "PhVariant.hpp"
#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

class PH_API PhTypeInfo {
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

public:
  PhTypeInfo(std::string_view name, std::type_index typeIndex)
      : _name(name), _typeIndex(typeIndex) {}

  // Basic info
  const std::string &getName() const { return _name; }
  std::type_index getTypeIndex() const { return _typeIndex; }
  size_t getSize() const { return _size; }
  size_t getAlignment() const { return _alignment; }

  void setSize(size_t size) { _size = size; }
  void setAlignment(size_t alignment) { _alignment = alignment; }

  // Type traits
  bool isCopyConstructible() const { return _isCopyConstructible; }
  bool isMoveConstructible() const { return _isMoveConstructible; }
  bool isAbstract() const { return _isAbstract; }

  void setCopyConstructible(bool value) { _isCopyConstructible = value; }
  void setMoveConstructible(bool value) { _isMoveConstructible = value; }
  void setAbstract(bool value) { _isAbstract = value; }

  // Constructor management
  void addConstructor(PhConstructorInfo &&ctor) {
    _constructors.push_back(std::move(ctor));
  }

  std::span<const PhConstructorInfo> getConstructors() const {
    return _constructors;
  }

  PhConstructorInfo *getConstructor(std::span<PhTypeInfo *> argTypes) {
    for (auto &ctor : _constructors) {
      if (ctor.matches(argTypes)) {
        return &ctor;
      }
    }
    return nullptr;
  }

  PhVariant create(std::span<PhVariant> args = {}) {
    if (_isAbstract) {
      return PhVariant();
    }

    std::vector<PhTypeInfo *> argTypes;
    argTypes.reserve(args.size());
    for (const auto &arg : args) {
      // TODO: Get type info from PhVariant
      argTypes.push_back(nullptr);
    }

    auto *ctor = getConstructor(argTypes);
    if (!ctor) {
      if (args.empty() && !_constructors.empty()) {
        return _constructors[0].construct(nullptr, 0);
      }
      return PhVariant();
    }

    return ctor->construct(const_cast<PhVariant *>(args.data()), args.size());
  }

  // Property management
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

  bool setPropertyValue(void *obj, std::string_view name,
                        const PhVariant &value) {
    if (auto *prop = getProperty(name)) {
      return prop->setValue(obj, value);
    }
    return false;
  }

  // Method management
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

  PhVariant invoke(std::string_view methodName, void *obj,
                   std::span<PhVariant> args) {
    if (auto *method = getMethod(methodName)) {
      return method->call(obj, args);
    }
    return PhVariant();
  }

  bool hasMethod(std::string_view name) const {
    return _methodMap.find(std::string(name)) != _methodMap.end();
  }

  // Base class management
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

  // Metadata management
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
