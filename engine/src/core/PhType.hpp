#pragma once

#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhTypeTraits.hpp"
#include "PhVariant.hpp"
#include <string_view>
#include <type_traits>
#include <utility>

// PhInstance<T> proxy class for convenient instance handling.
template <typename T> class PhInstance {
private:
  PhVariant _variant;
  std::shared_ptr<T> _ptr;

public:
  explicit PhInstance(PhVariant variant)
      : _variant(std::move(variant)), _ptr(_variant.getAs<T>()) {}

  std::shared_ptr<T> operator->() const { return _ptr; }
  T &operator*() const { return *_ptr; }
  explicit operator bool() const { return _ptr != nullptr; }
  T *get() const { return _ptr.get(); }
  const PhVariant &getVariant() const { return _variant; }
};

template <typename T> class PhType {
private:
  PhTypeInfo *_typeInfo;

  // --- New private helper function ---
  // Decides whether to use getValue or getAs based on the target type.
  template <typename TargetType>
  static auto getArgumentFromVariant(const PhVariant &v) {
    using DecayedType = std::decay_t<TargetType>;
    if constexpr (PhTypeTraits::SmartPointer<DecayedType>) {
      // For smart pointers, use getAs to get a shared_ptr<U>.
      using ContainedType = typename DecayedType::element_type;
      return v.template getAs<ContainedType>();
    } else {
      // For primitives and other value types, use getValue.
      return v.template getValue<DecayedType>();
    }
  }

  // --- Modified helpers below ---
  template <typename... Args, size_t... Is>
  static PhVariant constructHelper(PhVariant *args,
                                   std::index_sequence<Is...>) {
    // Use the new helper to correctly extract arguments.
    return PhVariant(
        std::make_shared<T>(getArgumentFromVariant<Args>(args[Is])...));
  }

  template <typename RetType, typename... Args, size_t... Is>
  static PhVariant invokeHelper(void *obj, auto method, PhVariant *args,
                                std::index_sequence<Is...>) {
    T *instance = static_cast<T *>(obj);
    if constexpr (std::is_void_v<RetType>) {
      (instance->*method)(getArgumentFromVariant<Args>(args[Is])...);
      return PhVariant();
    } else {
      return PhVariant(
          (instance->*method)(getArgumentFromVariant<Args>(args[Is])...));
    }
  }

  template <typename RetType, typename... Args, size_t... Is>
  static PhVariant invokeConstHelper(void *obj, auto method, PhVariant *args,
                                     std::index_sequence<Is...>) {
    const T *instance = static_cast<const T *>(obj);
    if constexpr (std::is_void_v<RetType>) {
      (instance->*method)(getArgumentFromVariant<Args>(args[Is])...);
      return PhVariant();
    } else {
      return PhVariant(
          (instance->*method)(getArgumentFromVariant<Args>(args[Is])...));
    }
  }

  template <typename E> class EnumBuilder {
    PhType &_parent;
    PhEnumInfo *_enumInfo;

  public:
    EnumBuilder(PhType &parent, std::string_view name) : _parent(parent) {
      using UnderlyingType = std::underlying_type_t<E>;
      _enumInfo = PhTypeRegistry::registerEnum<E>(name);
      parent._typeInfo->addInnerEnum(name, _enumInfo);
    }

    EnumBuilder &value(std::string_view name, E val) {
      _enumInfo->addValue(name, static_cast<int64_t>(val));
      return *this;
    }

    EnumBuilder &flags() {
      _enumInfo->setIsFlags(true);
      return *this;
    }

    PhType &end_enum() { return _parent; }
  };

public:
  explicit PhType(std::string_view name) {
    _typeInfo = PhTypeRegistry::registerType<T>(name);
    _typeInfo->setSize(sizeof(T));
    _typeInfo->setAlignment(alignof(T));

    if constexpr (std::is_copy_constructible_v<T>) {
      _typeInfo->setCopyConstructible(true);
    }
    if constexpr (std::is_move_constructible_v<T>) {
      _typeInfo->setMoveConstructible(true);
    }
    if constexpr (std::is_abstract_v<T>) {
      _typeInfo->setAbstract(true);
    }
  }

  template <typename... Args> PhType &constructor() {
    PhConstructorInfo ctorInfo;

    if constexpr (sizeof...(Args) > 0) {
      ctorInfo.setParameterTypes({std::type_index(
          typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>))...});
    }

    ctorInfo.setConstruct([](PhVariant *args, size_t) -> PhVariant {
      if constexpr (sizeof...(Args) == 0) {
        return PhVariant(std::make_shared<T>());
      } else {
        return constructHelper<Args...>(args,
                                        std::index_sequence_for<Args...>{});
      }
    });

    _typeInfo->addConstructor(std::move(ctorInfo));
    return *this;
  }

  template <typename E>
    requires std::is_enum_v<E>
  EnumBuilder<E> begin_enum(std::string_view name) {
    return EnumBuilder<E>(*this, name);
  }

  template <typename PropType>
  PhType &property(std::string_view name, PropType (T::*getter)() const,
                   void (T::*setter)(PropType)) {
    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<std::decay_t<PropType>>());

    propInfo.setGetter([getter](void *obj) -> PhVariant {
      if constexpr (std::is_enum_v<PropType>) {
        // Convert enum to underlying integer type
        auto value = (static_cast<T *>(obj)->*getter)();
        return PhVariant(static_cast<std::underlying_type_t<PropType>>(value));
      } else {
        return PhVariant((static_cast<T *>(obj)->*getter)());
      }
    });

    if (setter) {
      propInfo.setSetter([setter](void *obj, const PhVariant &value) {
        using ValueType = std::decay_t<PropType>;
        if constexpr (std::is_enum_v<ValueType>) {
          // Convert integer to enum
          auto enumValue = static_cast<ValueType>(value.toInt64());
          (static_cast<T *>(obj)->*setter)(enumValue);
        } else {
          (static_cast<T *>(obj)->*setter)(value.getValue<ValueType>());
        }
      });
    }

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  template <typename PropType>
  PhType &property(std::string_view name, PropType T::*memberPtr) {
    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<std::decay_t<PropType>>());

    propInfo.setGetter([memberPtr](void *obj) -> PhVariant {
      if constexpr (std::is_enum_v<PropType>) {
        auto value = static_cast<T *>(obj)->*memberPtr;
        return PhVariant(static_cast<std::underlying_type_t<PropType>>(value));
      } else {
        return PhVariant(static_cast<T *>(obj)->*memberPtr);
      }
    });

    propInfo.setSetter([memberPtr](void *obj, const PhVariant &value) {
      using ValueType = std::decay_t<PropType>;
      if constexpr (std::is_enum_v<ValueType>) {
        static_cast<T *>(obj)->*memberPtr =
            static_cast<ValueType>(value.toInt64());
      } else {
        static_cast<T *>(obj)->*memberPtr = value.getValue<ValueType>();
      }
    });

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  template <typename PropType>
  PhType &readonly_property(std::string_view name,
                            PropType (T::*getter)() const) {
    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<std::decay_t<PropType>>());

    propInfo.setGetter([getter](void *obj) -> PhVariant {
      if constexpr (std::is_enum_v<PropType>) {
        auto value = (static_cast<const T *>(obj)->*getter)();
        return PhVariant(static_cast<std::underlying_type_t<PropType>>(value));
      } else {
        return PhVariant((static_cast<const T *>(obj)->*getter)());
      }
    });

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  template <typename RetType, typename... Args>
  PhType &method(std::string_view name, RetType (T::*methodPtr)(Args...)) {
    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnType(
        PhTypeRegistry::getType<PhTypeTraits::get_reflected_type_t<RetType>>());
    methodInfo.setConst(false);
    methodInfo.setStatic(false);

    if constexpr (sizeof...(Args) > 0) {
      methodInfo.setParameterTypes({PhTypeRegistry::getType<
          PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>>()...});
    }

    methodInfo.setInvoke([methodPtr](void *obj, PhVariant *args,
                                     size_t) -> PhVariant {
      return invokeHelper<RetType, Args...>(obj, methodPtr, args,
                                            std::index_sequence_for<Args...>{});
    });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  template <typename RetType, typename... Args>
  PhType &method(std::string_view name,
                 RetType (T::*methodPtr)(Args...) const) {
    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnType(
        PhTypeRegistry::getType<PhTypeTraits::get_reflected_type_t<RetType>>());
    methodInfo.setConst(true);
    methodInfo.setStatic(false);

    if constexpr (sizeof...(Args) > 0) {
      methodInfo.setParameterTypes({PhTypeRegistry::getType<
          PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>>()...});
    }

    methodInfo.setInvoke(
        [methodPtr](void *obj, PhVariant *args, size_t) -> PhVariant {
          return invokeConstHelper<RetType, Args...>(
              obj, methodPtr, args, std::index_sequence_for<Args...>{});
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  template <typename RetType, typename... Args>
  PhType &static_method(std::string_view name, RetType (*funcPtr)(Args...)) {
    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnType(
        PhTypeRegistry::getType<PhTypeTraits::get_reflected_type_t<RetType>>());
    methodInfo.setConst(false);
    methodInfo.setStatic(true);

    if constexpr (sizeof...(Args) > 0) {
      methodInfo.setParameterTypes({PhTypeRegistry::getType<
          PhTypeTraits::get_reflected_type_t<std::decay_t<Args>>>()...});
    }

    methodInfo.setInvoke(
        [funcPtr](void *, PhVariant *args, size_t) -> PhVariant {
          // Case 1: The static function takes no arguments.
          if constexpr (sizeof...(Args) == 0) {
            if constexpr (std::is_void_v<RetType>) {
              funcPtr();
              return PhVariant();
            } else {
              return PhVariant(funcPtr());
            }
          }
          // Case 2: The static function takes one or more arguments.
          else {
            return [&]<size_t... Is>(std::index_sequence<Is...>) {
              if constexpr (std::is_void_v<RetType>) {
                // Use the new helper to correctly extract arguments.
                funcPtr(getArgumentFromVariant<Args>(args[Is])...);
                return PhVariant();
              } else {
                // Use the new helper here as well.
                return PhVariant(
                    funcPtr(getArgumentFromVariant<Args>(args[Is])...));
              }
            }(std::index_sequence_for<Args...>{});
          }
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  template <typename Base> PhType &base_class() {
    static_assert(std::is_base_of_v<Base, T>, "Invalid base class");

    PhTypeInfo *baseType = PhTypeRegistry::getType<Base>();
    if (!baseType) {
      baseType = PhTypeRegistry::registerType<Base>(typeid(Base).name());
    }

    PhTypeRegistry::registerInheritance(_typeInfo, baseType);

    PhBaseClassInfo baseInfo;
    baseInfo.setType(baseType);
    baseInfo.setCastFunction([](void *derived) -> void * {
      return static_cast<Base *>(static_cast<T *>(derived));
    });

    if constexpr (!std::is_same_v<Base, T>) {
      T *dummy = nullptr;
      Base *basePtr = static_cast<Base *>(dummy);
      baseInfo.setOffset(reinterpret_cast<size_t>(basePtr) -
                         reinterpret_cast<size_t>(dummy));
    }

    _typeInfo->addBaseClass(std::move(baseInfo));
    return *this;
  }

  template <typename RetType> PhType &singleton_instance(RetType (*funcPtr)()) {
    _typeInfo->setSingletonInstanceGetter([funcPtr]() -> PhVariant {
      if constexpr (std::is_reference_v<RetType>) {
        using BaseType = std::remove_reference_t<RetType>;
        BaseType &ref = funcPtr();
        return PhVariant(std::shared_ptr<BaseType>(&ref, [](BaseType *) {}));
      } else if constexpr (std::is_pointer_v<RetType>) {
        auto *ptr = funcPtr();
        using BaseType = std::remove_pointer_t<RetType>;
        return PhVariant(std::shared_ptr<BaseType>(ptr, [](BaseType *) {}));
      } else {
        return PhVariant(funcPtr());
      }
    });
    return *this;
  }

  PhType &metadata(std::string_view key, PhVariant value) {
    _typeInfo->addMetadata(key, std::move(value));
    return *this;
  }

  PhType &defaults(std::initializer_list<PhVariant> defaults) {
#ifdef PH_PLATFORM_WINDOWS
    // Windows: Use accessor pattern for DLL compatibility

    // Check methods first
    if (_typeInfo->getMethodCount() > 0) {
      PhMethodInfo *lastMethod =
          _typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1);
      if (lastMethod) {
        lastMethod->setDefaultArguments(defaults);
        return *this;
      }
    }

    // Check constructors
    if (_typeInfo->getConstructorCount() > 0) {
      PhConstructorInfo *lastCtor =
          _typeInfo->getConstructorAt(_typeInfo->getConstructorCount() - 1);
      if (lastCtor) {
        lastCtor->setDefaultArguments(defaults);
        return *this;
      }
    }
#else
    // Linux/macOS: Use C++20 features directly
    auto methods = _typeInfo->getMethods();
    if (!methods.empty()) {
      auto &lastMethod = const_cast<PhMethodInfo &>(methods.back());
      lastMethod.setDefaultArguments(defaults);
      return *this;
    }

    auto constructors = _typeInfo->getConstructors();
    if (!constructors.empty()) {
      auto &lastCtor = const_cast<PhConstructorInfo &>(constructors.back());
      lastCtor.setDefaultArguments(defaults);
      return *this;
    }
#endif

    return *this;
  }

  template <typename... Args> static PhInstance<T> create(Args &&...args) {
    std::initializer_list<PhVariant> variant_args = {
        PhVariant(std::forward<Args>(args))...};
    return create(variant_args);
  }

  static PhInstance<T> create() { return create({}); }

  static PhInstance<T> create(std::initializer_list<PhVariant> args) {
    PhTypeInfo *typeInfo = PhTypeRegistry::getType<T>();
    if (!typeInfo) {
      return PhInstance<T>(PhVariant());
    }

    if (typeInfo->isSingleton()) {
      if (args.size() > 0) {
        return PhInstance<T>(PhVariant());
      }
      return PhInstance<T>(typeInfo->getInstance());
    }

    return PhInstance<T>(typeInfo->create(args));
  }

  template <PhVariantContainer Container>
  static PhInstance<T> create(const Container &args) {
    PhTypeInfo *typeInfo = PhTypeRegistry::getType<T>();
    if (!typeInfo) {
      return PhInstance<T>(PhVariant());
    }

    if (typeInfo->isSingleton()) {
      if constexpr (std::ranges::sized_range<Container>) {
        if (std::ranges::size(args) > 0) {
          return PhInstance<T>(PhVariant());
        }
      } else {
        // For non-sized ranges, check if begin != end
        if (std::ranges::begin(args) != std::ranges::end(args)) {
          return PhInstance<T>(PhVariant());
        }
      }
      return PhInstance<T>(typeInfo->getInstance());
    }

    return PhInstance<T>(typeInfo->create(args));
  }

  PhTypeInfo *getTypeInfo() const { return _typeInfo; }
};
