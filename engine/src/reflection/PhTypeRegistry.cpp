#include "reflection/PhTypeRegistry.hpp"

#include "reflection/PhEnumInfo.hpp"
#include "reflection/PhModuleInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhRegistrationBlock.hpp"
#include "reflection/PhTypeInfo.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <mutex>
#include <shared_mutex>
#include <unordered_set>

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
  struct Former {
    PhTypeInfo *type = nullptr;
    Values values;
  };
  std::unordered_map<std::string, Former> formerNames;
  // Entered before their declaration, under a name it replaces.
  std::unordered_set<const PhTypeInfo *> provisional;
  // The other direction of PhTypeInfo::baseClasses.
  std::unordered_map<const PhTypeInfo *, std::vector<PhTypeInfo *>>
      derivedTypes;
  std::unordered_map<std::string, std::unique_ptr<PhModuleInfo>> modules;
  // The ones made for an owner's block or for a dynamic type: gone again once
  // nothing is in them.
  std::unordered_set<const PhModuleInfo *> ownedModules;
  // Owners whose types are set aside (isOffered).
  std::unordered_set<std::string> setAside;
  mutable std::shared_mutex mutex;

  bool offered(const PhTypeInfo *type) const {
    return type->owner().empty() || !setAside.contains(type->owner());
  }

  // Two C++ types can share a name, and which registers first is unspecified:
  // the fixed-width integer holds it, then a declared type over one only
  // reached.
  void claimName(PhTypeInfo *type) {
    const auto [named, added] = typesByName.emplace(type->name(), type);
    if (added || named->second == type)
      return;
    const PhTypeInfo *holder = named->second;
    const bool fixed = isFixedWidthInteger(type->typeInfo());
    const bool holderFixed = isFixedWidthInteger(holder->typeInfo());
    if (fixed != holderFixed
            ? fixed
            : !provisional.contains(type) && provisional.contains(holder))
      named->second = type;
  }
  void dropName(const PhTypeInfo *type) {
    if (const auto named = typesByName.find(type->name());
        named != typesByName.end() && named->second == type)
      typesByName.erase(named);
  }
  PhTypeInfo *byName(const std::string &name) const {
    if (const auto named = typesByName.find(name); named != typesByName.end())
      return named->second;
    const auto former = formerNames.find(name);
    return former == formerNames.end() ? nullptr : former->second.type;
  }

  void addBase(PhTypeInfo *type, PhBaseClassInfo base) {
    derivedTypes[base.type()].push_back(type);
    type->addBaseClass(base);
  }
  // Creates `name` and every ancestor, linking each to its parent.
  PhModuleInfo *ensureModule(std::string_view name, bool dynamic = false) {
    if (const auto it = modules.find(std::string(name)); it != modules.end())
      return it->second.get();

    auto made = std::make_unique<PhModuleInfo>(name);
    PhModuleInfo *module = made.get();
    modules.emplace(std::string(name), std::move(made));
    if (dynamic || !PhRegistrationBlock::currentOwner().empty())
      ownedModules.insert(module);

    if (!name.empty()) {
      const size_t dot = name.rfind('.');
      PhModuleInfo *parent = ensureModule(
          dot == std::string_view::npos ? "" : name.substr(0, dot), dynamic);
      module->setParent(parent);
      parent->addSubmodule(module);
    }
    return module;
  }
  void dropEmptyModules() {
    // A module is made after its parent, so a parent may only empty once its
    // last child is gone.
    while (std::erase_if(modules, [this](const auto &entry) {
      PhModuleInfo *module = entry.second.get();
      if (!module->isEmpty() || !ownedModules.contains(module))
        return false;
      ownedModules.erase(module);
      if (module->parent())
        module->parent()->removeSubmodule(module);
      return true;
    }))
      ;
  }

  // Both directions: a base that outlives the type would hand it out among its
  // derived ones, and a type that outlives its base would cast with code that
  // is gone.
  void dropInheritance(PhTypeInfo *type) {
    for (const PhBaseClassInfo &base : type->baseClasses())
      std::erase(derivedTypes[base.type()], type);
    if (const auto derived = derivedTypes.extract(type))
      for (PhTypeInfo *each : derived.mapped())
        each->removeBaseClass(type);
  }

  std::unique_ptr<PhTypeInfo> takeDynamic(const std::string &name) {
    if (auto retired = retiredTypes.extract(name))
      return std::move(retired.mapped());
    return std::make_unique<PhTypeInfo>(name, typeid(PhDynamicType));
  }
  PhTypeInfo *addDynamic(std::unique_ptr<PhTypeInfo> type,
                         std::string_view module) {
    PhTypeInfo *added = type.get();
    if (!module.empty())
      ensureModule(module, true)->addType(added);
    typesByName.emplace(added->name(), added);
    dynamicTypes.emplace(added->name(), std::move(type));
    return added;
  }
  void retireDynamic(decltype(dynamicTypes)::iterator it) {
    if (PhModuleInfo *module = it->second->module()) {
      module->removeType(it->second.get());
      dropEmptyModules();
    }
    it->second->reset();
    retiredTypes.insert(dynamicTypes.extract(it));
  }
};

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

  if (auto it = impl.typesByIndex.find(typeIndex);
      it != impl.typesByIndex.end()) {
    PhTypeInfo *type = it->second.get();
    // Declared after it was reached: the declaration names it, and it is the
    // declaring code's, which is where its members point.
    if (!provisional && impl.provisional.erase(type)) {
      if (type->name() != name) {
        impl.dropName(type);
        type->setName(name);
      }
      type->setOwner(PhRegistrationBlock::currentOwner());
      impl.claimName(type);
    }
    return type;
  }

  auto typeInfoObj = std::make_unique<PhTypeInfo>(name, typeInfo);
  typeInfoObj->setKind(kind);
  typeInfoObj->setOwner(PhRegistrationBlock::currentOwner());
  auto *ptr = typeInfoObj.get();

  impl.typesByIndex[typeIndex] = std::move(typeInfoObj);
  if (provisional)
    impl.provisional.insert(ptr);
  impl.claimName(ptr);

  return ptr;
}

