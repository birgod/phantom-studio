#include "PhTypeRegistry.hpp"
#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"

#include <iostream>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <unordered_set>

// PIMPL struct definition
struct PhTypeRegistry::Impl {
  std::unordered_map<std::string, std::unique_ptr<PhTypeInfo>> typesByName;
  std::unordered_map<std::type_index, PhTypeInfo *> typesByIndex;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> derivedTypes;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> baseTypes;
  std::unordered_map<std::type_index, std::unique_ptr<PhEnumInfo>> enumsByIndex;
  std::unordered_map<std::string, PhEnumInfo *> enumsByName;
  mutable std::shared_mutex mutex;
};

// --- Constructor, Destructor, Singleton Instance ---

PhTypeRegistry::PhTypeRegistry() : _impl(std::make_unique<Impl>()) {}
PhTypeRegistry::~PhTypeRegistry() = default;

PhTypeRegistry &PhTypeRegistry::getInstance() {
  static PhTypeRegistry instance;
  return instance;
}

// --- Type Registration & Query ---

PhTypeInfo *PhTypeRegistry::registerTypeImpl(const std::type_info &typeInfo,
                                             std::string_view name) {
  auto &registry = getInstance();
  std::type_index typeIndex(typeInfo);
  std::unique_lock lock(registry._impl->mutex);

  if (auto it = registry._impl->typesByIndex.find(typeIndex);
      it != registry._impl->typesByIndex.end()) {
    return it->second;
  }

  auto typeInfoObj = std::make_unique<PhTypeInfo>(name, typeInfo);
  auto *ptr = typeInfoObj.get();

  registry._impl->typesByName[std::string(name)] = std::move(typeInfoObj);
  registry._impl->typesByIndex[typeIndex] = ptr;

  return ptr;
}

PhTypeInfo *PhTypeRegistry::getType(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->typesByIndex.find(typeIndex);
      it != registry._impl->typesByIndex.end()) {
    return it->second;
  }
  return nullptr;
}

PhTypeInfo *PhTypeRegistry::getTypeByName(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->typesByName.find(std::string(name));
      it != registry._impl->typesByName.end()) {
    return it->second.get();
  }
  return nullptr;
}

std::vector<PhTypeInfo *> PhTypeRegistry::getAllTypes() {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhTypeInfo *> result;
  result.reserve(registry._impl->typesByName.size());
  for (const auto &[name, type] : registry._impl->typesByName) {
    result.push_back(type.get());
  }
  return result;
}

bool PhTypeRegistry::isRegistered(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.count(typeIndex) > 0;
}

bool PhTypeRegistry::isRegistered(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByName.count(std::string(name)) > 0;
}

size_t PhTypeRegistry::getTypeCount() {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByName.size();
}

// --- Inheritance Query ---

void PhTypeRegistry::registerInheritance(PhTypeInfo *derived,
                                         PhTypeInfo *base) {
  if (!derived || !base)
    return;
  auto &registry = getInstance();
  std::unique_lock lock(registry._impl->mutex);
  registry._impl->derivedTypes[base].push_back(derived);
  registry._impl->baseTypes[derived].push_back(base);
}

std::vector<PhTypeInfo *>
PhTypeRegistry::getDerivedTypes(PhTypeInfo *baseType) {
  if (!baseType)
    return {};
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->derivedTypes.find(baseType);
      it != registry._impl->derivedTypes.end()) {
    return it->second;
  }
  return {};
}

std::vector<PhTypeInfo *>
PhTypeRegistry::getBaseTypes(PhTypeInfo *derivedType) {
  if (!derivedType)
    return {};
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->baseTypes.find(derivedType);
      it != registry._impl->baseTypes.end()) {
    return it->second;
  }
  return {};
}

