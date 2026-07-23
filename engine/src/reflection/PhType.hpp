#pragma once

#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhContainerInfo.hpp"
#include "PhEnumInfo.hpp"
#include "PhSignalInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhTypeTraits.hpp"
#include "PhVariant.hpp"
#include <format>
#include <list>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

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

namespace PhReflectionDetail {

// Inheritance-aware alternative to PhVariant::getAs<E>(), which strict-compares
// the variant's runtime typeid against E and yields null whenever the live
// object's actual type is a *subclass* of E -- always true for any owned
// polymorphic sub-object declared as its abstract base (e.g. a physics
// backend's own settings resource, declared as PhPhysicsSettingsResource).
// PhVariant itself cannot make this check: it sits below PhTypeRegistry in the
// include graph, so it has no way to ask whether one typeid derives from
// another. This lives here instead, one layer up, where that answer is
// available. The shared_ptr's aliasing constructor keeps E pointing at the
// (possibly base-offset-adjusted) subobject while sharing the original's
// ownership/control block, so the object's lifetime is unaffected either way.
template <typename E>
std::shared_ptr<E> castObjectRef(const PhVariant &v) {
  auto obj = v.getObjectRef();
  if (!obj)
    return nullptr;
  PhTypeInfo *actualType = PhTypeRegistry::getType(&v.getTypeInfo());
  PhTypeInfo *declaredType = PhTypeRegistry::getType<E>();
  if (!actualType || !declaredType || !actualType->isDerivedFrom(declaredType))
    return nullptr;
  void *adjusted = actualType->castTo(obj.get(), declaredType);
  if (!adjusted)
    return nullptr;
  return std::shared_ptr<E>(obj, static_cast<E *>(adjusted));
}

} // namespace PhReflectionDetail

