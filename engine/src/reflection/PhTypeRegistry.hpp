#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhTypeKind.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

class PhTypeInfo;
class PhEnumInfo;
class PhModuleInfo;

// The typeid every dynamic type reports. It identifies the family, not the
// individual type -- dynamic types are told apart by name, which is why they
// live outside the typeid index.
struct PH_API PhDynamicType {};

class PH_API PhTypeRegistry {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  PhTypeRegistry();
  ~PhTypeRegistry();

  friend class PhRegistrationBlock;
  // Everything `owner`'s blocks registered: its types, its modules' functions
  // and constants, and the modules left with nothing in them.
  static void withdraw(std::string_view owner);
  // Sets `owner`'s types aside, or takes them up again (isOffered).
  static void setAside(std::string_view owner, bool aside);

  static PhTypeInfo *registerTypeImpl(const std::type_info &typeInfo,
                                      std::string_view name, PhTypeKind kind,
                                      bool provisional = false);
  // A type is its declarer's alone: two owners' members in one would leave it
  // pointing into whichever goes first.
  static void requireFree(const std::type_info &typeInfo,
                          std::string_view name);

public:
  // Thrown out of an owner's block, to PhRegistrationBlock::run().
  struct Taken : std::runtime_error {
    using std::runtime_error::runtime_error;
  };

  // What kind a C++ type registers as. Containers are recognised only once
  // PhContainerInfo is installed, so this answers Class for them.
  template <typename T> static constexpr PhTypeKind kindOf() {
    if constexpr (std::is_enum_v<T>)
      return PhTypeKind::Enum;
    else if constexpr (std::is_arithmetic_v<T> ||
                       std::is_same_v<T, std::string>)
      return PhTypeKind::Primitive;
    else
      return PhTypeKind::Class;
  }

  PhTypeRegistry(const PhTypeRegistry &) = delete;
  PhTypeRegistry &operator=(const PhTypeRegistry &) = delete;

  static PhTypeRegistry &instance();

  // The one way a type gets a base: what it derives from and what derives from
  // the base are then always the same links.
  static void registerInheritance(PhTypeInfo *derived, PhBaseClassInfo base);

  // What a type was called before: files and scripts still say it. The name
  // finds the type as long as no other has it. `values` are of the properties
  // that tell now what the name told then.
  using Values = std::vector<std::pair<std::string, PhVariant>>;
  static void registerFormerName(PhTypeInfo *type, std::string_view name,
                                 Values values);
  // Sets those of `name` on an object of its type, but the ones `has` says are
  // set already. None where it is no former name.
  static void
  applyFormerValues(std::string_view name, void *object,
                    const std::function<bool(const std::string &)> &has);
  // An object of the type that is or was called so; nothing when there is none
  // to make.
  static PhVariant create(std::string_view name);

  // Every type, set aside or not: a name or a C++ type is all it takes.
  static PhTypeInfo *findType(const std::type_info *typeInfo);
  static PhTypeInfo *findType(std::string_view name);
  // The ones offered. What lists types -- a menu, the importers an extension
  // has, the codecs, the stubs -- lists these.
  static std::vector<PhTypeInfo *> allTypes();

  // Whether a type is one to offer: false for one of a plugin left running
  // that the project does not use (PhRegistrationBlock::setAside). Such a type
  // is still there to be found -- what exists of it loads and runs, and its
  // plugin's own code finds it -- but nothing offers it to make more of.
  static bool isOffered(const PhTypeInfo *type);

  static bool isRegistered(const std::type_info *typeInfo);
  static size_t typeCount();

  // Every type below this one, not itself, of those offered.
  static std::vector<PhTypeInfo *> getAllDerivedTypes(PhTypeInfo *baseType);
  // PhTypeInfo::isDerivedFrom by name, for what only has the names. False when
  // either is not one of a type.
  static bool isDerivedFrom(std::string_view typeName,
                            std::string_view baseName);

