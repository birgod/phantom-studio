#include "core/PhNode.hpp"

#include "core/PhObjectLeases.hpp"
#include "core/PhObjectScript.hpp"
#include "core/PhStepProfile.hpp"
#include "reflection/PhReflection.hpp"

#include <atomic>

struct PhNode::Impl {
  std::atomic<bool> enabled{true};
  std::atomic<bool> locked{false};
  bool loaded = false;
  // Ahead of `started`: a script runs before the first onStart of its tree.
  bool scriptStarted = false;
  bool started = false;
  // The shared objects its properties hold, in use while it is loaded.
  std::unique_ptr<PhObjectLeases> leases;
};

PhNode::PhNode() : _impl(std::make_unique<Impl>()) {}

PhNode::~PhNode() = default;

bool PhNode::isEnabled() const {
  return _impl->enabled.load(std::memory_order_acquire);
}

void PhNode::setEnabled(bool enabled) {
  const bool old = _impl->enabled.exchange(enabled, std::memory_order_acq_rel);
  if (old == enabled) {
    return;
  }

  onStateChanged();
  notifyPropertyChanged("enabled");
  onEnabledChanged(enabled);

  if (!_impl->started) {
    return;
  }

  if (enabled) {
    onEnable();
    drivenRuns();
  } else {
    onDisable();
  }
}

bool PhNode::isLocked() const {
  return _impl->locked.load(std::memory_order_acquire);
}

void PhNode::setLocked(bool locked) {
  const bool old = _impl->locked.exchange(locked, std::memory_order_acq_rel);
  if (old == locked)
    return;
  onStateChanged();
  notifyPropertyChanged("locked");
}

bool PhNode::isLockedInHierarchy() const { return isLocked(); }

bool PhNode::isPropertyLocked(std::string_view name) const {
  return name != "locked" && isLockedInHierarchy();
}

bool PhNode::isLoaded() const { return _impl->loaded; }

bool PhNode::isStarted() const { return _impl->started; }

void PhNode::loadNode() {
  if (_impl->loaded)
    return;
  _impl->loaded = true;
  onStateChanged();
  if (PhObjectScript *own = script())
    own->load();
  // After the class is bound (a script's exported references count), before
  // onLoad (which may use them).
  if (!_impl->leases)
    _impl->leases = std::make_unique<PhObjectLeases>(*this);
  _impl->leases->setActive(true);
  onLoad();
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhNode *driven = drivenAt(i))
      driven->loadNode();
}

void PhNode::unloadNode() {
  if (!_impl->loaded)
    return;
  for (size_t i = drivenCount(); i-- > 0;)
    if (PhNode *driven = i < drivenCount() ? drivenAt(i) : nullptr)
      driven->unloadNode();
  onUnload();
  if (_impl->leases)
    _impl->leases->setActive(false);
  if (PhObjectScript *own = script())
    own->unload();
  _impl->loaded = false;
  onStateChanged();
}

void PhNode::startNode() {
  if (_impl->started)
    return;
  startScripts();
  _impl->started = true;
  onStateChanged();
  onStart();
  if (isEnabled())
    onEnable();
  drivenRuns();
}

void PhNode::startScripts() {
  if (_impl->scriptStarted)
    return;
  _impl->scriptStarted = true;
  if (PhObjectScript *own = script())
    own->start();
  if (!isRunning() || !playsDriven())
    return;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhNode *driven = drivenAt(i))
      driven->startScripts();
}

void PhNode::stopNode() {
  // Its script alone may be running: what an onStart switched off before its
  // turn came.
  if (!_impl->scriptStarted)
    return;
  if (playsDriven())
    for (size_t i = drivenCount(); i-- > 0;)
      if (PhNode *driven = i < drivenCount() ? drivenAt(i) : nullptr)
        driven->stopNode();
  if (_impl->started) {
    if (isEnabled())
      onDisable();
    onStop();
  }
  if (PhObjectScript *own = script())
    own->stop();
  _impl->started = false;
  _impl->scriptStarted = false;
  onStateChanged();
}

void PhNode::updateNode(double deltaTime) {
  if (isRunning())
    updateRunning(deltaTime);
}

void PhNode::updateRunning(double deltaTime) {
  if (!_impl->started)
    return;
  // The object before what it drives: a node script setting up state its
  // components read has run by the time they do.
  {
    PhStepProfile::Work work(*this, PhStepWork::Update);
    onUpdate(deltaTime);
  }
  if (!playsDriven())
    return;
  // Asked again: it may just have switched itself off.
  for (size_t i = 0; i < drivenCount() && isTakingPartHere(); ++i)
    if (PhNode *driven = drivenAt(i); driven && driven->isRunningHere())
      driven->updateRunning(deltaTime);
}

void PhNode::updateNodeContent() {
  // Loaded rather than started: a stopped scene still shows a camera, and the
  // editor expects the picture to be live before anything is played. Not
  // below what does not run: content there is not drawn, and taking its frames
  // anyway keeps every hidden movie decoding.
  if (isRunning())
    updateRunningContent();
}

