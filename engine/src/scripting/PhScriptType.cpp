#include "scripting/PhScriptType.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectRegistry.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhConstructorInfo.hpp"
#include "reflection/PhContainerInfo.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhParameterInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariantCast.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/script/PhScriptResource.hpp"
#include "scripting/PhScriptHandle.hpp"
#include "scripting/PhScriptHost.hpp"
#include "scripting/PhScriptInstance.hpp"
#include "scripting/PhScriptMeta.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <vector>

namespace {

bool derivesFrom(PhTypeInfo *type, const char *baseName) {
  return type && type->isDerivedFrom(PhTypeRegistry::findType(baseName));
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
  return PhScriptHandle::valueOf(
      PhObjectRegistry::find(authored.toString()).get());
}

PhVariant phCopyScriptValue(const PhVariant &value) {
  void *ptr = value.isRawRef()      ? value.rawPtr()
              : value.isObjectRef() ? value.objectRef().get()
                                    : nullptr;
  PhTypeInfo *type =
      ptr ? PhTypeRegistry::findType(&value.typeInfo()) : nullptr;
  // A number, a string, an id -- or one of the engine's own objects, which a
  // script never declares as a default and must never be duplicated.
  if (!type || phIsScriptReferenceType(type) || phIsScriptResourceType(type))
    return value;

  if (type->isContainer()) {
    PhContainerInfo *container = type->containerInfo();
    if (container->type() == PhContainerType::Associative) {
      auto entries = std::make_shared<std::map<std::string, PhVariant>>();
      for (const PhVariant &key : container->getKeys(ptr))
        entries->emplace(key.toString(),
                         phCopyScriptValue(container->getValue(ptr, key)));
      return PhVariant(std::move(entries));
    }
    auto values = std::make_shared<std::vector<PhVariant>>();
    const size_t size = container->getSize(ptr);
    values->reserve(size);
    for (size_t i = 0; i < size; ++i)
      values->push_back(phCopyScriptValue(container->getAt(ptr, i)));
    return PhVariant(std::move(values));
  }

  if (type->constructorCount() == 0)
    return value;
  PhVariant copy = type->create();
  void *target = copy.objectRef().get();
  if (!target)
    return value;
  for (const PhPropertyInfo &property : type->properties()) {
    if (property.isReadOnly())
      continue;
    type->trySetPropertyValue(target, property.name(),
                              type->getPropertyValue(ptr, property.name()));
  }
  return copy;
}

bool phIsScriptReferenceProperty(const PhPropertyInfo *property) {
  // Of resources, neither is one: those are held themselves, and resolving them
  // would replace each with nothing.
  return property && (phIsScriptReferenceType(property->refType()) ||
                      phIsScriptReferenceType(property->elementRefType()));
}

namespace {

// The engine type an exported member's elements are, from what the language
// backend said beside the list. Null for a list of plain values, and for
// anything that is not a list.
PhTypeInfo *elementTypeOf(const PhScriptProperty &property) {
  for (const auto &[key, value] : property.metadata)
    if (key == PhMeta::ElementType.name && value.isString())
      return PhTypeRegistry::findType(value.toString());
  return nullptr;
}

// A reference as it is kept: the id, whether it came as one or as the object,
// and for a list or a dict one per element. Empty when an object is not one of
// those the member takes.
std::optional<PhVariant> authoredReference(const PhVariant &value,
                                           const PhTypeInfo *referred) {
  const auto each = [&](const PhVariant &element) -> std::optional<PhVariant> {
    if (element.isString())
      return element;
    if (PhVariantCast::isNothing(element))
      return PhVariant(std::string());
    auto *object = static_cast<PhObject *>(
        PhVariantCast::toObject(element, typeid(PhObject)).pointer);
    if (!object || !object->typeInfo() ||
        !object->typeInfo()->isDerivedFrom(referred))
      return std::nullopt;
    return PhVariant(object->id());
  };
  if (const auto held = value.getAs<std::vector<PhVariant>>()) {
    auto ids = std::make_shared<std::vector<PhVariant>>();
    ids->reserve(held->size());
    for (const PhVariant &element : *held) {
      std::optional<PhVariant> id = each(element);
      if (!id)
        return std::nullopt;
      ids->push_back(std::move(*id));
    }
    return PhVariant(std::move(ids));
  }
  if (const auto held = value.getAs<std::map<std::string, PhVariant>>()) {
    auto ids = std::make_shared<std::map<std::string, PhVariant>>();
    for (const auto &[key, element] : *held) {
      std::optional<PhVariant> id = each(element);
      if (!id)
        return std::nullopt;
      ids->emplace(key, std::move(*id));
    }
    return PhVariant(std::move(ids));
  }
  return each(value);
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

// The host of what reflection passes around as a bare pointer: an object of the
// class's native base, which lists PhObject first.
PhScriptHost *hostOf(void *object) {
  return object ? PhScriptHost::find(*static_cast<PhObject *>(object))
                : nullptr;
}

// The type a declaration names, null while nothing of that name is registered.
// An enum is said beside the number it is held as.
PhTypeInfo *typeSaid(PhTypeInfo *type, const std::string &typeName) {
  PhTypeInfo *named =
      typeName.empty() ? nullptr : PhTypeRegistry::findType(typeName);
  return named && (!type || named->isEnum()) ? named : type;
}

// Whether a class names a type anywhere in what it declares.
bool names(const PhScriptClass &cls, const std::string &typeName) {
  const auto holds = [&](const PhScriptProperty &property) {
    return property.typeName == typeName ||
           std::ranges::any_of(property.metadata, [&](const auto &entry) {
             return entry.first == PhMeta::ElementType.name &&
                    entry.second.isString() &&
                    entry.second.toString() == typeName;
           });
  };
  const auto takes = [&](const PhScriptParameter &parameter) {
    return parameter.typeName == typeName || parameter.elementType == typeName;
  };
  return std::ranges::any_of(cls.properties, holds) ||
         std::ranges::any_of(cls.methods,
                             [&](const PhScriptMethod &method) {
                               return method.returnTypeName == typeName ||
                                      std::ranges::any_of(method.parameters,
                                                          takes);
                             }) ||
         std::ranges::find(cls.declaredSignals, typeName,
                           &PhScriptSignal::typeName) !=
             cls.declaredSignals.end();
}

// Accessors route through the host's instance.
void addScriptProperty(PhTypeInfo *type, const PhScriptProperty &property) {
  PhTypeInfo *const said = typeSaid(property.type, property.typeName);
  PhTypeInfo *const held = property.type ? property.type : said;
  // A name nothing has, or an enum whose number the language could not read:
  // the member stays the script's own.
  if (!held || held->isEnum())
    return;

  PhPropertyInfo info;
  info.setName(property.name);

  const std::string name = property.name;
  const bool isReference = phIsScriptReferenceType(held);
  // A list is the one member whose value has to exist for the panel and the
  // archive to have anything to work with: both fill a container in place. An
  // empty one per call, never a shared one -- filling that would fill it for
  // every object of the class at once.
  const bool isList = held->isContainer();
  // A dictionary is a container too, and the one difference that matters here
  // is what an empty one is.
  const bool isMap =
      isList && held->containerInfo() &&
      held->containerInfo()->type() == PhContainerType::Associative;
  // What a list holds, when that is one of the engine's own things. The row is
  // a picker for both kinds, and which picker follows from the type.
  PhTypeInfo *elementType = isList ? elementTypeOf(property) : nullptr;
  const bool isReferenceList = phIsScriptReferenceType(elementType);
  const bool isResourceList = phIsScriptResourceType(elementType);
  // Authored is the truth for a reference, single or in a list: the instance
  // holds what the ids resolved to, and asking it would answer "None" for a
  // target that has not been built yet.
  const bool authoredIsTruth = isReference || isReferenceList;

  info.setType(said);
  info.setReference(isReference || phIsScriptResourceType(held));
  if (isReferenceList || isResourceList)
    info.setElementRefType(elementType);

  // Rows of references are ids. The language wrote "nothing yet" as a null
  // where the element's class was not registered when it read the script.
  PhVariant declaredDefault = property.defaultValue;
  if (isReferenceList && declaredDefault.isValid())
    if (auto ids = authoredReference(declaredDefault, elementType))
      declaredDefault = std::move(*ids);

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
                  fallback =
                      std::move(declaredDefault)](void *object) -> PhVariant {
    auto *host = hostOf(object);
    if (authoredIsTruth) {
      const PhVariant *authored = host ? host->scriptValue(name) : nullptr;
      if (authored)
        return phCopyScriptValue(*authored);
      // What the class declares, which for a list of references is rows the
      // editor is meant to fill in. Skipping it left the row count at zero and
      // the declared entries nowhere.
      if (fallback.isValid())
        return phCopyScriptValue(fallback);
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
      return orEmpty(phCopyScriptValue(fallback));
    if (auto *instance = host->scriptInstance())
      return orEmpty(instance->get(name));
    if (const PhVariant *authored = host->scriptValue(name))
      return orEmpty(phCopyScriptValue(*authored));
    return orEmpty(phCopyScriptValue(fallback));
  });

  if (!property.readOnly) {
    PhTypeInfo *referred = isReference       ? held
                           : isReferenceList ? elementType
                                             : nullptr;
    info.setSetter([name, referred](void *object, const PhVariant &value) {
      auto *host = hostOf(object);
      if (!host)
        return false;
      std::optional<PhVariant> authored =
          referred ? authoredReference(value, referred) : value;
      if (!authored)
        return false;
      // Recorded first, always: this is what serialization writes and what the
      // next instance is built from.
      host->setScriptValue(name, *authored);
      host->giveScriptValue(name);
      return true;
    });
  }

  // Editor hints ride along exactly as a native property's do.
  for (const auto &[key, value] : property.metadata)
    info.setMetadata(key, value);

  type->addProperty(std::move(info));
}

void addScriptMethod(PhTypeInfo *type, const PhScriptMethod &method) {
  PhMethodInfo info;
  info.setName(method.name);

  const std::string name = method.name;
  info.setInvoke(
      [name](void *object, PhVariant *args, size_t count) -> PhVariant {
        auto *host = hostOf(object);
        auto *instance = host ? host->scriptInstance() : nullptr;
        if (!instance)
          return {};
        return instance->call(name, std::span<const PhVariant>(args, count));
      });

  std::vector<PhParameterInfo> parameters;
  std::vector<PhVariant> defaults;
  for (const PhScriptParameter &declared : method.parameters) {
    PhParameterInfo &parameter = parameters.emplace_back();
    parameter.setName(declared.name);
    parameter.setType(typeSaid(declared.type, declared.typeName));
    if (!declared.elementType.empty())
      parameter.setMeta(PhMeta::ElementType, declared.elementType);
    if (declared.defaultValue)
      defaults.push_back(*declared.defaultValue);
    else
      defaults.clear();
  }
  info.setParameters(std::move(parameters));
  info.setDefaultArguments(defaults);
  if (method.returnsNothing)
    info.setReturnTypeId(&typeid(void));
  else
    info.setReturnType(typeSaid(method.returnType, method.returnTypeName));
  if (!method.description.empty())
    info.setMeta(PhMeta::Description, method.description);

  type->addMethod(std::move(info));
}

// What is connected is kept by the object's host, so it lasts while the script
// is stopped, rebuilt or reloaded.
void addScriptSignal(PhTypeInfo *type, const PhScriptSignal &signal) {
  PhSignalInfo info;
  info.setName(signal.name);
  if (signal.carriesNothing)
    info.setEventTypeId(&typeid(void));
  else
    info.setEventType(typeSaid(signal.type, signal.typeName));
  const std::string name = signal.name;
  info.setConnect([name](void *object,
                         std::function<void(const void *)> callback) {
    auto *host = hostOf(object);
    return host ? host->connect(
                      name, [callback = std::move(callback)](
                                const PhVariant &value) { callback(&value); })
                : 0;
  });
  info.setDisconnect([name](void *object, uint64_t id) {
    if (auto *host = hostOf(object))
      host->disconnect(name, id);
  });
  info.setCopyEvent(
      [](const void *event) { return *static_cast<const PhVariant *>(event); });
  if (!signal.description.empty())
    info.setMeta(PhMeta::Description, signal.description);
  type->addSignal(std::move(info));
}

// Make the class creatable by name, so it stands beside the native components
// in Add Component and can be built by anything that works from a type name
// (the drop targets, the AI tools, a prefab being restored).
//
// What comes out is an object of the declared base with its script already
// pointed at this class -- which is the only way a caller holding just a type
// name could ever produce a working object.
void addScriptConstructor(PhTypeInfo *type, const PhScriptClass &cls) {
  const std::string baseType = cls.baseTypeName;
  const std::string className = cls.name;
  const std::string moduleId = cls.moduleId;

  PhConstructorInfo ctor;
  ctor.setConstruct([baseType, className, moduleId](PhVariant *,
                                                    size_t) -> PhVariant {
    PhTypeInfo *base = PhTypeRegistry::findType(baseType);
    if (!base || base->constructorCount() == 0)
      return {};

    PhVariant created = base->create();
    // Created, not recovered: the object is an ordinary one of its type and
    // has no script until it is given one, which is what this constructor
    // is for.
    auto *object = static_cast<PhObject *>(created.objectRef().get());
    if (!object)
      return created;
    PhScriptHost &host = PhScriptHost::ensure(*object);

    PhScriptSource source;
    source.className = className;
    // The module names the asset that holds it.
    if (moduleId.starts_with("asset:")) {
      const std::string assetId = moduleId.substr(6);
      auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
      auto script = resources ? std::dynamic_pointer_cast<PhScriptResource>(
                                    resources->findById(assetId))
                              : nullptr;
      if (!script)
        if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
          script = std::dynamic_pointer_cast<PhScriptResource>(
              assets->openAssetById(assetId));
      if (!script) {
        PH_LOG_WARN("Script class {}: its asset {} could not be opened",
                    className, assetId);
        return created;
      }
      source.asset = script;
    }
    host.setScriptSource(std::move(source));
    // The class, not an instance: creating a component must not run
    // anything.
    host.resolveScriptClass();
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
  info.setType(PhTypeRegistry::findType("ScriptResource"));
  // What makes the panel draw a reference field, and with it the way to reveal
  // the asset it points at.
  info.setReference(true);

  info.setGetter([](void *object) -> PhVariant {
    auto *host = hostOf(object);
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

// Whether a recompiled class declares the members its type already has. Every
// start-up, every scene that opens and every folder the asset browser expands
// loads the module again, and rewriting the type then would change nothing --
// while scene threads read it to publish their objects.
bool sameMembers(const PhScriptClass &a, const PhScriptClass &b) {
  const auto sameMetadata = [](const auto &x, const auto &y) {
    return x.first == y.first &&
           PhReflectionArchive::valueEquals(x.second, y.second);
  };
  // As it stands: a class the first reading could only name may since have been
  // registered.
  const auto sameType = [](const auto &x, const auto &y) {
    return typeSaid(x.type, x.typeName) == typeSaid(y.type, y.typeName);
  };
  const auto sameProperty = [&](const PhScriptProperty &x,
                                const PhScriptProperty &y) {
    return x.name == y.name && sameType(x, y) && x.readOnly == y.readOnly &&
           PhReflectionArchive::valueEquals(x.defaultValue, y.defaultValue) &&
           std::ranges::equal(x.metadata, y.metadata, sameMetadata);
  };
  const auto sameParameter = [&](const PhScriptParameter &x,
                                 const PhScriptParameter &y) {
    return x.name == y.name && sameType(x, y) &&
           x.elementType == y.elementType &&
           x.defaultValue.has_value() == y.defaultValue.has_value() &&
           (!x.defaultValue ||
            PhReflectionArchive::valueEquals(*x.defaultValue, *y.defaultValue));
  };
  const auto sameMethod = [&](const PhScriptMethod &x,
                              const PhScriptMethod &y) {
    return x.name == y.name && x.description == y.description &&
           typeSaid(x.returnType, x.returnTypeName) ==
               typeSaid(y.returnType, y.returnTypeName) &&
           x.returnsNothing == y.returnsNothing &&
           std::ranges::equal(x.parameters, y.parameters, sameParameter);
  };
  const auto sameSignal = [&](const PhScriptSignal &x,
                              const PhScriptSignal &y) {
    return x.name == y.name && x.description == y.description &&
           x.carriesNothing == y.carriesNothing && sameType(x, y);
  };
  return a.description == b.description &&
         std::ranges::equal(a.properties, b.properties, sameProperty) &&
         std::ranges::equal(a.methods, b.methods, sameMethod) &&
         std::ranges::equal(a.declaredSignals, b.declaredSignals, sameSignal);
}

void applyClass(PhTypeInfo *type, const PhScriptClass &cls) {
  type->clearProperties();
  type->clearMethods();
  type->clearSignals();
  type->removeMetadata(PhMeta::Description.name);
  if (!cls.description.empty())
    type->setMeta(PhMeta::Description, cls.description);

  // Re-added after every clear: a reload replaces the members, and the way back
  // to the asset is not one of the script's own.
  addScriptAssetProperty(type);

  for (const PhScriptProperty &property : cls.properties)
    addScriptProperty(type, property);
  for (const PhScriptMethod &method : cls.methods)
    addScriptMethod(type, method);
  for (const PhScriptSignal &signal : cls.declaredSignals)
    addScriptSignal(type, signal);
}

// A name has just been registered: the classes that could only name it get the
// members it makes possible. With g_mutex held.
void applyClassesNaming(const std::string &typeName) {
  for (const auto &[name, defined] : g_defined)
    if (name != typeName && names(defined.cls, typeName))
      applyClass(defined.type, defined.cls);
}

} // namespace

namespace {

// Every extension point a type offers, its bases' included.
//
// Inherited on purpose: a script extending Component3d overrides onUpdate,
// which SceneObject is the one to declare. Nearest declaration wins, so a type
// can restate a hook to change its signature.
const std::vector<PhScriptHookInfo> &declaredHooks(PhTypeInfo *type) {
  static thread_local std::vector<PhScriptHookInfo> collected;
  collected.clear();
  std::set<std::string> seen;
  if (type)
    for (const PhTypeInfo *each : type->lineage())
      for (const PhScriptHookInfo &hook : each->scriptHooks())
        if (seen.insert(hook.signature.name()).second)
          collected.push_back(hook);
  return collected;
}

// A type a script may be written against: it said so, and an object of it can
// actually be made -- an abstract base is not something a script class can be.
//
// Discovered rather than listed: the mark is written where the type is
// registered, so a plugin bringing its own scriptable type appears here without
// this file knowing about it, and no list here can fall out of step.
//
// Not cached: types come and go as plugins load.
bool isScriptableBase(const PhTypeInfo *type) {
  return type && type->isScriptable() && !type->isAbstract() &&
         type->constructorCount() > 0;
}

} // namespace

std::vector<std::string> PhScriptType::allowedBaseTypes() {
  std::vector<std::string> names;
  for (PhTypeInfo *type : PhTypeRegistry::allTypes())
    if (isScriptableBase(type))
      names.push_back(type->name());
  // By name, so the order a plugin happened to load in is not the order a menu
  // shows.
  std::ranges::sort(names);
  return names;
}

const std::vector<PhScriptHookInfo> &
PhScriptType::hooksFor(const std::string &declaredBase) {
  static const std::vector<PhScriptHookInfo> none;
  PhTypeInfo *type = PhTypeRegistry::findType(declaredBase);
  if (!isScriptableBase(type))
    return none;
  // Every extension point reachable from the base: its own and its bases'. A
  // type adding one does not hide the lifecycle every scene object has.
  return declaredHooks(type);
}

bool PhScriptType::isAllowedBase(const std::string &typeName) {
  return isScriptableBase(PhTypeRegistry::findType(typeName));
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
    if (!hook.required || cls.hasMethod(hook.signature.name()))
      continue;
    PH_LOG_ERROR("Script class {}: {} must implement {}(), which {} does not "
                 "provide",
                 cls.name, cls.name, hook.signature.name(), cls.baseTypeName);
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
    if (!sameMembers(it->second.cls, cls))
      applyClass(it->second.type, cls);
    it->second.cls = cls;
    return it->second.type;
  }

  PhTypeInfo *base = PhTypeRegistry::findType(cls.baseTypeName);
  PhTypeInfo *type =
      PhTypeRegistry::registerDynamicType(cls.name, base, kModule);
  if (!type) {
    PH_LOG_ERROR("Script class {}: the name is already taken by another type",
                 cls.name);
    return nullptr;
  }

  type->setMeta(PhMeta::Category, "Script");
  type->setMeta(PhMeta::ScriptModule, cls.moduleId);
  // Once, at registration: what it builds does not change when the class is
  // recompiled, only what that object then contains.
  addScriptConstructor(type, cls);
  applyClass(type, cls);

  g_defined.emplace(cls.name, Defined{type, cls});
  applyClassesNaming(cls.name);
  return type;
}

std::string PhScriptType::nameConflict(const std::string &className,
                                       const std::string &moduleId) {
  if (className.empty())
    return "A script class needs a name";

  std::lock_guard lock(g_mutex);
  if (auto it = g_defined.find(className); it != g_defined.end())
    return it->second.cls.moduleId == moduleId
               ? std::string()
               : "'" + className + "' is already declared by " +
                     it->second.cls.moduleId;
  // A script type registers in the same namespace as the engine's own, so a
  // name a C++ type holds is not free either.
  if (PhTypeRegistry::findType(className))
    return "The engine already has a type called '" + className + "'";
  return {};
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

  PhEnumInfo *info =
      PhTypeRegistry::registerDynamicEnum(declared.name, kModule);
  if (!info)
    return nullptr;

  // Refilled rather than replaced: a reload changes what the enum says, not
  // which enum it is, and a property that named it still names it.
  info->clearValues();
  for (const auto &[name, value] : declared.values)
    info->addValue(name, value);

  if (g_definedEnums.insert_or_assign(declared.name, declared.moduleId).second)
    applyClassesNaming(declared.name);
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
  auto it = g_defined.find(type->name());
  return it == g_defined.end() || it->second.type != type ? nullptr
                                                          : &it->second.cls;
}
