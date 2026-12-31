#include "resource/PhResource.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhObjectLeases.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace {

// PhResource::rebuildCount.
std::atomic<uint64_t> rebuilds{0};
// However long whoever paused the loads takes (pauseLoads).
constexpr std::chrono::seconds kLongestPause{30};
} // namespace

struct PhResource::Impl {
  std::atomic<uint64_t> version{0};
  std::atomic<bool> dirty{false};
  mutable std::mutex lifecycleMutex;
  // Told whenever the status settles (Ready, Failed, Unloaded).
  mutable std::condition_variable settled;
  PhResourceStatus status = PhResourceStatus::Unloaded;
  std::string loadError;
  // The thread running onLoad: a load() from inside it returns, as the
  // resource is as loaded as it is going to be there.
  std::thread::id loadingThread;
  // releaseIfUnused is in onUnload: a load waits for it to finish.
  bool releasing = false;
  // pauseLoads: until when, and by whom.
  std::chrono::steady_clock::time_point pausedUntil{};
  std::thread::id pausedBy;
  int enableCount = 0;
  std::atomic<std::chrono::steady_clock::rep> lastUsed{0};

  void touch() {
    lastUsed = std::chrono::steady_clock::now().time_since_epoch().count();
  }
  // A rebuild on a loading thread is one at a time: one asked for while one
  // waits is the same one (re-reading if either asked to).
  std::atomic<bool> rebuildQueued{false};
  std::atomic<bool> rebuildRereads{false};
  // What this resource uses (a material's textures), online while it is.
  std::unique_ptr<PhObjectLeases> leases;
  PhSignal<PhResourceChangedEvent> changed;
};

PhResource::PhResource() : PhSharedObject(), _impl(std::make_unique<Impl>()) {}
PhResource::~PhResource() = default;

bool PhResource::isSelfEnabled() const { return false; }
bool PhResource::loadSource(const std::string &) { return false; }

void PhResource::load() {
  {
    std::unique_lock lock(_impl->lifecycleMutex);
    for (;;) {
      if (_impl->releasing) {
        _impl->settled.wait(lock);
        continue;
      }
      if (_impl->status == PhResourceStatus::Ready)
        return;
      if (_impl->status != PhResourceStatus::Loading) {
        if (_impl->pausedBy == std::this_thread::get_id() ||
            std::chrono::steady_clock::now() >= _impl->pausedUntil)
          break;
        _impl->settled.wait_until(lock, _impl->pausedUntil);
        continue;
      }
      if (_impl->loadingThread == std::this_thread::get_id())
        return;
      _impl->settled.wait(lock);
    }
    _impl->status = PhResourceStatus::Loading;
    _impl->loadError.clear();
    _impl->loadingThread = std::this_thread::get_id();
  }
  _impl->changed.notify({PhResourceStatus::Loading, version()});

  const auto settle = [this](PhResourceStatus status, std::string error) {
    _impl->touch();
    {
      const std::lock_guard lock(_impl->lifecycleMutex);
      _impl->status = status;
      _impl->loadError = std::move(error);
      _impl->loadingThread = {};
    }
    _impl->settled.notify_all();
    _impl->changed.notify({status, version()});
  };
  try {
    onLoad();
  } catch (const std::exception &e) {
    settle(PhResourceStatus::Failed, e.what());
    throw;
  } catch (...) {
    settle(PhResourceStatus::Failed, "the load failed");
    throw;
  }
  settle(PhResourceStatus::Ready, {});
}

void PhResource::requestLoad() {
  if (isLoaded())
    return;
  auto *server = PhEngine::instance().findSubsystem<PhResourceServer>();
  if (server && !id().empty() && server->findById(id()).get() == this) {
    server->loadInBackground(id());
    return;
  }
  try {
    load();
  } catch (...) {
    // Failed, and says why: a request has no caller to throw to.
  }
}

bool PhResource::waitLoaded(std::chrono::milliseconds timeout) const {
  std::unique_lock lock(_impl->lifecycleMutex);
  _impl->settled.wait_for(lock, timeout, [this] {
    return _impl->status == PhResourceStatus::Ready ||
           _impl->status == PhResourceStatus::Failed;
  });
  return _impl->status == PhResourceStatus::Ready;
}

bool PhResource::pauseLoads(std::chrono::milliseconds timeout) {
  std::unique_lock lock(_impl->lifecycleMutex);
  const bool isIdle = _impl->settled.wait_for(lock, timeout, [this] {
    return _impl->status != PhResourceStatus::Loading;
  });
  _impl->pausedUntil = std::chrono::steady_clock::now() + kLongestPause;
  _impl->pausedBy = std::this_thread::get_id();
  return isIdle;
}

void PhResource::resumeLoads() {
  {
    const std::lock_guard lock(_impl->lifecycleMutex);
    _impl->pausedUntil = {};
    _impl->pausedBy = {};
  }
  _impl->settled.notify_all();
}

void PhResource::unload() {
  while (isEnabled())
    disable();

  {
    std::unique_lock lock(_impl->lifecycleMutex);
    // Not from under a loading thread: what it builds would outlive this.
    _impl->settled.wait(lock, [this] {
      return !_impl->releasing &&
             (_impl->status != PhResourceStatus::Loading ||
              _impl->loadingThread == std::this_thread::get_id());
    });
    if (_impl->status != PhResourceStatus::Ready)
      return;
    _impl->status = PhResourceStatus::Unloaded;
  }
  onUnload();
  _impl->settled.notify_all();
  _impl->changed.notify({PhResourceStatus::Unloaded, version()});
}

