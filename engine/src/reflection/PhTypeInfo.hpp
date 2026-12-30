#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhSignalInfo.hpp"
#include "reflection/PhTypeKind.hpp"
#include "reflection/PhVariant.hpp"

#include <concepts>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <vector>

class PhConstructorInfo;
class PhContainerInfo;
class PhModuleInfo;

struct PH_API PhCreateResult {
  bool success = false;
  PhVariant value;
  std::string diagnostic;

  static PhCreateResult ok(PhVariant value);
  static PhCreateResult fail(std::string diagnostic);
};

// A lifecycle entry point a script class may implement.
//
// The signature is the registered method's own, resolved on read rather than
// copied when the hook is declared:
// `.virtualMethod(...).params({"deltaTime"})` names the parameter after the
// hook is recorded, and a copy taken at declaration would keep the unnamed one
// forever.
struct PH_API PhScriptHookInfo {
  PhMethodInfo signature;
  // Pure virtual in C++: there is no base implementation to fall back to, so a
  // script class that does not provide it is rejected when it is defined,
  // rather than silently doing nothing at the point it was meant to act.
  bool required = false;
};

template <typename T>
concept PhVariantContainer = requires(T t) {
  requires std::ranges::contiguous_range<T>;
  requires std::convertible_to<std::ranges::range_value_t<T>, PhVariant>;
};

class PH_API PhTypeInfo : public PhMetadataHolder {
private:
  friend class PhModuleInfo;
  friend class PhTypeRegistry;
  struct Impl;
  std::unique_ptr<Impl> _impl;

  // Set through PhModuleInfo::addType only, which keeps both directions of the
  // membership link in step.
  void setModuleInternal(PhModuleInfo *module);
  // By PhTypeRegistry only, which keeps its name index in step.
  void setName(std::string_view name);
  // By PhTypeRegistry only: whose block registered it.
  void setOwner(std::string_view owner);
  // By PhTypeRegistry only: a dynamic type as it was before anything was
  // declared on it, at the address it has.
  void reset();
  // By PhTypeRegistry only, which knows the types derived from each.
  void addBaseClass(PhBaseClassInfo base);
  void removeBaseClass(const PhTypeInfo *type);

  // The nearest type that states something under a name, this one first, then
  // its bases; this one when none does.
  const PhTypeInfo &statingType(std::string_view metadataName) const;

  PhVariant createImpl(std::span<const PhVariant> args);
  PhCreateResult tryCreateImpl(std::span<const PhVariant> args);

public:
  PhTypeInfo(std::string_view name, const std::type_info &typeInfo);
  ~PhTypeInfo();

  PhTypeInfo(const PhTypeInfo &) = delete;
  PhTypeInfo &operator=(const PhTypeInfo &) = delete;
  PhTypeInfo(PhTypeInfo &&) = delete;
  PhTypeInfo &operator=(PhTypeInfo &&) = delete;

  const std::string &name() const;
  const std::type_info &typeInfo() const;
  // The C++ class an object of this type is: its own, or the one a script's
  // class extends -- those all share one typeid, which a PhVariant of an object
  // cannot be cast by.
  const std::type_info &nativeTypeInfo() const;
  std::type_index typeIndex() const;
  PhTypeKind kind() const;
  // The module this type belongs to, or the root module. Bindings need the
  // type -> module direction to place a class, so the link is kept on both
  // sides and PhModuleInfo::addType is the only writer.
  PhModuleInfo *module() const;
  // The plugin whose code it is, which goes when the plugin does. Empty for
  // the application's own and for a script's (PhTypeRegistry::isDynamicType).
  const std::string &owner() const;
  // "Math.PhVector3f". name() stays the bare, stable name that
  // serialization writes, so this is derived rather than stored.
  std::string qualifiedName() const;
  // What the type or the nearest of its bases states under a key: a type that
  // states it itself wins over its base, whichever was registered first. meta()
  // answers for the type alone.
  auto inheritedMeta(const auto &key) const {
    return statingType(key.name).meta(key);
  }

  void setKind(PhTypeKind kind);
  bool isAbstract() const;
  void setAbstract(bool value);

  void setContainerInfo(PhContainerInfo &&info);
  PhContainerInfo *containerInfo() const;
  bool isContainer() const;

  void addConstructor(PhConstructorInfo &&ctor);

  size_t constructorCount() const;
  const PhConstructorInfo *getConstructorAt(size_t index) const;
  PhConstructorInfo *getConstructorAt(size_t index);
  const std::vector<PhConstructorInfo> &constructors() const;

  void setSingletonInstanceGetter(std::function<PhVariant()> func);
  PhVariant instance() const;
  bool isSingleton() const;

