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

// Represents an invokable method.
struct PhMethodInfo {
  std::string name;
  std::function<PhVariant(PhClass *, const std::vector<PhVariant> &)> invoker;
};

struct PhClassInfo {
  std::string_view name;
  std::function<const PhClassInfo *()>
      getBaseClassInfo; // Lazily gets base info
  std::function<std::unique_ptr<PhClass>(const std::vector<PhVariant> &)>
      factory;

  // Implemented properties, mapped by name.
  std::unordered_map<std::string, PhPropertyInfo> properties;
  // Implemented invokable methods, mapped by name.
  std::unordered_map<std::string, PhMethodInfo> methods;
  // Names of pure virtual methods for external tool integration.
  std::vector<std::string> pure_virtual_methods;

  const PhPropertyInfo *getProperty(const std::string &propName) const {
    auto it = properties.find(propName);
    return it != properties.end() ? &it->second : nullptr;
  }

  const PhMethodInfo *getMethod(const std::string &methodName) const {
    auto it = methods.find(methodName);
    return it != methods.end() ? &it->second : nullptr;
  }
};
