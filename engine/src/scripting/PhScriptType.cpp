#include "PhScriptType.hpp"
#include "PhAssetServer.hpp"
#include "PhBaseClassInfo.hpp"
#include "PhConstructorInfo.hpp"
#include "PhContainerInfo.hpp"
#include "PhEngine.hpp"
#include "PhLog.hpp"
#include "PhMeta.hpp"
#include "PhObjectRegistry.hpp"
#include "PhParameterInfo.hpp"
#include "PhPropertyInfo.hpp"
#include "PhResourceServer.hpp"
#include "PhScriptHost.hpp"
#include "PhScriptInstance.hpp"
#include "PhScriptResource.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <vector>

namespace {

bool derivesFrom(PhTypeInfo *type, const char *baseName) {
  PhTypeInfo *base = PhTypeRegistry::getTypeByName(baseName);
  return type && base &&
         (type == base || PhTypeRegistry::isDerivedFrom(type, base));
}

} // namespace

bool phIsScriptResourceType(PhTypeInfo *type) {
  return derivesFrom(type, "Resource");
}

bool phIsScriptReferenceType(PhTypeInfo *type) {
  return derivesFrom(type, "Object") && !phIsScriptResourceType(type);
}

PhVariant phResolveScriptReference(const PhVariant &authored) {
  // A list of references resolves element by element and keeps its positions:
  // an id nothing answers to leaves an empty slot rather than a shorter list,
  // because the script indexes it and the panel numbers its rows.
  if (auto ids = authored.getAs<std::vector<PhVariant>>()) {
    auto resolved = std::make_shared<std::vector<PhVariant>>();
    resolved->reserve(ids->size());
    for (const PhVariant &id : *ids)
      resolved->push_back(phResolveScriptReference(id));
    return PhVariant(std::move(resolved));
  }
  // ...and a map resolves its values, keeping its keys. Which entry a target
  // was filed under is the script's business, not the target's.
  if (auto ids = authored.getAs<std::map<std::string, PhVariant>>()) {
    auto resolved = std::make_shared<std::map<std::string, PhVariant>>();
    for (const auto &[key, id] : *ids)
      resolved->emplace(key, phResolveScriptReference(id));
    return PhVariant(std::move(resolved));
  }
  if (!authored.isString())
    return {};
  PhObject *target = PhObjectRegistry::resolve(authored.toString());
  if (!target)
    return {};
  // The object's own type, not PhObject: it is what tells the .NET bridge which
  // wrapper class to build, and a member declared as a Node3d only accepts one.
  PhTypeInfo *type = target->getTypeInfo();
  return PhVariant::fromRawPtr(target,
                               type ? &type->getTypeInfo() : &typeid(PhObject));
}

bool phIsScriptReferenceProperty(const PhPropertyInfo *property) {
  if (!property)
    return false;
  if (property->hasMetadata("ref"))
    return true;
  // A list of them. Not every ref list is one: a list of resources is marked
  // the same way and holds the resources themselves, which nothing has to look
  // up -- and resolving those would replace every element with nothing.
  if (!property->hasMetadata("refElement"))
    return false;
  return phIsScriptReferenceType(PhTypeRegistry::getTypeByName(
      property->getMetadata("refElement").toString()));
}

