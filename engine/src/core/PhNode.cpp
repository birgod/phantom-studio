#include "core/PhNode.hpp"

#include "core/PhObjectUses.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhScriptHook.hpp"

#include <atomic>

struct PhNode::Impl {
  std::atomic<bool> enabled{true};
  std::atomic<bool> locked{false};
  bool loaded = false;
  bool started = false;
  // The shared objects its properties hold, in use while it is loaded.
  std::unique_ptr<PhObjectUses> uses;
};

PhNode::PhNode() : _impl(std::make_unique<Impl>()) {}

PhNode::~PhNode() = default;

PhNode::PhNode(PhNode &&) noexcept = default;
PhNode &PhNode::operator=(PhNode &&) noexcept = default;

bool PhNode::isEnabled() const {
  return _impl->enabled.load(std::memory_order_acquire);
}

void PhNode::setEnabled(bool enabled) {
  const bool old = _impl->enabled.exchange(enabled, std::memory_order_acq_rel);
  if (old == enabled) {
    return;
  }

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
  if (old != locked)
    notifyPropertyChanged("locked");
}

bool PhNode::isLockedInHierarchy() const { return isLocked(); }

bool PhNode::isPropertyLocked(std::string_view name) const {
  return name != "locked" && isLockedInHierarchy();
}

bool PhNode::isLoaded() const { return _impl->loaded; }

bool PhNode::isStarted() const { return _impl->started; }

// When a script exists and when it runs.
//
// Loading binds the class and nothing more: an object being edited needs its
// type, its exported members and its saved values, and none of that requires
// running anything. Starting is where the script first executes, and stopping
// throws the instance away -- the authored values stay on the object, so
// whatever the script did to them while playing is discarded. That is what
// makes playing a scene non-destructive.
// It is the host's lifecycle, so it belongs to the node, not to each kind of
// scriptable object.
void PhNode::loadNode() {
  if (_impl->loaded)
    return;
  _impl->loaded = true;
  if (PhScriptHost *host = scriptHost(); host && !host->scriptSource().empty())
    host->resolveScriptClass();
  // After the class is bound (a script's exported references count), before
  // onLoad (which may use them).
  if (!_impl->uses)
    _impl->uses = std::make_unique<PhObjectUses>(*this);
  _impl->uses->setActive(true);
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
  if (_impl->uses)
    _impl->uses->setActive(false);
  if (PhScriptHost *host = scriptHost())
    host->detachScript();
  _impl->loaded = false;
}

void PhNode::startNode() {
  if (_impl->started)
    return;
  _impl->started = true;
  if (PhScriptHost *host = scriptHost(); host && !host->scriptSource().empty())
    host->attachScript();
  onStart();
  if (isEnabled())
    onEnable();
  drivenRuns();
}

void PhNode::stopNode() {
  if (!_impl->started)
    return;
  if (playsDriven())
    for (size_t i = drivenCount(); i-- > 0;)
      if (PhNode *driven = i < drivenCount() ? drivenAt(i) : nullptr)
        driven->stopNode();
  if (isEnabled())
    onDisable();
  onStop();
  if (PhScriptHost *host = scriptHost())
    host->releaseScriptInstance();
  _impl->started = false;
}

void PhNode::updateNode(double deltaTime) {
  if (!_impl->started || !isRunning())
    return;
  // The object before what it drives: a node script setting up state its
  // components read has run by the time they do.
  onUpdate(deltaTime);
  if (!playsDriven())
    return;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhNode *driven = drivenAt(i))
      driven->updateNode(deltaTime);
}

void PhNode::updateNodeContent() {
  // Loaded rather than started: a stopped scene still shows a camera, and the
  // editor expects the picture to be live before anything is played. Not
  // below what does not run: content there is not drawn, and taking its frames
  // anyway keeps every hidden movie decoding.
  if (!_impl->loaded || !isRunning())
    return;
  onUpdateContent();
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhNode *driven = drivenAt(i))
      driven->updateNodeContent();
}

bool PhNode::nodeHasLiveContent() const {
  if (!_impl->loaded || !isRunning())
    return false;
  if (hasLiveContent())
    return true;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (const PhNode *driven = drivenAt(i);
        driven && driven->nodeHasLiveContent())
      return true;
  return false;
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
      driven->startNode();
}

bool PhNode::onEvent(const PhEvent &) { return false; }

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
      .base_class<PhObject>()
      .property("enabled", &PhNode::isEnabled, &PhNode::setEnabled)
      .property("locked", &PhNode::isLocked, &PhNode::setLocked)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("loaded", &PhNode::isLoaded)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("started", &PhNode::isStarted)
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
      .virtual_method("onLoad", &PhNode::onLoad)
      .virtual_method("onUnload", &PhNode::onUnload)
      .virtual_method("onStart", &PhNode::onStart)
      .virtual_method("onStop", &PhNode::onStop)
      .virtual_method("onUpdate", &PhNode::onUpdate)
      .params({"deltaTime"})
      .virtual_method("onUpdateContent", &PhNode::onUpdateContent);
}