  // Enum detail owned by this type, exactly as containers own PhContainerInfo.
  void setEnumInfo(PhEnumInfo &&enumInfo);
  PhEnumInfo *enumInfo() const;
  bool isEnum() const;
  void addInnerEnum(std::string_view name, PhEnumInfo *enumInfo);
  std::vector<PhEnumInfo *> innerEnums() const;

  template <PhVariantContainer Container>
  PhVariant create(const Container &args) {
    return tryCreate(args).value;
  }

  template <PhVariantContainer Container>
  PhCreateResult tryCreate(const Container &args) {
    std::vector<PhVariant> vec;
    if constexpr (std::ranges::sized_range<Container>) {
      vec.reserve(std::ranges::size(args));
    }
    std::ranges::copy(args, std::back_inserter(vec));
    return tryCreateImpl(vec);
  }

  PhVariant create(std::initializer_list<PhVariant> args) {
    return tryCreate(args).value;
  }

  PhCreateResult tryCreate(std::initializer_list<PhVariant> args) {
    return tryCreateImpl({args.begin(), args.end()});
  }

  PhVariant create() { return createImpl({}); }
  PhCreateResult tryCreate() { return tryCreateImpl({}); }

  void addProperty(PhPropertyInfo &&prop);
  // A property in one call: what PhType<T>::property() is made of, kept out of
  // the template so that each declaration does not repeat it. A property
  // without a setter is read-only; for `reference` see PhPropertyInfo::refType.
  PhPropertyInfo *addProperty(std::string_view name, PhTypeInfo *type,
                              const std::type_info *typeId,
                              std::function<PhVariant(void *)> &&getter,
                              PhPropertyInfo::Setter &&setter,
                              bool reference = false);
  PhPropertyInfo *findProperty(std::string_view name);

  // Drop every member declared directly on this type. Only a type whose
  // definition can change at runtime has any use for these: redefining a script
  // class replaces its members while keeping the PhTypeInfo itself, because
  // live scenes hold pointers to it.
  void clearProperties();
  void clearMethods();
  void clearSignals();

  // Find a property by name in this type or any base class. On success the
  // object pointer is adjusted to the property's declaring type via base casts.
  PhPropertyInfo *resolveProperty(std::string_view name, void *obj,
                                  void **adjustedObj);

  size_t propertyCount() const;
  const PhPropertyInfo *getPropertyAt(size_t index) const;
  PhPropertyInfo *getPropertyAt(size_t index);
  const std::vector<PhPropertyInfo> &properties() const;

  PhVariant getPropertyValue(void *obj, std::string_view name);
  PhPropertyResult tryGetPropertyValue(void *obj, std::string_view name);

  template <typename T>
    requires std::convertible_to<T, PhVariant>
  bool setPropertyValue(void *obj, std::string_view name, T &&value) {
    return trySetPropertyValue(obj, name, std::forward<T>(value)).success;
  }

  template <typename T>
    requires std::convertible_to<T, PhVariant>
  PhPropertyResult trySetPropertyValue(void *obj, std::string_view name,
                                       T &&value) {
    if (auto *prop = findProperty(name)) {
      return prop->trySetValue(obj, PhVariant(std::forward<T>(value)));
    }
    return PhPropertyResult::fail(
        std::format("Type '{}' has no property '{}'", this->name(), name));
  }

  void addMethod(PhMethodInfo &&method);
  // First declared overload of `name`, for callers that only need identity.
  PhMethodInfo *findMethod(std::string_view name);
  // Overload resolution by argument list, exactly as a constructor is chosen:
  // methods sharing a name form an overload set, and the reflected API keeps
  // the same shape as the C++ one instead of forcing declarations to be
  // renamed apart.
  PhMethodInfo *findMethod(std::string_view name,
                           std::span<const PhVariant> args);
  // Every overload of `name`, in declaration order. Bindings describe them all.
  std::vector<PhMethodInfo *> getMethodOverloads(std::string_view name);
  bool hasMethod(std::string_view name) const;

  // A method by name, here or on a base, with `obj` adjusted to the type that
  // declares it (as resolveProperty does). The nearest type to declare the name
  // hides its bases' overloads of it, as in C++.
  PhMethodInfo *resolveMethod(std::string_view name, void *obj,
                              void **adjustedObj);
  // The overload `args` fit.
  PhMethodInfo *resolveMethod(std::string_view name,
                              std::span<const PhVariant> args, void *obj,
                              void **adjustedObj);

  size_t methodCount() const;
  const PhMethodInfo *getMethodAt(size_t index) const;
  PhMethodInfo *getMethodAt(size_t index);
  const std::vector<PhMethodInfo> &methods() const;