  // Enums are ordinary registry entries whose PhTypeInfo carries a PhEnumInfo,
  // so there is one table, one owner and one name space for every reflected
  // type. These accessors are conveniences over that single table.
  static PhEnumInfo *registerEnum(const std::type_info *typeInfo,
                                  std::string_view name,
                                  const std::type_info *underlyingType);
  static PhEnumInfo *findEnumInfo(const std::type_info *typeInfo);
  static PhEnumInfo *findEnumInfo(std::string_view name);
  static std::vector<PhEnumInfo *> allEnums();

  // Modules give constants and free functions a home. Names are dot separated
  // and intermediate modules are created on demand, so registering
  // "Scene.Graph" also creates "Scene". The root module has an empty name.
  //
  // Names carry no vendor prefix: engine modules are "Math" / "Scene3d", and a
  // plugin uses its own name ("Bullet", "Mujoco"). Whether to namespace them
  // further is the binding layer's decision, not the registry's.
  static PhModuleInfo *registerModule(std::string_view name);
  static PhModuleInfo *findModule(std::string_view name);
  static PhModuleInfo *rootModule();
  static std::vector<PhModuleInfo *> allModules();

  // Types whose identity is a name rather than a C++ class. A scripting
  // language registers its classes this way, so a script class is a reflected
  // type like any other: serialization writes its name, the property panel
  // lists its properties, the AI tools reach it. What makes it work at the
  // instance level is PhObject::typeInfo(), which a scripted instance
  // overrides to return one of these.
  //
  // `base` is the native type the script class derives from and must already be
  // registered; the cast to it is the identity, because the instance really is
  // an object of the base type carrying a script. Fails (nullptr) when the name
  // is taken -- a script class may not shadow a C++ type or another script
  // class.
  //
  // `module` is the one it belongs to, gone again with its last type. Empty for
  // none.
  static PhTypeInfo *registerDynamicType(std::string_view name,
                                         PhTypeInfo *base,
                                         std::string_view module = {});
  // The same for an enum a script declares. Values are added by the caller and
  // may be replaced on a reload; what matters here is that the name resolves,
  // because that is how a property says which enum it holds and how the panel
  // finds the choices to offer. Returns the existing one when the name is
  // already a dynamic enum, null when it is taken by anything else.
  static PhEnumInfo *registerDynamicEnum(std::string_view name,
                                         std::string_view module = {});
  // The caller is responsible for there being no live instances left: their
  // typeInfo() would dangle.
  static bool unregisterDynamicType(std::string_view name);

  static bool isDynamicType(const PhTypeInfo *type);

  // A declaration (PhType): refused when the type or the name is another's.
  template <typename T> static PhTypeInfo *declareType(std::string_view name) {
    requireFree(typeid(T), name);
    return registerType<T>(name);
  }
  // Anyone's who is first: a builtin, a container.
  template <typename T> static PhTypeInfo *registerType(std::string_view name) {
    return registerTypeImpl(typeid(T), name, kindOf<T>());
  }
  // A type reached before it is declared -- a property's type, a base --
  // entered under a name of its own (its C++ one), which its declaration
  // (PhType, PhEnum) replaces whenever that runs. The order in which
  // translation units register is unspecified: link-time optimisation changed
  // it, and a nested enum then kept the name `Scene::SceneState`.
  template <typename T>
  static PhTypeInfo *registerProvisionalType(std::string_view name) {
    return registerTypeImpl(typeid(T), name, kindOf<T>(), true);
  }

  template <typename T> static PhTypeInfo *getType() {
    return findType(&typeid(T));
  }

  template <typename T> static bool isRegistered() {
    return isRegistered(&typeid(T));
  }

  template <typename E>
    requires std::is_enum_v<E>
  static PhEnumInfo *registerEnum(std::string_view name) {
    return registerEnum(&typeid(E), name, &typeid(std::underlying_type_t<E>));
  }

  template <typename E>
    requires std::is_enum_v<E>
  static PhEnumInfo *getEnumInfo() {
    return findEnumInfo(&typeid(E));
  }
};
