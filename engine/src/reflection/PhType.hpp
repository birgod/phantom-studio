#pragma once

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhCallableBuilder.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhSignalInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"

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

// A smart pointer or reference a lambda property would hold as a plain value
// (a pointer to the pointer): neither typed as a reference (RefType) nor
// resolved by id, and saved as nothing. Raw pointers are carried correctly.
template <typename P>
concept LambdaHeldReference =
    PhTypeTraits::AnyPointer<P> && !PhTypeTraits::RawPointer<P>;

template <typename T> class PhType {
private:
  PhTypeInfo *_typeInfo;

  // The one rule for a property that points somewhere.
  //
  // A PhObject is referred to by PhRef<T>, a node or an asset alike: saved as
  // the object's id and picked in the panel. A raw or standard smart pointer to
  // one is not a reference to reflection: a writable one would be saved by
  // writing the whole object into the file. A read-only T* is fine -- it lends
  // the object (a component's node) and is never saved.
  //
  // Pointers to anything else (an image, a plain value class) are values and
  // pass through untouched.
  template <typename D, bool Writable>
  static constexpr void checkPropertyType() {
    static_assert(!PhTypeTraits::WeakPointer<D>,
                  "std::weak_ptr cannot be a property: a reference to a scene "
                  "object or an asset is PhRef<T>");
    if constexpr (PhTypeTraits::SharedPointer<D>) {
      static_assert(!PhTypeTraits::ObjectPointee<typename D::element_type>,
                    "a property refers to a PhObject through PhRef<T>, not "
                    "std::shared_ptr");
    } else if constexpr (PhTypeTraits::RawPointer<D> && Writable) {
      static_assert(
          !PhTypeTraits::ObjectPointee<std::remove_pointer_t<D>>,
          "a writable property refers to a PhObject through PhRef<T>, not T*; "
          "a T* property must be read-only");
    }
  }

  // Resolve and register the PhTypeInfo for a property type.
  template <typename PropType> static PhTypeInfo *resolvePropType() {
    using D = std::decay_t<PropType>;
    if constexpr (PhTypeTraits::AnyPointer<D>) {
      using E = PhTypeTraits::pointer_element_type_t<D>;
      auto *info = PhTypeRegistry::getType<E>();
      if (!info)
        info = PhTypeRegistry::registerProvisionalType<E>(
            PhTypeTraits::typeNameOf<E>());
      return info;
    } else if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      return PhReflectionDetail::ensureContainerRegistered<D>();
    } else if constexpr (std::is_enum_v<D>) {
      auto *info = PhTypeRegistry::getType<D>();
      if (!info)
        info = PhTypeRegistry::registerProvisionalType<D>(
            PhTypeTraits::typeNameOf<D>());
      return info;
    } else {
      auto *info = PhTypeRegistry::getType<D>();
      // Primitives are registered on demand rather than relying on the
      // primitive registration block having run first -- static init order
      // across translation units is unspecified.
      if (!info && PhTypeRegistry::kindOf<D>() == PhTypeKind::Primitive)
        info = PhTypeRegistry::registerProvisionalType<D>(
            PhTypeTraits::typeNameOf<D>());
      return info;
    }
  }

  // Build a getter function from a raw accessor callable (void* -> PropType).
  // ByRef=true: class types returned via fromReference instead of shared_ptr
  // copy.
  template <typename PropType, bool ByRef = false>
  static std::function<PhVariant(void *)> makeGetter(auto rawGet) {
    using D = std::decay_t<PropType>;
    if constexpr (PhTypeTraits::AnyPointer<D>) {
      if constexpr (PhTypeTraits::PhRefPointer<D>) {
        // Shared when the reference holds its object (an asset), so whoever
        // reads it can hold it too; borrowed when it only watches.
        return [rawGet](void *obj) -> PhVariant {
          const auto ref = rawGet(obj);
          if (auto held = ref.shared())
            return PhVariant(std::move(held));
          return PhVariant(ref.get());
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
      if constexpr (PhTypeTraits::PhRefPointer<D>) {
        // Shared ownership is handed on (the reference keeps it if the object
        // is an asset); a borrowed pointer is watched.
        return [rawSet](void *obj, const PhVariant &v) {
          auto [pointer, owner] = PhVariantCast::toObject(
              v, PhTypeRegistry::getType<E>(), typeid(E));
          auto *object = static_cast<E *>(pointer);
          if (owner)
            rawSet(obj, D(std::shared_ptr<E>(std::move(owner), object)));
          else
            rawSet(obj, D(object));
        };
      } else if constexpr (PhTypeTraits::SharedPointer<D>) {
        return [rawSet](void *obj, const PhVariant &v) {
          rawSet(obj, PhVariantCast::to<E>(v));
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
        // A script's dict or a JSON object holds loose elements. Refilled here,
        // once, for every binding; skipping it leaves the setter uncalled while
        // the write still reports success.
        else if (auto converted = PhVariantCast::container<D>(v))
          rawSet(obj, *converted);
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
        } else if constexpr (std::is_default_constructible_v<D>) {
          // A script's dict or a JSON object, field by field ({"x": 1, "y": 2}
          // for a vector). ⚠️ Without it the setter is not called and the write
          // still reports success.
          if (auto fields = v.getAs<std::map<std::string, PhVariant>>()) {
            D built{};
            if (PhVariantCast::fillFields(PhTypeRegistry::getType<D>(), &built,
                                          *fields))
              rawSet(obj, built);
          }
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

  template <typename... Args, size_t... Is>
  static PhVariant constructHelper(PhVariant *args,
                                   std::index_sequence<Is...>) {
    return PhVariant(std::make_shared<T>(
        PhReflectionDetail::getArgumentFromVariant<Args>(args[Is])...));
  }

  // Unified invoke helper — IsConst selects const T* vs T*.
  template <bool IsConst, typename RetType, typename... Args, size_t... Is>
  static PhVariant invokeHelper(void *obj, auto method, PhVariant *args,
                                std::index_sequence<Is...>) {
    using ObjPtr = std::conditional_t<IsConst, const T *, T *>;
    if constexpr (std::is_void_v<RetType>) {
      (static_cast<ObjPtr>(obj)->*method)(
          PhReflectionDetail::getArgumentFromVariant<Args>(args[Is])...);
      return PhVariant();
    } else {
      return PhReflectionDetail::resultToVariant(
          (static_cast<ObjPtr>(obj)->*method)(
              PhReflectionDetail::getArgumentFromVariant<Args>(args[Is])...));
    }
  }

  template <typename E> class EnumBuilder {
    PhType &_parent;
    PhEnumInfo *_enumInfo;
    PhEnumValueInfo *_lastValue = nullptr;

  public:
    EnumBuilder(PhType &parent, std::string_view name) : _parent(parent) {
      _enumInfo = PhTypeRegistry::registerEnum<E>(name);
      parent._typeInfo->addInnerEnum(name, _enumInfo);
      // An enum declared inside a type belongs where that type does. Left
      // module-less it would be reachable only by its bare name, which is the
      // one thing the module rule exists to prevent -- and a binding that
      // namespaces by module would have nowhere to put it.
      if (PhModuleInfo *module = parent._typeInfo->getModule())
        module->addType(PhTypeRegistry::getType<E>());
    }

    EnumBuilder &value(std::string_view name, E val) {
      _lastValue = &_enumInfo->addValue(name, static_cast<int64_t>(val));
      return *this;
    }

    // Annotates the enumerator declared by the preceding value().
    template <typename V>
    EnumBuilder &value_meta(std::string_view key, V &&meta) {
      if (_lastValue)
        _lastValue->addMetadata(key, std::forward<V>(meta));
      return *this;
    }

    EnumBuilder &flags() {
      _enumInfo->setIsFlags(true);
      return *this;
    }

    PhType &end_enum() { return _parent; }
  };

public:
  // A declaration in progress. Trailing modifiers live here rather than on
  // PhType, so `.params(...)` / `.meta(...)` can only bind to the member they
  // follow -- reordering declarations can no longer silently move an annotation
  // onto a different member. Everything else forwards straight back to the
  // type, so a chain reads exactly as before.
  class Scope {
  protected:
    PhType &_type;

  public:
    explicit Scope(PhType &type) : _type(type) {}

    operator PhType &() { return _type; }
    PhTypeInfo *getTypeInfo() const { return _type.getTypeInfo(); }

#define PH_SCOPE_FORWARD(name)                                                 \
  template <typename... Args> decltype(auto) name(Args &&...args) {            \
    return _type.name(std::forward<Args>(args)...);                            \
  }
    PH_SCOPE_FORWARD(method)
    PH_SCOPE_FORWARD(virtual_method)
    PH_SCOPE_FORWARD(static_method)
    PH_SCOPE_FORWARD(property)
    PH_SCOPE_FORWARD(readonly_property)
    PH_SCOPE_FORWARD(constant)
    PH_SCOPE_FORWARD(module)
    PH_SCOPE_FORWARD(type_meta)
    PH_SCOPE_FORWARD(singleton_instance)
    PH_SCOPE_FORWARD(scriptable)
#undef PH_SCOPE_FORWARD

    // Explicit template arguments cannot be forwarded variadically.
    template <typename... Args> decltype(auto) constructor() {
      return _type.template constructor<Args...>();
    }
    template <typename Base> PhType &base_class() {
      return _type.template base_class<Base>();
    }
    template <typename E>
      requires std::is_enum_v<E>
    decltype(auto) begin_enum(std::string_view name) {
      return _type.template begin_enum<E>(name);
    }
    template <typename EventType, typename... Args>
    decltype(auto) signal(Args &&...args) {
      return _type.template signal<EventType>(std::forward<Args>(args)...);
    }
    template <typename Owner, typename Signal>
      requires requires { typename Signal::EventType; }
    PhType &signal(std::string_view name, Signal &(Owner::*accessor)()) {
      return _type.signal(name, accessor);
    }
  };

  // Scope of a method or constructor: parameter names, defaults, annotations.
  class CallableScope : public Scope {
    PhCallableInfo *_callable;

  public:
    CallableScope(PhType &type, PhCallableInfo *callable)
        : Scope(type), _callable(callable) {}

    CallableScope &params(std::initializer_list<std::string_view> names) {
      _callable->setParameterNames(names);
      return *this;
    }

    // Defaults bind to the trailing parameters, as they do in C++ itself.
    CallableScope &defaults(std::initializer_list<PhVariant> values) {
      _callable->setDefaultArguments(values);
      return *this;
    }

    template <typename V> CallableScope &meta(std::string_view key, V &&value) {
      _callable->addMetadata(key, std::forward<V>(value));
      return *this;
    }

    CallableScope &param_meta(size_t index, std::string_view key,
                              PhVariant value) {
      auto parameters = _callable->getParameters();
      if (index < parameters.size()) {
        parameters[index].addMetadata(key, std::move(value));
        _callable->setParameters(std::move(parameters));
      }
      return *this;
    }

    CallableScope &param_meta(std::string_view name, std::string_view key,
                              PhVariant value) {
      auto parameters = _callable->getParameters();
      for (auto &parameter : parameters) {
        if (parameter.getName() == name) {
          parameter.addMetadata(key, std::move(value));
          _callable->setParameters(std::move(parameters));
          break;
        }
      }
      return *this;
    }
  };

  class PropertyScope : public Scope {
    PhPropertyInfo *_property;

  public:
    PropertyScope(PhType &type, PhPropertyInfo *property)
        : Scope(type), _property(property) {}

    template <typename V> PropertyScope &meta(std::string_view key, V &&value) {
      _property->addMetadata(key, std::forward<V>(value));
      return *this;
    }
  };

  class ConstantScope : public Scope {
    PhConstantInfo *_constant;

  public:
    ConstantScope(PhType &type, PhConstantInfo *constant)
        : Scope(type), _constant(constant) {}

    template <typename V> ConstantScope &meta(std::string_view key, V &&value) {
      _constant->addMetadata(key, std::forward<V>(value));
      return *this;
    }
  };

private:
  CallableScope lastCallableScope() {
    return CallableScope(
        *this, _typeInfo->getMethodAt(_typeInfo->getMethodCount() - 1));
  }

  // Hands a property to the type: everything that does not depend on D is
  // done by PhTypeInfo::addProperty, once rather than in every declaration.
  // The declared typeid goes along with the resolved type, so a type
  // registered after this property still resolves on first access.
  template <typename D>
  PropertyScope
  declareProperty(std::string_view name,
                  std::function<PhVariant(void *)> &&getter,
                  std::function<void(void *, const PhVariant &)> &&setter) {
    auto add = [&](std::string_view refType) {
      return PropertyScope(*this,
                           _typeInfo->addProperty(
                               name, resolvePropType<D>(),
                               &typeid(PhTypeTraits::get_reflected_type_t<D>),
                               std::move(getter), std::move(setter), refType));
    };
    if constexpr (PhTypeTraits::PhRefPointer<D>)
      return add(
          PhTypeTraits::typeNameOf<PhTypeTraits::pointer_element_type_t<D>>());
    else
      return add({});
  }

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

  // This type runs scripts written against `baseTypeName`.
  //
  // The pair is what lets a caller holding only a base name find something that
  // can actually run it, and what lets the generated API know which of its
  // classes a script is allowed to extend.
  // A script may be written against this type: `class Spinner : PhComponent3d`.
  //
  // Separate from declaring hooks, because Component3d declares none and is
  // still one of these -- it runs the lifecycle SceneObject declares. Opt-in
  // rather than inherited: every scene type inherits that lifecycle, and taking
  // it as the qualification would promise far more than the engine has.
  PhType &scriptable() {
    _typeInfo->setScriptable(true);
    return *this;
  }

  template <typename... Args> CallableScope constructor() {
    PhConstructorInfo ctorInfo;

    ctorInfo.setParameters(PhReflectionDetail::makeParameterInfos<Args...>());

    ctorInfo.setConstruct([](PhVariant *args, size_t) -> PhVariant {
      if constexpr (sizeof...(Args) == 0) {
        return PhVariant(std::make_shared<T>());
      } else {
        return constructHelper<Args...>(args,
                                        std::index_sequence_for<Args...>{});
      }
    });

    _typeInfo->addConstructor(std::move(ctorInfo));
    return CallableScope(*this, _typeInfo->getConstructorAt(
                                    _typeInfo->getConstructorCount() - 1));
  }

  template <typename E>
    requires std::is_enum_v<E>
  EnumBuilder<E> begin_enum(std::string_view name) {
    return EnumBuilder<E>(*this, name);
  }

  // property(getter, setter) — const member function getter + member function
  // setter
  template <typename GetterType, typename SetterType>
  PropertyScope property(std::string_view name, GetterType (T::*getter)() const,
                         void (T::*setter)(SetterType)) {
    using D = std::decay_t<GetterType>;
    static_assert(std::is_same_v<D, std::decay_t<SetterType>>,
                  "Getter return type and setter parameter type must match "
                  "after cv/ref.");
    checkPropertyType<D, true>();
    return declareProperty<D>(
        name, makeGetter<D>([getter](void *obj) {
          return (static_cast<const T *>(obj)->*getter)();
        }),
        setter ? makeSetter<D>([setter](void *obj, const D &val) {
          (static_cast<T *>(obj)->*setter)(val);
        })
               : nullptr);
  }

  // property(memberPtr) — direct member variable binding
  template <typename PropType>
  PropertyScope property(std::string_view name, PropType T::*memberPtr) {
    using D = std::decay_t<PropType>;
    checkPropertyType<D, true>();

    // Class members returned by reference for in-place mutation.
    constexpr bool byRef = std::is_class_v<D> &&
                           !std::is_same_v<D, std::string> &&
                           !PhTypeTraits::AnyPointer<D> &&
                           !SequentialContainer<D> && !AssociativeContainer<D>;

    return declareProperty<D>(
        name, makeGetter<D, byRef>([memberPtr](void *obj) -> decltype(auto) {
          return static_cast<T *>(obj)->*memberPtr;
        }),
        makeSetter<D>([memberPtr](void *obj, const D &val) {
          static_cast<T *>(obj)->*memberPtr = val;
        }));
  }

  // readonly_property(getter) — const member function, no setter
  template <typename PropType>
  PropertyScope readonly_property(std::string_view name,
                                  PropType (T::*getter)() const) {
    using D = std::decay_t<PropType>;
    checkPropertyType<D, false>();
    return declareProperty<D>(name, makeGetter<D>([getter](void *obj) {
                                return (static_cast<const T *>(obj)->*getter)();
                              }),
                              nullptr);
  }

  // An inherited getter: a base's member, read off a T. What a kind of node
  // gets from PhSceneNodeOf is registered on the kind, typed as the kind.
  template <typename Base, typename PropType>
    requires(std::is_base_of_v<Base, T> && !std::is_same_v<Base, T>)
  PropertyScope readonly_property(std::string_view name,
                                  PropType (Base::*getter)() const) {
    return readonly_property(name,
                             static_cast<PropType (T::*)() const>(getter));
  }

  // property(getter_fn, setter_fn) — lambda-based getter + setter
  template <typename GetFn, typename SetFn>
    requires(!std::is_member_function_pointer_v<std::decay_t<GetFn>> &&
             !std::is_member_pointer_v<std::decay_t<GetFn>>)
  PropertyScope property(std::string_view name, GetFn &&getter_fn,
                         SetFn &&setter_fn) {
    using PropType = std::decay_t<std::invoke_result_t<GetFn, const T &>>;
    checkPropertyType<PropType, true>();
    static_assert(!LambdaHeldReference<PropType>,
                  "a reference property must be registered through member "
                  "functions (a PhRef getter and setter)");

    std::function<PhVariant(void *)> getter =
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
    };

    return declareProperty<PropType>(
        name, std::move(getter),
        [sfn = std::forward<SetFn>(setter_fn)](void *obj,
                                               const PhVariant &value) {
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
            } else if constexpr (SequentialContainer<PropType> ||
                                 AssociativeContainer<PropType>) {
              // The same refilling as makeSetter: a script's dict or a JSON
              // object arrives with loose elements.
              if (auto converted = PhVariantCast::container<PropType>(value))
                sfn(*instance, *converted);
            } else if constexpr (std::is_default_constructible_v<PropType>) {
              // And a value given as its fields, as makeSetter fills one.
              if (auto fields =
                      value.getAs<std::map<std::string, PhVariant>>()) {
                PropType built{};
                if (PhVariantCast::fillFields(
                        PhTypeRegistry::getType<PropType>(), &built, *fields))
                  sfn(*instance, built);
              }
            }
          } else {
            sfn(*instance, value.getValue<PropType>());
          }
        });
  }

  // readonly_property(getter_fn) — lambda-based getter only
  template <typename GetFn>
    requires(!std::is_member_function_pointer_v<std::decay_t<GetFn>> &&
             !std::is_member_pointer_v<std::decay_t<GetFn>>)
  PropertyScope readonly_property(std::string_view name, GetFn &&getter_fn) {
    using PropType = std::decay_t<std::invoke_result_t<GetFn, const T &>>;
    checkPropertyType<PropType, false>();
    static_assert(!LambdaHeldReference<PropType>,
                  "a reference property must be registered through member "
                  "functions (a PhRef getter and setter)");

    std::function<PhVariant(void *)> getter =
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
    };
    return declareProperty<PropType>(name, std::move(getter), nullptr);
  }

  // virtual_method() — a method a script may override.
  //
  // An ordinary reflected method, marked as an extension point. The mark is
  // what the generated APIs turn into a `virtual` a script can override and
  // what the new-script templates start a file with; the engine's own virtual
  // is the other half, and calls phCallScriptHook() before doing its own work.
  //
  // Being virtual in C++ is not enough to be one of these. `setGraph` is
  // virtual and nothing forwards it; an extension point exists where the
  // engine chose to hand over, and that choice is a public contract -- changing
  // the signature of one breaks every script that overrode it.
  template <typename RetType, typename... Args>
  CallableScope virtual_method(std::string_view name,
                               RetType (T::*methodPtr)(Args...),
                               bool required = false) {
    CallableScope scope = method(name, methodPtr);
    _typeInfo->addScriptHook(std::string(name), required);
    return scope;
  }

  template <typename RetType, typename... Args>
  CallableScope virtual_method(std::string_view name,
                               RetType (T::*methodPtr)(Args...) const,
                               bool required = false) {
    CallableScope scope = method(name, methodPtr);
    _typeInfo->addScriptHook(std::string(name), required);
    return scope;
  }

  // method() — non-const member function
  template <typename RetType, typename... Args>
  CallableScope method(std::string_view name,
                       RetType (T::*methodPtr)(Args...)) {
    using D = std::decay_t<RetType>;
    if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      PhReflectionDetail::ensureContainerRegistered<D>();
    }
    PhReflectionDetail::registerContainerArgs<Args...>();

    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnTypeId(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));
    methodInfo.setConst(false);
    methodInfo.setStatic(false);

    methodInfo.setParameters(PhReflectionDetail::makeParameterInfos<Args...>());

    methodInfo.setInvoke(
        [methodPtr](void *obj, PhVariant *args, size_t) -> PhVariant {
          return invokeHelper<false, RetType, Args...>(
              obj, methodPtr, args, std::index_sequence_for<Args...>{});
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return lastCallableScope();
  }

  // method() — const member function
  template <typename RetType, typename... Args>
  CallableScope method(std::string_view name,
                       RetType (T::*methodPtr)(Args...) const) {
    using D = std::decay_t<RetType>;
    if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      PhReflectionDetail::ensureContainerRegistered<D>();
    }
    PhReflectionDetail::registerContainerArgs<Args...>();

    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnTypeId(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));
    methodInfo.setConst(true);
    methodInfo.setStatic(false);

    methodInfo.setParameters(PhReflectionDetail::makeParameterInfos<Args...>());

    methodInfo.setInvoke(
        [methodPtr](void *obj, PhVariant *args, size_t) -> PhVariant {
          return invokeHelper<true, RetType, Args...>(
              obj, methodPtr, args, std::index_sequence_for<Args...>{});
        });

    _typeInfo->addMethod(std::move(methodInfo));
    return lastCallableScope();
  }

  // An inherited member function, called on a T (see readonly_property).
  template <typename Base, typename RetType, typename... Args>
    requires(std::is_base_of_v<Base, T> && !std::is_same_v<Base, T>)
  CallableScope method(std::string_view name,
                       RetType (Base::*methodPtr)(Args...)) {
    return method(name, static_cast<RetType (T::*)(Args...)>(methodPtr));
  }
  template <typename Base, typename RetType, typename... Args>
    requires(std::is_base_of_v<Base, T> && !std::is_same_v<Base, T>)
  CallableScope method(std::string_view name,
                       RetType (Base::*methodPtr)(Args...) const) {
    return method(name, static_cast<RetType (T::*)(Args...) const>(methodPtr));
  }

  // static_method() — free function
  template <typename RetType, typename... Args>
  CallableScope static_method(std::string_view name,
                              RetType (*funcPtr)(Args...)) {
    using D = std::decay_t<RetType>;
    if constexpr (SequentialContainer<D> || AssociativeContainer<D>) {
      PhReflectionDetail::ensureContainerRegistered<D>();
    }
    PhReflectionDetail::registerContainerArgs<Args...>();

    PhMethodInfo methodInfo;
    methodInfo.setName(std::string(name));
    methodInfo.setReturnTypeId(
        &typeid(PhTypeTraits::get_reflected_type_t<RetType>));
    methodInfo.setConst(false);
    methodInfo.setStatic(true);

    methodInfo.setParameters(PhReflectionDetail::makeParameterInfos<Args...>());

    methodInfo.setInvoke([funcPtr](void *, PhVariant *args,
                                   size_t) -> PhVariant {
      if constexpr (sizeof...(Args) == 0) {
        if constexpr (std::is_void_v<RetType>) {
          funcPtr();
          return PhVariant();
        } else {
          return PhReflectionDetail::resultToVariant(funcPtr());
        }
      } else {
        return [&]<size_t... Is>(std::index_sequence<Is...>) {
          if constexpr (std::is_void_v<RetType>) {
            funcPtr(
                PhReflectionDetail::getArgumentFromVariant<Args>(args[Is])...);
            return PhVariant();
          } else {
            return PhReflectionDetail::resultToVariant(funcPtr(
                PhReflectionDetail::getArgumentFromVariant<Args>(args[Is])...));
          }
        }(std::index_sequence_for<Args...>{});
      }
    });

    _typeInfo->addMethod(std::move(methodInfo));
    return lastCallableScope();
  }

  template <typename Base> PhType &base_class() {
    static_assert(std::is_base_of_v<Base, T>, "Invalid base class");

    PhTypeInfo *baseType = PhTypeRegistry::getType<Base>();
    if (!baseType) {
      baseType = PhTypeRegistry::registerProvisionalType<Base>(
          PhTypeTraits::typeNameOf<Base>());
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

  // module() -- declares which namespace this type belongs to. Equivalent to
  // PhModule(name).type<T>(), but stated where the type itself is declared,
  // which is where it is hardest to forget.
  PhType &module(std::string_view name) {
    PhTypeRegistry::registerModule(name)->addType(_typeInfo);
    return *this;
  }

  // constant() -- a value that belongs to the type rather than an instance.
  template <typename ValueType>
  ConstantScope constant(std::string_view name, ValueType value) {
    using D = std::decay_t<ValueType>;
    _typeInfo->addConstant(
        PhConstantInfo(name, PhVariant(value), resolvePropType<D>()));
    return ConstantScope(*this, _typeInfo->getConstant(name));
  }

  template <typename V> PhType &type_meta(std::string_view key, V &&value) {
    _typeInfo->addMetadata(key, std::forward<V>(value));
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
    signalInfo.setEventTypeId(&typeid(EventType));
    signalInfo.setCopyEvent([](const void *event) {
      return PhVariant::fromSharedPtr(
          std::make_shared<EventType>(*static_cast<const EventType *>(event)),
          &typeid(EventType));
    });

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

  // signal() for a type that hands out its signal: anything that names its
  // EventType and has connect(callback) -> id / disconnect(id) (PhSignal does).
  // Taken by shape, so reflection does not depend on where the signal lives.
  //
  //     PhSignal<PhSceneOpenedEvent> &opened();
  //     .signal("opened", &PhSceneServer::opened)
  template <typename Owner, typename Signal>
    requires requires { typename Signal::EventType; }
  PhType &signal(std::string_view name, Signal &(Owner::*accessor)()) {
    using EventType = typename Signal::EventType;
    PhSignalInfo signalInfo;
    signalInfo.setName(std::string(name));
    signalInfo.setEventTypeId(&typeid(EventType));
    signalInfo.setCopyEvent([](const void *event) {
      return PhVariant::fromSharedPtr(
          std::make_shared<EventType>(*static_cast<const EventType *>(event)),
          &typeid(EventType));
    });
    signalInfo.setConnect(
        [accessor](void *obj,
                   std::function<void(const void *)> cb) -> uint64_t {
          return (static_cast<T *>(obj)->*accessor)().connect(
              [cb](const EventType &event) { cb(&event); });
        });
    signalInfo.setDisconnect([accessor](void *obj, uint64_t id) {
      (static_cast<T *>(obj)->*accessor)().disconnect(id);
    });
    _typeInfo->addSignal(std::move(signalInfo));
    return *this;
  }

  // Set default arguments on the last registered method or constructor.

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
