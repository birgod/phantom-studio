#pragma once

#include "PhApi.hpp"
#include "PhClassDB.hpp"
#include <string>
#include <string_view>
#include <vector>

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
  static PhPropertyBuilder<ClassName> &getPropertyBuilder() {                  \
    static PhPropertyBuilder<ClassName> builder;                               \
    return builder;                                                            \
  }                                                                            \
  static PhMethodBuilder<ClassName> &getMethodBuilder() {                      \
    static PhMethodBuilder<ClassName> builder;                                 \
    return builder;                                                            \
  }                                                                            \
  static PhVirtualMethodBuilder<ClassName> &getVirtualMethodBuilder() {        \
    static PhVirtualMethodBuilder<ClassName> builder;                          \
    return builder;                                                            \
  }                                                                            \
  static PhConstructorBuilder<ClassName> &getConstructorBuilder() {            \
    static PhConstructorBuilder<ClassName> builder;                            \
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
      ThisClass::getMethodBuilder().method(#MethodName, #__VA_ARGS__,          \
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
      ThisClass::getVirtualMethodBuilder().method(#MethodName, #__VA_ARGS__);  \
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
      ThisClass::getMethodBuilder().method(#MethodName, #__VA_ARGS__,          \
                                           &ThisClass::MethodName);            \
    }                                                                          \
  } s_methodReg_##MethodName;                                                  \
                                                                               \
public:

#define PH_CONSTRUCTOR(ClassName, ...)                                         \
  ClassName(__VA_ARGS__);                                                      \
                                                                               \
private:                                                                       \
  [[maybe_unused]] inline static const bool PH_CONCAT(s_ctorReg_,              \
                                                      __COUNTER__) = [] {      \
    ThisClass::getConstructorBuilder().add(#__VA_ARGS__);                      \
    return true;                                                               \
  }();                                                                         \
                                                                               \
public:

#define PH_EXPLICIT_CONSTRUCTOR(ClassName, ...)                                \
  explicit ClassName(__VA_ARGS__);                                             \
                                                                               \
private:                                                                       \
  [[maybe_unused]] inline static const bool PH_CONCAT(s_ctorReg_,              \
                                                      __COUNTER__) = [] {      \
    ThisClass::getConstructorBuilder().add(#__VA_ARGS__);                      \
    return true;                                                               \
  }();                                                                         \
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

#define PH_REGISTER_CLASS(ClassName)                                           \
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
      ClassName::s_classInfo = info;                                           \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }
