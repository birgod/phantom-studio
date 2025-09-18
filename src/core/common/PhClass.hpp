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

  // 純粋仮想関数
  virtual PhClassInfo *getClassInfo() const = 0;
  virtual std::string_view getClassName() const = 0;

  // Property access via reflection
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

  // Method invocation via reflection
  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {}) {
    auto info = getClassInfo();
    if (auto it = info->methods.find(name); it != info->methods.end()) {
      return it->second.invoker(this, args);
    }
    return PhVariant();
  }
};

// ==========================================
// MACRO DEFINITIONS - 自動登録システム
// ==========================================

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

// プロパティマクロ - 内部PhVariant、外部型安全版
#define PH_PROPERTY(Type, Name, DefaultVal)                                    \
  friend struct PropertyRegistrar_##Name;                                      \
                                                                               \
protected:                                                                     \
  PhVariant _##Name = DefaultVal;                                              \
                                                                               \
public:                                                                        \
  virtual Type get##Name() const { return _##Name.getValue<Type>(); }          \
  virtual void set##Name(const Type &value) { _##Name = value; }               \
  /* PhVariant版アクセサ（リフレクション用） */                                \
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

// メソッドマクロ - 統一版（デフォルト引数対応）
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

// Class registration macro - 完全自動
#define PH_REGISTER_CLASS(ClassName)                                           \
  namespace {                                                                  \
  struct PhClassRegistrar_##ClassName {                                        \
    PhClassRegistrar_##ClassName() {                                           \
      auto info = new PhClassInfo();                                           \
      info->name = #ClassName;                                                 \
      info->factory = []() -> std::unique_ptr<PhClass> {                       \
        return std::make_unique<ClassName>();                                  \
      };                                                                       \
                                                                               \
      /* すべての登録済みプロパティとメソッドを自動的にビルド */               \
      ClassName::getPropertyBuilder().build(info);                             \
      ClassName::getMethodBuilder().build(info);                               \
                                                                               \
      ClassName::s_classInfo = info;                                           \
                                                                               \
      /* PhClassDBに登録 */                                                    \
      PhClassDB::getInstance().registerClass(#ClassName, info);                \
    }                                                                          \
  };                                                                           \
  static PhClassRegistrar_##ClassName s_registrar_##ClassName;                 \
  }
