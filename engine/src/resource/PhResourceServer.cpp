#include "resource/PhResourceServer.hpp"

#include "PhEngine.hpp"
#include "core/PhActivity.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhPictureColorSpace.hpp"
#include "resource/PhPictureCompressor.hpp"
#include "resource/PhResourceSettings.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <SDL3/SDL_cpuinfo.h>

struct PhResourceServer::Impl {
  bool initialized = false;
  mutable std::shared_mutex cacheMutex;
  std::unordered_map<std::string, std::shared_ptr<PhResource>> cache;
  // Ids being made, and by which thread: another thread asking for one waits
  // for it, and only for it -- a model parsed on a loading thread holds up
  // nothing else. The same thread asking again (a factory making itself) gets
  // nothing.
  std::mutex creationMutex;
  std::condition_variable creationDone;
  std::unordered_map<std::string, std::thread::id> creatingIds;

  // Thread pool for async loads
  std::queue<std::function<void()>> taskQueue;
  std::mutex taskMutex;
  std::condition_variable_any taskCv;

  // Loads asked for and not yet over (queued or running), and its signal.
  size_t loadsInFlight = 0;
  std::condition_variable_any loadsDone;

  // Resource ids whose definition changed and await reload at a runtime safe
  // point.
  std::mutex reloadMutex;
  // By id: true to re-read the source (queueReload), false for an edit.
  std::unordered_map<std::string, bool> pendingReloads;

  // When keepWithinBudget last looked; the engine's thread only.
  std::chrono::steady_clock::time_point lastBudgetCheck;
  // What followColorManagement last saw; the same.
  PhColorManagement colorManagement;

  PhPictureCompressor pictureCompressor;

  // Declared last so it is destroyed first: a worker blocks on taskCv/taskMutex
  // until its stop request lands, and ~jthread joins it. Everything a worker
  // touches therefore has to outlive the pool.
  std::vector<std::jthread> workers;
};

namespace {

PhTypeInfo *resourceTypeByName(const std::string &typeName) {
  PhTypeInfo *typeInfo = PhTypeRegistry::findType(typeName);
  PhTypeInfo *resourceType = PhTypeRegistry::getType<PhResource>();
  if (!typeInfo || !resourceType || typeInfo->isAbstract() ||
      !typeInfo->isDerivedFrom(resourceType) ||
      typeInfo->constructorCount() == 0) {
    return nullptr;
  }
  return typeInfo;
}

std::shared_ptr<PhResource> createResourceInstance(PhTypeInfo &typeInfo) {
  PhCreateResult result = typeInfo.tryCreate();
  if (!result.success)
    return nullptr;
  std::shared_ptr<void> object = result.value.objectRef();
  if (!object)
    return nullptr;
  return std::static_pointer_cast<PhResource>(object);
}

} // namespace

PhResourceServer::PhResourceServer() : _impl(std::make_unique<Impl>()) {}
// The workers stop first: they reach their queue through _impl, which libc++'s
// unique_ptr empties before it destroys what it held.
PhResourceServer::~PhResourceServer() { _impl->workers.clear(); }

bool PhResourceServer::initialize() {
  if (_impl->initialized)
    return false;

  const auto numWorkers = std::max(1u, std::thread::hardware_concurrency() / 2);
  _impl->workers.reserve(numWorkers);
  for (unsigned i = 0; i < numWorkers; ++i) {
    _impl->workers.emplace_back([this](std::stop_token st) {
      while (true) {
        std::function<void()> task;
        {
          std::unique_lock lock(_impl->taskMutex);
          if (!_impl->taskCv.wait(lock, st,
                                  [this] { return !_impl->taskQueue.empty(); }))
            return;
          task = std::move(_impl->taskQueue.front());
          _impl->taskQueue.pop();
        }
        task();
      }
    });
  }

  _impl->initialized = true;
  return true;
}

