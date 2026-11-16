#include "scripting/PhScriptHost.hpp"

#include "PhEngine.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "scripting/PhScriptInstance.hpp"
#include "scripting/PhScriptType.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <map>
#include <mutex>
#include <unordered_set>

namespace {

// Live hosts, for the reload path. A set rather than a scan of the scenes: a
// host can also live outside a scene (a preview, a test), and the reload has to
// reach those too.
std::mutex g_hostsMutex;
std::unordered_set<PhScriptHost *> g_hosts;

} // namespace

struct PhScriptHost::Impl {
  PhScriptSource source;
  std::unique_ptr<PhScriptInstance> instance;
  PhTypeInfo *type = nullptr;
  std::string className;
  std::string diagnostic;
  // Exported values as authored. Outlives every instance built from them.
  std::map<std::string, PhVariant, std::less<>> values;
};

PhScriptHost::PhScriptHost(PhObject &owner)
    : _owner(&owner), _impl(std::make_unique<Impl>()) {
  std::lock_guard lock(g_hostsMutex);
  g_hosts.insert(this);
}

PhScriptHost::~PhScriptHost() {
  std::lock_guard lock(g_hostsMutex);
  g_hosts.erase(this);
}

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
  _impl->source.asset.set(asset.shared());
}

PhScriptSourceMode PhScriptHost::scriptMode() const {
  return _impl->source.mode;
}

void PhScriptHost::setScriptMode(PhScriptSourceMode mode) {
  _impl->source.mode = mode;
}

const std::string &PhScriptHost::scriptCode() const {
  return _impl->source.code;
}

void PhScriptHost::setScriptCode(const std::string &code) {
  _impl->source.code = code;
}

const std::string &PhScriptHost::scriptLanguage() const {
  return _impl->source.language;
}

void PhScriptHost::setScriptLanguage(const std::string &language) {
  _impl->source.language = language;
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

PhTypeInfo *PhScriptHost::scriptType() const { return _impl->type; }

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
  return source.asset.get() != nullptr || !source.code.empty() ||
         !source.className.empty() || !_impl->className.empty();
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
    if (!asset || asset->getId() != assetId)
      continue;
    host->_impl->instance.reset();
    host->_impl->type = nullptr;
    host->_impl->source.asset.set(nullptr);
    host->_impl->diagnostic = diagnostic;
    ++forgotten;
  }
  return forgotten;
}

bool PhScriptHost::resolveScriptClass() {
  PhObject *owner = scriptOwner();
  if (!owner)
    return false;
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

  auto *server = PhEngine::getInstance().findSubsystem<PhScriptingServer>();
  if (!server) {
    _impl->diagnostic = "PhScriptingServer is not available";
    return false;
  }

  const PhScriptAttachResult result =
      server->resolveClass(_impl->source, owner->getId());
  _impl->diagnostic = result.diagnostic;
  if (!result.type)
    return false;

  _impl->className = result.className;
  _impl->type = result.type;
  owner->onScriptClassChanged();
  return true;
}

bool PhScriptHost::attachScript() {
  releaseScriptInstance();

  PhObject *owner = scriptOwner();
  if (!owner)
    return false;
  if (_impl->source.empty()) {
    _impl->diagnostic = "No script source";
    return false;
  }

  auto *server = PhEngine::getInstance().findSubsystem<PhScriptingServer>();
  if (!server) {
    _impl->diagnostic = "PhScriptingServer is not available";
    return false;
  }

  PhScriptAttachResult result = server->attach(_impl->source, owner);
  _impl->diagnostic = result.diagnostic;
  if (!result.instance)
    return false;

  _impl->instance = std::move(result.instance);
  _impl->className = result.className;
  _impl->type = result.type;
  owner->onScriptClassChanged();

  // The object starts from what the user authored, not from whatever the class
  // body happens to declare: the scene's values are the ones that were saved.
  //
  // A reference is authored as an id and resolved here rather than when it was
  // set, which is what makes load order not matter: the target may have been
  // built after the value was read back from the scene file.
  for (const auto &[name, value] : _impl->values) {
    const PhPropertyInfo *property =
        _impl->type ? _impl->type->getProperty(name) : nullptr;
    _impl->instance->set(name, phIsScriptReferenceProperty(property)
                                   ? phResolveScriptReference(value)
                                   : value);
  }
  return true;
}

void PhScriptHost::releaseScriptInstance() { _impl->instance.reset(); }

void PhScriptHost::detachScript() {
  const bool wasBound = _impl->type != nullptr;
  _impl->instance.reset();
  _impl->type = nullptr;
  _impl->className.clear();
  _impl->diagnostic.clear();
  if (PhObject *owner = wasBound ? scriptOwner() : nullptr)
    owner->onScriptClassChanged();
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

PhVariant PhScriptHost::callScript(std::string_view method,
                                   std::span<const PhVariant> args) {
  if (!_impl->instance || !_impl->instance->hasMember(method))
    return {};
  return _impl->instance->call(method, args);
}

PhScriptHost *phScriptHostOf(void *object) {
  // The reflection layer moves objects as void*, and this is the PhObject
  // subobject.
  auto *owner = static_cast<PhObject *>(object);
  if (!owner)
    return nullptr;
  // The object's own host, which any object may have.
  if (PhScriptHost *host = owner->scriptHost())
    return host;
  // The classes that still inherit a host instead of holding one.
  return dynamic_cast<PhScriptHost *>(owner);
}