namespace {

// The engine type an exported member's elements are, from what the language
// backend said beside the list. Null for a list of plain values, and for
// anything that is not a list.
PhTypeInfo *elementTypeOf(const PhScriptProperty &property) {
  for (const auto &[key, value] : property.metadata)
    if (key == "elementType" && value.isString())
      return PhTypeRegistry::getTypeByName(value.toString());
  return nullptr;
}

struct Defined {
  PhTypeInfo *type = nullptr;
  PhScriptClass cls;
};

std::mutex g_mutex;
std::map<std::string, Defined> g_defined;
// enum name -> the module that declared it. The values live on the PhEnumInfo
// in the registry; this only says whose it is, so a reload can retract what a
// module no longer declares.
std::map<std::string, std::string> g_definedEnums;

// A value the class declares, copied.
//
// The default belongs to the class, and the panel edits a container and a value
// object in place. Handing out the declared one itself would let the first
// object that is edited edit it for every object of that class that has not
// been -- including ones created later.
PhVariant copyScriptDefault(const PhVariant &value) {
  void *ptr = value.isRawRef()      ? value.getRawPtr()
              : value.isObjectRef() ? value.getObjectRef().get()
                                    : nullptr;
  PhTypeInfo *type =
      ptr ? PhTypeRegistry::getType(&value.getTypeInfo()) : nullptr;
  // A number, a string, an id -- or one of the engine's own objects, which a
  // script never declares as a default and must never be duplicated.
  if (!type || phIsScriptReferenceType(type) || phIsScriptResourceType(type))
    return value;

  if (type->isContainer()) {
    PhContainerInfo *container = type->getContainerInfo();
    if (container->getType() == PhContainerType::Associative) {
      auto entries = std::make_shared<std::map<std::string, PhVariant>>();
      for (const PhVariant &key : container->getKeys(ptr))
        entries->emplace(key.toString(),
                         copyScriptDefault(container->getValue(ptr, key)));
      return PhVariant(std::move(entries));
    }
    auto values = std::make_shared<std::vector<PhVariant>>();
    const size_t size = container->getSize(ptr);
    values->reserve(size);
    for (size_t i = 0; i < size; ++i)
      values->push_back(copyScriptDefault(container->getAt(ptr, i)));
    return PhVariant(std::move(values));
  }

  if (type->getConstructorCount() == 0)
    return value;
  PhVariant copy = type->create();
  void *target = copy.getObjectRef().get();
  if (!target)
    return value;
  for (const PhPropertyInfo &property : type->getProperties()) {
    if (property.isReadOnly())
      continue;
    type->trySetPropertyValue(target, property.getName(),
                              type->getPropertyValue(ptr, property.getName()));
  }
  return copy;
}

// Accessors route through the host's instance. `object` is the pointer the
// reflection layer carries; hosts list their engine base first, so it is the
// PhObject subobject and phScriptHostOf can recover the host from it.
void addScriptProperty(PhTypeInfo *type, const PhScriptProperty &property) {
  PhPropertyInfo info;
  info.setName(property.name);

  const std::string name = property.name;
  const bool isReference = phIsScriptReferenceType(property.type);
  // A list is the one member whose value has to exist for the panel and the
  // archive to have anything to work with: both fill a container in place. An
  // empty one per call, never a shared one -- filling that would fill it for
  // every object of the class at once.
  const bool isList = property.type && property.type->isContainer();
  // A dictionary is a container too, and the one difference that matters here
  // is what an empty one is.
  const bool isMap = isList && property.type->getContainerInfo() &&
                     property.type->getContainerInfo()->getType() ==
                         PhContainerType::Associative;
  // What a list holds, when that is one of the engine's own things. Both kinds
  // are marked the same way -- the row is a picker either way -- and which
  // picker it is follows from the type.
  PhTypeInfo *elementType = isList ? elementTypeOf(property) : nullptr;
  const bool isReferenceList = phIsScriptReferenceType(elementType);
  const bool isResourceList = phIsScriptResourceType(elementType);
  // Authored is the truth for a reference, single or in a list: the instance
  // holds what the ids resolved to, and asking it would answer "None" for a
  // target that has not been built yet.
  const bool authoredIsTruth = isReference || isReferenceList;

  // A member typed as one of the engine's objects is a *reference* to one, and
  // is stored as an id -- the same shape a graph node's target has, and for the
  // same reasons: a pointer does not survive a save, and it does not survive
  // the object being rebuilt on the next load either. The panel picker, the
  // drop target and the serialized form all come from saying so here.
  info.setType(isReference ? PhTypeRegistry::getType<std::string>()
                           : property.type);
  if (isReference)
    info.addMetadata("ref", PhVariant(std::string("object")));
  // A resource is a reference too, but the engine already has a shape for that
  // one: refType. It keeps the object itself rather than an id, because a
  // resource is held by a shared pointer that outlives the scene graph -- and
  // that is what gives the row an asset picker and a drop target from the asset
  // browser rather than a list of scene objects.
  else if (phIsScriptResourceType(property.type))
    info.addMetadata(PhMeta::RefType, PhVariant(property.type->getName()));
  if (isReferenceList || isResourceList)
    info.addMetadata("refElement", PhVariant(elementType->getName()));

  // A running object answers for itself; the rest of the time the value comes
  // from what the user authored, and failing that from the class's own default.
  // Without the last two, every exported property would read as empty whenever
  // no script is running -- which is most of an object's life, since a script
  // only runs when the scene does.
  //
  // A reference is the exception: what was authored is the truth even while a
  // script runs. The instance holds the resolved object, and asking it would
  // answer "None" for a reference whose target has not been built yet, which
  // reads as the reference having been lost.
  info.setGetter([name, authoredIsTruth, isReference, isList, isMap,
                  fallback = property.defaultValue](void *object) -> PhVariant {
    auto *host = phScriptHostOf(object);
    if (authoredIsTruth) {
      const PhVariant *authored = host ? host->scriptValue(name) : nullptr;
      if (authored)
        return *authored;
      // What the class declares, which for a list of references is rows the
      // editor is meant to fill in. Skipping it left the row count at zero and
      // the declared entries nowhere.
      if (fallback.isValid())
        return copyScriptDefault(fallback);
      if (isReference)
        return PhVariant(std::string());
      if (isMap)
        return PhVariant(std::make_shared<std::map<std::string, PhVariant>>());
      return PhVariant(std::make_shared<std::vector<PhVariant>>());
    }
    const auto orEmpty = [isList, isMap](const PhVariant &value) -> PhVariant {
      if (value.isValid() || !isList)
        return value;
      if (isMap)
        return PhVariant(std::make_shared<std::map<std::string, PhVariant>>());
      return PhVariant(std::make_shared<std::vector<PhVariant>>());
    };
    if (!host)
      return orEmpty(copyScriptDefault(fallback));
    if (auto *instance = host->scriptInstance())
      return orEmpty(instance->get(name));
    if (const PhVariant *authored = host->scriptValue(name))
      return orEmpty(*authored);
    return orEmpty(copyScriptDefault(fallback));
  });

  if (!property.readOnly) {
    info.setSetter([name, authoredIsTruth](void *object,
                                           const PhVariant &value) {
      auto *host = phScriptHostOf(object);
      if (!host)
        return;
      // Recorded first, always: this is what serialization writes and what the
      // next instance is built from.
      host->setScriptValue(name, value);
      if (auto *instance = host->scriptInstance())
        instance->set(name, authoredIsTruth ? phResolveScriptReference(value)
                                            : value);
    });
  }

  // Editor hints ride along exactly as a native property's do.
  for (const auto &[key, value] : property.metadata)
    info.addMetadata(key, value);

  type->addProperty(std::move(info));
}

void addScriptMethod(PhTypeInfo *type, const PhScriptMethod &method) {
  PhMethodInfo info;
  info.setName(method.name);

  const std::string name = method.name;
  info.setInvoke(
      [name](void *object, PhVariant *args, size_t count) -> PhVariant {
        auto *host = phScriptHostOf(object);
        auto *instance = host ? host->scriptInstance() : nullptr;
        if (!instance)
          return {};
        return instance->call(name, std::span<const PhVariant>(args, count));
      });

  std::vector<PhParameterInfo> parameters(method.parameterCount);
  for (size_t i = 0; i < method.parameterCount; ++i)
    parameters[i].setName("arg" + std::to_string(i));
  info.setParameters(std::move(parameters));

  type->addMethod(std::move(info));
}

// Make the class creatable by name, so it stands beside the native components
// in Add Component and can be built by anything that works from a type name
// (the drop targets, the AI tools, a prefab being restored).
//
// What comes out is the host component with its script already pointed at this
// class -- which is the only way a caller holding just a type name could ever
// produce a working object.
void addScriptConstructor(PhTypeInfo *type, const PhScriptClass &cls) {
  const std::string hostType = PhScriptType::hostTypeFor(cls.baseTypeName);
  const std::string className = cls.name;
  const std::string moduleId = cls.moduleId;

  PhConstructorInfo ctor;
  ctor.setConstruct([hostType, className, moduleId](PhVariant *,
                                                    size_t) -> PhVariant {
    PhTypeInfo *host = PhTypeRegistry::getTypeByName(hostType);
    if (!host || host->getConstructorCount() == 0)
      return {};

    PhVariant created = host->create();
    // Created, not recovered: the object is an ordinary one of its type and has
    // no script until it is given one, which is what this constructor is for.
    auto *object = static_cast<PhObject *>(created.getObjectRef().get());
    if (!object)
      return created;
    PhScriptHost *scriptHost = &object->ensureScriptHost();

    PhScriptSource source;
    source.className = className;
    // An asset-backed module names the asset that holds it; anything else is
    // embedded and carries its code with the object already.
    if (moduleId.starts_with("asset:")) {
      const std::string assetId = moduleId.substr(6);
      auto *resources =
          PhEngine::getInstance().getSubsystem<PhResourceServer>();
      auto script = resources ? std::dynamic_pointer_cast<PhScriptResource>(
                                    resources->getById(assetId))
                              : nullptr;
      if (!script)
        if (auto *assets =
                PhEngine::getInstance().getSubsystem<PhAssetServer>())
          script = std::dynamic_pointer_cast<PhScriptResource>(
              assets->openAssetById(assetId));
      if (!script) {
        PH_LOG_WARN("Script class {}: its asset {} could not be opened",
                    className, assetId);
        return created;
      }
      source.mode = PhScriptSourceMode::Asset;
      source.asset.set(script);
    }
    scriptHost->setScriptSource(std::move(source));
    // The class, not an instance: creating a component must not run anything.
    scriptHost->resolveScriptClass();
    return created;
  });
  type->addConstructor(std::move(ctor));
}

// Which asset this component's class came from.
//
// The panel lists a type's own properties, and a scripted component's type is
// the script class -- so nothing the host declares (this reference included)
// was ever reachable from it. Rather than make every component show its whole
// inheritance, the one thing an author needs from the host is put on the class
// itself: the way back to the file, first in the list, as Unity shows it.
void addScriptAssetProperty(PhTypeInfo *type) {
  PhPropertyInfo info;
  info.setName("script");
  info.setType(PhTypeRegistry::getTypeByName("ScriptResource"));
  // What makes the panel draw a reference field, and with it the way to reveal
  // the asset it points at.
  info.addMetadata(PhMeta::RefType, PhVariant(std::string("ScriptResource")));

  info.setGetter([](void *object) -> PhVariant {
    auto *host = phScriptHostOf(object);
    return host ? PhVariant(host->scriptAsset().shared()) : PhVariant();
  });

  // No setter, so the field shows and can be followed but not repointed.
  //
  // Pointing it elsewhere would change what the component *is*: the type it
  // reports, the properties it has, and the values already authored against
  // them. That is not an edit to one field, it is a different component -- so
  // it is done by removing this one and adding the other, and the reference
  // stays a statement of fact.
  type->addProperty(std::move(info));
}

void applyClass(PhTypeInfo *type, const PhScriptClass &cls) {
  type->clearProperties();
  type->clearMethods();

  // Re-added after every clear: a reload replaces the members, and the way back
  // to the asset is not one of the script's own.
  addScriptAssetProperty(type);

  for (const PhScriptProperty &property : cls.properties) {
    if (!property.type) {
      PH_LOG_WARN(
          "Script class {}: property '{}' has no resolved type, skipped",
          cls.name, property.name);
      continue;
    }
    addScriptProperty(type, property);
  }
  for (const PhScriptMethod &method : cls.methods)
    addScriptMethod(type, method);
}

} // namespace

