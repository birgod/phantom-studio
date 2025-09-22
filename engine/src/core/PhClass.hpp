#pragma once

#include "PhApi.hpp"
#include "PhClassDB.hpp"
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// --- Builder Classes ---
// These are header-only templates, no export needed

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
    for (auto &b : builders)
      b(info);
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

template <typename ClassType> class VirtualMethodBuilder {
public:
  std::vector<std::function<void(PhClassInfo *)>> builders;
  VirtualMethodBuilder &method(const std::string &name) {
    builders.push_back(
        [=](PhClassInfo *info) { info->pure_virtual_methods.push_back(name); });
    return *this;
  }
  void build(PhClassInfo *info) {
    for (auto &b : builders)
      b(info);
  }
};

template <typename ClassType> class ConstructorBuilder {
public:
  std::vector<PhConstructorInfo> constructors;

  // Add constructor with parameter info
  void addConstructor(PhConstructorInfo info) {
    constructors.push_back(std::move(info));
  }

  // Build into PhClassInfo
  void build(PhClassInfo *info) {
    info->constructors = std::move(constructors);
  }
};

// --- PhClass Base Class ---

class PH_API PhClass {
public:
  virtual ~PhClass() = default;

  static PhClassInfo *getStaticClassInfo() { return nullptr; }

  virtual PhClassInfo *getClassInfo() const = 0;
  virtual std::string_view getClassName() const = 0;

  void setProperty(const std::string &name, const PhVariant &value);
  PhVariant getProperty(const std::string &name) const;
  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {});
};

// --- Core Macros ---

#define PH_CLASS(ClassName, ParentClass)                                       \
public:                                                                        \
  using ThisClass = ClassName;                                                 \
  using BaseClass = ParentClass;                                               \
  static inline PhClassInfo *s_classInfo = nullptr;                            \
  static PhClassInfo *getStaticClassInfo() { return s_classInfo; }             \
  virtual PhClassInfo *getClassInfo() const override { return s_classInfo; }   \
  virtual std::string_view getClassName() const override {                     \
    return #ClassName;                                                         \
  }                                                                            \
  static PropertyBuilder<ClassName> &getPropertyBuilder() {                    \
    static PropertyBuilder<ClassName> builder;                                 \
    return builder;                                                            \
  }                                                                            \
  static MethodBuilder<ClassName> &getMethodBuilder() {                        \
    static MethodBuilder<ClassName> builder;                                   \
    return builder;                                                            \
  }                                                                            \
  static VirtualMethodBuilder<ClassName> &getVirtualMethodBuilder() {          \
    static VirtualMethodBuilder<ClassName> builder;                            \
    return builder;                                                            \
  }                                                                            \
  static ConstructorBuilder<ClassName> &getConstructorBuilder() {              \
    static ConstructorBuilder<ClassName> builder;                              \
    return builder;                                                            \
  }                                                                            \
                                                                               \
private:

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

#define PH_PURE_VIRTUAL_METHOD(RetType, MethodName, ...)                       \
public:                                                                        \
  virtual RetType MethodName(__VA_ARGS__) = 0;                                 \
                                                                               \
private:                                                                       \
  inline static struct VirtualMethodRegistrar_##MethodName {                   \
    VirtualMethodRegistrar_##MethodName() {                                    \
      ThisClass::getVirtualMethodBuilder().method(#MethodName);                \
    }                                                                          \
  } s_vMethodReg_##MethodName;                                                 \
                                                                               \
public:

#define PH_METHOD_OVERRIDE(RetType, MethodName, ...)                           \
public:                                                                        \
  RetType MethodName(__VA_ARGS__) override;                                    \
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

#define PH_SINGLETON_CLASS(ClassName, ParentClass)                             \
  PH_CLASS(ClassName, ParentClass)                                             \
public:                                                                        \
  PH_API static ClassName &getInstance();                                      \
  ClassName(const ClassName &) = delete;                                       \
  ClassName &operator=(const ClassName &) = delete;                            \
                                                                               \
private:                                                                       \
  friend struct PhClassRegistrar_##ClassName;

// --- Factory Helpers (header-only) ---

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

#define PH_REGISTER_CLASS(ClassName, ...)                                      \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->getBaseClassInfo = []() {                                          \
        return ClassName::BaseClass::getStaticClassInfo();                     \
      };                                                                       \
      /* Single constructor for backward compatibility */                      \
      PhConstructorInfo ctor;                                                  \
      ctor.factory =                                                           \
          [](const std::vector<PhVariant> &args) -> std::unique_ptr<PhClass> { \
        return ArgsHelper<__VA_ARGS__>::template create<ClassName>(args);      \
      };                                                                       \
      info->constructors.push_back(ctor);                                      \
                                                                               \
      ClassName::getVirtualMethodBuilder().build(info);                        \
      ClassName::getPropertyBuilder().build(info);                             \
      ClassName::getMethodBuilder().build(info);                               \
      ClassName::getConstructorBuilder().build(info);                          \
      ClassName::s_classInfo = info;                                           \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }

#define PH_REGISTER_ABSTRACT_CLASS(ClassName)                                  \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->getBaseClassInfo = []() {                                          \
        return ClassName::BaseClass::getStaticClassInfo();                     \
      };                                                                       \
      ClassName::getVirtualMethodBuilder().build(info);                        \
      ClassName::getPropertyBuilder().build(info);                             \
      ClassName::getMethodBuilder().build(info);                               \
      ClassName::getConstructorBuilder().build(info);                          \
      ClassName::s_classInfo = info;                                           \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }

#define PH_REGISTER_SINGLETON_CLASS(ClassName)                                 \
  ClassName &ClassName::getInstance() {                                        \
    static ClassName instance;                                                 \
    return instance;                                                           \
  }                                                                            \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->getBaseClassInfo = []() {                                          \
        return ClassName::BaseClass::getStaticClassInfo();                     \
      };                                                                       \
      info->getSingletonInstance = []() -> std::unique_ptr<PhClass> {          \
        auto deleter = [](PhClass *p) { /* Do nothing */ };                    \
        return std::unique_ptr<PhClass>(                                       \
            std::unique_ptr<PhClass, decltype(deleter)>(                       \
                &ClassName::getInstance(), deleter)                            \
                .release());                                                   \
      };                                                                       \
      ClassName::getVirtualMethodBuilder().build(info);                        \
      ClassName::getPropertyBuilder().build(info);                             \
      ClassName::getMethodBuilder().build(info);                               \
      ClassName::getConstructorBuilder().build(info);                          \
      ClassName::s_classInfo = info;                                           \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }
