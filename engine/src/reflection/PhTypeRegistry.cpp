#include "reflection/PhTypeRegistry.hpp"

#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhTypeInfo.hpp"

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <unordered_set>

struct PhTypeRegistry::Impl {
  std::unordered_map<std::type_index, std::unique_ptr<PhTypeInfo>> typesByIndex;
  // Types with no C++ class of their own. Owned separately because they cannot
  // be keyed by type_index -- they all share one typeid.
  std::unordered_map<std::string, std::unique_ptr<PhTypeInfo>> dynamicTypes;
  // The ones unregistered, emptied. Kept, because other scripts' classes hold
  // them as the type of a member: what they point at stays readable, and is
  // the type again once the name is registered again.
  std::unordered_map<std::string, std::unique_ptr<PhTypeInfo>> retiredTypes;
  std::unordered_map<std::string, PhTypeInfo *> typesByName;
  // Entered before their declaration, under a name it replaces.
  std::unordered_set<PhTypeInfo *> provisional;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> derivedTypes;
  std::unordered_map<PhTypeInfo *, std::vector<PhTypeInfo *>> baseTypes;
  std::unordered_map<std::string, std::unique_ptr<PhModuleInfo>> modules;
  mutable std::shared_mutex mutex;

  std::unique_ptr<PhTypeInfo> takeDynamic(const std::string &name) {
    if (auto retired = retiredTypes.extract(name))
      return std::move(retired.mapped());
    return std::make_unique<PhTypeInfo>(name, typeid(PhDynamicType));
  }
  void retireDynamic(decltype(dynamicTypes)::iterator it) {
    it->second->reset();
    retiredTypes.insert(dynamicTypes.extract(it));
  }
};

namespace {

// Two integer types of one size share a name (PhTypeTraits::integerName):
// macOS's uint64_t is unsigned long long beside an unsigned long, MSVC's long
// beside int32_t.
bool isFixedWidthInteger(const std::type_info &type) {
  return type == typeid(int8_t) || type == typeid(int16_t) ||
         type == typeid(int32_t) || type == typeid(int64_t) ||
         type == typeid(uint8_t) || type == typeid(uint16_t) ||
         type == typeid(uint32_t) || type == typeid(uint64_t);
}

} // namespace

PhTypeRegistry::PhTypeRegistry() : _impl(std::make_unique<Impl>()) {}
PhTypeRegistry::~PhTypeRegistry() = default;

PhTypeRegistry &PhTypeRegistry::instance() {
  static auto *instance = new PhTypeRegistry();
  return *instance;
}

PhTypeInfo *PhTypeRegistry::registerTypeImpl(const std::type_info &typeInfo,
                                             std::string_view name,
                                             PhTypeKind kind,
                                             bool provisional) {
  auto &registry = instance();
  auto &impl = *registry._impl;
  std::type_index typeIndex(typeInfo);
  std::unique_lock lock(impl.mutex);

  // Two C++ types can share a name, and which registers first is unspecified:
  // the fixed-width integer holds it, then a declared type over one only
  // reached.
  auto claimName = [&](PhTypeInfo *type) {
    auto [named, added] = impl.typesByName.emplace(type->name(), type);
    if (added || named->second == type)
      return;
    PhTypeInfo *holder = named->second;
    bool fixed = isFixedWidthInteger(type->typeInfo());
    bool holderFixed = isFixedWidthInteger(holder->typeInfo());
    if (fixed != holderFixed ? fixed
                             : !impl.provisional.contains(type) &&
                                   impl.provisional.contains(holder))
      named->second = type;
  };

  if (auto it = impl.typesByIndex.find(typeIndex);
      it != impl.typesByIndex.end()) {
    PhTypeInfo *type = it->second.get();
    // Declared after it was reached: the declaration names it.
    if (!provisional && impl.provisional.erase(type)) {
      if (type->name() != name) {
        if (auto named = impl.typesByName.find(type->name());
            named != impl.typesByName.end() && named->second == type)
          impl.typesByName.erase(named);
        type->setName(name);
      }
      claimName(type);
    }
    return type;
  }

  auto typeInfoObj = std::make_unique<PhTypeInfo>(name, typeInfo);
  typeInfoObj->setKind(kind);
  auto *ptr = typeInfoObj.get();

  impl.typesByIndex[typeIndex] = std::move(typeInfoObj);
  if (provisional)
    impl.provisional.insert(ptr);
  claimName(ptr);

  return ptr;
}

PhTypeInfo *PhTypeRegistry::findType(const std::type_info *typeInfo) {
  // What a script declares has no C++ type: a C# method's parameters.
  if (!typeInfo)
    return nullptr;
  auto &registry = instance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->typesByIndex.find(typeIndex);
      it != registry._impl->typesByIndex.end()) {
    return it->second.get();
  }
  return nullptr;
}

