#include "resource/PhResourceServer.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"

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

  // Declared last so it is destroyed first: a worker blocks on taskCv/taskMutex
  // until its stop request lands, and ~jthread joins it. Everything a worker
  // touches therefore has to outlive the pool.
  std::vector<std::jthread> workers;
};

namespace {

PhTypeInfo *resourceTypeByName(const std::string &typeName) {
  PhTypeInfo *typeInfo = PhTypeRegistry::getTypeByName(typeName);
  PhTypeInfo *resourceType = PhTypeRegistry::getType<PhResource>();
  if (!typeInfo || !resourceType || typeInfo->isAbstract() ||
      !typeInfo->isDerivedFrom(resourceType) ||
      typeInfo->getConstructorCount() == 0) {
    return nullptr;
  }
  return typeInfo;
}

std::shared_ptr<PhResource> createResourceInstance(PhTypeInfo &typeInfo) {
  PhCreateResult result = typeInfo.tryCreate();
  if (!result.success)
    return nullptr;
  std::shared_ptr<void> object = result.value.getObjectRef();
  if (!object)
    return nullptr;
  return std::static_pointer_cast<PhResource>(object);
}

} // namespace

PhResourceServer::PhResourceServer() : _impl(std::make_unique<Impl>()) {}
PhResourceServer::~PhResourceServer() = default;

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

  if (when == PhResourceLoad::InBackground || resource->loadsInBackground()) {
    loadInBackground(id);
    return resource;
  }
  // Only self-enabled resources are brought online (holder-driven ones come
  // online when an active holder claims them).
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
  runInBackground([this, id] {
    if (auto resource = getById(id)) {
      try {
        resource->load();
        if (resource->isSelfEnabled() && !resource->isEnabled())
          resource->enable();
      } catch (...) {
        // Failed, and says why (PhResource::getLoadError).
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

void PhResourceServer::queueReload(const std::string &id) {
  if (id.empty())
    return;
  if (auto resource = getById(id))
    resource->markDirty();
  {
    std::lock_guard lock(_impl->reloadMutex);
    _impl->pendingReloads[id] = true;
  }
  PhEngine::getInstance().wake();
}

void PhResourceServer::queueEdited(PhResource &resource) {
  if (resource.getId().empty())
    return;
  resource.markDirty();
  {
    std::lock_guard lock(_impl->reloadMutex);
    _impl->pendingReloads.try_emplace(resource.getId(), false);
  }
  PhEngine::getInstance().wake();
}

void PhResourceServer::queueReload(PhResource &resource) {
  resource.markDirty();
  queueReload(resource.getId());
}

void PhResourceServer::processQueuedReloads() {
  std::unordered_map<std::string, bool> queued;
  {
    std::lock_guard lock(_impl->reloadMutex);
    if (_impl->pendingReloads.empty())
      return;
    queued.swap(_impl->pendingReloads);
  }
  std::unordered_map<std::string, bool> deferred;
  for (const auto &[id, reread] : queued) {
    auto resource = getById(id);
    if (!resource)
      continue;
    if (resource->getStatus() == PhResourceStatus::Loading) {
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
PhResourceServer::getById(const std::string &id) const {
  std::shared_lock lock(_impl->cacheMutex);
  auto it = _impl->cache.find(id);
  return (it != _impl->cache.end()) ? it->second : nullptr;
}

bool PhResourceServer::isCreated(const std::string &id) const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.contains(id);
}

std::vector<std::string> PhResourceServer::getCreatedIds() const {
  std::shared_lock lock(_impl->cacheMutex);
  std::vector<std::string> ids;
  ids.reserve(_impl->cache.size());
  for (const auto &[id, _] : _impl->cache)
    ids.push_back(id);
  return ids;
}

size_t PhResourceServer::getCacheSize() const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.size();
}

PH_REGISTRATION {
  PhType<PhResourceServer>("ResourceServer")
      .module("Resource")
      .constructor<>()
      .base_class<PhSubsystem>()
      .method("create",
              static_cast<std::shared_ptr<PhResource> (PhResourceServer::*)(
                  const std::string &, const std::string &)>(
                  &PhResourceServer::create))
      .params({"typeName", "id"})
      .method("initialize", &PhResourceServer::initialize)
      .method("finalize", &PhResourceServer::finalize)
      .method("isCreated", &PhResourceServer::isCreated)
      .method("destroy", &PhResourceServer::destroy)
      .meta(PhMeta::Internal, true)
      .method("destroyAll", &PhResourceServer::destroyAll)
      .meta(PhMeta::Internal, true)
      .method("getById", &PhResourceServer::getById)
      .params({"id"})
      .method("getCreatedIds", &PhResourceServer::getCreatedIds)
      .method("getCacheSize", &PhResourceServer::getCacheSize)
      .method("queueReload",
              static_cast<void (PhResourceServer::*)(const std::string &)>(
                  &PhResourceServer::queueReload))
      .method("processQueuedReloads", &PhResourceServer::processQueuedReloads)
      .meta(PhMeta::Internal, true);
}