void PhNode::updateRunningContent() {
  if (!_impl->loaded)
    return;
  {
    PhStepProfile::Work work(*this, PhStepWork::Content);
    onUpdateContent();
  }
  // Asked again: it may just have switched itself off.
  for (size_t i = 0; i < drivenCount() && isTakingPartHere(); ++i)
    if (PhNode *driven = drivenAt(i); driven && driven->isRunningHere())
      driven->updateRunningContent();
}

bool PhNode::nodeHasLiveContent() const {
  return isRunning() && isRunningContentLive();
}

bool PhNode::isRunningContentLive() const {
  if (!_impl->loaded)
    return false;
  if (hasLiveContent())
    return true;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (const PhNode *driven = drivenAt(i);
        driven && driven->isRunningHere() && driven->isRunningContentLive())
      return true;
  return false;
}

namespace {
constexpr std::string_view nameOf(PhNode::Pass pass) {
  switch (pass) {
  case PhNode::Pass::Update:
    return "onUpdate";
  case PhNode::Pass::Content:
    return "onUpdateContent";
  case PhNode::Pass::LiveContent:
    return "hasLiveContent";
  case PhNode::Pass::PeelPose:
    return "peelPose";
  case PhNode::Pass::LateContent:
    return "lateUpdateContent";
  case PhNode::Pass::Draw:
    return "render3d";
  case PhNode::Pass::Gizmo:
    return "renderGizmo";
  }
  return {};
}
} // namespace

void PhNode::noteLeftAsIs(PhTypeInfo &type, Pass pass) {
  type.noteLeftAsIs(nameOf(pass));
}

bool PhNode::answersTo(Pass pass) const {
  if (script() && pass != Pass::Draw && pass != Pass::Gizmo)
    return true;
  // ⚠️ By its very class: one that is not registered may have an override.
  const PhTypeInfo *type = PhTypeRegistry::findType(&typeid(*this));
  return !type || !type->isLeftAsIs(nameOf(pass));
}

void PhNode::onScriptGiven() {
  if (_impl->leases)
    _impl->leases->onScriptGiven();
}

bool PhNode::isRunning() const { return isEnabled() && isTakingPart(); }

void PhNode::syncDriven(PhNode &driven) const {
  if (!_impl->loaded)
    return;
  driven.loadNode();
  if (_impl->started && isRunning() && playsDriven())
    driven.startNode();
}

void PhNode::drivenRuns() {
  if (!_impl->started || !isRunning() || !playsDriven())
    return;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhNode *driven = drivenAt(i))
      driven->startScripts();
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhNode *driven = drivenAt(i))
      driven->startNode();
}

// The engine's own behaviour is nothing, so a script's override is the whole
// body. Types that do something here call phCallScriptHook first and return if
// it handled the call.
void PhNode::onLoad() { phCallScriptHook(this, "onLoad"); }
void PhNode::onUnload() { phCallScriptHook(this, "onUnload"); }
void PhNode::onStart() { phCallScriptHook(this, "onStart"); }
void PhNode::onStop() { phCallScriptHook(this, "onStop"); }
void PhNode::onUpdate(double deltaTime) {
  phCallScriptHook(this, "onUpdate", deltaTime);
}
void PhNode::onUpdateContent() { phCallScriptHook(this, "onUpdateContent"); }
void PhNode::onEnable() {}
void PhNode::onDisable() {}

PH_REGISTRATION {
  PhType<PhNode>("Node")
      .module("Core")
      .constructor<>()
      .base<PhObject>()
      .property("enabled", &PhNode::isEnabled, &PhNode::setEnabled)
      .property("locked", &PhNode::isLocked, &PhNode::setLocked)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("loaded", &PhNode::isLoaded)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("started", &PhNode::isStarted)
      .meta(PhMeta::EditorVisible, false)
      .method("loadNode", &PhNode::loadNode)
      .method("unloadNode", &PhNode::unloadNode)
      // What a script extending any node may implement. Declared here
      // rather than on each kind of object: the lifecycle belongs to this
      // class, so nodes, components and graph nodes all get it at once.
      //
      // Additive, as in Godot and Unity: the engine does its own work and the
      // script is called as well. An extension point that answers a question
      // rather than being told something -- pick(), drawsInPass() -- is the
      // other kind, and replaces the engine's answer when the script has one.
      .virtualMethod("onLoad", &PhNode::onLoad)
      .virtualMethod("onUnload", &PhNode::onUnload)
      .virtualMethod("onStart", &PhNode::onStart)
      .virtualMethod("onStop", &PhNode::onStop)
      .virtualMethod("onUpdate", &PhNode::onUpdate)
      .params({"deltaTime"})
      .virtualMethod("onUpdateContent", &PhNode::onUpdateContent);
}
