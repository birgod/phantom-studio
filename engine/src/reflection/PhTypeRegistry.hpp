#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhTypeKind.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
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

  // Internal implementation
  static PhTypeInfo *registerTypeImpl(const std::type_info &typeInfo,
                                      std::string_view name, PhTypeKind kind,
                                      bool provisional = false);

public:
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

  static PhTypeRegistry &getInstance();

  static void registerInheritance(PhTypeInfo *derived, PhTypeInfo *base);

  static PhTypeInfo *getType(const std::type_info *typeInfo);
  static PhTypeInfo *getTypeByName(std::string_view name);
  static std::vector<PhTypeInfo *> getAllTypes();

  static bool isRegistered(const std::type_info *typeInfo);
  static bool isRegistered(std::string_view name);
  static size_t getTypeCount();

  static std::vector<PhTypeInfo *> getDerivedTypes(PhTypeInfo *baseType);
  static std::vector<PhTypeInfo *> getBaseTypes(PhTypeInfo *derivedType);
  static std::vector<PhTypeInfo *> getAllDerivedTypes(PhTypeInfo *baseType);
  static bool isDerivedFrom(PhTypeInfo *derived, PhTypeInfo *base);

  // Enums are ordinary registry entries whose PhTypeInfo carries a PhEnumInfo,
  // so there is one table, one owner and one name space for every reflected
  // type. These accessors are conveniences over that single table.
  static PhEnumInfo *registerEnum(const std::type_info *typeInfo,
                                  std::string_view name,
                                  const std::type_info *underlyingType);
  static PhEnumInfo *getEnumInfo(const std::type_info *typeInfo);
  static PhEnumInfo *getEnumInfoByName(std::string_view name);
  static std::vector<PhEnumInfo *> getAllEnums();
  static bool isEnumRegistered(const std::type_info *typeInfo);
  static bool isEnumRegistered(std::string_view name);

  // Modules give constants and free functions a home. Names are dot separated
  // and intermediate modules are created on demand, so registering
  // "Scene.Graph" also creates "Scene". The root module has an empty name.
  //
  // Names carry no vendor prefix: engine modules are "Math" / "Scene3d", and a
  // plugin uses its own name ("Bullet", "Mujoco"). Whether to namespace them
  // further is the binding layer's decision, not the registry's.
  static PhModuleInfo *registerModule(std::string_view name);
  static PhModuleInfo *getModule(std::string_view name);
  static PhModuleInfo *getRootModule();
  static std::vector<PhModuleInfo *> getAllModules();

  // Types whose identity is a name rather than a C++ class. A scripting
  // language registers its classes this way, so a script class is a reflected
  // type like any other: serialization writes its name, the property panel
  // lists its properties, the AI tools reach it. What makes it work at the
  // instance level is PhObject::getTypeInfo(), which a scripted instance
  // overrides to return one of these.
  //
  // `base` is the native type the script class derives from and must already be
  // registered; the cast to it is the identity, because the instance really is
  // an object of the base type carrying a script. Fails (nullptr) when the name
  // is taken -- a script class may not shadow a C++ type or another script
  // class.
  static PhTypeInfo *registerDynamicType(std::string_view name,
                                         PhTypeInfo *base);
  // The same for an enum a script declares. Values are added by the caller and
  // may be replaced on a reload; what matters here is that the name resolves,
  // because that is how a property says which enum it holds and how the panel
  // finds the choices to offer. Returns the existing one when the name is
  // already a dynamic enum, null when it is taken by anything else.
  static PhEnumInfo *registerDynamicEnum(std::string_view name);
  // The caller is responsible for there being no live instances left: their
  // getTypeInfo() would dangle.
  static bool unregisterDynamicType(std::string_view name);

  // Forget a type registered by code that is about to go away -- a plugin being
  // unloaded. ⚠️ Not an optional tidy-up: a PhTypeInfo is little more than
  // pointers into that code (its constructor, its property accessors), so a
  // registry entry left behind is a call into an unmapped library the next time
  // anything walks it. Enums go the same way; they are registry entries too.
  //
  // The caller is responsible for there being no live instances and no held
  // PhTypeInfo pointers left.
  static bool unregisterType(std::string_view name);
  static bool isDynamicType(const PhTypeInfo *type);

  static void clear();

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
    return getType(&typeid(T));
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
    return getEnumInfo(&typeid(E));
  }

  template <typename E>
    requires std::is_enum_v<E>
  static bool isEnumRegistered() {
    return isEnumRegistered(&typeid(E));
  }
};
