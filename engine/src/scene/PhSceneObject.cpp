#include "PhSceneObject.hpp"
#include "PhReflection.hpp"
#include <atomic>

struct PhSceneObject::Impl {
  std::atomic<bool> enabled{true};
  std::atomic<bool> locked{false};
  bool loaded = false;
  bool started = false;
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

  if (!_impl->started) {
    return;
  }

  if (enabled) {
    onEnable();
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

bool PhSceneObject::isLoaded() const { return _impl->loaded; }

bool PhSceneObject::isStarted() const { return _impl->started; }

void PhSceneObject::load() {
  if (_impl->loaded)
    return;
  _impl->loaded = true;
  onLoad();
}

void PhSceneObject::unload() {
  if (!_impl->loaded)
    return;
  onUnload();
  _impl->loaded = false;
}

void PhSceneObject::start() {
  if (_impl->started) {
    return;
  }

  _impl->started = true;
  onStart();

  if (isEnabled()) {
    onEnable();
  }
}

void PhSceneObject::stop() {
  if (!_impl->started) {
    return;
  }

  if (isEnabled()) {
    onDisable();
  }

  onStop();
  _impl->started = false;
}

void PhSceneObject::update(double deltaTime) {
  if (!_impl->started || !isEnabled()) {
    return;
  }
  onUpdate(deltaTime);
}

void PhSceneObject::lateUpdate(double deltaTime) {
  if (!_impl->started || !isEnabled()) {
    return;
  }
  onLateUpdate(deltaTime);
}

bool PhSceneObject::onEvent(const PhEvent &) { return false; }

void PhSceneObject::onLoad() {}
void PhSceneObject::onUnload() {}
void PhSceneObject::onStart() {}
void PhSceneObject::onStop() {}
void PhSceneObject::onEnable() {}
void PhSceneObject::onDisable() {}
void PhSceneObject::onUpdate(double) {}
void PhSceneObject::onLateUpdate(double) {}

void PhSceneObject::setStarted(bool started) { _impl->started = started; }

PH_REGISTRATION {
  PhType<PhSceneObject>("PhSceneObject")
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
      .method("load", &PhSceneObject::load)
      .method("unload", &PhSceneObject::unload);
}

PH_REGISTRATION {
  PhEnum<PhComponentFlag>("PhComponentFlag")
      .module("Scene")
      .flags()
      .value("EditorOnly", PhComponentFlag::EditorOnly);
}