namespace {

// What the user writes -> what actually runs it.
//
// Discovered rather than listed: a host says which base it runs where it is
// registered (`.script_host_for("Component3d")`), so a plugin that brings its
// own host appears here without this file knowing about it, and a list here
// could not fall out of step with the hosts that exist.
//
// Not cached: types come and go as plugins load.
// Every extension point a type offers, its bases' included.
//
// Inherited on purpose: a script extending Component3d overrides onUpdate,
// which SceneObject is the one to declare. Nearest declaration wins, so a type
// can restate a hook to change its signature.
const std::vector<PhScriptHookInfo> &declaredHooks(PhTypeInfo *type) {
  static thread_local std::vector<PhScriptHookInfo> collected;
  collected.clear();
  std::set<std::string> seen;
  for (PhTypeInfo *current = type; current;) {
    for (const PhScriptHookInfo &hook : current->getScriptHooks())
      if (seen.insert(hook.signature.getName()).second)
        collected.push_back(hook);
    PhTypeInfo *next = nullptr;
    for (const PhBaseClassInfo &base : current->getBaseClasses())
      if (base.getType()) {
        next = base.getType();
        break;
      }
    current = next;
  }
  return collected;
}

std::vector<std::pair<std::string, PhTypeInfo *>> hostMap() {
  std::vector<std::pair<std::string, PhTypeInfo *>> map;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (!type || type->getScriptHostFor().empty())
      continue;
    map.emplace_back(type->getScriptHostFor(), type);
  }
  // By base name, so the order a plugin happened to load in is not the order a
  // menu shows.
  std::ranges::sort(map, {}, &std::pair<std::string, PhTypeInfo *>::first);
  return map;
}

} // namespace