void PhTypeRegistry::requireFree(const std::type_info &typeInfo,
                                 std::string_view name) {
  const std::string &owner = PhRegistrationBlock::currentOwner();
  // The application's come first and are not let in one by one.
  if (owner.empty())
    return;
  auto &impl = *instance()._impl;
  std::shared_lock lock(impl.mutex);
  const auto refuse = [&](const PhTypeInfo *holder) {
    // Only reached so far: the declaration takes it over.
    if (holder->owner() == owner || impl.provisional.contains(holder))
      return;
    throw Taken(std::format("it registers {}, which {} already has", name,
                            isDynamicType(holder)     ? "a script"
                            : holder->owner().empty() ? "the engine"
                                                      : holder->owner()));
  };
  if (const auto it = impl.typesByIndex.find(typeInfo);
      it != impl.typesByIndex.end())
    refuse(it->second.get());
  if (const auto it = impl.typesByName.find(std::string(name));
      it != impl.typesByName.end())
    refuse(it->second);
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
  return registry._impl->byName(std::string(name));
}

void PhTypeRegistry::registerFormerName(PhTypeInfo *type, std::string_view name,
                                        Values values) {
  auto &impl = *instance()._impl;
  std::unique_lock lock(impl.mutex);
  impl.formerNames.insert_or_assign(std::string(name),
                                    Impl::Former{type, std::move(values)});
}

void PhTypeRegistry::applyFormerValues(
    std::string_view name, void *object,
    const std::function<bool(const std::string &)> &has) {
  auto &impl = *instance()._impl;
  Impl::Former former;
  {
    std::shared_lock lock(impl.mutex);
    const std::string key(name);
    const auto found = impl.formerNames.find(key);
    if (found == impl.formerNames.end() || impl.typesByName.contains(key))
      return;
    former = found->second;
  }
  for (const auto &[property, value] : former.values) {
    if (has(property))
      continue;
    void *owner = object;
    if (PhPropertyInfo *info =
            former.type->resolveProperty(property, object, &owner))
      info->setValue(owner, value);
  }
}

PhVariant PhTypeRegistry::create(std::string_view name) {
  PhTypeInfo *type = findType(name);
  if (!type || type->isAbstract() || type->constructorCount() == 0)
    return {};
  PhVariant made = type->create();
  if (const auto object = made.objectRef())
    applyFormerValues(name, object.get(),
                      [](const std::string &) { return false; });
  return made;
}

std::vector<PhTypeInfo *> PhTypeRegistry::allTypes() {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  std::vector<PhTypeInfo *> result;
  result.reserve(registry._impl->typesByIndex.size() +
                 registry._impl->dynamicTypes.size());
  for (const auto &[index, type] : registry._impl->typesByIndex)
    if (registry._impl->offered(type.get()))
      result.push_back(type.get());
  // Script classes are types like any other; anything enumerating the registry
  // (bindings, catalogs, documentation) has to see them.
  for (const auto &[name, type] : registry._impl->dynamicTypes) {
    result.push_back(type.get());
  }
  return result;
}

bool PhTypeRegistry::isOffered(const PhTypeInfo *type) {
  if (!type)
    return false;
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->offered(type);
}

void PhTypeRegistry::setAside(std::string_view owner, bool aside) {
  if (owner.empty())
    return;
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  if (aside)
    registry._impl->setAside.emplace(owner);
  else
    registry._impl->setAside.erase(std::string(owner));
}