void PhResourceServer::finalize() {
  if (!_impl->initialized)
    return;

  // request_stop() + join() for each jthread
  _impl->workers.clear();
  _impl->pictureCompressor.stop();

  destroyAll();
  _impl->initialized = false;
}

std::shared_ptr<PhResource> PhResourceServer::createInternal(
    const std::string &id, std::function<std::shared_ptr<PhResource>()> factory,
    PhResourceLoad when) {
  {
    std::shared_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(id);
    if (it != _impl->cache.end())
      return it->second;
  }

  std::shared_ptr<PhResource> resource;
  {
    std::unique_lock creating(_impl->creationMutex);
    for (;;) {
      {
        std::shared_lock lock(_impl->cacheMutex);
        if (const auto it = _impl->cache.find(id); it != _impl->cache.end())
          return it->second;
      }
      const auto making = _impl->creatingIds.find(id);
      if (making == _impl->creatingIds.end())
        break;
      if (making->second == std::this_thread::get_id())
        return nullptr;
      _impl->creationDone.wait(creating);
    }
    _impl->creatingIds.emplace(id, std::this_thread::get_id());
  }
  const auto finished = [this, &id] {
    {
      const std::lock_guard creating(_impl->creationMutex);
      _impl->creatingIds.erase(id);
    }
    _impl->creationDone.notify_all();
  };
  try {
    resource = factory();
  } catch (...) {
    finished();
    throw;
  }
  if (resource) {
    resource->setId(id);
    std::unique_lock lock(_impl->cacheMutex);
    _impl->cache.emplace(id, resource);
  }
  finished();
  if (!resource)
    return nullptr;

  if (when == PhResourceLoad::IfRoom) {
    loadInBackground(id, true);
    return resource;
  }
  if (when == PhResourceLoad::InBackground || resource->loadsInBackground()) {
    loadInBackground(id);
    return resource;
  }
  // Only self-enabled resources are brought online (holder-driven ones come
  // online when something uses them).
  resource->load();
  if (resource->isSelfEnabled())
    resource->enable();
  return resource;
}

std::shared_ptr<PhResource>
PhResourceServer::create(const std::string &typeName, const std::string &id) {
  PhTypeInfo *typeInfo = resourceTypeByName(typeName);
  if (!typeInfo)
    return nullptr;
  return createInternal(
      id, [typeInfo]() { return createResourceInstance(*typeInfo); });
}

void PhResourceServer::loadInBackground(const std::string &id) {
  loadInBackground(id, false);
}

void PhResourceServer::loadInBackground(const std::string &id, bool ifRoom) {
  runInBackground([this, id, ifRoom] {
    if (auto resource = findById(id)) {
      if (ifRoom && !resource->isSelfEnabled() &&
          contentBytes() >= memoryBudget())
        return;
      const PhActivity activity(resource->name().empty()
                                    ? std::string("Loading an asset")
                                    : "Loading " + resource->name());
      try {
        resource->load();
        if (resource->isSelfEnabled() && !resource->isEnabled())
          resource->enable();
      } catch (...) {
        // Failed, and says why (PhResource::loadError).
      }
    }
  });
}

void PhResourceServer::runInBackground(std::function<void()> work) {
  if (!work)
    return;
  if (!_impl->initialized) {
    work();
    return;
  }
  {
    std::lock_guard lock(_impl->taskMutex);
    ++_impl->loadsInFlight;
    _impl->taskQueue.push([this, work = std::move(work)] {
      try {
        work();
      } catch (...) {
        // A loading thread outlives what threw.
      }
      {
        std::lock_guard done(_impl->taskMutex);
        --_impl->loadsInFlight;
      }
      _impl->loadsDone.notify_all();
    });
  }
  _impl->taskCv.notify_one();
}

bool PhResourceServer::waitForLoads(std::chrono::milliseconds timeout) {
  std::unique_lock lock(_impl->taskMutex);
  return _impl->loadsDone.wait_for(
      lock, timeout, [this] { return _impl->loadsInFlight == 0; });
}

PhPictureCompressor &PhResourceServer::pictureCompressor() {
  return _impl->pictureCompressor;
}

