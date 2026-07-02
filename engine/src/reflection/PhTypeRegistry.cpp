#include "PhTypeRegistry.hpp"
#include "PhEnumInfo.hpp"
#include "PhTypeInfo.hpp"

#include <mutex>
#include <queue>
#include <shared_mutex>
#include <unordered_set>

struct PhTypeRegistry::Impl {
  std::unordered_map<std::type_index, std::unique_ptr<PhTypeInfo>> typesByIndex;
  std::unordered_map<std::string, PhTypeInfo *> typesByName;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> derivedTypes;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> baseTypes;
  std::unordered_map<std::type_index, std::unique_ptr<PhEnumInfo>> enumsByIndex;
  std::unordered_map<std::string, PhEnumInfo *> enumsByName;
  mutable std::shared_mutex mutex;
};

PhTypeRegistry::PhTypeRegistry() : _impl(std::make_unique<Impl>()) {}
PhTypeRegistry::~PhTypeRegistry() = default;

PhTypeRegistry &PhTypeRegistry::getInstance() {
  static auto *instance = new PhTypeRegistry();
  return *instance;
}

PhTypeInfo *PhTypeRegistry::registerTypeImpl(const std::type_info &typeInfo,
                                             std::string_view name) {
  auto &registry = getInstance();
  std::type_index typeIndex(typeInfo);
  std::unique_lock lock(registry._impl->mutex);

  if (auto it = registry._impl->typesByIndex.find(typeIndex);
      it != registry._impl->typesByIndex.end()) {
    return it->second.get();
  }

  auto typeInfoObj = std::make_unique<PhTypeInfo>(name, typeInfo);
  auto *ptr = typeInfoObj.get();

  registry._impl->typesByIndex[typeIndex] = std::move(typeInfoObj);
  registry._impl->typesByName.emplace(std::string(name), ptr);

  return ptr;
}

PhTypeInfo *PhTypeRegistry::getType(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->typesByIndex.find(typeIndex);
      it != registry._impl->typesByIndex.end()) {
    return it->second.get();
  }
  return nullptr;
}

PhTypeInfo *PhTypeRegistry::getTypeByName(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->typesByName.find(std::string(name));
      it != registry._impl->typesByName.end()) {
    return it->second;
  }
  return nullptr;
}

std::vector<PhTypeInfo *> PhTypeRegistry::getAllTypes() {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhTypeInfo *> result;
  result.reserve(registry._impl->typesByIndex.size());
  for (const auto &[index, type] : registry._impl->typesByIndex) {
    result.push_back(type.get());
  }
  return result;
}

bool PhTypeRegistry::isRegistered(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.contains(typeIndex);
}

bool PhTypeRegistry::isRegistered(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByName.contains(std::string(name));
}

size_t PhTypeRegistry::getTypeCount() {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.size();
}

namespace {

void bfsTypes(PhTypeInfo *start,
              const std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>>
                  &adjacency,
              std::vector<PhTypeInfo *> &out) {
  std::queue<PhTypeInfo *> queue;
  std::unordered_set<PhTypeInfo *> visited;
  queue.push(start);
  while (!queue.empty()) {
    auto *current = queue.front();
    queue.pop();
    if (auto it = adjacency.find(current); it != adjacency.end()) {
      for (auto *next : it->second) {
        if (visited.insert(next).second) {
          out.push_back(next);
          queue.push(next);
        }
      }
    }
  }
}

} // namespace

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
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhTypeInfo *> result;
  bfsTypes(baseType, registry._impl->derivedTypes, result);
  return result;
}

bool PhTypeRegistry::isDerivedFrom(PhTypeInfo *derived, PhTypeInfo *base) {
  if (!derived || !base)
    return false;
  if (derived == base)
    return true;
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhTypeInfo *> ancestors;
  bfsTypes(derived, registry._impl->baseTypes, ancestors);
  for (auto *t : ancestors) {
    if (t == base)
      return true;
  }
  return false;
}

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
  registry._impl->enumsByName.emplace(std::string(name), ptr);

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
  result.reserve(registry._impl->enumsByIndex.size());
  for (const auto &[index, info] : registry._impl->enumsByIndex) {
    result.push_back(info.get());
  }
  return result;
}

bool PhTypeRegistry::isEnumRegistered(const std::type_info *typeInfo) {
  auto &registry = getInstance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->enumsByIndex.contains(typeIndex);
}

bool PhTypeRegistry::isEnumRegistered(std::string_view name) {
  auto &registry = getInstance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->enumsByName.contains(std::string(name));
}

void PhTypeRegistry::clear() {
  auto &registry = getInstance();
  std::unique_lock lock(registry._impl->mutex);
  registry._impl->typesByIndex.clear();
  registry._impl->derivedTypes.clear();
  registry._impl->baseTypes.clear();
  registry._impl->enumsByName.clear();
  registry._impl->typesByName.clear();
  registry._impl->enumsByIndex.clear();
}
