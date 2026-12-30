#pragma once

#include "reflection/PhCallableBuilder.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhDeclared.hpp"
#include "reflection/PhEnum.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhSignalInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhTypeTraits.hpp"
#include "reflection/PhVariant.hpp"
#include "reflection/PhVariantCast.hpp"

#include <format>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

template <typename T, typename E> class PhInnerEnum;

template <typename T> class PhType {
private:
  using MethodMember = PhDeclared<PhType, PhMethodInfo>;
  using ConstructorMember = PhDeclared<PhType, PhConstructorInfo>;
  using PropertyMember = PhDeclared<PhType, PhPropertyInfo>;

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
    if constexpr (PhTypeTraits::FixedArray<D>) {
      return resolvePropType<PhTypeTraits::get_reflected_type_t<D>>();
    } else if constexpr (PhTypeTraits::AnyPointer<D>) {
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
    } else if constexpr (PhTypeTraits::FixedArray<D>) {
      return [rawGet](void *obj) -> PhVariant {
        const D &values = rawGet(obj);
        return PhVariant(
            std::make_shared<PhTypeTraits::get_reflected_type_t<D>>(
                values.begin(), values.end()));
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

  // Build a setter from a raw mutator callable (void*, const PropType &) ->
  // void. It answers whether the value was one the property takes; when it was
  // not, the mutator is not called.
  template <typename PropType>
  static PhPropertyInfo::Setter makeSetter(auto rawSet) {
    return [rawSet](void *obj, const PhVariant &value) {
      const auto converted = PhVariantCast::convert<PropType>(value);
      if (converted)
        rawSet(obj, *converted);
      return static_cast<bool>(converted);
    };
  }

  template <typename... Args, size_t... Is>
  static PhVariant constructHelper(PhVariant *args,
                                   std::index_sequence<Is...>) {
    return PhVariant(std::make_shared<T>(static_cast<Args>(
        *PhVariantCast::require<std::decay_t<Args>>(args[Is]))...));
  }

  MethodMember addMethod(PhMethodInfo method) {
    _typeInfo->addMethod(std::move(method));
    return MethodMember(*this,
                        _typeInfo->getMethodAt(_typeInfo->methodCount() - 1));
  }

  template <typename Get>
  using ValueOf = std::decay_t<std::invoke_result_t<Get, const T &>>;

  template <typename Get> static auto reader(Get get) {
    return [get](void *obj) -> decltype(auto) {
      return std::invoke(get, *static_cast<const T *>(obj));
    };
  }

  // ⚠️ A setter of another number type compiles and drops what does not fit.
  template <typename D, typename Ret, typename Class, typename Value>
  static constexpr void checkSetter(Ret (Class::*)(Value)) {
    static_assert(!std::is_arithmetic_v<D> ||
                      std::is_same_v<D, std::decay_t<Value>>,
                  "the getter and the setter are of different number types");
  }
  template <typename D> static constexpr void checkSetter(const auto &) {}

  // Hands a property to the type: everything that does not depend on D is
  // done by PhTypeInfo::addProperty, once rather than in every declaration.
  // The declared typeid goes along with the resolved type, so a type
  // registered after this property still resolves on first access.
  template <typename D>
  PropertyMember declareProperty(std::string_view name,
                                 std::function<PhVariant(void *)> &&getter,
                                 PhPropertyInfo::Setter &&setter) {
    return PropertyMember(
        *this,
        _typeInfo->addProperty(name, resolvePropType<D>(),
                               &typeid(PhTypeTraits::get_reflected_type_t<D>),
                               std::move(getter), std::move(setter),
                               PhTypeTraits::PhRefPointer<D>));
  }

public:
  explicit PhType(std::string_view name) {
    _typeInfo = PhTypeRegistry::declareType<T>(name);
    if constexpr (std::is_abstract_v<T>) {
      _typeInfo->setAbstract(true);
    }
    // What a base wants to know of every class derived from it.
    if constexpr (requires { T::template noteKind<T>(*_typeInfo); })
      T::template noteKind<T>(*_typeInfo);
  }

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

  template <typename... Args> ConstructorMember constructor() {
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
    return ConstructorMember(
        *this, _typeInfo->getConstructorAt(_typeInfo->constructorCount() - 1));
  }

  template <typename E>
    requires std::is_enum_v<E>
  PhInnerEnum<T, E> beginEnum(std::string_view name) {
    return PhInnerEnum<T, E>(*this, name);
  }

  // A property read and written through any two things callable on the object:
  // member functions, its own or a base's, and lambdas where there is work to
  // do.
  //
  //     .property("pitch", &PhVoice::pitch, &PhVoice::setPitch)
  template <typename Get, typename Set>
    requires(!std::is_function_v<Get>)
  PropertyMember property(std::string_view name, Get get, Set set) {
    using D = ValueOf<Get>;
    checkPropertyType<D, true>();
    checkSetter<D>(set);
    return declareProperty<D>(name, makeGetter<D>(reader(get)),
                              makeSetter<D>([set](void *obj, const D &value) {
                                std::invoke(set, *static_cast<T *>(obj), value);
                              }));
  }

  // The same for a getter that is overloaded, which has to be named:
  //
  //     .property<const PhTimeline &() const>("timeline", &X::timeline, ...)
  template <typename Signature, typename Set>
    requires std::is_function_v<Signature>
  PropertyMember property(std::string_view name, Signature T::*get, Set set) {
    return property<Signature T::*, Set>(name, get, set);
  }

  // A member variable. A class is lent rather than copied, so what reads it
  // can change it in place.
  template <typename Value, typename Class>
    requires(!std::is_function_v<Value>)
  PropertyMember property(std::string_view name, Value Class::*member) {
    using D = std::decay_t<Value>;
    checkPropertyType<D, true>();
    constexpr bool lent = PhContainerValueObject<D> &&
                          !SequentialContainer<D> && !AssociativeContainer<D> &&
                          !PhTypeTraits::FixedArray<D>;
    return declareProperty<D>(
        name, makeGetter<D, lent>([member](void *obj) -> decltype(auto) {
          return static_cast<T *>(obj)->*member;
        }),
        makeSetter<D>([member](void *obj, const D &value) {
          static_cast<T *>(obj)->*member = value;
        }));
  }

  // A property nothing writes: a getter, or a member variable (copied).
  template <typename Get>
    requires(!std::is_function_v<Get>)
  PropertyMember readOnlyProperty(std::string_view name, Get get) {
    using D = ValueOf<Get>;
    checkPropertyType<D, false>();
    return declareProperty<D>(name, makeGetter<D>(reader(get)), nullptr);
  }
  template <typename Signature>
    requires std::is_function_v<Signature>
  PropertyMember readOnlyProperty(std::string_view name, Signature T::*get) {
    return readOnlyProperty<Signature T::*>(name, get);
  }

  // virtualMethod() — a method a script may override.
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
  template <typename Member>
  MethodMember virtualMethod(std::string_view name, Member member,
                             bool required = false) {
    _typeInfo->addScriptHook(std::string(name), required);
    return method(name, member);
  }

  // A member function, the type's own or a base's. One of several overloads is
  // named by its signature:
  //
  //     .method<void(const PhColor &)>("fill", &PhImage::fill)
  //
  // ⚠️ Always named: GCC takes some unnamed ones that Clang does not.
  template <typename Member>
    requires std::is_member_function_pointer_v<Member>
  MethodMember method(std::string_view name, Member member) {
    return addMethod(PhReflectionDetail::makeMethodInfo<T>(name, member));
  }
  template <typename Signature>
    requires std::is_function_v<Signature>
  MethodMember method(std::string_view name, Signature T::*member) {
    return addMethod(PhReflectionDetail::makeMethodInfo<T>(name, member));
  }

  // A free function, under the type's name.
  template <typename Signature>
  MethodMember staticMethod(std::string_view name, Signature *function) {
    return addMethod(PhReflectionDetail::makeFunctionInfo(name, function));
  }

  template <typename Base> PhType &base() {
    static_assert(std::is_base_of_v<Base, T>, "Invalid base class");

    PhTypeInfo *baseType = PhTypeRegistry::getType<Base>();
    if (!baseType) {
      baseType = PhTypeRegistry::registerProvisionalType<Base>(
          PhTypeTraits::typeNameOf<Base>());
    }

    PhTypeRegistry::registerInheritance(
        _typeInfo, {baseType, [](void *derived) -> void * {
                      return static_cast<Base *>(static_cast<T *>(derived));
                    }});
    return *this;
  }

  template <typename RetType> PhType &singletonInstance(RetType (*funcPtr)()) {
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

  // What the type was called before, and what of its properties said the same
  // then as the name: files, scripts and formulas that have it go on working
  // (PhTypeRegistry::registerFormerName).
  //
  //     .formerName("VectorShape", {{"shape", static_cast<int>(Kind::Path)}})
  PhType &formerName(std::string_view name,
                     PhTypeRegistry::Values values = {}) {
    PhTypeRegistry::registerFormerName(_typeInfo, name, std::move(values));
    return *this;
  }

  // module() -- declares which namespace this type belongs to. Equivalent to
  // PhModule(name).type<T>(), but stated where the type itself is declared,
  // which is where it is hardest to forget.
  PhType &module(std::string_view name) {
    PhTypeRegistry::registerModule(name)->addType(_typeInfo);
    return *this;
  }

  PhType &typeMeta(const PhMetaFlag &key) {
    _typeInfo->setMeta(key);
    return *this;
  }
  template <typename V>
  PhType &typeMeta(const PhMetaKey<V> &key,
                   typename PhMetaKey<V>::Argument value) {
    _typeInfo->setMeta(key, value);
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

  PhTypeInfo *typeInfo() const { return _typeInfo; }
};

// An enum declared inside a type: `.beginEnum<State>("State")`, its values,
// `.endEnum()` back to the type.
template <typename T, typename E>
class PhInnerEnum : public PhEnumValues<PhInnerEnum<T, E>, E> {
private:
  PhType<T> _parent;

public:
  PhInnerEnum(const PhType<T> &parent, std::string_view name)
      : PhEnumValues<PhInnerEnum, E>(name), _parent(parent) {
    parent.typeInfo()->addInnerEnum(name, this->enumInfo());
    // An enum declared inside a type belongs where that type does. Left
    // module-less it would be reachable only by its bare name, which is the
    // one thing the module rule exists to prevent -- and a binding that
    // namespaces by module would have nowhere to put it.
    if (PhModuleInfo *module = parent.typeInfo()->module())
      module->addType(PhTypeRegistry::getType<E>());
  }

  PhType<T> endEnum() { return _parent; }
};
