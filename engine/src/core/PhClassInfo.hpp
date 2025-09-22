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

struct PhParameterInfo {
  std::string name;
  std::string typeName;
  PhVariant defaultValue;

  bool hasDefault() const { return defaultValue.isValid(); }
};

struct PhMethodInfo {
  std::string name;
  std::function<PhVariant(PhClass *, const std::vector<PhVariant> &)> invoker;
};

struct PhConstructorInfo {
  std::vector<PhParameterInfo> parameters;
  std::function<std::unique_ptr<PhClass>(const std::vector<PhVariant> &)>
      factory;

  size_t getMinArgs() const {
    size_t count = 0;
    for (const auto &param : parameters) {
      if (!param.hasDefault())
        count++;
    }
    return count;
  }

  size_t getMaxArgs() const { return parameters.size(); }

  bool acceptsArgCount(size_t count) const {
    return count >= getMinArgs() && count <= getMaxArgs();
  }

  // Apply default values for missing arguments
  std::vector<PhVariant>
  applyDefaults(const std::vector<PhVariant> &args) const {
    if (args.size() > parameters.size()) {
      throw std::runtime_error("Too many arguments");
    }

    std::vector<PhVariant> result = args;

    for (size_t i = args.size(); i < parameters.size(); ++i) {
      if (!parameters[i].hasDefault()) {
        throw std::runtime_error("Missing required parameter: " +
                                 parameters[i].name);
      }
      result.push_back(parameters[i].defaultValue);
    }

    return result;
  }

  // Resolve named arguments to positional
  std::vector<PhVariant> resolveNamedArgs(
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    std::vector<PhVariant> positionalArgs;

    for (const auto &param : parameters) {
      auto it = namedArgs.find(param.name);
      if (it != namedArgs.end()) {
        positionalArgs.push_back(it->second);
      } else if (param.hasDefault()) {
        positionalArgs.push_back(param.defaultValue);
      } else {
        throw std::runtime_error("Missing required parameter: " + param.name);
      }
    }

    return positionalArgs;
  }

  // Check if constructor can be called with given named arguments
  bool canConstructWithNamed(
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    for (const auto &param : parameters) {
      if (!param.hasDefault() &&
          namedArgs.find(param.name) == namedArgs.end()) {
        return false;
      }
    }
    return true;
  }
};

struct PhClassInfo {
  std::string_view name;
  std::function<const PhClassInfo *()> getBaseClassInfo;
  std::function<std::unique_ptr<PhClass>()> getSingletonInstance;

  std::vector<PhConstructorInfo> constructors;
  std::unordered_map<std::string, PhPropertyInfo> properties;
  std::unordered_map<std::string, PhMethodInfo> methods;
  std::vector<std::string> pure_virtual_methods;

  bool isSingleton() const { return getSingletonInstance != nullptr; }

  bool isAbstract() const {
    return !pure_virtual_methods.empty() && !isSingleton();
  }

  bool isInstantiable() const { return !constructors.empty() || isSingleton(); }

  const PhPropertyInfo *getProperty(const std::string &propName) const {
    auto it = properties.find(propName);
    return it != properties.end() ? &it->second : nullptr;
  }

  const PhMethodInfo *getMethod(const std::string &methodName) const {
    auto it = methods.find(methodName);
    return it != methods.end() ? &it->second : nullptr;
  }

  // Find constructor by argument count
  const PhConstructorInfo *findConstructor(size_t arg_count) const {
    for (const auto &ctor : constructors) {
      if (ctor.acceptsArgCount(arg_count)) {
        return &ctor;
      }
    }
    return nullptr;
  }

  // Find constructor by named arguments
  const PhConstructorInfo *findConstructor(
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    for (const auto &ctor : constructors) {
      if (ctor.canConstructWithNamed(namedArgs)) {
        return &ctor;
      }
    }
    return nullptr;
  }

  // Find constructor by argument values
  const PhConstructorInfo *
  findConstructor(const std::vector<PhVariant> &args) const {
    for (const auto &ctor : constructors) {
      if (ctor.acceptsArgCount(args.size())) {
        return &ctor;
      }
    }
    return nullptr;
  }
};
