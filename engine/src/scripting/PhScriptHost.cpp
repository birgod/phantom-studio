#include "scripting/PhScriptHost.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "core/PhObject.hpp"
#include "core/PhSignal.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhVariantCast.hpp"
#include "scripting/PhScriptInstance.hpp"
#include "scripting/PhScriptType.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <map>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

// Live hosts, for the reload path. A set rather than a scan of the scenes: a
// host can also live outside a scene (a preview, a test), and the reload has to
// reach those too.
std::mutex g_hostsMutex;
std::unordered_set<PhScriptHost *> g_hosts;

// The running instances that were given a reference to an object, by the
// object's id, and whose thread each is on: told when that object's script is
// built anew. Under g_hostsMutex. An entry may outlive the reference; what the
// host is authored with says whether it still holds one.
std::unordered_map<std::string,
                   std::unordered_map<PhScriptHost *, const void *>>
    g_referrers;

// The ids a reference, or a list or dict of them, names.
void collectIds(const PhVariant &authored, std::vector<std::string> &ids) {
  if (const auto rows = authored.getAs<std::vector<PhVariant>>()) {
    for (const PhVariant &row : *rows)
      collectIds(row, ids);
  } else if (const auto entries =
                 authored.getAs<std::map<std::string, PhVariant>>()) {
    for (const auto &[key, entry] : *entries)
      collectIds(entry, ids);
  } else if (authored.isString()) {
    if (std::string id = authored.toString(); !id.empty())
      ids.push_back(std::move(id));
  }
}

// `value` as a signal of `type` carries it, or nothing when it is something
// else. A script's numbers are as wide as its language makes them.
std::optional<PhVariant> carried(const PhVariant &value, PhTypeInfo *type) {
  if (!type)
    return value;
  if (type == PhTypeRegistry::getType<double>()) {
    const auto number = PhVariantCast::toReal(value);
    return number ? std::optional(PhVariant(*number)) : std::nullopt;
  }
  if (type == PhTypeRegistry::getType<int64_t>() || type->isEnum()) {
    const auto number = PhVariantCast::toSigned(value);
    return number ? std::optional(PhVariant(*number)) : std::nullopt;
  }
  if (type == PhTypeRegistry::getType<bool>())
    return value.isBool() ? std::optional(value) : std::nullopt;
  if (type == PhTypeRegistry::getType<std::string>())
    return value.isString() ? std::optional(value) : std::nullopt;
  if (PhVariantCast::isNothing(value))
    return value;
  if (type->isContainer()) {
    const PhTypeInfo *given = PhTypeRegistry::findType(&value.typeInfo());
    return given && given->isContainer() &&
                   given->containerInfo()->type() ==
                       type->containerInfo()->type()
               ? std::optional(value)
               : std::nullopt;
  }
  // By the object rather than the variant: what a script made of it is known
  // to the object only.
  const auto *object = static_cast<const PhObject *>(
      PhVariantCast::toObject(value, typeid(PhObject)).pointer);
  const PhTypeInfo *given =
      object ? object->typeInfo() : PhTypeRegistry::findType(&value.typeInfo());
  return given && given->isDerivedFrom(type) ? std::optional(value)
                                             : std::nullopt;
}

// The hooks being run, per thread: a script's super() re-enters on the stack of
// the virtual that called it. As deep as super() calls go, one or two.
struct RunningHook {
  const PhScriptHost *host;
  std::string_view hook;
};
thread_local std::vector<RunningHook> t_runningHooks;

} // namespace

struct PhScriptHost::Impl {
  PhObject *owner = nullptr;
  PhScriptSource source;
  std::unique_ptr<PhScriptInstance> instance;
  PhTypeInfo *type = nullptr;
  std::string className;
  std::string diagnostic;
  // Exported values as authored. Outlives every instance built from them.
  std::map<std::string, PhVariant, std::less<>> values;
  // By name, made by the first to connect. Connecting is any thread's.
  std::mutex signalsMutex;
  std::map<std::string, std::shared_ptr<PhSignal<PhVariant>>, std::less<>>
      signals;
};

PhScriptHost::PhScriptHost(PhObject &owner) : _impl(std::make_unique<Impl>()) {
  _impl->owner = &owner;
  std::lock_guard lock(g_hostsMutex);
  g_hosts.insert(this);
}

