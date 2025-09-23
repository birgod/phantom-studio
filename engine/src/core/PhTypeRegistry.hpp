#pragma once

#include "PhApi.hpp"
#include "PhTypeInfo.hpp"
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <typeindex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class PH_API PhTypeRegistry {
private:
  std::unordered_map<std::string, std::unique_ptr<PhTypeInfo>> _typesByName;
  std::unordered_map<std::type_index, PhTypeInfo *> _typesByIndex;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> _derivedTypes;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> _baseTypes;
  std::unordered_map<std::type_index, std::unique_ptr<PhEnumInfo>>
      _enumsByIndex;
  std::unordered_map<std::string, PhEnumInfo *> _enumsByName;
  mutable std::shared_mutex _mutex;

  PhTypeRegistry() = default;

public:
  static PhTypeRegistry &getInstance() {
    static PhTypeRegistry instance;
    return instance;
  }

  PhTypeRegistry(const PhTypeRegistry &) = delete;
  PhTypeRegistry &operator=(const PhTypeRegistry &) = delete;

  template <typename T> static PhTypeInfo *registerType(std::string_view name) {
    auto &registry = getInstance();
    std::unique_lock lock(registry._mutex);

    auto typeIndex = std::type_index(typeid(T));

    if (auto it = registry._typesByIndex.find(typeIndex);
        it != registry._typesByIndex.end()) {
      return it->second;
    }

    auto typeInfo = std::make_unique<PhTypeInfo>(name, typeIndex);
    auto *ptr = typeInfo.get();

    registry._typesByName[std::string(name)] = std::move(typeInfo);
    registry._typesByIndex[typeIndex] = ptr;

    return ptr;
  }

  static void registerInheritance(PhTypeInfo *derived, PhTypeInfo *base) {
    if (!derived || !base)
      return;

    auto &registry = getInstance();
    std::unique_lock lock(registry._mutex);

    registry._derivedTypes[base].push_back(derived);
    registry._baseTypes[derived].push_back(base);
  }

  template <typename T> static PhTypeInfo *getType() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    auto typeIndex = std::type_index(typeid(T));
    if (auto it = registry._typesByIndex.find(typeIndex);
        it != registry._typesByIndex.end()) {
      return it->second;
    }
    return nullptr;
  }

  static PhTypeInfo *getType(std::type_index index) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    if (auto it = registry._typesByIndex.find(index);
        it != registry._typesByIndex.end()) {
      return it->second;
    }
    return nullptr;
  }

  static PhTypeInfo *getTypeByName(std::string_view name) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    if (auto it = registry._typesByName.find(std::string(name));
        it != registry._typesByName.end()) {
      return it->second.get();
    }
    return nullptr;
  }

  static std::vector<PhTypeInfo *> getDerivedTypes(PhTypeInfo *baseType) {
    if (!baseType)
      return {};

    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    if (auto it = registry._derivedTypes.find(baseType);
        it != registry._derivedTypes.end()) {
      return it->second;
    }
    return {};
  }

  static std::vector<PhTypeInfo *> getBaseTypes(PhTypeInfo *derivedType) {
    if (!derivedType)
      return {};

    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    if (auto it = registry._baseTypes.find(derivedType);
        it != registry._baseTypes.end()) {
      return it->second;
    }
    return {};
  }

  static std::vector<PhTypeInfo *> getAllDerivedTypes(PhTypeInfo *baseType) {
    if (!baseType)
      return {};

    std::vector<PhTypeInfo *> result;
    std::unordered_set<PhTypeInfo *> visited;

    std::function<void(PhTypeInfo *)> collectDerived = [&](PhTypeInfo *type) {
      if (visited.count(type))
        return;
      visited.insert(type);

      auto directDerived = getDerivedTypes(type);
      for (auto *derived : directDerived) {
        result.push_back(derived);
        collectDerived(derived);
      }
    };

    collectDerived(baseType);
    return result;
  }

  static bool isDerivedFrom(PhTypeInfo *derived, PhTypeInfo *base) {
    if (!derived || !base)
      return false;
    if (derived == base)
      return true;

    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    std::queue<PhTypeInfo *> toCheck;
    std::unordered_set<PhTypeInfo *> visited;
    toCheck.push(derived);

    while (!toCheck.empty()) {
      auto *current = toCheck.front();
      toCheck.pop();

      if (visited.count(current))
        continue;
      visited.insert(current);

      if (auto it = registry._baseTypes.find(current);
          it != registry._baseTypes.end()) {
        for (auto *baseType : it->second) {
          if (baseType == base)
            return true;
          toCheck.push(baseType);
        }
      }
    }

    return false;
  }

  static std::vector<PhTypeInfo *> getAllTypes() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    std::vector<PhTypeInfo *> result;
    result.reserve(registry._typesByName.size());

    for (const auto &[name, type] : registry._typesByName) {
      result.push_back(type.get());
    }
    return result;
  }

  template <typename Func> static void forEach(Func &&func) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    for (const auto &[name, type] : registry._typesByName) {
      func(type.get());
    }
  }

  template <typename Predicate>
  static std::vector<PhTypeInfo *> findTypes(Predicate &&pred) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    std::vector<PhTypeInfo *> result;
    for (const auto &[name, type] : registry._typesByName) {
      if (pred(type.get())) {
        result.push_back(type.get());
      }
    }
    return result;
  }

  static bool isRegistered(std::string_view name) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);
    return registry._typesByName.count(std::string(name)) > 0;
  }

  template <typename T> static bool isRegistered() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);
    return registry._typesByIndex.count(std::type_index(typeid(T))) > 0;
  }

  static size_t getTypeCount() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);
    return registry._typesByName.size();
  }

  static void clear() {
    auto &registry = getInstance();
    std::unique_lock lock(registry._mutex);
    registry._typesByName.clear();
    registry._typesByIndex.clear();
    registry._derivedTypes.clear();
    registry._baseTypes.clear();
  }

  static void printInheritanceTree(PhTypeInfo *root = nullptr) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    std::function<void(PhTypeInfo *, int)> printTree = [&](PhTypeInfo *type,
                                                           int indent) {
      for (int i = 0; i < indent; ++i)
        std::cout << "  ";
      std::cout << "- " << type->getName() << std::endl;

      if (auto it = registry._derivedTypes.find(type);
          it != registry._derivedTypes.end()) {
        for (auto *derived : it->second) {
          printTree(derived, indent + 1);
        }
      }
    };

    if (root) {
      printTree(root, 0);
    } else {
      for (const auto &[name, type] : registry._typesByName) {
        if (registry._baseTypes.find(type.get()) == registry._baseTypes.end() ||
            registry._baseTypes[type.get()].empty()) {
          printTree(type.get(), 0);
        }
      }
    }
  }

  // Enum registration
  template <typename E>
    requires std::is_enum_v<E>
  static PhEnumInfo *registerEnum(std::string_view name,
                                  std::type_index underlyingType) {
    auto &registry = getInstance();
    std::unique_lock lock(registry._mutex);

    auto typeIndex = std::type_index(typeid(E));

    // Check if already registered
    if (auto it = registry._enumsByIndex.find(typeIndex);
        it != registry._enumsByIndex.end()) {
      return it->second.get();
    }

    // Create new enum info
    auto enumInfo =
        std::make_unique<PhEnumInfo>(name, typeIndex, underlyingType);
    auto *ptr = enumInfo.get();

    registry._enumsByIndex[typeIndex] = std::move(enumInfo);
    registry._enumsByName[std::string(name)] = ptr;

    return ptr;
  }

  // Get enum info by type
  template <typename E>
    requires std::is_enum_v<E>
  static PhEnumInfo *getEnumInfo() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    auto typeIndex = std::type_index(typeid(E));
    if (auto it = registry._enumsByIndex.find(typeIndex);
        it != registry._enumsByIndex.end()) {
      return it->second.get();
    }
    return nullptr;
  }

  // Get enum info by name
  static PhEnumInfo *getEnumInfoByName(std::string_view name) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    if (auto it = registry._enumsByName.find(std::string(name));
        it != registry._enumsByName.end()) {
      return it->second;
    }
    return nullptr;
  }

  // Get all registered enums
  static std::vector<PhEnumInfo *> getAllEnums() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);

    std::vector<PhEnumInfo *> result;
    result.reserve(registry._enumsByName.size());

    for (const auto &[name, info] : registry._enumsByName) {
      result.push_back(info);
    }
    return result;
  }

  // Check if enum is registered
  template <typename E>
    requires std::is_enum_v<E>
  static bool isEnumRegistered() {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);
    return registry._enumsByIndex.count(std::type_index(typeid(E))) > 0;
  }

  static bool isEnumRegistered(std::string_view name) {
    auto &registry = getInstance();
    std::shared_lock lock(registry._mutex);
    return registry._enumsByName.count(std::string(name)) > 0;
  }
};
