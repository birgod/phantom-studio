#pragma once

#include "PhVariant.hpp"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class PhClass;

struct PhPropertyInfo {
  std::string name;
  std::function<PhVariant(const PhClass *)> getter;
  std::function<void(PhClass *, const PhVariant &)> setter;
};

struct PhMethodInfo {
  std::string name;
  std::function<PhVariant(PhClass *, const std::vector<PhVariant> &)> invoker;
};

struct PhClassInfo {
  std::string_view name;
  std::function<const PhClassInfo *()> getBaseClassInfo;
  std::function<std::unique_ptr<PhClass>()> getSingletonInstance;
  std::function<std::unique_ptr<PhClass>(const std::vector<PhVariant> &)>
      factory;
  std::unordered_map<std::string, PhPropertyInfo> properties;
  std::unordered_map<std::string, PhMethodInfo> methods;
  std::vector<std::string> pure_virtual_methods;

  bool isSingleton() const { return getSingletonInstance != nullptr; }

  bool isAbstract() const {
    return !pure_virtual_methods.empty() && !isSingleton();
  }

  bool isInstantiable() const { return factory != nullptr || isSingleton(); }

  const PhPropertyInfo *getProperty(const std::string &propName) const {
    auto it = properties.find(propName);
    return it != properties.end() ? &it->second : nullptr;
  }

  const PhMethodInfo *getMethod(const std::string &methodName) const {
    auto it = methods.find(methodName);
    return it != methods.end() ? &it->second : nullptr;
  }
};
