#pragma once

#include "PhApi.hpp"
#include "PhClassInfo.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class PhClass;

class PH_API PhClassDB {
public:
  static PH_API PhClassDB &getInstance();

  PhClassDB(const PhClassDB &) = delete;
  PhClassDB &operator=(const PhClassDB &) = delete;
  PhClassDB(PhClassDB &&) = delete;
  PhClassDB &operator=(PhClassDB &&) = delete;

  void registerClass(const std::string &name, PhClassInfo *info);

  // Universal create without arguments
  std::unique_ptr<PhClass> create(const std::string &name) const {
    auto it = _classes.find(name);
    if (it != _classes.end()) {
      auto info = it->second;

      if (info->isSingleton()) {
        return info->getSingletonInstance();
      }

      if (auto ctor = info->findConstructor(0)) {
        return ctor->factory({});
      }
    }
    return nullptr;
  }

  // Universal create with variadic arguments
  template <typename... Args>
  std::unique_ptr<PhClass> create(const std::string &name,
                                  Args &&...args) const {
    auto it = _classes.find(name);
    if (it != _classes.end()) {
      auto info = it->second;

      if (info->isSingleton()) {
        return info->getSingletonInstance();
      }

      std::vector<PhVariant> variants;
      variants.reserve(sizeof...(Args));
      (variants.emplace_back(std::forward<Args>(args)), ...);

      if (auto ctor = info->findConstructor(variants)) {
        auto argsWithDefaults = ctor->applyDefaults(variants);
        return ctor->factory(argsWithDefaults);
      }
    }
    return nullptr;
  }

  // Create with named arguments
  std::unique_ptr<PhClass> createWithNamed(
      const std::string &name,
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    auto it = _classes.find(name);
    if (it != _classes.end()) {
      auto info = it->second;

      if (info->isSingleton()) {
        return info->getSingletonInstance();
      }

      if (auto ctor = info->findConstructor(namedArgs)) {
        auto args = ctor->resolveNamedArgs(namedArgs);
        return ctor->factory(args);
      }
    }
    return nullptr;
  }

  // Type-safe create without arguments
  template <typename T> std::unique_ptr<T> create() const {
    static_assert(std::is_base_of_v<PhClass, T>,
                  "T must be derived from PhClass");

    auto info = T::getStaticClassInfo();
    if (info && info->isSingleton()) {
      return std::unique_ptr<T>(
          static_cast<T *>(info->getSingletonInstance().release()));
    }

    auto obj = create(T::getStaticClassInfo()->name);
    return std::unique_ptr<T>(static_cast<T *>(obj.release()));
  }

  // Type-safe create with variadic arguments
  template <typename T, typename... Args>
  std::unique_ptr<T> create(Args &&...args) const {
    static_assert(std::is_base_of_v<PhClass, T>,
                  "T must be derived from PhClass");

    auto info = T::getStaticClassInfo();
    if (info && info->isSingleton()) {
      return std::unique_ptr<T>(
          static_cast<T *>(info->getSingletonInstance().release()));
    }

    if (info) {
      std::vector<PhVariant> variants;
      variants.reserve(sizeof...(Args));
      (variants.emplace_back(std::forward<Args>(args)), ...);

      if (auto ctor = info->findConstructor(variants)) {
        auto argsWithDefaults = ctor->applyDefaults(variants);
        auto obj = ctor->factory(argsWithDefaults);
        return std::unique_ptr<T>(static_cast<T *>(obj.release()));
      }
    }
    return nullptr;
  }

  // Type-safe create with named arguments
  template <typename T>
  std::unique_ptr<T> createWithNamed(
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    static_assert(std::is_base_of_v<PhClass, T>,
                  "T must be derived from PhClass");

    auto info = T::getStaticClassInfo();
    if (info && info->isSingleton()) {
      return std::unique_ptr<T>(
          static_cast<T *>(info->getSingletonInstance().release()));
    }

    if (info) {
      if (auto ctor = info->findConstructor(namedArgs)) {
        auto args = ctor->resolveNamedArgs(namedArgs);
        auto obj = ctor->factory(args);
        return std::unique_ptr<T>(static_cast<T *>(obj.release()));
      }
    }
    return nullptr;
  }

  const PhClassInfo *getClassInfo(const std::string &name) const;

  template <typename T> const PhClassInfo *getClassInfo() const {
    static_assert(std::is_base_of_v<PhClass, T>,
                  "T must be derived from PhClass");
    return T::getStaticClassInfo();
  }

  std::vector<std::string> getClassNames() const;

  bool hasClass(const std::string &name) const {
    return _classes.find(name) != _classes.end();
  }

  size_t getClassCount() const { return _classes.size(); }

private:
  PhClassDB() = default;
  std::unordered_map<std::string, PhClassInfo *> _classes;
};