bool PhTypeRegistry::isRegistered(const std::type_info *typeInfo) {
  auto &registry = instance();
  std::type_index typeIndex(*typeInfo);
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.contains(typeIndex);
}

size_t PhTypeRegistry::typeCount() {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  return registry._impl->typesByIndex.size() +
         registry._impl->dynamicTypes.size();
}

void PhTypeRegistry::registerInheritance(PhTypeInfo *derived,
                                         PhBaseClassInfo base) {
  if (!derived || !base.type())
    return;
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  registry._impl->addBase(derived, base);
}

std::vector<PhTypeInfo *>
PhTypeRegistry::getAllDerivedTypes(PhTypeInfo *baseType) {
  auto &registry = instance();
  std::shared_lock lock(registry._impl->mutex);
  const auto &derivedTypes = registry._impl->derivedTypes;
  std::vector<PhTypeInfo *> below;
  const auto append = [&](const PhTypeInfo *type) {
    if (const auto it = derivedTypes.find(type); it != derivedTypes.end())
      for (PhTypeInfo *each : it->second)
        if (std::ranges::find(below, each) == below.end())
          below.push_back(each);
  };
  append(baseType);
  for (size_t i = 0; i < below.size(); ++i)
    append(below[i]);
  // Through one set aside to what is below it, which may be another's.
  std::erase_if(below, [&](const PhTypeInfo *type) {
    return !registry._impl->offered(type);
  });
  return below;
}

bool PhTypeRegistry::isDerivedFrom(std::string_view typeName,
                                   std::string_view baseName) {
  const PhTypeInfo *type = findType(typeName);
  return type && type->isDerivedFrom(findType(baseName));
}

PhEnumInfo *PhTypeRegistry::registerEnum(const std::type_info *typeInfo,
                                         std::string_view name,
                                         const std::type_info *underlyingType) {
  requireFree(*typeInfo, name);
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
  const auto collect = [&](const auto &types) {
    for (const auto &[key, type] : types)
      if (PhEnumInfo *enumInfo = type->enumInfo())
        result.push_back(enumInfo);
  };
  collect(registry._impl->typesByIndex);
  collect(registry._impl->dynamicTypes);
  return result;
}

PhModuleInfo *PhTypeRegistry::registerModule(std::string_view name) {
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  return registry._impl->ensureModule(name);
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
                                                PhTypeInfo *base,
                                                std::string_view module) {
  if (name.empty() || !base)
    return nullptr;

  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);
  if (registry._impl->typesByName.contains(std::string(name)))
    return nullptr;

  auto type = registry._impl->takeDynamic(std::string(name));
  type->setKind(PhTypeKind::Class);
  // The instance is an object of the base type carrying a script, so it is
  // already a base pointer: no adjustment to make.
  registry._impl->addBase(type.get(),
                          {base, [](void *derived) { return derived; }});
  return registry._impl->addDynamic(std::move(type), module);
}

PhEnumInfo *PhTypeRegistry::registerDynamicEnum(std::string_view name,
                                                std::string_view module) {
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
  return registry._impl->addDynamic(std::move(type), module)->enumInfo();
}

bool PhTypeRegistry::unregisterDynamicType(std::string_view name) {
  auto &registry = instance();
  std::unique_lock lock(registry._impl->mutex);

  auto it = registry._impl->dynamicTypes.find(std::string(name));
  if (it == registry._impl->dynamicTypes.end())
    return false;

  PhTypeInfo *type = it->second.get();
  registry._impl->typesByName.erase(std::string(name));

  registry._impl->dropInheritance(type);
  registry._impl->retireDynamic(it);
  return true;
}

void PhTypeRegistry::withdraw(std::string_view owner) {
  auto &impl = *instance()._impl;
  std::unique_lock lock(impl.mutex);
  // What it registers again is offered.
  impl.setAside.erase(std::string(owner));

  // While the types are there to say whose they are.
  for (const auto &[name, module] : impl.modules)
    module->removeMembersOf(owner);
  impl.dropEmptyModules();

  for (const auto &[index, type] : impl.typesByIndex) {
    if (type->owner() != owner)
      continue;
    impl.dropName(type.get());
    impl.dropInheritance(type.get());
    impl.provisional.erase(type.get());
    std::erase_if(impl.formerNames, [&](const auto &entry) {
      return entry.second.type == type.get();
    });
  }
  std::erase_if(impl.typesByIndex, [&](const auto &entry) {
    return entry.second->owner() == owner;
  });
  // A name one of them held over another type goes back to it.
  for (const auto &[index, type] : impl.typesByIndex)
    impl.claimName(type.get());
}

bool PhTypeRegistry::isDynamicType(const PhTypeInfo *type) {
  return type && type->typeInfo() == typeid(PhDynamicType);
}