std::vector<std::string> PhScriptType::allowedBaseTypes() {
  std::vector<std::string> names;
  for (const auto &[declared, host] : hostMap())
    names.push_back(declared);

  // Every type that declares extension points of its own is scriptable too --
  // no host class, and none to write. Which is the point: the set is what the
  // engine chose to make overridable, not what someone remembered to add.
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (!type || type->isAbstract() || type->getConstructorCount() == 0)
      continue;
    if (type->getScriptHooks().empty() ||
        std::ranges::find(names, type->getName()) != names.end())
      continue;
    names.push_back(type->getName());
  }
  std::ranges::sort(names);
  return names;
}

PhTypeInfo *PhScriptType::hostTypeInfoFor(const std::string &declaredBase) {
  // A class that was given a host of its own.
  for (const auto &[declared, host] : hostMap())
    if (declared == declaredBase)
      return host;

  // Otherwise the base runs its own scripts: an object with a script in its
  // slot is a PhComponent3d that runs one, not a separate class.
  //
  // Declared rather than inherited. Every scene type inherits SceneObject's
  // lifecycle, and taking that as the qualification would make each of them a
  // base a script may extend -- a much larger promise than the engine has
  // made, and one that turns every one of them into something `new` can build.
  PhTypeInfo *type = PhTypeRegistry::getTypeByName(declaredBase);
  if (type && !type->isAbstract() && type->getConstructorCount() > 0 &&
      !type->getScriptHooks().empty())
    return type;
  return nullptr;
}