std::vector<PhTypeInfo *>
PhTypeRegistry::getAllDerivedTypes(PhTypeInfo *baseType) {
  if (!baseType)
    return {};
  std::vector<PhTypeInfo *> result;
  std::unordered_set<PhTypeInfo *> visited;
  std::queue<PhTypeInfo *> toCheck;
  toCheck.push(baseType);

  while (!toCheck.empty()) {
    PhTypeInfo *current = toCheck.front();
    toCheck.pop();

    auto directDerived = getDerivedTypes(current);
    for (auto *derived : directDerived) {
      if (visited.find(derived) == visited.end()) {
        visited.insert(derived);
        result.push_back(derived);
        toCheck.push(derived);
      }
    }
  }
  return result;
}

bool PhTypeRegistry::isDerivedFrom(PhTypeInfo *derived, PhTypeInfo *base) {
  if (!derived || !base)
    return false;
  if (derived == base)
    return true;

  std::queue<PhTypeInfo *> toCheck;
  std::unordered_set<PhTypeInfo *> visited;
  toCheck.push(derived);

  while (!toCheck.empty()) {
    auto *current = toCheck.front();
    toCheck.pop();

    if (visited.count(current))
      continue;
    visited.insert(current);

    auto baseTypes = getBaseTypes(current);
    for (auto *baseType : baseTypes) {
      if (baseType == base)
        return true;
      toCheck.push(baseType);
    }
  }
  return false;
}

// --- Enum Registration & Query ---

PhEnumInfo *PhTypeRegistry::registerEnum(const std::type_info *typeInfo,
                                         std::string_view name,
                                         const std::type_info *underlyingType) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::unique_lock lock(registry._impl->mutex);

  if (auto it = registry._impl->enumsByIndex.find(typeIndex);
      it != registry._impl->enumsByIndex.end()) {
    return it->second.get();
  }

  auto enumInfo = std::make_unique<PhEnumInfo>(name, typeInfo, underlyingType);
  auto *ptr = enumInfo.get();

  registry._impl->enumsByIndex[typeIndex] = std::move(enumInfo);
  registry._impl->enumsByName[std::string(name)] = ptr;

  return ptr;
}

PhEnumInfo *PhTypeRegistry::getEnumInfo(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->enumsByIndex.find(typeIndex);
      it != registry._impl->enumsByIndex.end()) {
    return it->second.get();
  }
  return nullptr;
}

PhEnumInfo *PhTypeRegistry::getEnumInfoByName(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->enumsByName.find(std::string(name));
      it != registry._impl->enumsByName.end()) {
    return it->second;
  }
  return nullptr;
}

std::vector<PhEnumInfo *> PhTypeRegistry::getAllEnums() {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhEnumInfo *> result;
  result.reserve(registry._impl->enumsByName.size());
  for (const auto &[name, info] : registry._impl->enumsByName) {
    result.push_back(info);
  }
  return result;
}

bool PhTypeRegistry::isEnumRegistered(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->enumsByIndex.count(typeIndex) > 0;
}

bool PhTypeRegistry::isEnumRegistered(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->enumsByName.count(std::string(name)) > 0;
}

// --- Utility ---

void PhTypeRegistry::clear() {
  auto &registry = getInstance();
  std::unique_lock lock(registry._impl->mutex);
  registry._impl->typesByName.clear();
  registry._impl->typesByIndex.clear();
  registry._impl->derivedTypes.clear();
  registry._impl->baseTypes.clear();
  registry._impl->enumsByIndex.clear();
  registry._impl->enumsByName.clear();
}

void PhTypeRegistry::printInheritanceTree(PhTypeInfo *root) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);

  std::function<void(PhTypeInfo *, int)> printNode = [&](PhTypeInfo *type,
                                                         int indent) {
    for (int i = 0; i < indent; ++i)
      std::cout << "  ";
    std::cout << "- " << type->getName() << std::endl;

    if (auto it = registry._impl->derivedTypes.find(type);
        it != registry._impl->derivedTypes.end()) {
      for (auto *derived : it->second) {
        printNode(derived, indent + 1);
      }
    }
  };

  if (root) {
    printNode(root, 0);
  } else {
    for (const auto &[name, type] : registry._impl->typesByName) {
      if (registry._impl->baseTypes.find(type.get()) ==
              registry._impl->baseTypes.end() ||
          registry._impl->baseTypes[type.get()].empty()) {
        printNode(type.get(), 0);
      }
    }
  }
}