PhTypeInfo *PhTypeRegistry::findType(std::string_view name) {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  if (auto it = registry._impl->typesByName.find(std::string(name));
      it != registry._impl->typesByName.end()) {
    return it->second;
  }
  return nullptr;
}

std::vector<PhTypeInfo *> PhTypeRegistry::allTypes() {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhTypeInfo *> result;
  result.reserve(registry._impl->typesByIndex.size() +
                 registry._impl->dynamicTypes.size());
  for (const auto &[index, type] : registry._impl->typesByIndex) {
    result.push_back(type.get());
  }
  // Script classes are types like any other; anything enumerating the registry
  // (bindings, catalogs, documentation) has to see them.
  for (const auto &[name, type] : registry._impl->dynamicTypes) {
    result.push_back(type.get());
  }
  return result;
}

bool PhTypeRegistry::isRegistered(const std::type_info *typeInfo) {
  auto &registry = instance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.contains(typeIndex);
}

bool PhTypeRegistry::isRegistered(std::string_view name) {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByName.contains(std::string(name));
}

size_t PhTypeRegistry::typeCount() {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.size() +
         registry._impl->dynamicTypes.size();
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
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  registry._impl->derivedTypes[base].push_back(derived);
  registry._impl->baseTypes[derived].push_back(base);
}

std::vector<PhTypeInfo *>
PhTypeRegistry::getDerivedTypes(PhTypeInfo *baseType) {
  if (!baseType)
    return {};
  auto &registry = instance();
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
  auto &registry = instance();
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
  auto &registry = instance();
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
  auto &registry = instance();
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
  // The enum's PhTypeInfo may already exist -- property/parameter resolution
  // registers types on demand and can reach an enum before its values are
  // declared -- so install the detail on whatever entry the type table holds.
  PhTypeInfo *type = registerTypeImpl(*typeInfo, name, PhTypeKind::Enum);

  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  if (!type->enumInfo()) {
    type->setEnumInfo(PhEnumInfo(name, typeInfo, underlyingType));
  }
  return type->enumInfo();
}

PhEnumInfo *PhTypeRegistry::findEnumInfo(const std::type_info *typeInfo) {
  PhTypeInfo *type = findType(typeInfo);
  return type ? type->enumInfo() : nullptr;
}

PhEnumInfo *PhTypeRegistry::findEnumInfo(std::string_view name) {
  PhTypeInfo *type = findType(name);
  return type ? type->enumInfo() : nullptr;
}

std::vector<PhEnumInfo *> PhTypeRegistry::allEnums() {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhEnumInfo *> result;
  for (const auto &[index, type] : registry._impl->typesByIndex) {
    if (PhEnumInfo *enumInfo = type->enumInfo())
      result.push_back(enumInfo);
  }
  return result;
}

bool PhTypeRegistry::isEnumRegistered(const std::type_info *typeInfo) {
  return findEnumInfo(typeInfo) != nullptr;
}

bool PhTypeRegistry::isEnumRegistered(std::string_view name) {
  return findEnumInfo(name) != nullptr;
}

namespace {

// Creates `name` and every ancestor, linking each to its parent. Caller holds
// the registry lock.
PhModuleInfo *ensureModule(
    std::unordered_map<std::string, std::unique_ptr<PhModuleInfo>> &modules,
    std::string_view name) {
  auto it = modules.find(std::string(name));
  if (it != modules.end())
    return it->second.get();

  auto module = std::make_unique<PhModuleInfo>(name);
  PhModuleInfo *ptr = module.get();
  modules.emplace(std::string(name), std::move(module));

  if (!name.empty()) {
    const size_t dot = name.rfind('.');
    const std::string_view parentName = dot == std::string_view::npos
                                            ? std::string_view{}
                                            : name.substr(0, dot);
    PhModuleInfo *parent = ensureModule(modules, parentName);
    ptr->setParent(parent);
    parent->addSubmodule(ptr);
  }
  return ptr;
}

} // namespace

PhModuleInfo *PhTypeRegistry::registerModule(std::string_view name) {
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  return ensureModule(registry._impl->modules, name);
}

PhModuleInfo *PhTypeRegistry::findModule(std::string_view name) {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  auto it = registry._impl->modules.find(std::string(name));
  return it != registry._impl->modules.end() ? it->second.get() : nullptr;
}

PhModuleInfo *PhTypeRegistry::rootModule() { return registerModule(""); }

std::vector<PhModuleInfo *> PhTypeRegistry::allModules() {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhModuleInfo *> result;
  result.reserve(registry._impl->modules.size());
  for (const auto &[name, module] : registry._impl->modules)
    result.push_back(module.get());
  return result;
}

