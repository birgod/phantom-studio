#pragma once

#include "PhApi.hpp"
#include <memory>
#include <string_view>
#include <typeindex>
#include <typeinfo>
#include <vector>

class PhTypeInfo;
class PhEnumInfo;

class PH_API PhTypeRegistry {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  PhTypeRegistry();
  ~PhTypeRegistry();

  // Internal implementation
  static PhTypeInfo *registerTypeImpl(const std::type_info &typeInfo,
                                      std::string_view name);

public:
  PhTypeRegistry(const PhTypeRegistry &) = delete;
  PhTypeRegistry &operator=(const PhTypeRegistry &) = delete;

  static PhTypeRegistry &getInstance();

  // --- Type Registration & Query ---
  static void registerInheritance(PhTypeInfo *derived, PhTypeInfo *base);

  static PhTypeInfo *getType(std::type_index index);
  static PhTypeInfo *getTypeByName(std::string_view name);
  static std::vector<PhTypeInfo *> getAllTypes();

  static bool isRegistered(std::type_index typeIndex);
  static bool isRegistered(std::string_view name);
  static size_t getTypeCount();

  // --- Inheritance Query ---
  static std::vector<PhTypeInfo *> getDerivedTypes(PhTypeInfo *baseType);
  static std::vector<PhTypeInfo *> getBaseTypes(PhTypeInfo *derivedType);
  static std::vector<PhTypeInfo *> getAllDerivedTypes(PhTypeInfo *baseType);
  static bool isDerivedFrom(PhTypeInfo *derived, PhTypeInfo *base);

  // --- Enum Registration & Query ---
  static PhEnumInfo *registerEnum(const std::type_info *typeInfo,
                                  std::string_view name,
                                  const std::type_info *underlyingType);
  static PhEnumInfo *getEnumInfo(const std::type_info *typeInfo);
  static PhEnumInfo *getEnumInfoByName(std::string_view name);
  static std::vector<PhEnumInfo *> getAllEnums();
  static bool isEnumRegistered(const std::type_info *typeInfo);
  static bool isEnumRegistered(std::string_view name);

  // --- Utility ---
  static void clear();
  static void printInheritanceTree(PhTypeInfo *root = nullptr);

  // --- Template Methods ---
  template <typename T> static PhTypeInfo *registerType(std::string_view name) {
    return registerTypeImpl(typeid(T), name);
  }

  template <typename T> static PhTypeInfo *getType() {
    return getType(std::type_index(typeid(T)));
  }

  template <typename T> static bool isRegistered() {
    return isRegistered(std::type_index(typeid(T)));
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
