#include "PhResourceServer.hpp"
#include "PhFilePath.hpp"
#include "PhReflection.hpp"
#include <functional>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>

struct PhResourceServer::Impl {
  bool initialized = false;

  // Asset root for "assets://" path resolution (file I/O only)
  std::string projectRoot;
  mutable std::mutex projectRootMutex;

  // UUID-based cache: asset UUID → resource
  mutable std::shared_mutex cacheMutex;
  std::unordered_map<std::string, std::shared_ptr<PhResource>> cache;

  // Named resources for procedural/runtime resources
  mutable std::shared_mutex namedMutex;
  std::unordered_map<std::string, std::shared_ptr<PhResource>> named;
};

PhResourceServer::PhResourceServer() : _impl(std::make_unique<Impl>()) {}
PhResourceServer::~PhResourceServer() = default;

bool PhResourceServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "PhResourceServer already initialized." << std::endl;
    return false;
  }
  std::cout << "PhResourceServer initialized." << std::endl;
  _impl->initialized = true;
  return true;
}

void PhResourceServer::finalize() {
  if (!_impl->initialized) return;
  destroyAll();
  {
    std::unique_lock lock(_impl->namedMutex);
    _impl->named.clear();
  }
  std::cout << "PhResourceServer finalized." << std::endl;
  _impl->initialized = false;
}

// --- Project root (for file I/O path resolution only) ---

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

// --- Resource lifecycle (UUID-keyed) ---

std::shared_ptr<PhResource>
PhResourceServer::createInternal(const std::string &uuid,
                                 std::function<std::shared_ptr<PhResource>()> factory) {
  // Return cached instance if already created
  {
    std::shared_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(uuid);
    if (it != _impl->cache.end()) return it->second;
  }

  auto resource = factory();
  resource->setUuid(uuid);
  resource->enabled();

  {
    std::unique_lock lock(_impl->cacheMutex);
    _impl->cache.emplace(uuid, resource);
  }

  return resource;
}

void PhResourceServer::destroy(const std::string &uuid) {
  std::shared_ptr<PhResource> resource;
  {
    std::unique_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(uuid);
    if (it == _impl->cache.end()) return;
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
  for (auto &[uuid, resource] : snapshot)
    resource->disabled();
}

// --- Cache query ---

std::shared_ptr<PhResource> PhResourceServer::getByUuid(const std::string &uuid) const {
  std::shared_lock lock(_impl->cacheMutex);
  auto it = _impl->cache.find(uuid);
  return (it != _impl->cache.end()) ? it->second : nullptr;
}

bool PhResourceServer::isCreated(const std::string &uuid) const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.find(uuid) != _impl->cache.end();
}

// --- Query ---

std::vector<std::string> PhResourceServer::getCreatedUuids() const {
  std::shared_lock lock(_impl->cacheMutex);
  std::vector<std::string> uuids;
  uuids.reserve(_impl->cache.size());
  for (const auto &[uuid, _] : _impl->cache)
    uuids.push_back(uuid);
  return uuids;
}

size_t PhResourceServer::getCacheSize() const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.size();
}

// --- Named resource management ---

bool PhResourceServer::registerResource(const std::string &name,
                                        std::shared_ptr<PhResource> resource) {
  if (!resource) return false;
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
  return _impl->named.find(name) != _impl->named.end();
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
      .base_class<PhServerInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhResourceServer::initialize)
      .method("finalize", &PhResourceServer::finalize)
      .property("projectRoot", &PhResourceServer::getProjectRoot,
                &PhResourceServer::setProjectRoot)
      .method("resolvePath", &PhResourceServer::resolvePath)
      .method("isCreated", &PhResourceServer::isCreated)
      .method("destroy", &PhResourceServer::destroy)
      .method("destroyAll", &PhResourceServer::destroyAll)
      .method("getCreatedUuids", &PhResourceServer::getCreatedUuids)
      .method("getCacheSize", &PhResourceServer::getCacheSize)
      .method("registerResource", &PhResourceServer::registerResource)
      .method("unregisterResource", &PhResourceServer::unregisterResource)
      .method("getResource", &PhResourceServer::getResource)
      .method("hasResource", &PhResourceServer::hasResource)
      .method("getResourceNames", &PhResourceServer::getResourceNames);
}
