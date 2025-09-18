#pragma once

#include "PhClassDB.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

template <typename ClassType> class PropertyBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;

  PropertyBuilder &property(const std::string &name,
                            PhVariant ClassType::*member,
                            void (ClassType::*setter)(const PhVariant &),
                            const PhVariant &(ClassType::*getter)() const) {
    builders.push_back([=](PhClassInfo *info) {
      PhPropertyInfo prop;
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
    for (auto &builder : builders) {
      builder(info);
    }
  }
};

template <typename ClassType> class MethodBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;

  template <typename R, typename... Args>
  MethodBuilder &method(const std::string &name,
                        R (ClassType::*method)(Args...)) {
    builders.push_back([=](PhClassInfo *info) {
      PhMethodInfo mInfo;
      mInfo.name = name;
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
  template <typename R, typename... Args, size_t... Is>
  static PhVariant invokeMethod(ClassType *obj, R (ClassType::*method)(Args...),
                                const std::vector<PhVariant> &args,
                                std::index_sequence<Is...>) {
    if constexpr (std::is_void_v<R>) {
      (obj->*method)(args[Is].getValue<Args>()...);
      return PhVariant();
    } else {
      return PhVariant((obj->*method)(args[Is].getValue<Args>()...));
    }
  }

public:
  void build(PhClassInfo *info) {
    for (auto &builder : builders) {
      builder(info);
    }
  }
};

class PhClass {
public:
  virtual ~PhClass() = default;

  virtual PhClassInfo *getClassInfo() const = 0;
  virtual std::string_view getClassName() const = 0;

  void setProperty(const std::string &name, const PhVariant &value) {
    auto info = getClassInfo();
    if (auto it = info->properties.find(name); it != info->properties.end()) {
      it->second.setter(this, value);
    }
  }

  PhVariant getProperty(const std::string &name) const {
    auto info = getClassInfo();
    if (auto it = info->properties.find(name); it != info->properties.end()) {
      return it->second.getter(this);
    }
    return PhVariant();
  }

  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {}) {
    auto info = getClassInfo();
    if (auto it = info->methods.find(name); it != info->methods.end()) {
      return it->second.invoker(this, args);
    }
    return PhVariant();
  }
};

// Class declaration macro
#define PH_CLASS(ClassName, ParentClass)                                       \
public:                                                                        \
  using ThisClass = ClassName;                                                 \
  using BaseClass = ParentClass;                                               \
  static inline PhClassInfo *s_classInfo = nullptr;                            \
                                                                               \
  static PhClassInfo *getStaticClassInfo() { return s_classInfo; }             \
                                                                               \
  virtual PhClassInfo *getClassInfo() const override { return s_classInfo; }   \
                                                                               \
  virtual std::string_view getClassName() const override {                     \
    return #ClassName;                                                         \
  }                                                                            \
                                                                               \
  static PropertyBuilder<ClassName> &getPropertyBuilder() {                    \
    static PropertyBuilder<ClassName> builder;                                 \
    return builder;                                                            \
  }                                                                            \
                                                                               \
  static MethodBuilder<ClassName> &getMethodBuilder() {                        \
    static MethodBuilder<ClassName> builder;                                   \
    return builder;                                                            \
  }                                                                            \
                                                                               \
private:

// Property macro
#define PH_PROPERTY(Type, Name, DefaultVal)                                    \
  friend struct PropertyRegistrar_##Name;                                      \
                                                                               \
protected:                                                                     \
  PhVariant _##Name = DefaultVal;                                              \
                                                                               \
public:                                                                        \
  virtual Type get##Name() const { return _##Name.getValue<Type>(); }          \
  virtual void set##Name(const Type &value) { _##Name = value; }               \
  const PhVariant &get##Name##Variant() const { return _##Name; }              \
  void set##Name##Variant(const PhVariant &value) { _##Name = value; }         \
                                                                               \
private:                                                                       \
  inline static struct PropertyRegistrar_##Name {                              \
    PropertyRegistrar_##Name() {                                               \
      ThisClass::getPropertyBuilder().property(                                \
          #Name, &ThisClass::_##Name, &ThisClass::set##Name##Variant,          \
          &ThisClass::get##Name##Variant);                                     \
    }                                                                          \
  } s_propReg_##Name;                                                          \
                                                                               \
public:

// Method macro
#define PH_METHOD(RetType, MethodName, ...)                                    \
public:                                                                        \
  RetType MethodName(__VA_ARGS__);                                             \
                                                                               \
private:                                                                       \
  inline static struct MethodRegistrar_##MethodName {                          \
    MethodRegistrar_##MethodName() {                                           \
      ThisClass::getMethodBuilder().method(#MethodName,                        \
                                           &ThisClass::MethodName);            \
    }                                                                          \
  } s_methodReg_##MethodName;                                                  \
                                                                               \
public:

// Helper for creating objects with arguments
template <typename T, typename... Args, size_t... Is>
std::unique_ptr<PhClass> createWithArgs(const std::vector<PhVariant> &args,
                                        std::index_sequence<Is...>) {
  return std::make_unique<T>(args[Is].getValue<Args>()...);
}

// Register class without constructor arguments
#define PH_REGISTER_CLASS(ClassName)                                           \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->factory =                                                          \
          [](const std::vector<PhVariant> &args) -> std::unique_ptr<PhClass> { \
        if (!args.empty()) {                                                   \
          throw std::runtime_error(#ClassName                                  \
                                   " does not accept constructor arguments");  \
        }                                                                      \
        return std::make_unique<ClassName>();                                  \
      };                                                                       \
                                                                               \
      ClassName::getPropertyBuilder().build(info);                             \
      ClassName::getMethodBuilder().build(info);                               \
                                                                               \
      ClassName::s_classInfo = info;                                           \
                                                                               \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }

// Register class with constructor arguments
#define PH_REGISTER_CLASS_WITH_ARGS(ClassName, ...)                            \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->factory =                                                          \
          [](const std::vector<PhVariant> &args) -> std::unique_ptr<PhClass> { \
        constexpr size_t expectedArgs =                                        \
            std::tuple_size_v<std::tuple<__VA_ARGS__>>;                        \
        if (args.size() != expectedArgs) {                                     \
          throw std::runtime_error(                                            \
              #ClassName " expects " + std::to_string(expectedArgs) +          \
              " constructor arguments, got " + std::to_string(args.size()));   \
        }                                                                      \
        return createWithArgs<ClassName, __VA_ARGS__>(                         \
            args, std::make_index_sequence<expectedArgs>{});                   \
      };                                                                       \
                                                                               \
      ClassName::getPropertyBuilder().build(info);                             \
      ClassName::getMethodBuilder().build(info);                               \
                                                                               \
      ClassName::s_classInfo = info;                                           \
                                                                               \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }

// Auto version
#define PH_REGISTER_CLASS_AUTO(ClassName, ...)                                 \
  PH_REGISTER_CLASS_WITH_ARGS(ClassName, ##__VA_ARGS__)