std::string PhScriptType::hostTypeFor(const std::string &declaredBase) {
  PhTypeInfo *host = hostTypeInfoFor(declaredBase);
  return host ? host->getName() : std::string{};
}

const std::vector<PhScriptHookInfo> &
PhScriptType::hooksFor(const std::string &declaredBase) {
  static const std::vector<PhScriptHookInfo> none;
  PhTypeInfo *host = hostTypeInfoFor(declaredBase);
  if (!host)
    return none;
  // Every extension point reachable from what actually runs the script: its
  // own, the base it runs, and that base's bases. A host adding one does not
  // hide the lifecycle every scene object has.
  return declaredHooks(host);
}

bool PhScriptType::isAllowedBase(const std::string &typeName) {
  const std::string host = hostTypeFor(typeName);
  // Both ends have to exist: the declared base, and a host built for it.
  return !host.empty() && PhTypeRegistry::getTypeByName(typeName) &&
         PhTypeRegistry::getTypeByName(host);
}

PhTypeInfo *PhScriptType::define(const PhScriptClass &cls) {
  if (!cls.isValid())
    return nullptr;

  if (!isAllowedBase(cls.baseTypeName)) {
    PH_LOG_ERROR("Script class {}: '{}' is not a base scripts may extend",
                 cls.name, cls.baseTypeName);
    return nullptr;
  }

  // A required hook stands for a pure virtual: there is no base behaviour to
  // fall back on, so a class without it has nothing to run at the point it was
  // meant to act. Refused here rather than at the call, where a hook that is
  // simply absent is indistinguishable from one that does nothing -- and where
  // a hook with a return value would have no answer to give.
  for (const PhScriptHookInfo &hook : hooksFor(cls.baseTypeName)) {
    if (!hook.required || cls.hasMethod(hook.signature.getName()))
      continue;
    PH_LOG_ERROR("Script class {}: {} must implement {}(), which {} does not "
                 "provide",
                 cls.name, cls.name, hook.signature.getName(),
                 cls.baseTypeName);
    return nullptr;
  }

  std::lock_guard lock(g_mutex);

  // Reload: the type object stays, its members are replaced. Live scenes hold
  // PhTypeInfo pointers, so swapping the object would strand them.
  if (auto it = g_defined.find(cls.name); it != g_defined.end()) {
    if (it->second.cls.moduleId != cls.moduleId) {
      PH_LOG_ERROR("Script class {} is already defined by module {}", cls.name,
                   it->second.cls.moduleId);
      return nullptr;
    }
    applyClass(it->second.type, cls);
    it->second.cls = cls;
    return it->second.type;
  }

  // The registry base is the host, not the declared base: the instance really
  // is a host object, and its own properties (which script, which class) have
  // to serialize alongside the script's. The declared base is still reached,
  // one link further up.
  PhTypeInfo *base =
      PhTypeRegistry::getTypeByName(hostTypeFor(cls.baseTypeName));
  PhTypeInfo *type = PhTypeRegistry::registerDynamicType(cls.name, base);
  if (!type) {
    PH_LOG_ERROR("Script class {}: the name is already taken by another type",
                 cls.name);
    return nullptr;
  }

  type->addMetadata(PhMeta::Category, "Script");
  type->addMetadata("scriptModule", cls.moduleId);
  // Once, at registration: what it builds does not change when the class is
  // recompiled, only what that object then contains.
  addScriptConstructor(type, cls);
  applyClass(type, cls);

  g_defined.emplace(cls.name, Defined{type, cls});
  return type;
}

