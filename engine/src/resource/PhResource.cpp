#include "resource/PhResource.hpp"

#include "reflection/PhReflection.hpp"
#include "resource/PhResourceUses.hpp"

#include <atomic>
#include <mutex>

struct PhResource::Impl {
  std::atomic<size_t> size{0};
  std::atomic<uint64_t> version{0};
  std::atomic<bool> dirty{false};
  std::atomic<ResourceState> state{ResourceState::Pending};
  mutable std::mutex lifecycleMutex;
  bool loaded = false;
  int enableCount = 0;
  // What this resource uses (a material's textures), online while it is.
  std::unique_ptr<PhResourceUses> uses;
};

PhResource::PhResource() : PhObject(), _impl(std::make_unique<Impl>()) {}
PhResource::~PhResource() = default;
PhResource::PhResource(PhResource &&) noexcept = default;
PhResource &PhResource::operator=(PhResource &&) noexcept = default;

bool PhResource::isSelfEnabled() const { return false; }
bool PhResource::needsMainThreadFinalize() const { return false; }
void PhResource::finalizeOnMainThread() {}
bool PhResource::loadSource(const std::string &) { return false; }

void PhResource::load() {
  bool callOnLoad = false;
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    if (_impl->loaded)
      return;
    _impl->loaded = true;
    callOnLoad = true;
  }

  if (!callOnLoad)
    return;

  try {
    onLoad();
  } catch (...) {
    std::lock_guard lock(_impl->lifecycleMutex);
    _impl->loaded = false;
    throw;
  }
}

void PhResource::unload() {
  while (isEnabled())
    disable();

  bool callOnUnload = false;
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    if (!_impl->loaded)
      return;
    _impl->loaded = false;
    callOnUnload = true;
  }

  if (callOnUnload)
    onUnload();
}

bool PhResource::isLoaded() const {
  std::lock_guard lock(_impl->lifecycleMutex);
  return _impl->loaded;
}

void PhResource::reload() {
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    if (!_impl->loaded)
      return;
  }
  onReload();
  incrementVersion();
  markDirty();
}

void PhResource::edited() {
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    if (!_impl->loaded)
      return;
  }
  onEdited();
  incrementVersion();
  markDirty();
}

void PhResource::enable() {
  load();

  bool callOnEnable = false;
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    ++_impl->enableCount;
    callOnEnable = _impl->enableCount == 1;
  }

  if (!callOnEnable)
    return;

  if (!_impl->uses)
    _impl->uses = std::make_unique<PhResourceUses>(*this);
  _impl->uses->setActive(true);
  try {
    onEnable();
  } catch (...) {
    _impl->uses->setActive(false);
    std::lock_guard lock(_impl->lifecycleMutex);
    if (_impl->enableCount > 0)
      --_impl->enableCount;
    throw;
  }
}

void PhResource::disable() {
  bool callOnDisable = false;
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    if (_impl->enableCount <= 0)
      return;
    --_impl->enableCount;
    callOnDisable = _impl->enableCount == 0;
  }

  if (callOnDisable) {
    onDisable();
    if (_impl->uses)
      _impl->uses->setActive(false);
  }
}

bool PhResource::isEnabled() const { return getEnableCount() > 0; }

int PhResource::getEnableCount() const {
  std::lock_guard lock(_impl->lifecycleMutex);
  return _impl->enableCount;
}

void PhResource::onLoad() {}

void PhResource::onUnload() {}

void PhResource::onReload() {
  onUnload();
  onLoad();
}

void PhResource::onEnable() {}

void PhResource::onDisable() {}

ResourceState PhResource::getState() const {
  return _impl->state.load(std::memory_order_acquire);
}

void PhResource::setState(ResourceState state) {
  _impl->state.store(state, std::memory_order_release);
}

bool PhResource::isReady() const { return getState() == ResourceState::Ready; }

bool PhResource::hasFailed() const {
  return getState() == ResourceState::Failed;
}

size_t PhResource::getSize() const {
  return _impl->size.load(std::memory_order_acquire);
}

void PhResource::setSize(size_t size) {
  _impl->size.store(size, std::memory_order_release);
}

uint64_t PhResource::getVersion() const {
  return _impl->version.load(std::memory_order_acquire);
}

void PhResource::incrementVersion() {
  _impl->version.fetch_add(1, std::memory_order_release);
}

void PhResource::markDirty() {
  _impl->dirty.store(true, std::memory_order_release);
}

bool PhResource::isDirty() const {
  return _impl->dirty.load(std::memory_order_acquire);
}

void PhResource::clearDirty() {
  _impl->dirty.store(false, std::memory_order_release);
}

PH_REGISTRATION {
  PhType<PhResource>("Resource")
      .module("Resource")
      .constructor<>()
      .base_class<PhObject>()
      .property("size", &PhResource::getSize, &PhResource::setSize)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .readonly_property("version", &PhResource::getVersion)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("dirty", &PhResource::isDirty)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("ready", &PhResource::isReady)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("failed", &PhResource::hasFailed)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("loaded", &PhResource::isLoaded)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("enabled", &PhResource::isEnabled)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("enableCount", &PhResource::getEnableCount)
      .meta(PhMeta::EditorVisible, false)
      .method("load", &PhResource::load)
      .method("loadSource", &PhResource::loadSource)
      .params({"path"})
      .method("unload", &PhResource::unload)
      // Declared once here, so every resource type offers it: the asset context
      // menu and PhToolCatalog both read the same reflected verb.
      .method("reload", &PhResource::reload)
      .meta(PhMeta::AssetAction, "Reload")
      .meta(PhMeta::AssetActionWhen, "sourceBacked")
      .method("enable", &PhResource::enable)
      .method("disable", &PhResource::disable)
      .method("finalizeOnMainThread", &PhResource::finalizeOnMainThread)
      .method("markDirty", &PhResource::markDirty)
      .method("clearDirty", &PhResource::clearDirty);
}