PhScriptHost::~PhScriptHost() {
  std::lock_guard lock(g_hostsMutex);
  g_hosts.erase(this);
  std::erase_if(g_referrers, [this](auto &entry) {
    entry.second.erase(this);
    return entry.second.empty();
  });
}

PhScriptHost *PhScriptHost::find(const PhObject &object) {
  return dynamic_cast<PhScriptHost *>(object.script());
}

PhScriptHost &PhScriptHost::ensure(PhObject &object) {
  if (PhScriptHost *host = find(object))
    return *host;
  auto made = std::make_unique<PhScriptHost>(object);
  PhScriptHost &host = *made;
  object.setScript(std::move(made));
  return host;
}

PhObject &PhScriptHost::owner() const { return *_impl->owner; }

std::vector<PhScriptHost *> PhScriptHost::liveHosts() {
  std::lock_guard lock(g_hostsMutex);
  return {g_hosts.begin(), g_hosts.end()};
}

const PhScriptSource &PhScriptHost::scriptSource() const {
  return _impl->source;
}

void PhScriptHost::setScriptSource(PhScriptSource source) {
  _impl->source = std::move(source);
}

PhRef<PhScriptResource> PhScriptHost::scriptAsset() const {
  return _impl->source.asset.shared();
}

void PhScriptHost::setScriptAsset(PhRef<PhScriptResource> asset) {
  _impl->source.asset = asset;
}

const std::string &PhScriptHost::scriptClass() const {
  return _impl->source.className;
}

void PhScriptHost::setScriptClass(const std::string &className) {
  _impl->source.className = className;
}

PhScriptInstance *PhScriptHost::scriptInstance() const {
  return _impl->instance.get();
}

PhTypeInfo *PhScriptHost::type() const { return _impl->type; }

const std::string &PhScriptHost::scriptClassName() const {
  return _impl->className;
}

const std::string &PhScriptHost::scriptDiagnostic() const {
  return _impl->diagnostic;
}

bool PhScriptHost::scriptMissing() const {
  if (_impl->type)
    return false;
  // Anything saying this object was meant to run something -- including a class
  // it resolved earlier and has since lost, which is all that is left of a
  // component whose file named its class implicitly. Having code is not the
  // test: a deleted file leaves the reference behind and the text empty, which
  // is precisely the case this has to catch.
  const PhScriptSource &source = _impl->source;
  return source.asset.get() != nullptr || !source.className.empty() ||
         !_impl->className.empty();
}

size_t PhScriptHost::forgetClass(std::string_view className,
                                 const std::string &diagnostic) {
  size_t forgotten = 0;
  for (PhScriptHost *host : liveHosts()) {
    // Only a host actually holding the type: one that never resolved has
    // nothing to drop, and overwriting its diagnostic would replace a specific
    // complaint with a vaguer one.
    if (!host || !host->_impl->type || host->_impl->className != className)
      continue;
    host->_impl->instance.reset();
    host->_impl->type = nullptr;
    host->_impl->diagnostic = diagnostic;
    ++forgotten;
  }
  return forgotten;
}

size_t PhScriptHost::forgetAsset(const std::string &assetId,
                                 const std::string &diagnostic) {
  size_t forgotten = 0;
  for (PhScriptHost *host : liveHosts()) {
    const auto *asset = host ? host->_impl->source.asset.get() : nullptr;
    if (!asset || asset->id() != assetId)
      continue;
    host->_impl->instance.reset();
    host->_impl->type = nullptr;
    host->_impl->source.asset.reset();
    host->_impl->diagnostic = diagnostic;
    ++forgotten;
  }
  return forgotten;
}

bool PhScriptHost::resolveScriptClass() {
  if (_impl->source.empty()) {
    // "Nothing was ever set here" and "what was set is gone" look the same from
    // inside, and only the second is a problem worth naming.
    if (!scriptMissing())
      _impl->diagnostic = "No script source";
    else if (_impl->source.className.empty())
      _impl->diagnostic = "The script this object refers to is missing";
    else
      _impl->diagnostic = "Missing script '" + _impl->source.className + "'";
    return false;
  }

  auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!server) {
    _impl->diagnostic = "PhScriptingServer is not available";
    return false;
  }

  const PhScriptAttachResult result = server->resolveClass(_impl->source);
  _impl->diagnostic = result.diagnostic;
  if (!result.type)
    return false;

  _impl->className = result.className;
  _impl->type = result.type;
  _impl->owner->onScriptClassChanged();
  return true;
}