bool PhScriptType::undefine(const std::string &className) {
  {
    std::lock_guard lock(g_mutex);
    auto it = g_defined.find(className);
    if (it == g_defined.end())
      return false;
    g_defined.erase(it);
  }
  // Outside the lock, and before the type object goes. Outside because letting
  // go destroys script objects, and a language's destructor is free to ask this
  // table what it is looking at. Before because the hosts report that type as
  // their own, so they have to let go of it while there is still something
  // there to let go of.
  PhScriptHost::forgetClass(className,
                            "Script class '" + className + "' is gone");
  return PhTypeRegistry::unregisterDynamicType(className);
}

PhEnumInfo *PhScriptType::defineEnum(const PhScriptEnum &declared) {
  if (!declared.isValid())
    return nullptr;

  std::lock_guard lock(g_mutex);

  auto it = g_definedEnums.find(declared.name);
  if (it != g_definedEnums.end() && it->second != declared.moduleId)
    return nullptr;

  PhEnumInfo *info = PhTypeRegistry::registerDynamicEnum(declared.name);
  if (!info)
    return nullptr;

  // Refilled rather than replaced: a reload changes what the enum says, not
  // which enum it is, and a property that named it still names it.
  info->clearValues();
  for (const auto &[name, value] : declared.values)
    info->addValue(name, value);

  g_definedEnums[declared.name] = declared.moduleId;
  return info;
}

bool PhScriptType::undefineEnum(const std::string &enumName) {
  {
    std::lock_guard lock(g_mutex);
    if (g_definedEnums.erase(enumName) == 0)
      return false;
  }
  return PhTypeRegistry::unregisterDynamicType(enumName);
}

std::string PhScriptType::moduleOfEnum(const std::string &enumName) {
  std::lock_guard lock(g_mutex);
  auto it = g_definedEnums.find(enumName);
  return it == g_definedEnums.end() ? std::string() : it->second;
}

std::vector<std::string>
PhScriptType::enumsOfModule(const std::string &moduleId) {
  std::lock_guard lock(g_mutex);
  std::vector<std::string> names;
  for (const auto &[name, owner] : g_definedEnums)
    if (owner == moduleId)
      names.push_back(name);
  return names;
}

std::vector<PhTypeInfo *> PhScriptType::definedTypes() {
  std::lock_guard lock(g_mutex);
  std::vector<PhTypeInfo *> types;
  types.reserve(g_defined.size());
  for (const auto &[name, defined] : g_defined)
    types.push_back(defined.type);
  return types;
}

std::string PhScriptType::moduleOf(const std::string &className) {
  std::lock_guard lock(g_mutex);
  auto it = g_defined.find(className);
  return it == g_defined.end() ? std::string() : it->second.cls.moduleId;
}

std::vector<std::string>
PhScriptType::classesOfModule(const std::string &moduleId) {
  std::lock_guard lock(g_mutex);
  std::vector<std::string> names;
  for (const auto &[name, defined] : g_defined)
    if (defined.cls.moduleId == moduleId)
      names.push_back(name);
  return names;
}

const PhScriptClass *PhScriptType::classOf(const PhTypeInfo *type) {
  if (!type)
    return nullptr;
  std::lock_guard lock(g_mutex);
  auto it = g_defined.find(type->getName());
  return it == g_defined.end() || it->second.type != type ? nullptr
                                                          : &it->second.cls;
}