PhTypeInfo *PhTypeRegistry::registerDynamicType(std::string_view name,
                                                PhTypeInfo *base) {
  if (name.empty() || !base)
    return nullptr;

  auto &registry = instance();
  PhTypeInfo *created = nullptr;
  {
    std::unique_lock lock(registry._impl->mutex);
    if (registry._impl->typesByName.contains(std::string(name)))
      return nullptr;

    auto type = registry._impl->takeDynamic(std::string(name));
    type->setKind(PhTypeKind::Class);

    // The instance is an object of the base type carrying a script, so it is
    // already a base pointer: no adjustment to make.
    PhBaseClassInfo baseInfo;
    baseInfo.setType(base);
    baseInfo.setCastFunction([](void *derived) { return derived; });
    type->addBaseClass(std::move(baseInfo));

    created = type.get();
    registry._impl->dynamicTypes.emplace(std::string(name), std::move(type));
    registry._impl->typesByName.emplace(std::string(name), created);
  }

  // Takes the lock itself, so it stays outside the block above.
  registerInheritance(created, base);
  return created;
}

PhEnumInfo *PhTypeRegistry::registerDynamicEnum(std::string_view name) {
  if (name.empty())
    return nullptr;

  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);

  if (auto it = registry._impl->typesByName.find(std::string(name));
      it != registry._impl->typesByName.end())
    // Only a dynamic enum of the same name is ours to hand back. Anything else
    // owning that name is a collision the caller has to hear about.
    return isDynamicType(it->second) ? it->second->enumInfo() : nullptr;

  auto type = registry._impl->takeDynamic(std::string(name));
  type->setKind(PhTypeKind::Enum);
  type->setEnumInfo(PhEnumInfo(name, &typeid(PhDynamicType), &typeid(int64_t)));

  PhTypeInfo *created = type.get();
  registry._impl->dynamicTypes.emplace(std::string(name), std::move(type));
  registry._impl->typesByName.emplace(std::string(name), created);
  return created->enumInfo();
}

bool PhTypeRegistry::unregisterDynamicType(std::string_view name) {
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);

  auto it = registry._impl->dynamicTypes.find(std::string(name));
  if (it == registry._impl->dynamicTypes.end())
    return false;

  PhTypeInfo *type = it->second.get();
  registry._impl->typesByName.erase(std::string(name));

  // Drop the inheritance links in both directions, or a later
  // getAllDerivedTypes would hand out a freed type.
  for (PhTypeInfo *base : registry._impl->baseTypes[type]) {
    auto &derived = registry._impl->derivedTypes[base];
    std::erase(derived, type);
  }
  registry._impl->baseTypes.erase(type);
  registry._impl->derivedTypes.erase(type);

  registry._impl->retireDynamic(it);
  return true;
}

bool PhTypeRegistry::unregisterType(std::string_view name) {
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);

  const std::string key(name);
  auto byName = registry._impl->typesByName.find(key);
  if (byName == registry._impl->typesByName.end())
    return false;
  PhTypeInfo *type = byName->second;
  registry._impl->typesByName.erase(byName);

  // Both directions, or a later getAllDerivedTypes hands out a freed type --
  // and a base that outlives the plugin keeps a pointer to code that is gone.
  for (PhTypeInfo *base : registry._impl->baseTypes[type])
    std::erase(registry._impl->derivedTypes[base], type);
  for (PhTypeInfo *derived : registry._impl->derivedTypes[type])
    std::erase(registry._impl->baseTypes[derived], type);
  registry._impl->baseTypes.erase(type);
  registry._impl->derivedTypes.erase(type);
  registry._impl->provisional.erase(type);

  if (PhModuleInfo *module = type->module())
    module->removeType(type);

  // Owned either by type_index (a C++ class) or by name (a script class); the
  // entry is destroyed here, while the code that would run its members is still
  // mapped.
  if (auto dynamic = registry._impl->dynamicTypes.find(key);
      dynamic != registry._impl->dynamicTypes.end()) {
    registry._impl->retireDynamic(dynamic);
    return true;
  }
  for (auto it = registry._impl->typesByIndex.begin();
       it != registry._impl->typesByIndex.end(); ++it) {
    if (it->second.get() == type) {
      registry._impl->typesByIndex.erase(it);
      return true;
    }
  }
  return true;
}

bool PhTypeRegistry::isDynamicType(const PhTypeInfo *type) {
  return type && type->typeInfo() == typeid(PhDynamicType);
}

void PhTypeRegistry::clear() {
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  registry._impl->dynamicTypes.clear();
  registry._impl->retiredTypes.clear();
  registry._impl->typesByIndex.clear();
  registry._impl->derivedTypes.clear();
  registry._impl->baseTypes.clear();
  registry._impl->typesByName.clear();
  registry._impl->provisional.clear();
  registry._impl->modules.clear();
}