bool PhScriptHost::attachScript() {
  stop();

  if (_impl->source.empty()) {
    _impl->diagnostic = "No script source";
    return false;
  }

  auto *server = PhEngine::instance().findSubsystem<PhScriptingServer>();
  if (!server) {
    _impl->diagnostic = "PhScriptingServer is not available";
    return false;
  }

  PhScriptAttachResult result = server->attach(_impl->source, _impl->owner);
  _impl->diagnostic = result.diagnostic;
  if (!result.instance)
    return false;

  _impl->instance = std::move(result.instance);
  _impl->className = result.className;
  _impl->type = result.type;
  _impl->owner->onScriptClassChanged();

  // The object starts from what the user authored, not from whatever the class
  // body happens to declare: the scene's values are the ones that were saved.
  for (const auto &[name, value] : _impl->values)
    giveScriptValue(name);

  // Those that were given this object before its script ran, or while it ran
  // another instance. This thread's only: another's may be going as we look.
  const std::string id = _impl->owner->id();
  std::vector<PhScriptHost *> referrers;
  {
    std::lock_guard lock(g_hostsMutex);
    if (const auto it = g_referrers.find(id); it != g_referrers.end())
      for (const auto &[host, affinity] : it->second)
        if (host != this && affinity == _impl->owner->affinity())
          referrers.push_back(host);
  }
  for (PhScriptHost *host : referrers)
    for (const auto &[name, value] : host->_impl->values) {
      std::vector<std::string> ids;
      collectIds(value, ids);
      if (std::ranges::find(ids, id) != ids.end())
        host->giveScriptValue(name);
    }
  return true;
}

void PhScriptHost::giveScriptValue(std::string_view name) {
  const auto it = _impl->values.find(name);
  if (!_impl->instance || it == _impl->values.end())
    return;
  const PhPropertyInfo *property =
      _impl->type ? _impl->type->findProperty(name) : nullptr;
  if (!phIsScriptReferenceProperty(property)) {
    _impl->instance->set(name, it->second);
    return;
  }
  // A reference is authored as an id and resolved here rather than when it was
  // set, which is what makes load order not matter: the target may have been
  // built after the value was read back from the scene file.
  std::vector<std::string> ids;
  collectIds(it->second, ids);
  {
    std::lock_guard lock(g_hostsMutex);
    for (const std::string &id : ids)
      g_referrers[id].insert_or_assign(this, _impl->owner->affinity());
  }
  _impl->instance->set(name, phResolveScriptReference(it->second));
}

PhScriptInstance *PhScriptHost::instanceFor(const PhObject &receiver,
                                            const PhVariant &object) {
  const auto *other = static_cast<const PhObject *>(
      PhVariantCast::toObject(object, typeid(PhObject)).pointer);
  if (!other || other->affinity() != receiver.affinity())
    return nullptr;
  const PhScriptHost *host = find(*other);
  return host ? host->scriptInstance() : nullptr;
}

uint64_t
PhScriptHost::connect(const std::string &signal,
                      std::function<void(const PhVariant &)> callback) {
  std::shared_ptr<PhSignal<PhVariant>> told;
  {
    std::lock_guard lock(_impl->signalsMutex);
    auto &held = _impl->signals[signal];
    if (!held)
      held = std::make_shared<PhSignal<PhVariant>>();
    told = held;
  }
  return told->connect(std::move(callback));
}

void PhScriptHost::disconnect(const std::string &signal, uint64_t id) {
  std::shared_ptr<PhSignal<PhVariant>> told;
  {
    std::lock_guard lock(_impl->signalsMutex);
    if (const auto it = _impl->signals.find(signal); it != _impl->signals.end())
      told = it->second;
  }
  if (told)
    told->disconnect(id);
}

