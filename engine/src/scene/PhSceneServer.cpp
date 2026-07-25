#include "PhSceneServer.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhSceneRuntime.hpp"
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

struct PhSceneEntry {
  std::string sceneId;
  PhScene::SceneType sceneType = PhScene::SceneType::Custom;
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
  shutdownAllRuntimes();
  unloadAllScenes();
  {
    std::unique_lock lock(_impl->mutex);
    _impl->entries.clear();
  }
  _impl->initialized = false;
}

std::shared_ptr<PhSceneRuntime>
PhSceneServer::getRuntimeForSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return nullptr;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.sceneId == sceneId)
      return entry.runtime;
  return nullptr;
}

std::string PhSceneServer::getSceneId(const std::string &name) const {
  if (name.empty())
    return {};

  std::shared_lock lock(_impl->mutex);
  auto it = _impl->entries.find(name);
  return it != _impl->entries.end() ? it->second.sceneId : std::string{};
}

bool PhSceneServer::hasSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return false;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.sceneId == sceneId)
      return true;
  return false;
}

std::optional<PhScene::SceneType>
PhSceneServer::getSceneTypeForId(const std::string &sceneId) const {
  if (sceneId.empty())
    return std::nullopt;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.sceneId == sceneId)
      return entry.sceneType;
  return std::nullopt;
}

std::optional<PhScene::SceneState>
PhSceneServer::getSceneStateForId(const std::string &sceneId) const {
  if (sceneId.empty())
    return std::nullopt;

  auto runtime = getRuntimeForSceneId(sceneId);
  return runtime ? std::optional<PhScene::SceneState>(
                       runtime->lifecycleSnapshot().sceneState)
                 : std::nullopt;
}

std::shared_ptr<PhSceneRuntime>
PhSceneServer::findRuntimeForObject(const std::string &objectId) const {
  if (objectId.empty())
    return nullptr;

  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }

  for (const auto &runtime : runtimes) {
    auto directory = runtime->latestObjectDirectory();
    if (directory && directory->findObject(objectId))
      return runtime;
  }
  return nullptr;
}

std::vector<PhSceneInfo> PhSceneServer::getSceneInfos() const {
  struct SnapshotEntry {
    std::string name;
    std::string sceneId;
    PhScene::SceneType sceneType = PhScene::SceneType::Custom;
    std::shared_ptr<PhSceneRuntime> runtime;
  };
  std::vector<SnapshotEntry> entries;
  {
    std::shared_lock lock(_impl->mutex);
    entries.reserve(_impl->entries.size());
    for (const auto &[name, entry] : _impl->entries) {
      if (!entry.runtime)
        continue;
      entries.push_back(SnapshotEntry{
          .name = name,
          .sceneId = entry.sceneId,
          .sceneType = entry.sceneType,
          .runtime = entry.runtime,
      });
    }
  }

  std::vector<PhSceneInfo> infos;
  infos.reserve(entries.size());
  for (const auto &entry : entries) {
    const auto snapshot = entry.runtime->lifecycleSnapshot();
    infos.push_back(PhSceneInfo{
        .name = entry.name,
        .id = entry.sceneId,
        .type = entry.sceneType,
        .state = snapshot.sceneState,
        .loaded = snapshot.loaded,
        .hasRuntime = true,
    });
  }
  return infos;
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

  std::unique_lock lock(_impl->mutex);
  if (_impl->entries.contains(name)) {
    return false;
  }

  auto runtime = std::make_shared<PhSceneRuntime>(scene);
  const auto snapshot = runtime->lifecycleSnapshot();
  _impl->entries[name] = {
      .sceneId = snapshot.sceneId,
      .sceneType = snapshot.sceneType,
      .runtime = std::move(runtime),
  };
  return true;
}

bool PhSceneServer::unregisterScene(const std::string &name) {
  std::shared_ptr<PhSceneRuntime> runtime;
  {
    std::unique_lock lock(_impl->mutex);
    auto it = _impl->entries.find(name);
    if (it == _impl->entries.end()) {
      return false;
    }
    runtime = it->second.runtime;
    _impl->entries.erase(it);
  }

  if (runtime)
    runtime->unload();
  return true;
}

bool PhSceneServer::renameScene(const std::string &oldName,
                                const std::string &newName) {
  if (oldName.empty() || newName.empty() || oldName == newName)
    return false;

  std::unique_lock lock(_impl->mutex);
  auto it = _impl->entries.find(oldName);
  if (it == _impl->entries.end() || _impl->entries.contains(newName))
    return false;

  auto entry = std::move(it->second);
  _impl->entries.erase(it);
  _impl->entries.emplace(newName, std::move(entry));
  return true;
}

bool PhSceneServer::loadScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->load();
  return true;
}

bool PhSceneServer::unloadScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->unload();
  return true;
}

bool PhSceneServer::startScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->start();
  return true;
}

bool PhSceneServer::stopScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->stop();
  return true;
}

bool PhSceneServer::pauseScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->pause();
  return true;
}

bool PhSceneServer::resumeScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->resume();
  return true;
}

bool PhSceneServer::stepScene(const std::string &sceneId) {
  auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->stepOnce();
  return true;
}

void PhSceneServer::startAllScenes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    if (runtime->lifecycleSnapshot().autoStart)
      runtime->start();
}

void PhSceneServer::stopAllScenes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    runtime->stop();
}

void PhSceneServer::shutdownAllRuntimes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }

  auto stopIfRunning = [](const std::shared_ptr<PhSceneRuntime> &runtime) {
    if (runtime &&
        runtime->lifecycleSnapshot().sceneState != PhScene::SceneState::Stopped)
      runtime->stop();
  };

  for (auto &runtime : runtimes)
    stopIfRunning(runtime);
  for (auto &runtime : runtimes)
    runtime->setThreaded(false);
  for (auto &runtime : runtimes)
    stopIfRunning(runtime);
}

void PhSceneServer::loadAllScenes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    runtime->load();
}

void PhSceneServer::unloadAllScenes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    if (runtime->lifecycleSnapshot().loaded)
      runtime->unload();
}

void PhSceneServer::pauseAllScenes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    runtime->pause();
}

void PhSceneServer::resumeAllScenes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    runtime->resume();
}

void PhSceneServer::updateRuntimes() {
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  for (auto &runtime : runtimes)
    runtime->update();
}

PH_REGISTRATION {
  PhType<PhSceneServer>("PhSceneServer")
      .module("Phantom.Scene")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getSceneId", &PhSceneServer::getSceneId)
      .parameter_names({"name"})
      .method("hasSceneId", &PhSceneServer::hasSceneId)
      .parameter_names({"sceneId"})
      .method("getSceneCount", &PhSceneServer::getSceneCount)
      .method("unregisterScene", &PhSceneServer::unregisterScene)
      .parameter_names({"name"})
      .method("renameScene", &PhSceneServer::renameScene)
      .parameter_names({"oldName", "newName"})
      .method("loadScene", &PhSceneServer::loadScene)
      .parameter_names({"sceneId"})
      .method("unloadScene", &PhSceneServer::unloadScene)
      .parameter_names({"sceneId"})
      .method("startScene", &PhSceneServer::startScene)
      .parameter_names({"sceneId"})
      .method("stopScene", &PhSceneServer::stopScene)
      .parameter_names({"sceneId"})
      .method("pauseScene", &PhSceneServer::pauseScene)
      .parameter_names({"sceneId"})
      .method("resumeScene", &PhSceneServer::resumeScene)
      .parameter_names({"sceneId"});
}
