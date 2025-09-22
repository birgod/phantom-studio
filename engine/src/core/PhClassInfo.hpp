// PhClassInfo.hpp - Updated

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

// Parameter parser utility
class PH_API PhParameterInfoParser {
public:
  static std::vector<PhParameterInfo> parse(const std::string &parametersStr);
  static PhParameterInfo parseOne(const std::string &paramStr);

private:
  static PhVariant parseDefaultValue(const std::string &str);
  static std::vector<std::string> splitByComma(const std::string &str);
  static size_t findEquals(const std::string &str);
  static void parseTypeAndName(const std::string &decl, std::string &typeName,
                               std::string &name);
  static std::string trim(const std::string &str);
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

  const PhConstructorInfo *findConstructor(size_t arg_count) const {
    for (const auto &ctor : constructors) {
      if (ctor.acceptsArgCount(arg_count)) {
        return &ctor;
      }
    }
    return nullptr;
  }

  const PhConstructorInfo *findConstructor(
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    for (const auto &ctor : constructors) {
      if (ctor.canConstructWithNamed(namedArgs)) {
        return &ctor;
      }
    }
    return nullptr;
  }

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
