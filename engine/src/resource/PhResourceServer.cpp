#include "PhResourceServer.hpp"
#include "PhReflection.hpp"
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

struct PhResourceServer::Impl {
  bool initialized = false;

  // Project root for "res://" resolution
  std::string projectRoot;
  mutable std::mutex projectRootMutex;

  // Path-based cache: normalized absolute path → resource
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
  if (!_impl->initialized) {
    return;
  }

  destroyAll();
  {
    std::unique_lock lock(_impl->namedMutex);
    _impl->named.clear();
  }

  std::cout << "PhResourceServer finalized." << std::endl;
  _impl->initialized = false;
}

// --- Project root ---

void PhResourceServer::setProjectRoot(std::string rootPath) {
  std::lock_guard lock(_impl->projectRootMutex);
  _impl->projectRoot = std::move(rootPath);
}

std::string PhResourceServer::getProjectRoot() const {
  std::lock_guard lock(_impl->projectRootMutex);
  return _impl->projectRoot;
}

std::string PhResourceServer::resolvePath(const std::string &path) const {
  constexpr std::string_view prefix = "res://";
  if (path.starts_with(prefix)) {
    std::lock_guard lock(_impl->projectRootMutex);
    const std::string rel(path.substr(prefix.size()));
    return _impl->projectRoot.empty() ? rel : (_impl->projectRoot + "/" + rel);
  }
  return path;
}

// --- Resource lifecycle ---

static std::string normalizePath(const std::string &path) {
  std::error_code ec;
  auto canonical = std::filesystem::weakly_canonical(path, ec);
  return ec ? path : canonical.string();
}

std::shared_ptr<PhResource>
PhResourceServer::createInternal(const std::string &path,
                                 std::function<std::shared_ptr<PhResource>()> factory) {
  const std::string resolved = normalizePath(resolvePath(path));

  // Return cached instance if already created
  {
    std::shared_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(resolved);
    if (it != _impl->cache.end()) {
      return it->second;
    }
  }

  // Instantiate via factory (T-specific construction)
  auto resource = factory();

  // Register path and notify resource it is now active
  resource->setPath(path);
  resource->enabled();

  {
    std::unique_lock lock(_impl->cacheMutex);
    _impl->cache.emplace(resolved, resource);
  }

  return resource;
}

void PhResourceServer::destroy(const std::string &path) {
  const std::string resolved = normalizePath(resolvePath(path));

  std::shared_ptr<PhResource> resource;
  {
    std::unique_lock lock(_impl->cacheMutex);
    auto it = _impl->cache.find(resolved);
    if (it == _impl->cache.end()) {
      return;
    }
    resource = std::move(it->second);
    _impl->cache.erase(it);
  }

  // Notify resource it is being deactivated before destruction
  resource->disabled();
}

void PhResourceServer::destroyAll() {
  std::unordered_map<std::string, std::shared_ptr<PhResource>> snapshot;
  {
    std::unique_lock lock(_impl->cacheMutex);
    snapshot.swap(_impl->cache);
  }

  for (auto &[key, resource] : snapshot) {
    resource->disabled();
  }
}

// --- Cache query ---

std::shared_ptr<PhResource> PhResourceServer::getByPath(const std::string &path) const {
  const std::string resolved = normalizePath(resolvePath(path));
  std::shared_lock lock(_impl->cacheMutex);
  auto it = _impl->cache.find(resolved);
  return (it != _impl->cache.end()) ? it->second : nullptr;
}

bool PhResourceServer::isCreated(const std::string &path) const {
  const std::string resolved = normalizePath(resolvePath(path));
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.find(resolved) != _impl->cache.end();
}

// --- Query ---

std::vector<std::string> PhResourceServer::getCreatedPaths() const {
  std::shared_lock lock(_impl->cacheMutex);
  std::vector<std::string> paths;
  paths.reserve(_impl->cache.size());
  for (const auto &[resolvedPath, resource] : _impl->cache) {
    // Prefer the virtual path stored on the resource for display
    const std::string &vpath = resource->getPath();
    paths.push_back(vpath.empty() ? resolvedPath : vpath);
  }
  return paths;
}

size_t PhResourceServer::getCacheSize() const {
  std::shared_lock lock(_impl->cacheMutex);
  return _impl->cache.size();
}

// --- Named resource management ---

bool PhResourceServer::registerResource(const std::string &name,
                                        std::shared_ptr<PhResource> resource) {
  if (!resource) {
    return false;
  }
  std::unique_lock lock(_impl->namedMutex);
  auto [it, inserted] = _impl->named.emplace(name, std::move(resource));
  return inserted;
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
  for (const auto &[name, _] : _impl->named) {
    names.push_back(name);
  }
  return names;
}

// Registration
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
      .method("getCreatedPaths", &PhResourceServer::getCreatedPaths)
      .method("getCacheSize", &PhResourceServer::getCacheSize)
      .method("registerResource", &PhResourceServer::registerResource)
      .method("unregisterResource", &PhResourceServer::unregisterResource)
      .method("getResource", &PhResourceServer::getResource)
      .method("hasResource", &PhResourceServer::hasResource)
      .method("getResourceNames", &PhResourceServer::getResourceNames);
}
