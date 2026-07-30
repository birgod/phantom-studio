#include "PhScriptType.hpp"
#include "PhLog.hpp"
#include "PhMeta.hpp"
#include "PhParameterInfo.hpp"
#include "PhScriptHost.hpp"
#include "PhScriptInstance.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include <map>
#include <mutex>
#include <span>
#include <vector>

namespace {

struct Defined {
  PhTypeInfo *type = nullptr;
  PhScriptClass cls;
};

std::mutex g_mutex;
std::map<std::string, Defined> g_defined;

// Accessors route through the host's instance. `object` is the pointer the
// reflection layer carries; hosts list their engine base first, so it is the
// PhObject subobject and phScriptHostOf can recover the host from it.
void addScriptProperty(PhTypeInfo *type, const PhScriptProperty &property) {
  PhPropertyInfo info;
  info.setName(property.name);
  info.setType(property.type);

  const std::string name = property.name;

  // A running object answers for itself; the rest of the time the value comes
  // from what the user authored, and failing that from the class's own default.
  // Without the last two, every exported property would read as empty whenever
  // no script is running -- which is most of an object's life, since a script
  // only runs when the scene does.
  info.setGetter(
      [name, fallback = property.defaultValue](void *object) -> PhVariant {
        auto *host = phScriptHostOf(object);
        if (!host)
          return fallback;
        if (auto *instance = host->scriptInstance())
          return instance->get(name);
        if (const PhVariant *authored = host->scriptValue(name))
          return *authored;
        return fallback;
      });

  if (!property.readOnly) {
    info.setSetter([name](void *object, const PhVariant &value) {
      auto *host = phScriptHostOf(object);
      if (!host)
        return;
      // Recorded first, always: this is what serialization writes and what the
      // next instance is built from.
      host->setScriptValue(name, value);
      if (auto *instance = host->scriptInstance())
        instance->set(name, value);
    });
  }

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

void applyClass(PhTypeInfo *type, const PhScriptClass &cls) {
  type->clearProperties();
  type->clearMethods();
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

// What the user writes -> what actually runs it. Growing this list means adding
// a host that knows how to drive that kind of object.
const std::vector<std::pair<std::string, std::string>> &hostMap() {
  static const std::vector<std::pair<std::string, std::string>> map = {
      {"PhComponent3d", "PhScriptComponent3d"},
      {"PhComponent2d", "PhScriptComponent2d"},
      {"PhGraphNode", "PhScriptGraphNode"},
  };
  return map;
}

} // namespace

const std::vector<std::string> &PhScriptType::allowedBaseTypes() {
  static const std::vector<std::string> bases = [] {
    std::vector<std::string> names;
    for (const auto &[declared, host] : hostMap())
      names.push_back(declared);
    return names;
  }();
  return bases;
}

std::string PhScriptType::hostTypeFor(const std::string &declaredBase) {
  for (const auto &[declared, host] : hostMap())
    if (declared == declaredBase)
      return host;
  return {};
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
  applyClass(type, cls);

  g_defined.emplace(cls.name, Defined{type, cls});
  return type;
}

bool PhScriptType::undefine(const std::string &className) {
  std::lock_guard lock(g_mutex);
  auto it = g_defined.find(className);
  if (it == g_defined.end())
    return false;
  g_defined.erase(it);
  return PhTypeRegistry::unregisterDynamicType(className);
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
