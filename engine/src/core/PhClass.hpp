#pragma once

#include "PhClassDB.hpp"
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

  static PhClassInfo *getStaticClassInfo() { return nullptr; }

  virtual PhClassInfo *getClassInfo() const = 0;
  virtual std::string_view getClassName() const = 0;

  void setProperty(const std::string &name, const PhVariant &value) {
    const PhClassInfo *info = getClassInfo();
    while (info) {
      if (auto it = info->properties.find(name); it != info->properties.end()) {
        it->second.setter(this, value);
        return;
      }
      // Traverse up the inheritance chain.
      info = info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;
    }
  }

  PhVariant getProperty(const std::string &name) const {
    const PhClassInfo *info = getClassInfo();
    while (info) {
      if (auto it = info->properties.find(name); it != info->properties.end()) {
        return it->second.getter(this);
      }
      // Traverse up the inheritance chain.
      info = info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;
    }
    return PhVariant();
  }

  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {}) {
    const PhClassInfo *info = getClassInfo();
    while (info) {
      if (auto it = info->methods.find(name); it != info->methods.end()) {
        return it->second.invoker(this, args);
      }
      // Traverse up the inheritance chain.
      info = info->getBaseClassInfo ? info->getBaseClassInfo() : nullptr;
    }
    return PhVariant();
  }
};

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

#define PH_SINGLETON_CLASS(ClassName, ParentClass)                             \
  /* Inject reflection capabilities */                                         \
  PH_CLASS(ClassName, ParentClass)                                             \
public:                                                                        \
  /* Provide the static getInstance() method */                                \
  static ClassName &getInstance() {                                            \
    static ClassName instance;                                                 \
    return instance;                                                           \
  }                                                                            \
                                                                               \
  /* Forbid copying */                                                         \
  ClassName(const ClassName &) = delete;                                       \
  ClassName &operator=(const ClassName &) = delete;                            \
                                                                               \
private:                                                                       \
  /*                                                                           \
   * The private constructor is implicitly defined here.                       \
   * Any members declared after this macro without an access specifier         \
   * will be private by default.                                               \
   */                                                                          \
  friend struct PhClassRegistrar_##ClassName;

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

template <typename T, typename... Args, size_t... Is>
std::unique_ptr<PhClass> createWithArgs(const std::vector<PhVariant> &args,
                                        std::index_sequence<Is...>) {
  return std::make_unique<T>(args[Is].getValue<Args>()...);
}

template <typename... Args> struct ArgsHelper {
  static constexpr size_t count = sizeof...(Args);

  template <typename T>
  static std::unique_ptr<PhClass> create(const std::vector<PhVariant> &args) {
    if (args.size() != count) {
      throw std::runtime_error(
          std::string(typeid(T).name()) + " expects " + std::to_string(count) +
          " constructor arguments, got " + std::to_string(args.size()));
    }
    return createWithArgs<T, Args...>(args, std::make_index_sequence<count>{});
  }
};

template <> struct ArgsHelper<> {
  static constexpr size_t count = 0;

  template <typename T>
  static std::unique_ptr<PhClass> create(const std::vector<PhVariant> &args) {
    if (!args.empty()) {
      throw std::runtime_error(std::string(typeid(T).name()) +
                               " does not accept constructor arguments");
    }
    return std::make_unique<T>();
  }
};

#define PH_REGISTER_CLASS(ClassName, ...)                                      \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->factory =                                                          \
          [](const std::vector<PhVariant> &args) -> std::unique_ptr<PhClass> { \
        return ArgsHelper<__VA_ARGS__>::template create<ClassName>(args);      \
      };                                                                       \
      info->getBaseClassInfo = []() {                                          \
        return ClassName::BaseClass::getStaticClassInfo();                     \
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

#define PH_REGISTER_SINGLETON(ClassName)                                       \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->factory = nullptr; /* Singleton cannot be created via factory */   \
      info->getBaseClassInfo = []() {                                          \
        return ClassName::BaseClass::getStaticClassInfo();                     \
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