bool PhScriptHost::tell(std::string_view signal, const PhVariant &value) {
  const PhSignalInfo *declared =
      _impl->type ? _impl->type->findSignal(signal) : nullptr;
  if (!declared) {
    PH_LOG_ERROR("{} declares no signal '{}'",
                 _impl->className.empty() ? _impl->owner->typeName()
                                          : _impl->className,
                 signal);
    return false;
  }
  const bool carriesNothing =
      declared->eventTypeId() && *declared->eventTypeId() == typeid(void);
  const std::optional<PhVariant> event =
      !carriesNothing                   ? carried(value, declared->eventType())
      : PhVariantCast::isNothing(value) ? std::optional(value)
                                        : std::nullopt;
  if (!event) {
    PH_LOG_ERROR("{}.{} tells {}, not {}", _impl->className, signal,
                 carriesNothing ? "nothing" : declared->eventType()->name(),
                 PhVariantCast::describe(value));
    return false;
  }
  // Held over the telling: a handler may be what takes this object away.
  std::shared_ptr<PhSignal<PhVariant>> told;
  {
    std::lock_guard lock(_impl->signalsMutex);
    if (const auto it = _impl->signals.find(signal); it != _impl->signals.end())
      told = it->second;
  }
  // A copy: what hears it may keep it, and the script goes on with its own.
  if (told)
    told->notify(phCopyScriptValue(*event));
  return true;
}

void PhScriptHost::load() {
  if (!_impl->source.empty())
    resolveScriptClass();
}

void PhScriptHost::start() {
  if (!_impl->source.empty())
    attachScript();
}

void PhScriptHost::stop() { _impl->instance.reset(); }

void PhScriptHost::unload() {
  const bool wasBound = _impl->type != nullptr;
  _impl->instance.reset();
  _impl->type = nullptr;
  _impl->className.clear();
  _impl->diagnostic.clear();
  if (wasBound)
    _impl->owner->onScriptClassChanged();
}

bool PhScriptHost::reload() {
  return _impl->instance ? attachScript() : resolveScriptClass();
}

const PhVariant *PhScriptHost::scriptValue(std::string_view name) const {
  auto it = _impl->values.find(name);
  return it == _impl->values.end() ? nullptr : &it->second;
}

void PhScriptHost::setScriptValue(std::string_view name,
                                  const PhVariant &value) {
  _impl->values.insert_or_assign(std::string(name), value);
}

bool PhScriptHost::reattachScript() {
  // Nothing was running, so nothing starts running now. A save triggers this
  // for every host of the class, and an edited script must not begin executing
  // just because it was saved -- only the class binding is refreshed.
  if (!_impl->instance)
    return resolveScriptClass();

  // Exported state is the object's data, not the instance's: it has to survive
  // the class being recompiled underneath it.
  std::vector<PhScriptInstance::StateEntry> state =
      _impl->instance->captureState();

  if (!attachScript())
    return false;

  if (!state.empty())
    _impl->instance->restoreState(state);
  return true;
}

std::optional<PhVariant>
PhScriptHost::callHook(std::string_view hook, std::span<const PhVariant> args) {
  if (!_impl->instance || !_impl->instance->hasMember(hook))
    return std::nullopt;
  for (const RunningHook &running : t_runningHooks)
    if (running.host == this && running.hook == hook)
      return std::nullopt;

  struct Running {
    Running(const PhScriptHost *host, std::string_view hook) {
      t_runningHooks.push_back({host, hook});
    }
    ~Running() { t_runningHooks.pop_back(); }
  } running(this, hook);
  return _impl->instance->call(hook, args);
}

void phDeclareScriptMembers(PhType<PhObject> &type) {
  // Not a row in the panel: it shows a Script section when there is one, which
  // is a different shape from a value object's rows.
  type.property(
          "script",
          [](const PhObject &object) {
            const PhScriptHost *host = PhScriptHost::find(object);
            return host ? host->scriptSource() : PhScriptSource{};
          },
          [](PhObject &object, const PhScriptSource &source) {
            PhScriptHost::ensure(object).setScriptSource(source);
          })
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::OmitWhen, "empty")
      .readOnlyProperty("scriptDiagnostic",
                        [](const PhObject &object) {
                          const PhScriptHost *host = PhScriptHost::find(object);
                          return host ? host->scriptDiagnostic()
                                      : std::string();
                        })
      .meta(PhMeta::EditorVisible, false);
}
