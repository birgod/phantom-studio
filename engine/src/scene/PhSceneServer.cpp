#include "PhSceneServer.hpp"
#include "PhScene.hpp"
#include "PhScene3d.hpp"
#include "PhScene3dArchive.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhSceneRuntime.hpp"
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

struct PhSceneEntry {
  std::shared_ptr<PhScene> scene;
  std::shared_ptr<PhSceneRuntime> runtime;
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

  return PhScene3dArchive::saveToFile(*scene3d, path);
}

std::shared_ptr<PhSceneRuntime>
PhSceneServer::getRuntime(const std::string &name) const {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  return it != _impl->entries.end() ? it->second.runtime : nullptr;
}

std::shared_ptr<PhSceneRuntime>
PhSceneServer::getRuntimeForSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return nullptr;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.scene && entry.scene->getId() == sceneId)
      return entry.runtime;
  return nullptr;
}

std::string PhSceneServer::getSceneId(const std::string &name) const {
  if (name.empty())
    return {};

  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  return it != _impl->entries.end() && it->second.scene
             ? it->second.scene->getId()
             : std::string{};
}

PhScene *PhSceneServer::getScene(const std::string &name) const {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  return it != _impl->entries.end() ? it->second.scene.get() : nullptr;
}

PhScene *PhSceneServer::findSceneById(const std::string &sceneId) const {
  if (sceneId.empty())
    return nullptr;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.scene && entry.scene->getId() == sceneId)
      return entry.scene.get();
  return nullptr;
}

bool PhSceneServer::hasSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return false;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.scene && entry.scene->getId() == sceneId)
      return true;
  return false;
}

std::optional<PhScene::SceneType>
PhSceneServer::getSceneTypeForId(const std::string &sceneId) const {
  if (sceneId.empty())
    return std::nullopt;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.scene && entry.scene->getId() == sceneId)
      return entry.scene->getSceneType();
  return std::nullopt;
}

PhSceneObjectLookup
PhSceneServer::findObject(const std::string &objectId) const {
  if (objectId.empty())
    return {};

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries) {
    if (!entry.scene)
      continue;
    if (entry.runtime && entry.runtime->isThreaded()) {
      auto directory = entry.runtime->latestObjectDirectory();
      if (directory && directory->findObject(objectId))
        return {entry.scene.get(), entry.runtime, nullptr};
      continue;
    }
    if (auto *object = entry.scene->findObjectById(objectId))
      return {entry.scene.get(), entry.runtime, object};
  }
  return {};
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

  auto runtime = std::make_shared<PhSceneRuntime>(scene);

  std::unique_lock lock(_impl->mutex);
  if (_impl->entries.contains(name)) {
    return false;
  }

  _impl->entries[name] = {scene, runtime};
  return true;
}

bool PhSceneServer::unregisterScene(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it == _impl->entries.end()) {
    return false;
  }

  if (it->second.runtime) {
    it->second.runtime->stop();
  }

  _impl->entries.erase(it);
  return true;
}

void PhSceneServer::startScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.runtime) {
    it->second.runtime->start();
  }
}

void PhSceneServer::stopScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.runtime) {
    it->second.runtime->stop();
  }
}

void PhSceneServer::pauseScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.runtime) {
    it->second.runtime->pause();
  }
}

void PhSceneServer::resumeScene(const std::string &name) {
  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  if (it != _impl->entries.end() && it->second.runtime) {
    it->second.runtime->resume();
  }
}

void PhSceneServer::startAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.runtime && entry.scene && entry.scene->autoStart()) {
      entry.runtime->start();
    }
  }
}

void PhSceneServer::stopAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.runtime)
      entry.runtime->stop();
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
    if (entry.runtime) {
      entry.runtime->pause();
    }
  }
}

void PhSceneServer::resumeAllScenes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.runtime) {
      entry.runtime->resume();
    }
  }
}

void PhSceneServer::updateRuntimes() {
  std::shared_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries) {
    if (entry.runtime)
      entry.runtime->update();
  }
}