void PhResourceServer::queueReload(const std::string &id) {
  if (id.empty())
    return;
  if (auto resource = findById(id))
    resource->markDirty();
  {
    std::lock_guard lock(_impl->reloadMutex);
    _impl->pendingReloads[id] = true;
  }
  PhEngine::instance().wake();
}

void PhResourceServer::queueEdited(PhResource &resource) {
  if (resource.id().empty())
    return;
  resource.markDirty();
  {
    std::lock_guard lock(_impl->reloadMutex);
    _impl->pendingReloads.try_emplace(resource.id(), false);
  }
  PhEngine::instance().wake();
}

void PhResourceServer::queueReload(PhResource &resource) {
  resource.markDirty();
  queueReload(resource.id());
}

void PhResourceServer::followColorManagement() {
  PhColorManagement now = phColorManagement();
  if (now == _impl->colorManagement)
    return;
  _impl->colorManagement = std::move(now);
  std::vector<std::shared_ptr<PhResource>> dependent;
  {
    std::shared_lock lock(_impl->cacheMutex);
    for (const auto &[id, resource] : _impl->cache)
      if (resource->usesColorManagement())
        dependent.push_back(resource);
  }
  for (const auto &resource : dependent)
    queueEdited(*resource);
}

void PhResourceServer::processQueuedReloads() {
  followColorManagement();
  std::unordered_map<std::string, bool> queued;
  {
    std::lock_guard lock(_impl->reloadMutex);
    if (_impl->pendingReloads.empty())
      return;
    queued.swap(_impl->pendingReloads);
  }
  std::unordered_map<std::string, bool> deferred;
  for (const auto &[id, reread] : queued) {
    auto resource = findById(id);
    if (!resource)
      continue;
    if (resource->loadStatus() == PhResourceStatus::Loading) {
      deferred.emplace(id, reread);
      continue;
    }
    if (reread)
      resource->reload();
    else
      resource->edited();
  }
  if (!deferred.empty()) {
    std::lock_guard lock(_impl->reloadMutex);
    for (const auto &[id, reread] : deferred)
      _impl->pendingReloads[id] = _impl->pendingReloads[id] || reread;
  }
}

namespace {
// Unused for less than this, content stays whatever the budget says: a scene
// switched away from and straight back is not read twice.
constexpr std::chrono::seconds kReleaseAfterIdle{10};
} // namespace

size_t PhResourceServer::contentBytes() const {
  std::shared_lock lock(_impl->cacheMutex);
  size_t total = 0;
  for (const auto &[id, resource] : _impl->cache)
    total += resource->contentBytes();
  return total;
}

size_t PhResourceServer::memoryBudget() const {
  constexpr size_t kMb = 1024 * 1024;
  if (const auto *settings = PhSettingsServer::section<PhResourceSettings>())
    if (settings->memoryBudgetMb > 0)
      return static_cast<size_t>(settings->memoryBudgetMb) * kMb;
  const int systemMb = SDL_GetSystemRAM();
  return static_cast<size_t>(systemMb > 0 ? systemMb : 4096) * kMb / 4;
}

size_t PhResourceServer::releaseUnused(size_t budget,
                                       std::chrono::milliseconds idleFor) {
  struct Held {
    std::shared_ptr<PhResource> resource;
    size_t bytes = 0;
    std::chrono::steady_clock::time_point lastUsed;
  };
  std::vector<Held> held;
  size_t total = 0;
  {
    std::shared_lock lock(_impl->cacheMutex);
    held.reserve(_impl->cache.size());
    for (const auto &[id, resource] : _impl->cache) {
      const size_t bytes = resource->contentBytes();
      total += bytes;
      if (bytes > 0)
        held.push_back({resource, bytes, resource->lastUsed()});
    }
  }
  if (total <= budget)
    return 0;
  std::ranges::sort(held, {}, &Held::lastUsed);
  const auto before = std::chrono::steady_clock::now() - idleFor;
  size_t released = 0;
  for (const Held &each : held) {
    if (total - released <= budget || each.lastUsed > before)
      break;
    if (each.resource->releaseIfUnused())
      released += each.bytes;
  }
  if (released > 0)
    PH_LOG_DEBUG("Let go of {} MB of content nothing uses (budget {} MB)",
                 released / (1024 * 1024), budget / (1024 * 1024));
  return released;
}

