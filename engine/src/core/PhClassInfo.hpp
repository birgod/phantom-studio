#pragma once

#include "PhVariant.hpp"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class PhClass;

struct PhPropertyInfoOld {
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

struct PhMethodInfoOld {
  std::string name;
  std::vector<PhParameterInfo> parameters;
  std::function<PhVariant(PhClass *, const std::vector<PhVariant> &)> invoker;
};

struct PhConstructorInfoOld {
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

  std::vector<PhConstructorInfoOld> constructors;

  std::unordered_map<std::string, PhPropertyInfoOld> properties;
  std::unordered_map<std::string, PhMethodInfoOld> methods;
  std::vector<std::string> pureVirtualMethods;

  bool isSingleton() const { return getSingletonInstance != nullptr; }

  bool isAbstract() const {
    return !pureVirtualMethods.empty() && !isSingleton();
  }

  bool isInstantiable() const { return !constructors.empty() || isSingleton(); }

  const PhPropertyInfoOld *getProperty(const std::string &propName) const {
    auto it = properties.find(propName);
    return it != properties.end() ? &it->second : nullptr;
  }

  const PhMethodInfoOld *getMethod(const std::string &methodName) const {
    auto it = methods.find(methodName);
    return it != methods.end() ? &it->second : nullptr;
  }

  const PhConstructorInfoOld *findConstructor(size_t arg_count) const {
    for (const auto &ctor : constructors) {
      if (ctor.acceptsArgCount(arg_count)) {
        return &ctor;
      }
    }
    return nullptr;
  }

  const PhConstructorInfoOld *findConstructor(
      const std::unordered_map<std::string, PhVariant> &namedArgs) const {
    for (const auto &ctor : constructors) {
      if (ctor.canConstructWithNamed(namedArgs)) {
        return &ctor;
      }
    }
    return nullptr;
  }

  const PhConstructorInfoOld *
  findConstructor(const std::vector<PhVariant> &args) const {
    for (const auto &ctor : constructors) {
      if (ctor.acceptsArgCount(args.size())) {
        return &ctor;
      }
    }
    return nullptr;
  }
};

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

template <typename ClassType> class PhPropertyBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;
  PhPropertyBuilder &property(const std::string &name,
                              PhVariant ClassType::*member,
                              void (ClassType::*setter)(const PhVariant &),
                              const PhVariant &(ClassType::*getter)() const) {
    builders.push_back([=](PhClassInfo *info) {
      PhPropertyInfoOld prop;
      prop.name = name;
      prop.setter = [setter](PhClass *obj, const PhVariant &value) {
        (static_cast<ClassType *>(obj)->*setter)(value);
      };
      prop.getter = [getter](const PhClass *obj) -> PhVariant {
        return (static_cast<const ClassType *>(obj)->*getter)();
      };
      info->properties[name] = prop;
    });
    return *this;
  }
  void build(PhClassInfo *info) {
    for (auto &b : builders)
      b(info);
  }
};

template <typename ClassType> class PhMethodBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;
  template <typename R, typename... Args>
  PhMethodBuilder &method(const std::string &name, const char *paramsStr,
                          R (ClassType::*method)(Args...)) {
    builders.push_back([=](PhClassInfo *info) {
      PhMethodInfoOld mInfo;
      mInfo.name = name;
      mInfo.parameters = PhParameterInfoParser::parse(paramsStr);
      mInfo.invoker =
          [method](PhClass *obj,
                   const std::vector<PhVariant> &args) -> PhVariant {
        return invokeMethod(static_cast<ClassType *>(obj), method, args,
                            std::index_sequence_for<Args...>{});
      };
      info->methods[name] = mInfo;
    });
    return *this;
  }

private:
  // Helper to convert PhVariant to the correct argument type.
  template <typename T> struct ArgumentConverter {
    // Default case: use getValue for basic types.
    static T convert(const PhVariant &v) { return v.template getValue<T>(); }
  };

  // Specialization for shared_ptr to PhClass derivatives.
  template <PhClassDerived T> struct ArgumentConverter<std::shared_ptr<T>> {
    // Use getAs for safe downcasting.
    static std::shared_ptr<T> convert(const PhVariant &v) {
      auto ptr = v.template getAs<T>();
      if (!ptr) {
        // Provides a more informative error message if the cast fails.
        throw std::runtime_error(
            "Argument type mismatch: could not cast PhClass object to the "
            "required derived type.");
      }
      return ptr;
    }
  };

  template <typename R, typename... Args, size_t... Is>
  static PhVariant invokeMethod(ClassType *obj, R (ClassType::*method)(Args...),
                                const std::vector<PhVariant> &args,
                                std::index_sequence<Is...>) {
    if constexpr (std::is_void_v<R>) {
      // Use the ArgumentConverter to handle type conversions.
      (obj->*method)(
          ArgumentConverter<std::decay_t<Args>>::convert(args[Is])...);
      return PhVariant();
    } else {
      // Use the ArgumentConverter here as well.
      return PhVariant((obj->*method)(
          ArgumentConverter<std::decay_t<Args>>::convert(args[Is])...));
    }
  }

public:
  void build(PhClassInfo *info) {
    for (auto &b : builders)
      b(info);
  }
};

template <typename ClassType> class PhVirtualMethodBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;
  PhVirtualMethodBuilder &method(const std::string &name,
                                 const char *paramsStr) {
    builders.push_back(
        [=](PhClassInfo *info) { info->pureVirtualMethods.push_back(name); });
    return *this;
  }
  void build(PhClassInfo *info) {
    for (auto &b : builders)
      b(info);
  }
};

template <typename T, typename... Args, size_t... Is>
std::unique_ptr<PhClass> createWithArgs(const std::vector<PhVariant> &args,
                                        std::index_sequence<Is...>) {
  return std::make_unique<T>(
      args[Is].template getValue<std::decay_t<Args>>()...);
}

template <typename... Args> struct ArgsHelper {
  static constexpr size_t count = sizeof...(Args);
  template <typename T>
  static std::unique_ptr<PhClass> create(const std::vector<PhVariant> &args) {
    if (args.size() != count) {
      throw std::runtime_error(
          "Mismatched constructor argument count for class " +
          std::string(typeid(T).name()) + ". Expected " +
          std::to_string(count) + ", got " + std::to_string(args.size()));
    }
    return createWithArgs<T, Args...>(args, std::make_index_sequence<count>{});
  }
};

template <> struct ArgsHelper<> {
  static constexpr size_t count = 0;
  template <typename T>
  static std::unique_ptr<PhClass> create(const std::vector<PhVariant> &args) {
    if (!args.empty()) {
      throw std::runtime_error(
          "Mismatched constructor argument count for class " +
          std::string(typeid(T).name()) + ". Expected 0, got " +
          std::to_string(args.size()));
    }
    return std::make_unique<T>();
  }
};

template <typename ClassType> class PhConstructorBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;

  template <typename... Args> PhConstructorBuilder &add(const char *paramsStr) {
    builders.push_back([=](PhClassInfo *info) {
      PhConstructorInfoOld ctorInfo;
      ctorInfo.parameters = PhParameterInfoParser::parse(paramsStr);
      ctorInfo.factory =
          [](const std::vector<PhVariant> &args) -> std::unique_ptr<PhClass> {
        return ArgsHelper<Args...>::template create<ClassType>(args);
      };
      info->constructors.push_back(std::move(ctorInfo));
    });
    return *this;
  }

  void build(PhClassInfo *info) {
    for (auto &b : builders)
      b(info);
  }
};
