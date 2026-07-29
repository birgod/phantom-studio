#include "PhScriptHost.hpp"
#include "PhEngine.hpp"
#include "PhObject.hpp"
#include "PhScriptInstance.hpp"
#include "PhScriptType.hpp"
#include "PhScriptingServer.hpp"
#include "PhTypeInfo.hpp"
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
};

PhScriptHost::PhScriptHost() : _impl(std::make_unique<Impl>()) {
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

PhSharedRef<PhScriptResource> PhScriptHost::scriptAsset() const {
  return _impl->source.asset.shared();
}

void PhScriptHost::setScriptAsset(PhSharedRef<PhScriptResource> asset) {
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

bool PhScriptHost::attachScript() {
  detachScript();

  PhObject *owner = scriptOwner();
  if (!owner)
    return false;
  if (_impl->source.empty()) {
    _impl->diagnostic = "No script source";
    return false;
  }

  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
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
  return true;
}

void PhScriptHost::detachScript() {
  _impl->instance.reset();
  _impl->type = nullptr;
  _impl->className.clear();
  _impl->diagnostic.clear();
}

bool PhScriptHost::reattachScript() {
  // Exported state is the object's data, not the instance's: it has to survive
  // the class being recompiled underneath it.
  std::vector<PhScriptInstance::StateEntry> state;
  if (_impl->instance)
    state = _impl->instance->captureState();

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
  // The reflection layer moves objects as void*; hosts declare their engine
  // base first, so this is the PhObject subobject and the cross-cast to the
  // mixin is a dynamic_cast away.
  return dynamic_cast<PhScriptHost *>(static_cast<PhObject *>(object));
}