bool PhResource::releaseIfUnused() {
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    if (_impl->enableCount > 0 || _impl->releasing ||
        _impl->status != PhResourceStatus::Ready || !canReleaseContent())
      return false;
    _impl->status = PhResourceStatus::Unloaded;
    _impl->releasing = true;
  }
  onUnload();
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    _impl->releasing = false;
  }
  _impl->settled.notify_all();
  _impl->changed.notify({PhResourceStatus::Unloaded, version()});
  return true;
}

std::chrono::steady_clock::time_point PhResource::lastUsed() const {
  return std::chrono::steady_clock::time_point(
      std::chrono::steady_clock::duration(_impl->lastUsed.load()));
}

PhResourceStatus PhResource::loadStatus() const {
  const std::lock_guard lock(_impl->lifecycleMutex);
  return _impl->status;
}

bool PhResource::isLoaded() const {
  return loadStatus() == PhResourceStatus::Ready;
}

std::string PhResource::loadError() const {
  const std::lock_guard lock(_impl->lifecycleMutex);
  return _impl->loadError;
}

PhSignal<PhResourceChangedEvent> &PhResource::changed() {
  return _impl->changed;
}

void PhResource::reload() { rebuild(true); }

void PhResource::edited() { rebuild(false); }

uint64_t PhResource::rebuildCount() { return rebuilds.load(); }

void PhResource::countRebuild() { rebuilds.fetch_add(1); }

void PhResource::rebuild(bool reread) {
  if (!isLoaded())
    return;
  if (loadsInBackground())
    if (auto *server = PhEngine::instance().findSubsystem<PhResourceServer>())
      if (auto self = server->findById(id()); self.get() == this) {
        if (reread)
          _impl->rebuildRereads = true;
        if (_impl->rebuildQueued.exchange(true))
          return;
        server->runInBackground([self] {
          self->_impl->rebuildQueued = false;
          self->rebuildHere(self->_impl->rebuildRereads.exchange(false));
        });
        return;
      }
  rebuildHere(reread);
}

void PhResource::rebuildHere(bool reread) {
  if (!isLoaded())
    return;
  if (reread)
    onReload();
  else
    onEdited();
  incrementVersion();
  markDirty();
  countRebuild();
  _impl->changed.notify({PhResourceStatus::Ready, version()});
}

void PhResource::enable() {
  // Counted before it loads: releaseIfUnused, seeing a holder, keeps it.
  bool callOnEnable = false;
  {
    std::lock_guard lock(_impl->lifecycleMutex);
    ++_impl->enableCount;
    callOnEnable = _impl->enableCount == 1;
  }
  // What loads off the thread that asks is not waited for: the holder sees it
  // when it is there (onEnable still runs now).
  try {
    if (loadsInBackground())
      requestLoad();
    else
      load();
  } catch (...) {
    std::lock_guard lock(_impl->lifecycleMutex);
    --_impl->enableCount;
    throw;
  }

  if (!callOnEnable)
    return;

  if (!_impl->leases)
    _impl->leases = std::make_unique<PhObjectLeases>(*this);
  _impl->leases->setActive(true);
  try {
    onEnable();
  } catch (...) {
    _impl->leases->setActive(false);
    std::lock_guard lock(_impl->lifecycleMutex);
    if (_impl->enableCount > 0)
      --_impl->enableCount;
    throw;
  }
}

void PhResource::onScriptGiven() {
  if (_impl->leases)
    _impl->leases->onScriptGiven();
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
    _impl->touch();
    onDisable();
    if (_impl->leases)
      _impl->leases->setActive(false);
  }
}

bool PhResource::isEnabled() const { return enableCount() > 0; }

int PhResource::enableCount() const {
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

uint64_t PhResource::version() const {
  return _impl->version.load(std::memory_order_acquire);
}

void PhResource::incrementVersion() {
  _impl->version.fetch_add(1, std::memory_order_release);
  noteChange();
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
  PhEnum<PhResourceStatus>("ResourceStatus")
      .module("Resource")
      .value("Unloaded", PhResourceStatus::Unloaded)
      .value("Loading", PhResourceStatus::Loading)
      .value("Ready", PhResourceStatus::Ready)
      .value("Failed", PhResourceStatus::Failed);

  PhType<PhResourceChangedEvent>("ResourceChangedEvent")
      .module("Resource")
      .constructor<>()
      .property("status", &PhResourceChangedEvent::status)
      .property("version", &PhResourceChangedEvent::version);

  PhType<PhResource>("Resource")
      .module("Resource")
      .constructor<>()
      .base<PhObject>()
      .readOnlyProperty("contentBytes", &PhResource::contentBytes)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("version", &PhResource::version)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("dirty", &PhResource::isDirty)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("loadStatus", &PhResource::loadStatus)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("loadError", &PhResource::loadError)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("loaded", &PhResource::isLoaded)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("enabled", &PhResource::isEnabled)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("enableCount", &PhResource::enableCount)
      .meta(PhMeta::EditorVisible, false)
      .signal("changed", &PhResource::changed)
      .method("load", &PhResource::load)
      .method("requestLoad", &PhResource::requestLoad)
      .meta(PhMeta::Description,
            "Load on a loading thread and return at once; 'changed' tells "
            "when it is Ready or Failed.")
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
      .method("markDirty", &PhResource::markDirty)
      .method("clearDirty", &PhResource::clearDirty);
}
