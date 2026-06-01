#include "PhSceneServer.hpp"
#include "PhAssetServer.hpp"
#include "PhScene.hpp"
#include "PhScene3d.hpp"
#include "PhSceneLoop.hpp"
#include "PhSceneSerializer.hpp"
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
    return false;
  }
  _impl->initialized = true;
  return true;
}

void PhSceneServer::finalize() {
  if (!_impl->initialized) {
    return;
  }
  stopAllScenes();
  unloadAllScenes();
  {
    std::unique_lock lock(_impl->mutex);
    _impl->entries.clear();
  }
  _impl->initialized = false;
}

std::shared_ptr<PhSceneLoop>
PhSceneServer::createFromFile(const std::string &name, const std::string &path,
                              PhResourceServer *rs, PhAssetServer *as) {
  auto scene = std::make_shared<PhScene3d>();
  if (!PhSceneSerializer::loadFromFile(*scene, path, rs, as)) {
    return nullptr;
  }

  scene->load();
  auto loop = std::make_shared<PhSceneLoop>(scene);

  {
    std::unique_lock lock(_impl->mutex);
    if (_impl->entries.contains(name)) {
      scene->unload();
      return nullptr;
    }
    _impl->entries[name] = {scene, loop};
  }

  return loop;
}

bool PhSceneServer::saveToFile(const std::string &name,
                               const std::string &path) const {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it == _impl->entries.end()) {
    return false;
  }

  auto *scene3d = dynamic_cast<PhScene3d *>(it->second.scene.get());
  if (!scene3d) {
    return false;
  }

  return PhSceneSerializer::saveToFile(*scene3d, path);
}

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
  return _impl->entries.contains(name);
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

bool PhSceneServer::registerScene(const std::string &name,
                                  std::shared_ptr<PhScene> scene) {
  if (!scene) {
    return false;
  }

  auto loop = std::make_shared<PhSceneLoop>(scene);

  std::unique_lock lock(_impl->mutex);
  if (_impl->entries.contains(name)) {
    return false;
  }

  _impl->entries[name] = {scene, loop};
  return true;
}

bool PhSceneServer::unregisterScene(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it == _impl->entries.end()) {
    return false;
  }

  if (it->second.loop) {
    it->second.loop->stop();
  }

  _impl->entries.erase(it);
  return true;
}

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

void PhSceneServer::startAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop && entry.scene && entry.scene->autoStart()) {
      entry.loop->start();
    }
  }
}

void PhSceneServer::stopAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop)
      entry.loop->stop();
  }
}

void PhSceneServer::loadAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.scene)
      entry.scene->load();
  }
}

void PhSceneServer::unloadAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.scene)
      entry.scene->unload();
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

void PhSceneServer::tickAll() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.loop)
      entry.loop->tick();
  }
}
