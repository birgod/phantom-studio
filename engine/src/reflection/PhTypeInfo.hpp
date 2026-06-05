#pragma once

#include "PhApi.hpp"
#include "PhMethodInfo.hpp"
#include "PhPropertyInfo.hpp"
#include "PhSignalInfo.hpp"
#include "PhVariant.hpp"
#include <concepts>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

class PhConstructorInfo;
class PhBaseClassInfo;
class PhEnumInfo;
class PhContainerInfo;

template <typename T>
concept PhVariantContainer = requires(T t) {
  requires std::ranges::contiguous_range<T>;
  requires std::convertible_to<std::ranges::range_value_t<T>, PhVariant>;
};

class PH_API PhTypeInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  PhVariant createImpl(std::span<const PhVariant> args);

public:
  PhTypeInfo(std::string_view name, const std::type_info &typeInfo);
  ~PhTypeInfo();

  PhTypeInfo(const PhTypeInfo &) = delete;
  PhTypeInfo &operator=(const PhTypeInfo &) = delete;
  PhTypeInfo(PhTypeInfo &&) = delete;
  PhTypeInfo &operator=(PhTypeInfo &&) = delete;

  const std::string &getName() const;
  const std::type_info &getTypeInfo() const;
  std::type_index getTypeIndex() const;
  size_t getSize() const;
  size_t getAlignment() const;
  void setSize(size_t size);
  void setAlignment(size_t alignment);

  bool isCopyConstructible() const;
  bool isMoveConstructible() const;
  bool isAbstract() const;
  void setCopyConstructible(bool value);
  void setMoveConstructible(bool value);
  void setAbstract(bool value);

  void setContainerInfo(PhContainerInfo &&info);
  PhContainerInfo *getContainerInfo() const;
  bool isContainer() const;

  void addConstructor(PhConstructorInfo &&ctor);

  size_t getConstructorCount() const;
  const PhConstructorInfo *getConstructorAt(size_t index) const;
  PhConstructorInfo *getConstructorAt(size_t index);
  PhConstructorInfo *getConstructor(std::span<const PhVariant> args);
#ifndef PH_PLATFORM_WINDOWS
  std::span<const PhConstructorInfo> getConstructors() const;
#endif

  void setSingletonInstanceGetter(std::function<PhVariant()> func);
  PhVariant getInstance() const;
  bool isSingleton() const;

  void setEnumInfo(PhEnumInfo *enumInfo);
  PhEnumInfo *getEnumInfo() const;
  bool isEnum() const;
  void addInnerEnum(std::string_view name, PhEnumInfo *enumInfo);
  PhEnumInfo *getInnerEnum(std::string_view name) const;
  std::vector<PhEnumInfo *> getInnerEnums() const;

  template <PhVariantContainer Container>
  PhVariant create(const Container &args) {
    std::vector<PhVariant> vec;
    if constexpr (std::ranges::sized_range<Container>) {
      vec.reserve(std::ranges::size(args));
    }
    std::ranges::copy(args, std::back_inserter(vec));
    return createImpl(vec);
  }

  PhVariant create(std::initializer_list<PhVariant> args) {
    return createImpl({args.begin(), args.end()});
  }

  PhVariant create() { return createImpl({}); }

  void addProperty(PhPropertyInfo &&prop);
  PhPropertyInfo *getProperty(std::string_view name);

  // Find a property by name in this type or any base class. On success the
  // object pointer is adjusted to the property's declaring type via base casts.
  PhPropertyInfo *findProperty(std::string_view name, void *obj,
                               void **adjustedObj);

  size_t getPropertyCount() const;
  const PhPropertyInfo *getPropertyAt(size_t index) const;
  PhPropertyInfo *getPropertyAt(size_t index);
#ifndef PH_PLATFORM_WINDOWS
  std::span<const PhPropertyInfo> getProperties() const;
#endif

  PhVariant getPropertyValue(void *obj, std::string_view name);

  template <typename T>
    requires std::convertible_to<T, PhVariant>
  bool setPropertyValue(void *obj, std::string_view name, T &&value) {
    if (auto *prop = getProperty(name)) {
      return prop->setValue(obj, PhVariant(std::forward<T>(value)));
    }
    return false;
  }

  void addMethod(PhMethodInfo &&method);
  PhMethodInfo *getMethod(std::string_view name);
  bool hasMethod(std::string_view name) const;

  size_t getMethodCount() const;
  const PhMethodInfo *getMethodAt(size_t index) const;
  PhMethodInfo *getMethodAt(size_t index);
#ifndef PH_PLATFORM_WINDOWS
  std::span<const PhMethodInfo> getMethods() const;
#endif

  void addSignal(PhSignalInfo &&signal);
  PhSignalInfo *getSignal(std::string_view name);
  const PhSignalInfo *getSignal(std::string_view name) const;

  size_t getSignalCount() const;
  const PhSignalInfo *getSignalAt(size_t index) const;
  PhSignalInfo *getSignalAt(size_t index);
#ifndef PH_PLATFORM_WINDOWS
  std::span<const PhSignalInfo> getSignals() const;
#endif

  template <PhVariantContainer Container>
  PhVariant invoke(std::string_view methodName, void *obj,
                   const Container &args) {
    if (auto *method = getMethod(methodName)) {
      std::vector<PhVariant> vec;
      if constexpr (std::ranges::sized_range<Container>) {
        vec.reserve(std::ranges::size(args));
      }
      std::ranges::copy(args, std::back_inserter(vec));
      return method->call(obj, vec);
    }
    return PhVariant();
  }

  PhVariant invoke(std::string_view methodName, void *obj,
                   std::initializer_list<PhVariant> args) {
    if (auto *method = getMethod(methodName)) {
      return method->call(obj, std::span<const PhVariant>(args));
    }
    return PhVariant();
  }

  PhVariant invoke(std::string_view methodName, void *obj) {
    if (auto *method = getMethod(methodName)) {
      return method->call(obj, {});
    }
    return PhVariant();
  }

  void addBaseClass(PhBaseClassInfo &&base);

  size_t getBaseClassCount() const;
  const PhBaseClassInfo *getBaseClassAt(size_t index) const;
  PhBaseClassInfo *getBaseClassAt(size_t index);
#ifndef PH_PLATFORM_WINDOWS
  std::span<const PhBaseClassInfo> getBaseClasses() const;
#endif

  bool isDerivedFrom(const PhTypeInfo *base) const;
  void *castTo(void *obj, const PhTypeInfo *targetType) const;

  void addMetadata(std::string_view key, PhVariant value);
  PhVariant getMetadata(std::string_view key) const;
  bool hasMetadata(std::string_view key) const;
  const std::unordered_map<std::string, PhVariant> &getAllMetadata() const;
};
