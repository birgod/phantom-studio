#include "scene/PhSceneObject.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/PhResourceUses.hpp"
#include "scripting/PhScriptHook.hpp"

#include <atomic>

struct PhSceneObject::Impl {
  std::atomic<bool> enabled{true};
  std::atomic<bool> locked{false};
  bool loaded = false;
  bool started = false;
  // The resources this object's properties hold, enabled while it is loaded.
  std::unique_ptr<PhResourceUses> uses;
};

PhSceneObject::PhSceneObject() : _impl(std::make_unique<Impl>()) {}

PhSceneObject::~PhSceneObject() = default;

PhSceneObject::PhSceneObject(PhSceneObject &&) noexcept = default;
PhSceneObject &PhSceneObject::operator=(PhSceneObject &&) noexcept = default;

bool PhSceneObject::isEnabled() const {
  return _impl->enabled.load(std::memory_order_acquire);
}

void PhSceneObject::setEnabled(bool enabled) {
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

bool PhSceneObject::isLocked() const {
  return _impl->locked.load(std::memory_order_acquire);
}

void PhSceneObject::setLocked(bool locked) {
  const bool old = _impl->locked.exchange(locked, std::memory_order_acq_rel);
  if (old != locked)
    notifyPropertyChanged("locked");
}

bool PhSceneObject::isLockedInHierarchy() const { return isLocked(); }

bool PhSceneObject::isPropertyLocked(std::string_view name) const {
  return name != "locked" && isLockedInHierarchy();
}

bool PhSceneObject::isLoaded() const { return _impl->loaded; }

bool PhSceneObject::isStarted() const { return _impl->started; }

// When a script exists and when it runs.
//
// Loading binds the class and nothing more: an object being edited needs its
// type, its exported members and its saved values, and none of that requires
// running anything. Starting is where the script first executes, and stopping
// throws the instance away -- the authored values stay on the object, so
// whatever the script did to them while playing is discarded. That is what
// makes playing a scene non-destructive.
// It is the scene's own lifecycle, so it belongs to the scene object, not to
// each kind of scriptable object.
void PhSceneObject::sceneLoad() {
  if (_impl->loaded)
    return;
  _impl->loaded = true;
  if (PhScriptHost *host = scriptHost(); host && !host->scriptSource().empty())
    host->resolveScriptClass();
  // After the class is bound (a script's exported references count), before
  // onLoad (which may use them).
  if (!_impl->uses)
    _impl->uses = std::make_unique<PhResourceUses>(*this);
  _impl->uses->setActive(true);
  onLoad();
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhSceneObject *driven = drivenAt(i))
      driven->sceneLoad();
}

void PhSceneObject::sceneUnload() {
  if (!_impl->loaded)
    return;
  for (size_t i = drivenCount(); i-- > 0;)
    if (PhSceneObject *driven = i < drivenCount() ? drivenAt(i) : nullptr)
      driven->sceneUnload();
  onUnload();
  if (_impl->uses)
    _impl->uses->setActive(false);
  if (PhScriptHost *host = scriptHost())
    host->detachScript();
  _impl->loaded = false;
}

void PhSceneObject::sceneStart() {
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

void PhSceneObject::sceneStop() {
  if (!_impl->started)
    return;
  if (playsDriven())
    for (size_t i = drivenCount(); i-- > 0;)
      if (PhSceneObject *driven = i < drivenCount() ? drivenAt(i) : nullptr)
        driven->sceneStop();
  if (isEnabled())
    onDisable();
  onStop();
  if (PhScriptHost *host = scriptHost())
    host->releaseScriptInstance();
  _impl->started = false;
}

void PhSceneObject::sceneUpdate(double deltaTime) {
  if (!_impl->started || !isRunning())
    return;
  // The object before what it drives: a node script setting up state its
  // components read has run by the time they do.
  onUpdate(deltaTime);
  if (!playsDriven())
    return;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhSceneObject *driven = drivenAt(i))
      driven->sceneUpdate(deltaTime);
}

