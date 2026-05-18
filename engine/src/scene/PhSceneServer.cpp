#include "PhSceneServer.hpp"
#include "PhAssetServer.hpp"
#include "PhScene.hpp"
#include "PhScene3d.hpp"
#include "PhSceneAsset.hpp"
#include "PhSceneLoop.hpp"
#include "PhSceneSerializer.hpp"
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

struct PhSceneEntry {
  std::shared_ptr<PhScene> scene;
  std::shared_ptr<PhSceneLoop> loop;
};

struct PhSceneServer::Impl {
  bool initialized = false;
  mutable std::shared_mutex mutex;
  std::unordered_map<std::string, PhSceneEntry> entries;
};

PhSceneServer::PhSceneServer() : _impl(std::make_unique<Impl>()) {}
PhSceneServer::~PhSceneServer() { finalize(); }

bool PhSceneServer::initialize() {
  if (_impl->initialized) {
    std::cerr << "PhSceneServer: already initialized." << std::endl;
    return false;
  }
  std::cout << "PhSceneServer: initializing..." << std::endl;
  _impl->initialized = true;
  std::cout << "PhSceneServer: ready." << std::endl;
  return true;
}

void PhSceneServer::finalize() {
  if (!_impl->initialized) {
    return;
  }
  std::cout << "PhSceneServer: finalizing..." << std::endl;
  stopAllScenes();
  {
    std::unique_lock lock(_impl->mutex);
    _impl->entries.clear();
  }
  _impl->initialized = false;
  std::cout << "PhSceneServer: finalized." << std::endl;
}

// --- Asset <-> Scene ---

std::shared_ptr<PhSceneLoop>
PhSceneServer::createFromAsset(const std::string &name, PhSceneAsset *asset,
                               PhResourceServer *rs, PhAssetServer *as) {
  if (!asset || asset->getData().empty()) {
    std::cerr << "PhSceneServer: asset is null or has no data." << std::endl;
    return nullptr;
  }

  auto scene = std::make_shared<PhScene3d>();
  if (!PhSceneSerializer::deserializeFromJson(*scene, asset->getData(), rs, as)) {
    std::cerr << "PhSceneServer: failed to deserialize scene '" << name << "'."
              << std::endl;
    return nullptr;
  }

  auto loop = std::make_shared<PhSceneLoop>(scene);

  {
    std::unique_lock lock(_impl->mutex);
    if (_impl->entries.count(name)) {
      std::cerr << "PhSceneServer: scene '" << name << "' already registered."
                << std::endl;
      return nullptr;
    }
    _impl->entries[name] = {scene, loop};
  }

  std::cout << "PhSceneServer: scene '" << name << "' created from asset."
            << std::endl;
  return loop;
}

bool PhSceneServer::saveToAsset(const std::string &name,
                                PhSceneAsset *asset) const {
  if (!asset) {
    return false;
  }

  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it == _impl->entries.end()) {
    std::cerr << "PhSceneServer: scene '" << name << "' not found."
              << std::endl;
    return false;
  }

  auto *scene3d = dynamic_cast<PhScene3d *>(it->second.scene.get());
  if (!scene3d) {
    std::cerr << "PhSceneServer: scene '" << name
              << "' is not a PhScene3d — saveToAsset not supported."
              << std::endl;
    return false;
  }

  asset->setData(PhSceneSerializer::serializeToJson(*scene3d));
  return true;
}

// --- Loop / scene access ---

std::shared_ptr<PhSceneLoop>
PhSceneServer::getLoop(const std::string &name) const {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  return it != _impl->entries.end() ? it->second.loop : nullptr;
}

PhScene *PhSceneServer::getScene(const std::string &name) const {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  return it != _impl->entries.end() ? it->second.scene.get() : nullptr;
}

bool PhSceneServer::hasScene(const std::string &name) const {
  std::shared_lock lock(_impl->mutex);
  return _impl->entries.count(name) > 0;
}

std::vector<std::string> PhSceneServer::getSceneNames() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<std::string> names;
  names.reserve(_impl->entries.size());
  for (const auto &[name, _] : _impl->entries) {
    names.push_back(name);
  }
  return names;
}

size_t PhSceneServer::getSceneCount() const {
  std::shared_lock lock(_impl->mutex);
  return _impl->entries.size();
}

// --- Registration (manual) ---

bool PhSceneServer::registerScene(const std::string &name,
                                  std::shared_ptr<PhScene> scene) {
  if (!scene) {
    std::cerr << "PhSceneServer: cannot register null scene." << std::endl;
    return false;
  }

  auto loop = std::make_shared<PhSceneLoop>(scene);

  std::unique_lock lock(_impl->mutex);
  if (_impl->entries.count(name)) {
    std::cerr << "PhSceneServer: scene '" << name << "' already registered."
              << std::endl;
    return false;
  }

  _impl->entries[name] = {scene, loop};
  std::cout << "PhSceneServer: scene '" << name << "' registered." << std::endl;
  return true;
}

bool PhSceneServer::unregisterScene(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it == _impl->entries.end()) {
    std::cerr << "PhSceneServer: scene '" << name << "' not found."
              << std::endl;
    return false;
  }

  if (it->second.loop) {
    it->second.loop->stop();
  }

  _impl->entries.erase(it);
  std::cout << "PhSceneServer: scene '" << name << "' unregistered."
            << std::endl;
  return true;
}

// --- Per-scene lifecycle ---

void PhSceneServer::startScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.loop) {
    it->second.loop->start();
  }
}

void PhSceneServer::stopScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.loop) {
    it->second.loop->stop();
  }
}

void PhSceneServer::pauseScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.loop) {
    it->second.loop->pause();
  }
}

void PhSceneServer::resumeScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.loop) {
    it->second.loop->resume();
  }
}

// --- Bulk lifecycle ---

void PhSceneServer::startAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop) {
      entry.loop->start();
    }
  }
}

void PhSceneServer::stopAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop) {
      entry.loop->stop();
    }
  }
}

void PhSceneServer::pauseAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop) {
      entry.loop->pause();
    }
  }
}

void PhSceneServer::resumeAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop) {
      entry.loop->resume();
    }
  }
}