template <typename T> class PhType {
private:
  PhTypeInfo *_typeInfo;

  template <typename Container> static std::string getContainerTypeName() {
    if constexpr (requires { typename Container::value_type; }) {
      using ValueType = typename Container::value_type;
      if constexpr (std::is_same_v<Container, std::vector<ValueType>>) {
        return std::format("vector<{}>", PhTypeTraits::typeNameOf<ValueType>());
      }
      if constexpr (std::is_same_v<Container, std::list<ValueType>>) {
        return std::format("list<{}>", PhTypeTraits::typeNameOf<ValueType>());
      }
    }
    return PhTypeTraits::typeNameOf<Container>();
  }

  template <typename Container> static PhTypeInfo *ensureContainerRegistered() {
    auto *containerType = PhTypeRegistry::getType<Container>();
    if (!containerType) {
      containerType = PhTypeRegistry::registerType<Container>(
          getContainerTypeName<Container>());

      if constexpr (SequentialContainer<Container>) {
        containerType->setContainerInfo(
            PhContainerInfo::createSequential<Container>());
      } else if constexpr (AssociativeContainer<Container>) {
        containerType->setContainerInfo(
            PhContainerInfo::createAssociative<Container>());
      }
    }
    return containerType;
  }

  // Resolve and register the PhTypeInfo for a property type.
  template <typename PropType> static PhTypeInfo *resolvePropType() {
    using D = std::decay_t<PropType>;
    if constexpr (PhTypeTraits::AnyPointer<D>) {
      using E = PhTypeTraits::pointer_element_type_t<D>;
      auto *info = PhTypeRegistry::getType<E>();
      if (!info)
        info = PhTypeRegistry::registerType<E>(PhTypeTraits::typeNameOf<E>());
      return info;
    } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      return ensureContainerRegistered<D>();
    } else if constexpr (std::is_enum_v<D>) {
      auto *info = PhTypeRegistry::getType<D>();
      if (!info)
        info = PhTypeRegistry::registerType<D>(PhTypeTraits::typeNameOf<D>());
      return info;
    } else {
      return PhTypeRegistry::getType<D>();
    }
  }

  // Build a getter function from a raw accessor callable (void* -> PropType).
  // ByRef=true: class types returned via fromReference instead of shared_ptr
  // copy.
  template <typename PropType, bool ByRef = false>
  static std::function<PhVariant(void *)> makeGetter(auto rawGet) {
    using D = std::decay_t<PropType>;
    if constexpr (PhTypeTraits::AnyPointer<D>) {
      if constexpr (PhTypeTraits::PhSharedRefPointer<D>) {
        return [rawGet](void *obj) -> PhVariant {
          return PhVariant(rawGet(obj).shared());
        };
      } else if constexpr (PhTypeTraits::PhRefPointer<D> ||
                           PhTypeTraits::PhWeakRefPointer<D>) {
        return [rawGet](void *obj) -> PhVariant {
          return PhVariant(rawGet(obj).get());
        };
      } else {
        return
            [rawGet](void *obj) -> PhVariant { return PhVariant(rawGet(obj)); };
      }
    } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      return [rawGet](void *obj) -> PhVariant {
        return PhVariant(std::make_shared<D>(rawGet(obj)));
      };
    } else if constexpr (std::is_enum_v<D>) {
      return [rawGet](void *obj) -> PhVariant {
        return PhVariant(static_cast<std::underlying_type_t<D>>(rawGet(obj)));
      };
    } else if constexpr (std::is_same_v<D, PhVariant>) {
      return [rawGet](void *obj) -> PhVariant { return rawGet(obj); };
    } else if constexpr (std::is_class_v<D> &&
                         !std::is_same_v<D, std::string>) {
      if constexpr (ByRef) {
        return [rawGet](void *obj) -> PhVariant {
          return PhVariant::fromReference(rawGet(obj));
        };
      } else {
        return [rawGet](void *obj) -> PhVariant {
          return PhVariant(std::make_shared<D>(rawGet(obj)));
        };
      }
    } else {
      return
          [rawGet](void *obj) -> PhVariant { return PhVariant(rawGet(obj)); };
    }
  }

  // Build a setter function from a raw mutator callable (void*, PropType) ->
  // void.
  template <typename PropType>
  static std::function<void(void *, const PhVariant &)>
  makeSetter(auto rawSet) {
    using D = std::decay_t<PropType>;
    if constexpr (PhTypeTraits::AnyPointer<D>) {
      using E = PhTypeTraits::pointer_element_type_t<D>;
      if constexpr (PhTypeTraits::PhSharedRefPointer<D>) {
        return [rawSet](void *obj, const PhVariant &v) {
          rawSet(obj, D(PhReflectionDetail::castObjectRef<E>(v)));
        };
      } else if constexpr (PhTypeTraits::PhRefPointer<D> ||
                           PhTypeTraits::PhWeakRefPointer<D>) {
        return [rawSet](void *obj, const PhVariant &v) {
          rawSet(obj, D(v.getValue<E *>()));
        };
      } else if constexpr (PhTypeTraits::SharedPointer<D>) {
        return [rawSet](void *obj, const PhVariant &v) {
          rawSet(obj, PhReflectionDetail::castObjectRef<E>(v));
        };
      } else if constexpr (PhTypeTraits::WeakPointer<D>) {
        return [rawSet](void *obj, const PhVariant &v) {
          rawSet(obj, v.getWeakAs<E>());
        };
      } else {
        return [rawSet](void *obj, const PhVariant &v) {
          rawSet(obj, v.getValue<D>());
        };
      }
    } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      return [rawSet](void *obj, const PhVariant &v) {
        if (auto ptr = v.getAs<D>())
          rawSet(obj, *ptr);
      };
    } else if constexpr (std::is_enum_v<D>) {
      // Archived enums round-trip through TOML/JSON as integers whose variant
      // width need not match int64 (the getter stores the underlying type, e.g.
      // int). Coerce instead of demanding an exact int64 alternative.
      return [rawSet](void *obj, const PhVariant &v) {
        rawSet(obj, static_cast<D>(v.toInteger()));
      };
    } else if constexpr (std::is_same_v<D, PhVariant>) {
      return [rawSet](void *obj, const PhVariant &v) { rawSet(obj, v); };
    } else if constexpr (std::is_class_v<D> &&
                         !std::is_same_v<D, std::string>) {
      return [rawSet](void *obj, const PhVariant &v) {
        if (const auto *rawPtr = static_cast<const D *>(v.getRawPtr())) {
          rawSet(obj, *rawPtr);
        } else if (auto sharedPtr = v.getAs<D>()) {
          rawSet(obj, *sharedPtr);
        }
      };
    } else if constexpr (std::is_arithmetic_v<D> && !std::is_same_v<D, bool>) {
      // Coerce numerics: archived values round-trip through TOML/JSON as
      // int64/double and must convert back into narrower or unsigned
      // properties instead of demanding an exact variant match.
      return [rawSet](void *obj, const PhVariant &v) {
        if constexpr (std::is_floating_point_v<D>)
          rawSet(obj, static_cast<D>(v.toReal()));
        else
          rawSet(obj, static_cast<D>(v.toInteger()));
      };
    } else {
      return [rawSet](void *obj, const PhVariant &v) {
        rawSet(obj, v.getValue<D>());
      };
    }
  }

  // Register container types for method parameters/return.
  template <typename... Args> static void registerContainerArgs() {
    (
        []() {
          using D = std::decay_t<Args>;
          if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
            ensureContainerRegistered<D>();
          }
        }(),
        ...);
  }

  template <typename Arg> static PhParameterInfo makeParameterInfo() {
    PhParameterInfo info;
    info.setType(
        &typeid(PhTypeTraits::get_reflected_type_t<std::decay_t<Arg>>));
    return info;
  }

  template <typename... Args>
  static std::vector<PhParameterInfo> makeParameterInfos() {
    std::vector<PhParameterInfo> parameters;
    parameters.reserve(sizeof...(Args));
    (parameters.push_back(makeParameterInfo<Args>()), ...);
    return parameters;
  }

  template <typename TargetType>
  static decltype(auto) getArgumentFromVariant(const PhVariant &v) {
    using DecayedType = std::decay_t<TargetType>;

    if constexpr (std::is_same_v<DecayedType, PhVariant>) {
      return (const PhVariant &)v;
    } else if constexpr (PhTypeTraits::SmartPointer<DecayedType>) {
      using ContainedType = typename DecayedType::element_type;
      return v.template getAs<ContainedType>();
    } else if constexpr (std::is_pointer_v<DecayedType>) {
      return v.template getValue<TargetType>();
    } else if constexpr (SequentialContainer<DecayedType> ||
                         AssociativeContainer<DecayedType>) {
      auto ptr = v.getAs<DecayedType>();
      if (!ptr) {
        static DecayedType empty;
        return (const DecayedType &)empty;
      }
      return (const DecayedType &)*ptr;
    } else if constexpr (!PhVariantBasicType<DecayedType> &&
                         std::is_class_v<DecayedType>) {
      auto ptr = v.getAs<DecayedType>();
      if (!ptr) {
        throw std::runtime_error(
            std::format("Failed to get object of type '{}' from PhVariant.",
                        PhTypeTraits::typeNameOf<DecayedType>()));
      }
      return *ptr;
    } else {
      return v.template getValue<DecayedType>();
    }
  }

  template <typename ResultType>
  static PhVariant resultToVariant(ResultType &&result) {
    using D = std::decay_t<ResultType>;
    if constexpr (std::is_void_v<D>) {
      return PhVariant();
    } else if constexpr (std::is_same_v<D, PhVariant>) {
      return std::forward<ResultType>(result);
    } else if constexpr (std::is_pointer_v<D>) {
      return PhVariant(std::forward<ResultType>(result));
    } else if constexpr (PhTypeTraits::SmartPointer<D>) {
      return PhVariant(std::forward<ResultType>(result));
    } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      return PhVariant(std::make_shared<D>(std::forward<ResultType>(result)));
    } else if constexpr (PhVariantBasicType<D>) {
      return PhVariant(std::forward<ResultType>(result));
    } else {
      return PhVariant(std::make_shared<D>(std::forward<ResultType>(result)));
    }
  }

  template <typename... Args, size_t... Is>
  static PhVariant constructHelper(PhVariant *args,
                                   std::index_sequence<Is...>) {
    return PhVariant(
        std::make_shared<T>(getArgumentFromVariant<Args>(args[Is])...));
  }

  // Unified invoke helper — IsConst selects const T* vs T*.
  template <bool IsConst, typename RetType, typename... Args, size_t... Is>
  static PhVariant invokeHelper(void *obj, auto method, PhVariant *args,
                                std::index_sequence<Is...>) {
    using ObjPtr = std::conditional_t<IsConst, const T *, T *>;
    if constexpr (std::is_void_v<RetType>) {
      (static_cast<ObjPtr>(obj)->*method)(
          getArgumentFromVariant<Args>(args[Is])...);
      return PhVariant();
    } else {
      return resultToVariant((static_cast<ObjPtr>(obj)->*method)(
          getArgumentFromVariant<Args>(args[Is])...));
    }
  }

  template <typename E> class EnumBuilder {
    PhType &_parent;
    PhEnumInfo *_enumInfo;

  public:
    EnumBuilder(PhType &parent, std::string_view name) : _parent(parent) {
      _enumInfo = PhTypeRegistry::registerEnum<E>(name);
      auto *enumTypeInfo = PhTypeRegistry::getType<E>();
      if (!enumTypeInfo)
        enumTypeInfo = PhTypeRegistry::registerType<E>(name);
      enumTypeInfo->setEnumInfo(_enumInfo);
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

    ctorInfo.setParameters(makeParameterInfos<Args...>());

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

  // property(getter, setter) — const member function getter + member function
  // setter
  template <typename GetterType, typename SetterType>
  PhType &property(std::string_view name, GetterType (T::*getter)() const,
                   void (T::*setter)(SetterType)) {
    using D = std::decay_t<GetterType>;
    static_assert(std::is_same_v<D, std::decay_t<SetterType>>,
                  "Getter return type and setter parameter type must match "
                  "after cv/ref.");

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(resolvePropType<D>());

    if constexpr (PhTypeTraits::AnyPointer<D> &&
                  (PhTypeTraits::PhSharedRefPointer<D> ||
                   PhTypeTraits::PhRefPointer<D> ||
                   PhTypeTraits::PhWeakRefPointer<D>)) {
      using E = PhTypeTraits::pointer_element_type_t<D>;
      propInfo.addMetadata("refType", PhVariant(PhTypeTraits::typeNameOf<E>()));
    }

    propInfo.setGetter(makeGetter<D>([getter](void *obj) {
      return (static_cast<const T *>(obj)->*getter)();
    }));

    if (setter) {
      propInfo.setSetter(makeSetter<D>([setter](void *obj, const D &val) {
        (static_cast<T *>(obj)->*setter)(val);
      }));
    }

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // property(memberPtr) — direct member variable binding
  template <typename PropType>
  PhType &property(std::string_view name, PropType T::*memberPtr) {
    using D = std::decay_t<PropType>;

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(resolvePropType<D>());

    if constexpr (PhTypeTraits::AnyPointer<D> &&
                  (PhTypeTraits::PhSharedRefPointer<D> ||
                   PhTypeTraits::PhRefPointer<D> ||
                   PhTypeTraits::PhWeakRefPointer<D>)) {
      using E = PhTypeTraits::pointer_element_type_t<D>;
      propInfo.addMetadata("refType", PhVariant(PhTypeTraits::typeNameOf<E>()));
    }

    // Class members returned by reference for in-place mutation.
    constexpr bool byRef = std::is_class_v<D> &&
                           !std::is_same_v<D, std::string> &&
                           !PhTypeTraits::AnyPointer<D> &&
                           !SequentialContainer<D> && !AssociativeContainer<D>;

    propInfo.setGetter(
        makeGetter<D, byRef>([memberPtr](void *obj) -> decltype(auto) {
          return static_cast<T *>(obj)->*memberPtr;
        }));

    propInfo.setSetter(makeSetter<D>([memberPtr](void *obj, const D &val) {
      static_cast<T *>(obj)->*memberPtr = val;
    }));

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // readonly_property(getter) — const member function, no setter
  template <typename PropType>
  PhType &readonly_property(std::string_view name,
                            PropType (T::*getter)() const) {
    using D = std::decay_t<PropType>;

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(resolvePropType<D>());

    if constexpr (PhTypeTraits::AnyPointer<D> &&
                  (PhTypeTraits::PhSharedRefPointer<D> ||
                   PhTypeTraits::PhRefPointer<D> ||
                   PhTypeTraits::PhWeakRefPointer<D>)) {
      using E = PhTypeTraits::pointer_element_type_t<D>;
      propInfo.addMetadata("refType", PhVariant(PhTypeTraits::typeNameOf<E>()));
    }

    propInfo.setGetter(makeGetter<D>([getter](void *obj) {
      return (static_cast<const T *>(obj)->*getter)();
    }));

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // property(getter_fn, setter_fn) — lambda-based getter + setter
  template <typename GetFn, typename SetFn>
    requires(!std::is_member_function_pointer_v<std::decay_t<GetFn>> &&
             !std::is_member_pointer_v<std::decay_t<GetFn>>)
  PhType &property(std::string_view name, GetFn &&getter_fn,
                   SetFn &&setter_fn) {
    using PropType = std::decay_t<std::invoke_result_t<GetFn, const T &>>;

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<PropType>());

    propInfo.setGetter(
        [gfn = std::forward<GetFn>(getter_fn)](void *obj) -> PhVariant {
          const T *instance = static_cast<const T *>(obj);
          if constexpr (std::is_same_v<PropType, PhVariant>) {
            return gfn(*instance);
          } else if constexpr (std::is_class_v<PropType> &&
                               !std::is_same_v<PropType, std::string>) {
            return PhVariant(std::make_shared<PropType>(gfn(*instance)));
          } else {
            return PhVariant(gfn(*instance));
          }
        });

    propInfo.setSetter([sfn = std::forward<SetFn>(setter_fn)](
                           void *obj, const PhVariant &value) {
      T *instance = static_cast<T *>(obj);
      if constexpr (std::is_same_v<PropType, PhVariant>) {
        sfn(*instance, value);
      } else if constexpr (std::is_class_v<PropType> &&
                           !std::is_same_v<PropType, std::string>) {
        if (auto ptr = value.getAs<PropType>()) {
          sfn(*instance, *ptr);
        } else if (const auto *rawPtr =
                       static_cast<const PropType *>(value.getRawPtr())) {
          sfn(*instance, *rawPtr);
        }
      } else {
        sfn(*instance, value.getValue<PropType>());
      }
    });

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // readonly_property(getter_fn) — lambda-based getter only
  template <typename GetFn>
    requires(!std::is_member_function_pointer_v<std::decay_t<GetFn>> &&
             !std::is_member_pointer_v<std::decay_t<GetFn>>)
  PhType &readonly_property(std::string_view name, GetFn &&getter_fn) {
    using PropType = std::decay_t<std::invoke_result_t<GetFn, const T &>>;

    PhPropertyInfo propInfo;
    propInfo.setName(std::string(name));
    propInfo.setType(PhTypeRegistry::getType<PropType>());

    propInfo.setGetter(
        [gfn = std::forward<GetFn>(getter_fn)](void *obj) -> PhVariant {
          const T *instance = static_cast<const T *>(obj);
          if constexpr (std::is_same_v<PropType, PhVariant>) {
            return gfn(*instance);
          } else if constexpr (std::is_class_v<PropType> &&
                               !std::is_same_v<PropType, std::string>) {
            return PhVariant(std::make_shared<PropType>(gfn(*instance)));
          } else {
            return PhVariant(gfn(*instance));
          }
        });

    _typeInfo->addProperty(std::move(propInfo));
    return *this;
  }

  // method() — non-const member function
  template <typename RetType, typename... Args>
  PhType &method(std::string_view name, RetType (T::*methodPtr)(Args...)) {
    using D = std::decay_t<RetType>;
    if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      ensureContainerRegistered<D>();
    }
    registerContainerArgs<Args...>();

    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnType(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));
    methodInfo.setConst(false);
    methodInfo.setStatic(false);

    methodInfo.setParameters(makeParameterInfos<Args...>());

    methodInfo.setInvoke(
        [methodPtr](void *obj, PhVariant *args, size_t) -> PhVariant {
          return invokeHelper<false, RetType, Args...>(
              obj, methodPtr, args, std::index_sequence_for<Args...>{});
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  // method() — const member function
  template <typename RetType, typename... Args>
  PhType &method(std::string_view name,
                 RetType (T::*methodPtr)(Args...) const) {
    using D = std::decay_t<RetType>;
    if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      ensureContainerRegistered<D>();
    }
    registerContainerArgs<Args...>();

    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnType(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));
    methodInfo.setConst(true);
    methodInfo.setStatic(false);

    methodInfo.setParameters(makeParameterInfos<Args...>());

    methodInfo.setInvoke(
        [methodPtr](void *obj, PhVariant *args, size_t) -> PhVariant {
          return invokeHelper<true, RetType, Args...>(
              obj, methodPtr, args, std::index_sequence_for<Args...>{});
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return *this;
  }

  // static_method() — free function
  template <typename RetType, typename... Args>
  PhType &static_method(std::string_view name, RetType (*funcPtr)(Args...)) {
    using D = std::decay_t<RetType>;
    if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      ensureContainerRegistered<D>();
    }
    registerContainerArgs<Args...>();

    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnType(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));
    methodInfo.setConst(false);
    methodInfo.setStatic(true);

    methodInfo.setParameters(makeParameterInfos<Args...>());

    methodInfo.setInvoke(
        [funcPtr](void *, PhVariant *args, size_t) -> PhVariant {
          if constexpr (sizeof...(Args) == 0) {
            if constexpr (std::is_void_v<RetType>) {
              funcPtr();
              return PhVariant();
            } else {
              return resultToVariant(funcPtr());
            }
          } else {
            return [&]<size_t... Is>(std::index_sequence<Is...>) {
              if constexpr (std::is_void_v<RetType>) {
                funcPtr(getArgumentFromVariant<Args>(args[Is])...);
                return PhVariant();
              } else {
                return resultToVariant(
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
      baseType =
          PhTypeRegistry::registerType<Base>(PhTypeTraits::typeNameOf<Base>());
    }

    PhTypeRegistry::registerInheritance(_typeInfo, baseType);

    PhBaseClassInfo baseInfo;
    baseInfo.setType(baseType);
    baseInfo.setCastFunction([](void *derived) -> void * {
      return static_cast<Base *>(static_cast<T *>(derived));
    });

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

  PhType &type_meta(std::string_view key, PhVariant value) {
    _typeInfo->addMetadata(key, std::move(value));
    return *this;
  }

  PhType &property_meta(std::string_view key, PhVariant value) {
    if (_typeInfo->getPropertyCount() > 0) {
      auto *last = _typeInfo->getPropertyAt(_typeInfo->getPropertyCount() - 1);
      if (last)
        last->addMetadata(key, value);
    }
    return *this;
  }

  // signal() — register a signal with connect/disconnect member functions.
  // Callbacks are delivered as const void* pointing to the event; cast to
  // const EventType* in the receiving binding layer.
  template <typename EventType>
  PhType &
  signal(std::string_view name,
         uint64_t (T::*connectFn)(std::function<void(const EventType &)>),
         void (T::*disconnectFn)(uint64_t)) {
    PhSignalInfo signalInfo;
    signalInfo.setName(std::string(name));
    signalInfo.setEventType(&typeid(EventType));

    signalInfo.setConnect(
        [connectFn](void *obj,
                    std::function<void(const void *)> cb) -> uint64_t {
          return (static_cast<T *>(obj)->*connectFn)(
              [cb](const EventType &event) { cb(&event); });
        });

    signalInfo.setDisconnect([disconnectFn](void *obj, uint64_t id) {
      (static_cast<T *>(obj)->*disconnectFn)(id);
    });

    _typeInfo->addSignal(std::move(signalInfo));
    return *this;
  }

  PhType &method_meta(std::string_view key, PhVariant value) {
    if (_typeInfo->getMethodCount() > 0) {
      auto *last = _typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1);
      if (last)
        last->addMetadata(key, value);
    }
    return *this;
  }

  PhType &parameter_names(std::initializer_list<std::string_view> names) {
    auto applyNames = [names](auto *callable) {
      if (!callable)
        return;
      auto parameters = callable->getParameters();
      size_t index = 0;
      for (std::string_view name : names) {
        if (index >= parameters.size())
          break;
        parameters[index].setName(std::string(name));
        ++index;
      }
      callable->setParameters(std::move(parameters));
    };

    if (_typeInfo->getMethodCount() > 0) {
      applyNames(_typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1));
      return *this;
    }
    if (_typeInfo->getConstructorCount() > 0) {
      applyNames(
          _typeInfo->getConstructorAt(_typeInfo->getConstructorCount() - 1));
    }
    return *this;
  }

  PhType &parameter_meta(size_t index, std::string_view key, PhVariant value) {
    std::string keyName(key);
    auto applyMetadata = [index, keyName, value](auto *callable) {
      if (!callable)
        return;
      auto parameters = callable->getParameters();
      if (index >= parameters.size())
        return;
      parameters[index].addMetadata(keyName, value);
      callable->setParameters(std::move(parameters));
    };

    if (_typeInfo->getMethodCount() > 0) {
      applyMetadata(_typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1));
      return *this;
    }
    if (_typeInfo->getConstructorCount() > 0) {
      applyMetadata(
          _typeInfo->getConstructorAt(_typeInfo->getConstructorCount() - 1));
    }
    return *this;
  }

  PhType &parameter_meta(std::string_view name, std::string_view key,
                         PhVariant value) {
    std::string parameterName(name);
    std::string keyName(key);
    auto applyMetadata = [parameterName, keyName, value](auto *callable) {
      if (!callable)
        return;
      auto parameters = callable->getParameters();
      for (auto &parameter : parameters) {
        if (parameter.getName() == parameterName) {
          parameter.addMetadata(keyName, value);
          callable->setParameters(std::move(parameters));
          return;
        }
      }
    };

    if (_typeInfo->getMethodCount() > 0) {
      applyMetadata(_typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1));
      return *this;
    }
    if (_typeInfo->getConstructorCount() > 0) {
      applyMetadata(
          _typeInfo->getConstructorAt(_typeInfo->getConstructorCount() - 1));
    }
    return *this;
  }

  // Set default arguments on the last registered method or constructor.
  PhType &defaults(std::initializer_list<PhVariant> defaults) {
#ifdef PH_PLATFORM_WINDOWS
    if (_typeInfo->getMethodCount() > 0) {
      PhMethodInfo *lastMethod =
          _typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1);
      if (lastMethod) {
        lastMethod->setDefaultArguments(defaults);
        return *this;
      }
    }
    if (_typeInfo->getConstructorCount() > 0) {
      PhConstructorInfo *lastCtor =
          _typeInfo->getConstructorAt(_typeInfo->getConstructorCount() - 1);
      if (lastCtor) {
        lastCtor->setDefaultArguments(defaults);
        return *this;
      }
    }
#else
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
