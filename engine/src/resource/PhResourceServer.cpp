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
  std::recursive_mutex creationMutex;
  std::unordered_set<std::string> creatingIds;

  // Thread pool for async loads
  std::queue<std::function<void()>> taskQueue;
  std::mutex taskMutex;
  std::condition_variable_any taskCv;

  // Resources that finished background load but need main-thread finalization
  std::mutex pendingMutex;
  std::vector<std::shared_ptr<PhResource>> pendingMainThread;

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
    const std::string &id,
    std::function<std::shared_ptr<PhResource>()> factory) {
  {
    std::shared_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(id);
    if (it != _impl->cache.end())
      return it->second;
  }

  std::shared_ptr<PhResource> resource;
  {
    std::lock_guard creationLock(_impl->creationMutex);
    {
      std::shared_lock lock(_impl->cacheMutex);
      auto it = _impl->cache.find(id);
      if (it != _impl->cache.end())
        return it->second;
    }

    if (_impl->creatingIds.contains(id))
      return nullptr;
    _impl->creatingIds.insert(id);

    try {
      resource = factory();
    } catch (...) {
      _impl->creatingIds.erase(id);
      throw;
    }
    _impl->creatingIds.erase(id);
    if (!resource)
      return nullptr;

    resource->setId(id);
    {
      std::unique_lock lock(_impl->cacheMutex);
      _impl->cache.emplace(id, resource);
    }
  }

  // Load CPU data now; only self-enabled resources are brought online (holder-
  // driven ones come online when an active holder claims them).
  resource->load();
  if (resource->isSelfEnabled())
    resource->enable();
  resource->setState(ResourceState::Ready);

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

std::shared_ptr<PhResource> PhResourceServer::createAsyncInternal(
    const std::string &id,
    std::function<std::shared_ptr<PhResource>()> factory) {
  {
    std::shared_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(id);
    if (it != _impl->cache.end())
      return it->second;
  }

  std::shared_ptr<PhResource> resource;
  {
    std::lock_guard creationLock(_impl->creationMutex);
    {
      std::shared_lock lock(_impl->cacheMutex);
      auto it = _impl->cache.find(id);
      if (it != _impl->cache.end())
        return it->second;
    }

    if (_impl->creatingIds.contains(id))
      return nullptr;
    _impl->creatingIds.insert(id);

    try {
      resource = factory();
    } catch (...) {
      _impl->creatingIds.erase(id);
      throw;
    }
    _impl->creatingIds.erase(id);
    if (!resource)
      return nullptr;

    resource->setId(id);
    {
      std::unique_lock lock(_impl->cacheMutex);
      _impl->cache.emplace(id, resource);
    }
  }

  // Decode CPU data on a worker thread. Self-enabled resources are also brought
  // online here; holder-driven ones stay offline until an active holder claims
  // them. GPU/main-thread finalize is deferred to processPendingLoads.
  {
    std::lock_guard lock(_impl->taskMutex);
    _impl->taskQueue.push([this, resource]() {
      resource->setState(ResourceState::Loading);
      try {
        resource->load();
        if (resource->isSelfEnabled())
          resource->enable();
        if (resource->needsMainThreadFinalize()) {
          {
            std::lock_guard plock(_impl->pendingMutex);
            _impl->pendingMainThread.push_back(resource);
          }
          PhEngine::getInstance().wake();
        } else {
          resource->setState(ResourceState::Ready);
        }
      } catch (...) {
        resource->setState(ResourceState::Failed);
      }
    });
  }
  _impl->taskCv.notify_one();

  return resource;
}

std::shared_ptr<PhResource>
PhResourceServer::createAsync(const std::string &typeName,
                              const std::string &id) {
  PhTypeInfo *typeInfo = resourceTypeByName(typeName);
  if (!typeInfo)
    return nullptr;
  return createAsyncInternal(
      id, [typeInfo]() { return createResourceInstance(*typeInfo); });
}

void PhResourceServer::waitAll() {
  while (true) {
    processPendingLoads();
    {
      std::shared_lock lock(_impl->cacheMutex);
      bool anyLoading = false;
      for (const auto &[id, resource] : _impl->cache) {
        const auto state = resource->getState();
        if (state == ResourceState::Pending ||
            state == ResourceState::Loading) {
          anyLoading = true;
          break;
        }
      }
      if (!anyLoading)
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void PhResourceServer::processPendingLoads() {
  std::vector<std::shared_ptr<PhResource>> pending;
  {
    std::lock_guard lock(_impl->pendingMutex);
    pending.swap(_impl->pendingMainThread);
  }
  for (auto &resource : pending) {
    try {
      resource->finalizeOnMainThread();
      resource->setState(ResourceState::Ready);
    } catch (...) {
      resource->setState(ResourceState::Failed);
    }
  }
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
    const auto state = resource->getState();
    if (state == ResourceState::Pending || state == ResourceState::Loading) {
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

void PhResourceServer::processRuntimeSafePoint() {
  processPendingLoads();
  processQueuedReloads();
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
      .method("createAsync",
              static_cast<std::shared_ptr<PhResource> (PhResourceServer::*)(
                  const std::string &, const std::string &)>(
                  &PhResourceServer::createAsync))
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
      .method("processPendingLoads", &PhResourceServer::processPendingLoads)
      .meta(PhMeta::Internal, true)
      .method("queueReload",
              static_cast<void (PhResourceServer::*)(const std::string &)>(
                  &PhResourceServer::queueReload))
      .method("processQueuedReloads", &PhResourceServer::processQueuedReloads)
      .meta(PhMeta::Internal, true)
      .method("processRuntimeSafePoint",
              &PhResourceServer::processRuntimeSafePoint)
      .meta(PhMeta::Internal, true)
      .method("waitAll", &PhResourceServer::waitAll)
      .meta(PhMeta::Internal, true);
}
