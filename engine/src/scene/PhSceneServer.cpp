#include "PhSceneServer.hpp"
#include "PhComponent2d.hpp"
#include "PhComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhNode2d.hpp"
#include "PhNode3d.hpp"
#include "PhObjectRegistry.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhSceneObjectDirectory.hpp"
#include "PhSceneRuntime.hpp"
#include "PhScriptingServer.hpp"
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

// Which scene an object belongs to, whatever kind of object it is. A component
// belongs to its node's scene; a graph node to its graph.
const PhScene *sceneOf(const PhObject &object) {
  if (auto *scene = dynamic_cast<const PhScene *>(&object))
    return scene;
  if (auto *node = dynamic_cast<const PhNode3d *>(&object))
    return node->getScene();
  if (auto *node = dynamic_cast<const PhNode2d *>(&object))
    return node->getScene();
  if (auto *component = dynamic_cast<const PhComponent3d *>(&object))
    return component->getNode() ? component->getNode()->getScene() : nullptr;
  if (auto *component = dynamic_cast<const PhComponent2d *>(&object))
    return component->getNode() ? component->getNode()->getScene() : nullptr;
  if (auto *node = dynamic_cast<const PhGraphNode *>(&object))
    return node->getGraph();
  return nullptr;
}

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

  // A scene is addressable too: "create a node" is a call on the scene.
  if (auto runtime = getRuntimeForSceneId(objectId))
    return runtime;

  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }

  // Ask the object itself which scene it belongs to. The published directory
  // is a snapshot: an object created a moment ago is not in it yet, and
  // resolving it there would run the next call on the caller's thread --
  // straight into the scene the runtime is stepping.
  if (PhObject *object = PhObjectRegistry::resolve(objectId)) {
    if (const PhScene *owner = sceneOf(*object))
      for (const auto &runtime : runtimes)
        if (runtime->scene() == owner)
          return runtime;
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
        .targetFps = entry.runtime->getTargetFPS(),
        .currentFps = entry.runtime->getCurrentFPS(),
    });
  }
  return infos;
}

PhScriptResult PhSceneServer::runScript(const std::string &sceneId,
                                        const std::string &code,
                                        const std::string &language) {
  const auto runtime = getRuntimeForSceneId(sceneId);
  if (!runtime)
    return PhScriptResult::fail("no scene has the id " + sceneId);
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!scripting)
    return PhScriptResult::fail("scripting is not available");

  PhScriptResult result =
      PhScriptResult::fail("the scene's runtime did not run the script");
  // Not on the caller's thread: a script that creates a node there changes the
  // scene while its runtime steps and draws it, and the node is never
  // published -- it exists, and nobody can see it.
  runtime->runTaskSync([&](PhScene &scene) {
    PhScriptContext context;
    context.setValue(PhScriptContext::ScopeName, "scene:" + sceneId);
    context.setValue(
        "scene",
        PhVariant::fromRawPtr(dynamic_cast<void *>(&scene), &typeid(scene)));
    result = scripting->runStringWithContext(code, language, context);
  });
  return result;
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
  PhType<PhSceneInfo>("SceneInfo")
      .module("Scene")
      .constructor<>()
      .property("id", &PhSceneInfo::id)
      .property("name", &PhSceneInfo::name)
      .property("type", &PhSceneInfo::type)
      .property("state", &PhSceneInfo::state)
      .property("loaded", &PhSceneInfo::loaded)
      .property("targetFps", &PhSceneInfo::targetFps)
      .property("currentFps", &PhSceneInfo::currentFps);

  PhType<PhSceneServer>("SceneServer")
      .module("Scene")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getSceneId", &PhSceneServer::getSceneId)
      .params({"name"})
      .method("hasSceneId", &PhSceneServer::hasSceneId)
      .params({"sceneId"})
      .method("getSceneCount", &PhSceneServer::getSceneCount)
      .method("runScript", &PhSceneServer::runScript)
      .params({"sceneId", "code", "language"})
      .defaults({std::string("python")})
      .meta(PhMeta::Description,
            "Run code in a scene, on the thread that owns it. The script sees "
            "the scene as `scene` and the engine as the PhantomEngine module; "
            "the last expression, or a variable named result, comes back as "
            "value, and print() as output. Names it defines stay for the next "
            "script in the same scene. Its edits are not undo steps: use "
            "command_execute for a change the user may want to take back.")
      .method("getSceneInfos", &PhSceneServer::getSceneInfos)
      .meta(PhMeta::Description,
            "The open scenes: id, name, type, play state, frame rates. A "
            "scene's id is what scene_objects and scene_render take.")
      .method("unregisterScene", &PhSceneServer::unregisterScene)
      .params({"name"})
      .meta(PhMeta::Internal, true)
      .method("renameScene", &PhSceneServer::renameScene)
      .params({"oldName", "newName"})
      .method("loadScene", &PhSceneServer::loadScene)
      .params({"sceneId"})
      .method("unloadScene", &PhSceneServer::unloadScene)
      .params({"sceneId"})
      .method("startScene", &PhSceneServer::startScene)
      .params({"sceneId"})
      .method("stopScene", &PhSceneServer::stopScene)
      .params({"sceneId"})
      .method("pauseScene", &PhSceneServer::pauseScene)
      .params({"sceneId"})
      .method("resumeScene", &PhSceneServer::resumeScene)
      .params({"sceneId"});
}