void PhResourceServer::keepWithinBudget() {
  const auto now = std::chrono::steady_clock::now();
  if (now - _impl->lastBudgetCheck < std::chrono::seconds(1))
    return;
  _impl->lastBudgetCheck = now;
  releaseUnused(memoryBudget(), kReleaseAfterIdle);
}

void PhResourceServer::destroy(const std::string &id) {
  std::shared_ptr<PhResource> resource;
  {
    std::unique_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(id);
    if (it == _impl->cache.end())
      return;
    resource = std::move(it->second);
    _impl->cache.erase(it);
  }
  resource->unload();
}

void PhResourceServer::forget(const std::string &id) {
  std::shared_ptr<PhResource> resource; // let go of outside the lock
  std::unique_lock lock(_impl->cacheMutex);
  if (const auto it = _impl->cache.find(id); it != _impl->cache.end()) {
    resource = std::move(it->second);
    _impl->cache.erase(it);
  }
}

void PhResourceServer::destroyAll() {
  std::unordered_map<std::string, std::shared_ptr<PhResource>> snapshot;
  {
    std::unique_lock lock(_impl->cacheMutex);
    snapshot.swap(_impl->cache);
  }
  for (auto &[id, resource] : snapshot)
    resource->unload();
}

std::shared_ptr<PhResource>
PhResourceServer::findById(const std::string &id) const {
  std::shared_lock lock(_impl->cacheMutex);
  auto it = _impl->cache.find(id);
  return (it != _impl->cache.end()) ? it->second : nullptr;
}

bool PhResourceServer::isCreated(const std::string &id) const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.contains(id);
}

std::vector<std::string> PhResourceServer::createdIds() const {
  std::shared_lock lock(_impl->cacheMutex);
  std::vector<std::string> ids;
  ids.reserve(_impl->cache.size());
  for (const auto &[id, _] : _impl->cache)
    ids.push_back(id);
  return ids;
}

size_t PhResourceServer::cacheSize() const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.size();
}

PH_REGISTRATION {
  PhType<PhResourceServer>("ResourceServer")
      .module("Resource")
      .constructor<>()
      .base<PhSubsystem>()
      .method<std::shared_ptr<PhResource>(
          const std::string &, const std::string &)>("create",
                                                     &PhResourceServer::create)
      .params({"typeName", "id"})
      .method("initialize", &PhResourceServer::initialize)
      .method("finalize", &PhResourceServer::finalize)
      .method("isCreated", &PhResourceServer::isCreated)
      .method("destroy", &PhResourceServer::destroy)
      .meta(PhMeta::Internal)
      .method("destroyAll", &PhResourceServer::destroyAll)
      .meta(PhMeta::Internal)
      .method("findById", &PhResourceServer::findById)
      .params({"id"})
      .method("createdIds", &PhResourceServer::createdIds)
      .method("cacheSize", &PhResourceServer::cacheSize)
      .method<void(const std::string &)>("queueReload",
                                         &PhResourceServer::queueReload)
      .method("processQueuedReloads", &PhResourceServer::processQueuedReloads)
      .meta(PhMeta::Internal)
      .method("contentBytes", &PhResourceServer::contentBytes)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Bytes of decoded content (pictures, sounds, point clouds) all "
            "loaded resources hold in memory.")
      .method("memoryBudget", &PhResourceServer::memoryBudget)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Bytes of content kept while nothing uses it before the longest "
            "unused is let go (Settings > Rendering > Memory).")
      .method("keepWithinBudget", &PhResourceServer::keepWithinBudget)
      .meta(PhMeta::Internal);
}
