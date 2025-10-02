#include "PhResourceServer.hpp"
#include "PhReflection.hpp"
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

struct PhResourceServer::Impl {
  bool initialized = false;

  mutable std::shared_mutex resourcesMutex;
  std::unordered_map<std::string, std::shared_ptr<PhResource>> resources;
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

  stopAllResources();

  {
    std::unique_lock lock(_impl->resourcesMutex);
    _impl->resources.clear();
  }

  std::cout << "PhResourceServer finalized." << std::endl;
  _impl->initialized = false;
}

bool PhResourceServer::registerResource(const std::string &name,
                                        std::shared_ptr<PhResource> resource) {
  if (!resource) {
    return false;
  }

  std::unique_lock lock(_impl->resourcesMutex);
  auto [it, inserted] = _impl->resources.emplace(name, std::move(resource));
  return inserted;
}

bool PhResourceServer::unregisterResource(const std::string &name) {
  std::unique_lock lock(_impl->resourcesMutex);
  auto it = _impl->resources.find(name);
  if (it == _impl->resources.end()) {
    return false;
  }

  if (it->second && it->second->isStarted()) {
    it->second->stop();
  }

  _impl->resources.erase(it);
  return true;
}

std::shared_ptr<PhResource>
PhResourceServer::getResource(const std::string &name) const {
  std::shared_lock lock(_impl->resourcesMutex);
  auto it = _impl->resources.find(name);
  return (it != _impl->resources.end()) ? it->second : nullptr;
}

bool PhResourceServer::hasResource(const std::string &name) const {
  std::shared_lock lock(_impl->resourcesMutex);
  return _impl->resources.find(name) != _impl->resources.end();
}

void PhResourceServer::updateAllResources(double deltaTime) {
  std::shared_lock lock(_impl->resourcesMutex);
  for (auto &[name, resource] : _impl->resources) {
    if (resource) {
      resource->update(deltaTime);
    }
  }
}

void PhResourceServer::startAllResources() {
  std::shared_lock lock(_impl->resourcesMutex);
  for (auto &[name, resource] : _impl->resources) {
    if (resource && !resource->isStarted()) {
      resource->start();
    }
  }
}

void PhResourceServer::stopAllResources() {
  std::shared_lock lock(_impl->resourcesMutex);
  for (auto &[name, resource] : _impl->resources) {
    if (resource && resource->isStarted()) {
      resource->stop();
    }
  }
}

size_t PhResourceServer::getResourceCount() const {
  std::shared_lock lock(_impl->resourcesMutex);
  return _impl->resources.size();
}

std::vector<std::string> PhResourceServer::getResourceNames() const {
  std::shared_lock lock(_impl->resourcesMutex);
  std::vector<std::string> names;
  names.reserve(_impl->resources.size());
  for (const auto &[name, _] : _impl->resources) {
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
      .method("registerResource", &PhResourceServer::registerResource)
      .method("unregisterResource", &PhResourceServer::unregisterResource)
      .method("getResource", &PhResourceServer::getResource)
      .method("hasResource", &PhResourceServer::hasResource)
      .method("updateAllResources", &PhResourceServer::updateAllResources)
      .method("startAllResources", &PhResourceServer::startAllResources)
      .method("stopAllResources", &PhResourceServer::stopAllResources)
      .method("getResourceCount", &PhResourceServer::getResourceCount);
  /*.method("getResourceNames", &PhResourceServer::getResourceNames);*/
}
