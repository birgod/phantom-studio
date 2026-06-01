#include "PhResourceServer.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

struct PhResourceServer::Impl {
  bool initialized = false;
  std::string projectRoot;
  mutable std::mutex projectRootMutex;
  mutable std::shared_mutex cacheMutex;
  std::unordered_map<std::string, std::shared_ptr<PhResource>> cache;
  mutable std::shared_mutex namedMutex;
  std::unordered_map<std::string, std::shared_ptr<PhResource>> named;

  // Thread pool for async loads
  std::vector<std::jthread> workers;
  std::queue<std::function<void()>> taskQueue;
  std::mutex taskMutex;
  std::condition_variable_any taskCv;

  // Resources that finished background load but need main-thread finalization
  std::mutex pendingMutex;
  std::vector<std::shared_ptr<PhResource>> pendingMainThread;
};

PhResourceServer::PhResourceServer() : _impl(std::make_unique<Impl>()) {}
PhResourceServer::~PhResourceServer() = default;

bool PhResourceServer::initialize() {
  if (_impl->initialized)
    return false;

  const auto numWorkers =
      std::max(1u, std::thread::hardware_concurrency() / 2);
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
  {
    std::unique_lock lock(_impl->namedMutex);
    _impl->named.clear();
  }
  _impl->initialized = false;
}

void PhResourceServer::setProjectRoot(std::string rootPath) {
  std::lock_guard lock(_impl->projectRootMutex);
  _impl->projectRoot = std::move(rootPath);
  PhFilePath::setAssetsRoot(_impl->projectRoot);
}

std::string PhResourceServer::getProjectRoot() const {
  std::lock_guard lock(_impl->projectRootMutex);
  return _impl->projectRoot;
}

std::string PhResourceServer::resolvePath(const std::string &path) const {
  constexpr std::string_view prefix = PhFilePath::AssetsPrefix;
  if (path.starts_with(prefix)) {
    std::lock_guard lock(_impl->projectRootMutex);
    const std::string rel(path.substr(prefix.size()));
    return _impl->projectRoot.empty() ? rel : (_impl->projectRoot + "/" + rel);
  }
  return PhFilePath::resolveString(path);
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
    std::unique_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(id);
    if (it != _impl->cache.end())
      return it->second;
    resource = factory();
    resource->setId(id);
    _impl->cache.emplace(id, resource);
  }

  if (resource->shouldAutoEnable()) {
    resource->enabled();
    resource->setState(ResourceState::Ready);
  }

  return resource;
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
    std::unique_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(id);
    if (it != _impl->cache.end())
      return it->second;
    resource = factory();
    resource->setId(id);
    _impl->cache.emplace(id, resource);
  }

  if (!resource->shouldAutoEnable())
    return resource;

  {
    std::lock_guard lock(_impl->taskMutex);
    _impl->taskQueue.push([this, resource]() {
      resource->setState(ResourceState::Loading);
      try {
        resource->enabled();
        if (resource->needsMainThreadFinalize()) {
          std::lock_guard plock(_impl->pendingMutex);
          _impl->pendingMainThread.push_back(resource);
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

void PhResourceServer::waitAll() {
  while (true) {
    processPendingLoads();
    {
      std::shared_lock lock(_impl->cacheMutex);
      bool anyLoading = false;
      for (const auto &[id, resource] : _impl->cache) {
        const auto state = resource->getState();
        if (state == ResourceState::Pending || state == ResourceState::Loading) {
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
  resource->disabled();
}

void PhResourceServer::destroyAll() {
  std::unordered_map<std::string, std::shared_ptr<PhResource>> snapshot;
  {
    std::unique_lock lock(_impl->cacheMutex);
    snapshot.swap(_impl->cache);
  }
  for (auto &[id, resource] : snapshot)
    resource->disabled();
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

bool PhResourceServer::registerResource(const std::string &name,
                                        std::shared_ptr<PhResource> resource) {
  if (!resource)
    return false;
  std::unique_lock lock(_impl->namedMutex);
  return _impl->named.emplace(name, std::move(resource)).second;
}

bool PhResourceServer::unregisterResource(const std::string &name) {
  std::unique_lock lock(_impl->namedMutex);
  return _impl->named.erase(name) > 0;
}

std::shared_ptr<PhResource>
PhResourceServer::getResource(const std::string &name) const {
  std::shared_lock lock(_impl->namedMutex);
  auto it = _impl->named.find(name);
  return (it != _impl->named.end()) ? it->second : nullptr;
}

bool PhResourceServer::hasResource(const std::string &name) const {
  std::shared_lock lock(_impl->namedMutex);
  return _impl->named.contains(name);
}

std::vector<std::string> PhResourceServer::getResourceNames() const {
  std::shared_lock lock(_impl->namedMutex);
  std::vector<std::string> names;
  names.reserve(_impl->named.size());
  for (const auto &[name, _] : _impl->named)
    names.push_back(name);
  return names;
}

PH_REGISTRATION {
  PhType<PhResourceServer>("PhResourceServer")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhResourceServer::initialize)
      .method("finalize", &PhResourceServer::finalize)
      .property("projectRoot", &PhResourceServer::getProjectRoot,
                &PhResourceServer::setProjectRoot)
      .method("resolvePath", &PhResourceServer::resolvePath)
      .method("isCreated", &PhResourceServer::isCreated)
      .method("destroy", &PhResourceServer::destroy)
      .method("destroyAll", &PhResourceServer::destroyAll)
      .method("getCreatedIds", &PhResourceServer::getCreatedIds)
      .method("getCacheSize", &PhResourceServer::getCacheSize)
      .method("processPendingLoads", &PhResourceServer::processPendingLoads)
      .method("waitAll", &PhResourceServer::waitAll)
      .method("registerResource", &PhResourceServer::registerResource)
      .method("unregisterResource", &PhResourceServer::unregisterResource)
      .method("getResource", &PhResourceServer::getResource)
      .method("hasResource", &PhResourceServer::hasResource)
      .method("getResourceNames", &PhResourceServer::getResourceNames);
}