  PhInvokeResult tryInvoke(std::string_view methodName, void *obj,
                           std::span<const PhVariant> args);

  // --- Script extension points --------------------------------------------
  //
  // Two separate statements, and they are separate because Component3d makes
  // them separately: it declares no hook of its own yet is one of the bases a
  // script is written against, running the lifecycle SceneObject declares.
  //
  // `scriptable` is the promise -- a script may extend this type -- and it is
  // opt-in because inheriting the lifecycle is not the same as offering to be
  // extended; every scene type inherits it.
  //
  // The hooks are the extension points declared here, which `.virtualMethod()`
  // records next to the phCallScriptHook() call it describes. What a script may
  // implement is those plus its bases'.
  void setScriptable(bool scriptable);
  bool isScriptable() const;

  void addScriptHook(std::string name, bool required);
  // By value: each hook is paired with the method of that name as it stands
  // now, so what a caller reads is what was registered, params and all.
  std::vector<PhScriptHookInfo> scriptHooks() const;

  // A virtual of a base that this C++ class has no override of, its bases
  // neither: calling it does what the base does. Said as the type is
  // registered, for the virtuals the base asks about (PhType).
  void noteLeftAsIs(std::string_view virtualName);
  bool isLeftAsIs(std::string_view virtualName) const;

  void addSignal(PhSignalInfo &&signal);
  PhSignalInfo *findSignal(std::string_view name);
  const PhSignalInfo *findSignal(std::string_view name) const;
  // A signal by name, here or on a base, with `obj` adjusted to the type that
  // declares it: what PhSignalInfo::connect takes (as resolveProperty does).
  const PhSignalInfo *resolveSignal(std::string_view name, void *obj,
                                    void **adjustedObj) const;

  size_t signalCount() const;
  const PhSignalInfo *getSignalAt(size_t index) const;
  PhSignalInfo *getSignalAt(size_t index);
  const std::vector<PhSignalInfo> &signalInfos() const;

  template <PhVariantContainer Container>
  PhVariant invoke(std::string_view methodName, void *obj,
                   const Container &args) {
    return tryInvoke(methodName, obj, args).value;
  }

  template <PhVariantContainer Container>
  PhInvokeResult tryInvoke(std::string_view methodName, void *obj,
                           const Container &args) {
    std::vector<PhVariant> vec;
    if constexpr (std::ranges::sized_range<Container>) {
      vec.reserve(std::ranges::size(args));
    }
    std::ranges::copy(args, std::back_inserter(vec));
    return tryInvoke(methodName, obj, std::span<const PhVariant>(vec));
  }

  PhVariant invoke(std::string_view methodName, void *obj,
                   std::initializer_list<PhVariant> args) {
    return tryInvoke(methodName, obj, std::span<const PhVariant>(args)).value;
  }

  PhInvokeResult tryInvoke(std::string_view methodName, void *obj,
                           std::initializer_list<PhVariant> args) {
    return tryInvoke(methodName, obj, std::span<const PhVariant>(args));
  }

  PhVariant invoke(std::string_view methodName, void *obj) {
    return tryInvoke(methodName, obj, std::span<const PhVariant>()).value;
  }

  PhInvokeResult tryInvoke(std::string_view methodName, void *obj) {
    return tryInvoke(methodName, obj, std::span<const PhVariant>());
  }

  // --- Inheritance ---------------------------------------------------------

  // The types this one is declared to derive from, not theirs in turn.
  const std::vector<PhBaseClassInfo> &baseClasses() const;
  // Whether it is `base` or derives from it. False for null.
  bool isDerivedFrom(const PhTypeInfo *base) const;
  // This type, then every type it derives from, nearest first and each once.
  // What looks behaviour up by type goes through them in this order, so what a
  // type says wins over its base, whichever was registered first.
  std::vector<PhTypeInfo *> lineage();
  std::vector<const PhTypeInfo *> lineage() const;
  // An object of this type as one of `target`, this type or one it derives
  // from. Null when it is neither, and for a null object.
  void *castTo(void *object, const PhTypeInfo *target) const;
  // Whether an object of this type is offered where a reference asks for
  // `asked`: it is derived from it, and no type on the way there says it is
  // offered only by its own name (PhMeta::OfferedByName). The one answer for
  // the property panel's picker, its drops and an agent's candidates.
  bool isOfferedFor(const PhTypeInfo *asked) const;

  // Names reachable on an instance: this type's and every base's, bases first,
  // each once.
  std::vector<std::string> allPropertyNames() const;
  std::vector<std::string> allMethodNames() const;
};