void PhSceneObject::sceneUpdateContent() {
  // Loaded rather than started: a stopped scene still shows a camera, and the
  // editor expects the picture to be live before anything is played. Not
  // below what does not run: content there is not drawn, and taking its frames
  // anyway keeps every hidden movie decoding.
  if (!_impl->loaded || !isRunning())
    return;
  onUpdateContent();
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhSceneObject *driven = drivenAt(i))
      driven->sceneUpdateContent();
}

bool PhSceneObject::sceneHasLiveContent() const {
  if (!_impl->loaded || !isRunning())
    return false;
  if (hasLiveContent())
    return true;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (const PhSceneObject *driven = drivenAt(i);
        driven && driven->sceneHasLiveContent())
      return true;
  return false;
}

bool PhSceneObject::isRunning() const { return isEnabled() && isTakingPart(); }

void PhSceneObject::syncDriven(PhSceneObject &driven) const {
  if (!_impl->loaded)
    return;
  driven.sceneLoad();
  if (_impl->started && isRunning() && playsDriven())
    driven.sceneStart();
}

void PhSceneObject::drivenRuns() {
  if (!_impl->started || !isRunning() || !playsDriven())
    return;
  for (size_t i = 0; i < drivenCount(); ++i)
    if (PhSceneObject *driven = drivenAt(i))
      driven->sceneStart();
}

bool PhSceneObject::onEvent(const PhEvent &) { return false; }

// The engine's own behaviour is nothing, so a script's override is the whole
// body. Types that do something here call phCallScriptHook first and return if
// it handled the call.
void PhSceneObject::onLoad() { phCallScriptHook(this, "onLoad"); }
void PhSceneObject::onUnload() { phCallScriptHook(this, "onUnload"); }
void PhSceneObject::onStart() { phCallScriptHook(this, "onStart"); }
void PhSceneObject::onStop() { phCallScriptHook(this, "onStop"); }
void PhSceneObject::onUpdate(double deltaTime) {
  phCallScriptHook(this, "onUpdate", deltaTime);
}
void PhSceneObject::onUpdateContent() {
  phCallScriptHook(this, "onUpdateContent");
}
void PhSceneObject::onEnable() {}
void PhSceneObject::onDisable() {}

PH_REGISTRATION {
  PhType<PhSceneObject>("SceneObject")
      .module("Scene")
      .constructor<>()
      .base_class<PhObject>()
      .property("enabled", &PhSceneObject::isEnabled,
                &PhSceneObject::setEnabled)
      .property("locked", &PhSceneObject::isLocked, &PhSceneObject::setLocked)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("loaded", &PhSceneObject::isLoaded)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("started", &PhSceneObject::isStarted)
      .meta(PhMeta::EditorVisible, false)
      .method("sceneLoad", &PhSceneObject::sceneLoad)
      .method("sceneUnload", &PhSceneObject::sceneUnload)
      // What a script extending any scene object may implement. Declared here
      // rather than on each kind of object: the lifecycle belongs to this
      // class, so nodes, components and graph nodes all get it at once.
      //
      // Additive, as in Godot and Unity: the engine does its own work and the
      // script is called as well. An extension point that answers a question
      // rather than being told something -- pick(), drawsInPass() -- is the
      // other kind, and replaces the engine's answer when the script has one.
      .virtual_method("onLoad", &PhSceneObject::onLoad)
      .virtual_method("onUnload", &PhSceneObject::onUnload)
      .virtual_method("onStart", &PhSceneObject::onStart)
      .virtual_method("onStop", &PhSceneObject::onStop)
      .virtual_method("onUpdate", &PhSceneObject::onUpdate)
      .params({"deltaTime"})
      .virtual_method("onUpdateContent", &PhSceneObject::onUpdateContent);
}

PH_REGISTRATION {
  PhEnum<PhComponentFlag>("ComponentFlag")
      .module("Scene")
      .flags()
      .value("EditorOnly", PhComponentFlag::EditorOnly);
}
