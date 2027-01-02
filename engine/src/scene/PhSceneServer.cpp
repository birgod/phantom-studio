#include "scene/PhSceneServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhActivity.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectAffinity.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhShowClock.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphArchive.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginServer.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/control/PhControlPanelResource.hpp"
#include "resource/control/PhSnapshotsResource.hpp"
#include "scene/PhLaunchSettings.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhScenePanelFlows.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneSnapshots.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhSceneFlow.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace {
// Every scene after the ones it draws with; those with no order between them
// (or in a loop) by id, so that it is the same one every run.
void sortUpstreamFirst(std::vector<std::shared_ptr<PhSceneRuntime>> &runtimes) {
  std::ranges::sort(runtimes, {}, [](const auto &runtime) {
    return runtime->scene() ? runtime->scene()->id() : std::string();
  });
  std::vector<std::shared_ptr<PhSceneRuntime>> sorted;
  std::unordered_set<std::string> visited;
  const std::function<void(const std::shared_ptr<PhSceneRuntime> &)> visit =
      [&](const std::shared_ptr<PhSceneRuntime> &runtime) {
        const std::string id = runtime->scene() ? runtime->scene()->id() : "";
        if (!visited.insert(id).second)
          return;
        for (const auto &upstream : PhSceneBoard::upstreamsOf(id))
          for (const auto &other : runtimes)
            if (other->scene() &&
                other->scene()->id() == upstream.upstreamSceneId)
              visit(other);
        sorted.push_back(runtime);
      };
  for (const auto &runtime : runtimes)
    visit(runtime);
  runtimes = std::move(sorted);
}

// Gives the scene back what it keeps for plugins that were not loaded, where
// one now is. Runtime thread.
void reviveAbsent(PhScene &scene, PhSceneRuntime &runtime,
                  const std::string &name) {
  if (PhSceneNode *root = scene.rootSceneNode())
    if (const size_t revived =
            PhSceneNodeArchive::reviveAbsentComponents(*root))
      PH_LOG_INFO("Scene '{}': {} component(s) of a plugin just turned on are "
                  "back",
                  name, revived);
  if (auto *graphScene = dynamic_cast<PhGraphScene *>(&scene))
    if (const size_t revived =
            PhGraphArchive::reviveAbsentNodes(graphScene->graph())) {
      // The steps hold the nodes that stood in: undone and redone, they would
      // bring those back beside the real ones.
      runtime.forgetHistory();
      PH_LOG_INFO("Scene '{}': {} node(s) of a plugin just turned on are back",
                  name, revived);
    }
  // Last: what was just made may be what one of these refers to.
  size_t values = 0;
  if (PhSceneNode *root = scene.rootSceneNode())
    values += PhSceneNodeArchive::reviveAbsentValues(scene, *root);
  if (auto *graphScene = dynamic_cast<PhGraphScene *>(&scene))
    values += PhGraphArchive::reviveAbsentValues(graphScene->graph());
  if (values)
    PH_LOG_INFO("Scene '{}': {} value(s) of a plugin just turned on are back",
                name, values);
}

// How long a launch waits for what its scenes use before starting anyway.
constexpr std::chrono::milliseconds kLaunchLoadWait{120'000};

// What a scene opened from an asset is called: the asset's file name.
std::string sceneNameForAsset(const std::string &assetPath) {
  return PhFilePath::toUtf8(PhFilePath::fromUtf8(assetPath).stem());
}

// One asset has several spellings (assets://, relative, absolute), and the
// asset server takes any of them: compare them as the file they name.
std::string fileKey(const std::string &path) {
  const std::filesystem::path resolved = PhFilePath::resolve(path);
  std::error_code error;
  const std::filesystem::path canonical =
      std::filesystem::weakly_canonical(resolved, error);
  return PhFilePath::toUtf8(error ? resolved.lexically_normal() : canonical);
}

constexpr size_t kUuidLength = 36;

// Where the next one in `text` begins, from `from` on; npos for none.
size_t nextUuid(std::string_view text, size_t from) {
  const auto isOne = [](std::string_view s) {
    for (size_t i = 0; i < s.size(); ++i) {
      const char c = s[i];
      if (i == 8 || i == 13 || i == 18 || i == 23) {
        if (c != '-')
          return false;
      } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                   (c >= 'A' && c <= 'F'))) {
        return false;
      }
    }
    return true;
  };
  // By its first dash, which few places have.
  for (size_t dash = text.find('-', from + 8); dash != std::string_view::npos;
       dash = text.find('-', dash + 1)) {
    if (dash - 8 + kUuidLength > text.size())
      break;
    if (isOne(text.substr(dash - 8, kUuidLength)))
      return dash - 8;
  }
  return std::string_view::npos;
}
} // namespace

struct PhSceneEntry {
  std::string sceneId;
  PhScene::SceneType sceneType = PhScene::SceneType::Custom;
  std::shared_ptr<PhSceneRuntime> runtime;
  // Who has it (holdScene), and whether one that let go of it wanted it closed.
  std::unordered_set<std::string> holders;
  bool closes = false;
};

struct PhSceneServer::Impl {
  bool threadsScenes = true;
  bool initialized = false;
  mutable std::shared_mutex mutex;
  std::unordered_map<std::string, PhSceneEntry> entries;
  PhSignal<PhSceneOpenedEvent> opened;
  // Assets being opened in the background (openSceneAssetInBackground); the
  // engine's thread only.
  std::unordered_set<std::string> opening;
  PhSignal<PhSceneModifiedEvent> modifiedChanged;
  PhSignal<PhSceneStateEvent> stateChanged;
  uint64_t assetsChanged = 0;
  uint64_t pluginsChanged = 0;
  // A pointer pressed on a picture of a scene, taken to that scene.
  PhPointerRouter pointers;

  // The entry registered under `name`, or under another spelling of the same
  // asset path. The caller holds the mutex.
  auto find(const std::string &name) {
    auto it = entries.find(name);
    if (it != entries.end() || name.empty())
      return it;
    const std::string key = fileKey(name);
    return std::ranges::find_if(entries, [&](const auto &entry) {
      return fileKey(entry.first) == key;
    });
  }

  // The path a runtime's scene is registered under now: a rename moves it.
  std::string nameOf(const PhSceneRuntime *runtime) const {
    std::shared_lock lock(mutex);
    for (const auto &[name, entry] : entries)
      if (entry.runtime.get() == runtime)
        return name;
    return {};
  }

  void notifyModified(const PhSceneRuntime *runtime, const std::string &sceneId,
                      bool now) {
    const std::string name = nameOf(runtime);
    if (name.empty())
      return;
    modifiedChanged.notify({name, sceneId, now});
  }

  void notifyState(const PhSceneRuntime *runtime, const std::string &sceneId,
                   PhScene::SceneState state) {
    const std::string name = nameOf(runtime);
    if (name.empty())
      return;
    stateChanged.notify({name, sceneId, state});
  }
};

PhSceneServer::PhSceneServer(const PhEngineConfig &config)
    : _impl(std::make_unique<Impl>()) {
  _impl->threadsScenes = config.sceneThreads;
}
PhSceneServer::~PhSceneServer() { finalize(); }

bool PhSceneServer::initialize() {
  if (_impl->initialized) {
    return false;
  }
  _impl->initialized = true;
  PhSnapshotsResource::setScenes(&phSceneSnapshots());
  PhControlPanelResource::setFlows(&phScenePanelFlows());
  // An open scene follows its asset however it was renamed or moved (the
  // asset browser, a script, a remote tool). Left under the old path, it would
  // keep answering there: a new asset made at that path would open as it.
  if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
    _impl->assetsChanged =
        assets->changed().connect([this](const PhAssetsChangedEvent &event) {
          if (event.moved && event.paths.size() == 2)
            followAssetMove(event.paths[0], event.paths[1]);
        });
  // A plugin turned on while its components, graph nodes or values sit in an
  // open scene, kept as saved because nothing could make them
  // (PhAbsentComponent, PhAbsentGraphNode, PhAbsentValues): made now.
  if (auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>())
    _impl->pluginsChanged =
        plugins->changed().connect([this](const PhPluginsChangedEvent &event) {
          if (event.started.empty())
            return;
          std::shared_lock lock(_impl->mutex);
          for (const auto &[name, entry] : _impl->entries)
            if (entry.runtime)
              // It runs its own tasks, so it is there when this one runs.
              entry.runtime->postTask(
                  [name, runtime = entry.runtime.get()](PhScene &scene) {
                    runtime->changeWithoutEdit(
                        [&] { reviveAbsent(scene, *runtime, name); });
                  });
        });
  // A scene object belongs to its scene's runtime thread. Say so to anyone who
  // reaches one from elsewhere -- a script run from the editor, a remote tool
  // -- so the call is carried there instead of racing the runtime's step.
  phSetAffinityExecutor(this, [this](const void *affinity,
                                     const std::string &id,
                                     const std::function<void()> &work) {
    // By whose it is, without touching it: the object may be going on its
    // own thread right now. Only an object no scene claimed (a resource)
    // is looked up by id, which asks the object itself.
    std::shared_ptr<PhSceneRuntime> runtime;
    if (affinity) {
      std::shared_lock lock(_impl->mutex);
      for (const auto &[_, entry] : _impl->entries)
        if (entry.runtime && entry.runtime->scene() == affinity) {
          runtime = entry.runtime;
          break;
        }
    } else {
      runtime = findRuntimeForObject(id);
    }
    if (!runtime)
      return false;
    // The directory follows at the next step: a script making many calls
    // reads the objects themselves, and should not rebuild it after each
    // one.
    runtime->runTaskSync([&work](PhScene &) { work(); },
                         PhSceneRuntime::Publish::WithNextStep);
    return true;
  });
  return true;
}

void PhSceneServer::finalize() {
  if (!_impl->initialized) {
    return;
  }
  phClearAffinityExecutor(this);
  if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
    assets->changed().disconnect(_impl->assetsChanged);
  _impl->assetsChanged = 0;
  if (auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
      plugins && _impl->pluginsChanged != 0)
    plugins->changed().disconnect(_impl->pluginsChanged);
  _impl->pluginsChanged = 0;
  shutdownAllRuntimes();
  unloadAllScenes();
  {
    std::unique_lock lock(_impl->mutex);
    for (auto &[_, entry] : _impl->entries)
      if (entry.runtime) {
        entry.runtime->setModifiedCallback({});
        entry.runtime->setStateCallback({});
      }
    _impl->entries.clear();
  }
  _impl->initialized = false;
}

std::shared_ptr<PhSceneRuntime>
PhSceneServer::findRuntimeForSceneId(const std::string &sceneId) const {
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
  auto it = _impl->find(name);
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
PhSceneServer::findSceneTypeForId(const std::string &sceneId) const {
  if (sceneId.empty())
    return std::nullopt;

  std::shared_lock lock(_impl->mutex);
  for (const auto &[_, entry] : _impl->entries)
    if (entry.sceneId == sceneId)
      return entry.sceneType;
  return std::nullopt;
}

std::optional<PhScene::SceneState>
PhSceneServer::findSceneStateForId(const std::string &sceneId) const {
  if (sceneId.empty())
    return std::nullopt;

  auto runtime = findRuntimeForSceneId(sceneId);
  return runtime ? std::optional<PhScene::SceneState>(
                       runtime->lifecycleSnapshot().sceneState)
                 : std::nullopt;
}

std::shared_ptr<PhSceneRuntime>
PhSceneServer::findRuntimeForObject(const std::string &objectId) const {
  if (objectId.empty())
    return nullptr;

  // A scene is addressable too: "create a node" is a call on the scene.
  if (auto runtime = findRuntimeForSceneId(objectId))
    return runtime;

  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }

  // Whose the object is, without touching it: it may be going on its own thread
  // right now. The published directory is a snapshot: an object created a
  // moment ago is not in it yet, and resolving it there would run the next call
  // on the caller's thread -- straight into the scene the runtime is stepping.
  if (const void *owner = PhObjectRegistry::find(objectId).affinity())
    for (const auto &runtime : runtimes)
      if (runtime->scene() == owner)
        return runtime;

  for (const auto &runtime : runtimes) {
    auto directory = runtime->latestObjectDirectory();
    if (directory && directory->findObject(objectId))
      return runtime;
  }
  return nullptr;
}

std::string PhSceneInfo::title() const {
  return PhFilePath::toUtf8(PhFilePath::fromUtf8(name).stem());
}

std::vector<PhSceneInfo> PhSceneServer::sceneInfos() const {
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
    const PhSceneRuntime::StepTimes times = entry.runtime->stepTimes();
    infos.push_back(PhSceneInfo{
        .name = entry.name,
        .id = entry.sceneId,
        .type = entry.sceneType,
        .state = snapshot.sceneState,
        .loaded = snapshot.loaded,
        .hasRuntime = true,
        .targetFps = entry.runtime->targetFPS(),
        .currentFps = entry.runtime->currentFPS(),
        .stepMs = times.stepMs,
        .longestStepMs = times.longestStepMs,
        .solveMs = times.solveMs,
        .speed = times.speed,
        .isLate = times.isLate,
        .modified = entry.runtime->isModified(),
        .plays = snapshot.plays,
    });
  }
  return infos;
}

PhScene *PhSceneServer::findScene(const std::string &sceneId) const {
  const auto runtime = findRuntimeForSceneId(sceneId);
  return runtime ? runtime->scene() : nullptr;
}

PhSceneObjectDirectory
PhSceneServer::getObjectDirectory(const std::string &sceneId) const {
  const auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    throw std::runtime_error("no scene has the id " + sceneId);
  const auto directory = runtime->latestObjectDirectory();
  if (!directory)
    throw std::runtime_error("scene " + sceneId + " has not published yet");
  return *directory;
}

std::vector<PhSceneDependency> PhSceneServer::sceneDependencies() const {
  return PhSceneBoard::dependencies();
}

PhSceneCaptureResult
PhSceneServer::capture(const PhSceneCaptureRequest &request) const {
  const auto runtime = !request.sceneId.empty()
                           ? findRuntimeForSceneId(request.sceneId)
                           : findRuntimeForObject(request.viewId);
  if (!runtime)
    throw std::runtime_error(
        "name a loaded scene (sceneId), or a view that belongs to one");
  PhSceneCaptureResult result;
  runtime->runTaskSync([&](PhScene &scene) {
    result = PhSceneCapture::capture(scene, request, runtime->renderRequests());
  });
  if (!result.image)
    throw std::runtime_error(result.error.empty() ? "nothing was rendered"
                                                  : result.error);
  return result;
}

size_t PhSceneServer::sceneCount() const {
  std::shared_lock lock(_impl->mutex);
  return _impl->entries.size();
}

std::string PhSceneServer::openSceneAsset(const std::string &assetPath) {
  return openAsset(assetPath, true);
}

std::string PhSceneServer::openSceneToPlay(const std::string &assetPath) {
  return openAsset(assetPath, false);
}

void PhSceneServer::holdScene(const std::string &sceneId,
                              const std::string &holder) {
  std::unique_lock lock(_impl->mutex);
  for (auto &[_, entry] : _impl->entries)
    if (entry.sceneId == sceneId)
      entry.holders.insert(holder);
}

bool PhSceneServer::releaseScene(const std::string &sceneId,
                                 const std::string &holder, bool close) {
  std::string name;
  {
    std::unique_lock lock(_impl->mutex);
    for (auto &[path, entry] : _impl->entries) {
      if (entry.sceneId != sceneId)
        continue;
      entry.holders.erase(holder);
      entry.closes |= close;
      if (entry.closes && entry.holders.empty())
        name = path;
      break;
    }
  }
  return !name.empty() && unregisterScene(name);
}

std::string PhSceneServer::openAsset(const std::string &assetPath,
                                     bool isDocument) {
  if (std::string open = getSceneId(assetPath); !open.empty())
    return open;

  const PhAsset *asset =
      PhEngine::instance().getSubsystem<PhAssetServer>().findByPath(assetPath);
  PhTypeInfo *type =
      asset ? PhTypeRegistry::findType(asset->typeName) : nullptr;
  // An asset that is edited as a scene (a Graph): that scene, on its model.
  const std::string editedIn =
      type ? type->inheritedMeta(PhMeta::EditedIn) : "";
  if (!editedIn.empty())
    type = PhTypeRegistry::findType(editedIn);
  if (!type || !type->isDerivedFrom(PhTypeRegistry::getType<PhScene>())) {
    PH_LOG_ERROR("PhSceneServer: '{}' is not a scene asset", assetPath);
    return {};
  }
  auto scene = std::static_pointer_cast<PhScene>(type->create().objectRef());
  if (!scene)
    return {};

  // What it draws on may have been read by now (preloadScenes).
  PhEngine::instance().getSubsystem<PhAssetServer>().adoptOpenedAhead();

  // Stopped, unless the file says it was left running. A new asset has no
  // file yet and starts empty.
  scene->setAutoStart(false);
  const std::string source = PhAssetServer::resolveSource(*asset);
  if (!editedIn.empty()) {
    if (!scene->editResource(
            PhEngine::instance().getSubsystem<PhAssetServer>().openAsset(
                assetPath)))
      PH_LOG_WARN("PhSceneServer: could not read '{}'; '{}' opens empty",
                  source, assetPath);
  } else if (PhFile::exists(source) && !scene->loadFromFile(source)) {
    PH_LOG_WARN("PhSceneServer: could not read '{}'; '{}' opens empty", source,
                assetPath);
  }
  scene->setName(sceneNameForAsset(assetPath));

  if (!addScene(assetPath, scene, true))
    return {};
  loadScene(scene->id());
  // What the file holds is the scene as it stands loaded: whatever loading
  // settles on its own (references found, a format migrated) is not an edit.
  if (auto runtime = findRuntimeForSceneId(scene->id()))
    runtime->runTaskSync([&runtime](PhScene &) { runtime->markSaved(); },
                         PhSceneRuntime::Publish::WithNextStep);

  _impl->opened.notify({assetPath, scene->id(), isDocument});
  return scene->id();
}

std::shared_future<void>
PhSceneServer::preloadScenes(const std::vector<std::string> &assetPaths,
                             std::function<void()> done) {
  auto &engine = PhEngine::instance();
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &resources = engine.getSubsystem<PhResourceServer>();
  // Taken here, on the asset server's thread: a loading thread reads this,
  // never the server.
  auto ahead = std::make_shared<
      const std::unordered_map<std::string, PhAssetServer::AheadAsset>>(
      assets.aheadAssets());
  std::vector<std::string> files;
  for (const auto &path : assetPaths)
    if (const PhAsset *asset = assets.findByPath(path))
      files.push_back(PhAssetServer::resolveSource(*asset));

  // The last of the reads to finish tells `done`.
  struct Pending {
    std::atomic<int> count{1};
    std::function<void()> done;
    std::promise<void> ready;
    void finishOne() {
      if (--count != 0)
        return;
      ready.set_value();
      if (done)
        PhEngine::instance().post(std::move(done));
    }
  };
  auto pending = std::make_shared<Pending>();
  pending->done = std::move(done);
  std::shared_future<void> ready = pending->ready.get_future().share();
  resources.runInBackground([ahead, files, pending, &resources] {
    std::unordered_set<std::string> seen;
    std::vector<std::string> toRead = files;
    // Whatever goes wrong, `done` still comes: an opening waits on it.
    try {
      while (!toRead.empty()) {
        const std::string file = std::move(toRead.back());
        toRead.pop_back();
        PhFile reading(file);
        if (!reading.open(PhFile::ReadOnly | PhFile::Text))
          continue;
        const std::string text = reading.readAll();
        // The scenes themselves are parsed here too.
        if (file.ends_with(".scene") &&
            std::ranges::find(files, file) != files.end()) {
          ++pending->count;
          resources.runInBackground([file, text, pending] {
            try {
              PhArchiveFile::parseAhead(
                  file, PhSceneNodeArchive::fileFormat(file), text);
            } catch (...) {
            }
            pending->finishOne();
          });
        }
        // An id is a UUID, wherever it sits: a reference, a sub-resource's
        // owner, a list of them.
        for (size_t at = 0; (at = nextUuid(text, at)) != std::string::npos;
             at += kUuidLength) {
          const std::string id = text.substr(at, kUuidLength);
          if (!seen.insert(id).second)
            continue;
          const auto found = ahead->find(id);
          // A scene named in another (by a Scene Flow) opens when its turn
          // comes, not with that one: all of a show at once is what the flow is
          // there to spare the memory.
          if (found == ahead->end() || found->second.source.ends_with(".scene"))
            continue;
          if (found->second.readsIds) {
            toRead.push_back(found->second.source);
            continue;
          }
          // Each on a loading thread of its own: models parse side by side.
          ++pending->count;
          resources.runInBackground(
              [id, asset = found->second, pending, &resources] {
                // A file that fails here fails again, with its reason, when
                // the scene opens it.
                try {
                  PhAssetServer::openAhead(id, asset, resources);
                } catch (...) {
                }
                pending->finishOne();
              });
        }
      }
    } catch (...) {
    }
    pending->finishOne();
  });
  return ready;
}

bool PhSceneServer::preloadScenesAndWait(
    const std::vector<std::string> &assetPaths,
    std::chrono::milliseconds timeout) {
  const auto until = std::chrono::steady_clock::now() + timeout;
  if (preloadScenes(assetPaths).wait_for(timeout) != std::future_status::ready)
    return false;
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
      until - std::chrono::steady_clock::now());
  return PhEngine::instance().getSubsystem<PhResourceServer>().waitForLoads(
      std::max(left, std::chrono::milliseconds(0)));
}

void PhSceneServer::openSceneAssetInBackground(const std::string &assetPath) {
  if (!getSceneId(assetPath).empty() ||
      !_impl->opening.insert(assetPath).second)
    return;
  // Until it is open, or could not be: the callback goes then.
  auto activity = std::make_shared<PhActivity>(
      std::format("Opening {}", sceneNameForAsset(assetPath)));
  preloadScenes({assetPath}, [this, assetPath, activity] {
    _impl->opening.erase(assetPath);
    openSceneAsset(assetPath);
  });
}

bool PhSceneServer::threadsScenes() const { return _impl->threadsScenes; }

std::string PhSceneServer::runSceneAsset(const std::string &assetPath) {
  const std::string sceneId = openSceneAsset(assetPath);
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return {};
  // Threaded before it starts: a runtime picks how it runs once.
  if (threadsScenes())
    runtime->setThreaded(true);
  // A Scene Flow is the show: there is no having it open and not going.
  const bool isFlow = dynamic_cast<PhSceneFlow *>(runtime->scene()) != nullptr;
  if (isFlow || runtime->lifecycleSnapshot().autoStart)
    runtime->start();
  return sceneId;
}

size_t PhSceneServer::runLaunchScenes() {
  const auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  if (!launch)
    return 0;
  const auto pathOf = [](const std::string &scene) {
    std::string path = scene;
    if (PhFilePath::hasVirtualPrefix(scene)) {
      path = PhFilePath::toUtf8(PhFilePath::resolve(scene).lexically_normal());
      std::replace(path.begin(), path.end(), '\\', '/');
    }
    return path;
  };
  // What they all draw on is read side by side first, not scene by scene.
  {
    std::vector<std::string> paths;
    for (const auto &scene : launch->scenes)
      paths.push_back(pathOf(scene));
    if (!preloadScenesAndWait(paths, kLaunchLoadWait))
      PH_LOG_WARN("The scenes this project opens at launch start before all "
                  "they use has loaded (still loading after {} s)",
                  kLaunchLoadWait.count() / 1000);
  }
  size_t running = 0;
  for (const std::string &scene : launch->scenes) {
    const std::string path = pathOf(scene);
    if (runSceneAsset(path).empty())
      PH_LOG_ERROR("The scene '{}' this project opens at launch did not open "
                   "(Settings > Project > Scenes at Launch)",
                   scene);
    else
      ++running;
  }
  return running;
}

PhSignal<PhSceneOpenedEvent> &PhSceneServer::opened() { return _impl->opened; }

PhSignal<PhSceneModifiedEvent> &PhSceneServer::modifiedChanged() {
  return _impl->modifiedChanged;
}

PhSignal<PhSceneStateEvent> &PhSceneServer::stateChanged() {
  return _impl->stateChanged;
}

bool PhSceneServer::saveSceneAsset(const std::string &assetPath) {
  auto runtime = findRuntimeForSceneId(getSceneId(assetPath));
  const PhAsset *asset =
      PhEngine::instance().getSubsystem<PhAssetServer>().findByPath(assetPath);
  if (!runtime || !asset || asset->source.empty()) {
    PH_LOG_WARN("PhSceneServer: cannot save '{}': {}", assetPath,
                !runtime ? "no scene is open from it" : "it is not an asset");
    return false;
  }
  const std::string path = PhAssetServer::resolveSource(*asset);
  bool saved = false;
  runtime->runTaskSync([&](PhScene &scene) {
    // Opened again the way it was left: running or not.
    scene.setAutoStart(scene.isRunning());
    saved = scene.saveToFile(path);
    if (saved)
      runtime->markSaved();
  });
  return saved;
}

bool PhSceneServer::isSceneModified(const std::string &assetPath) const {
  const auto runtime = findRuntimeForSceneId(getSceneId(assetPath));
  if (!runtime)
    return false;
  bool modified = false;
  runtime->runTaskSync(
      [&](PhScene &) { modified = runtime->refreshModified(); },
      PhSceneRuntime::Publish::WithNextStep);
  return modified;
}

std::vector<std::string> PhSceneServer::modifiedScenes() const {
  std::vector<std::pair<std::string, std::shared_ptr<PhSceneRuntime>>> entries;
  {
    std::shared_lock lock(_impl->mutex);
    for (const auto &[name, entry] : _impl->entries)
      if (entry.runtime)
        entries.emplace_back(name, entry.runtime);
  }
  std::vector<std::string> result;
  for (const auto &[name, runtime] : entries) {
    bool modified = false;
    runtime->runTaskSync(
        [&](PhScene &) { modified = runtime->refreshModified(); },
        PhSceneRuntime::Publish::WithNextStep);
    if (modified)
      result.push_back(name);
  }
  std::ranges::sort(result);
  return result;
}

bool PhSceneServer::registerScene(const std::string &name,
                                  std::shared_ptr<PhScene> scene) {
  return addScene(name, std::move(scene), false);
}

bool PhSceneServer::addScene(const std::string &name,
                             std::shared_ptr<PhScene> scene, bool loadsNext) {
  if (!scene) {
    return false;
  }

  {
    std::shared_lock lock(_impl->mutex);
    if (_impl->find(name) != _impl->entries.end()) {
      return false;
    }
  }

  // ⚠️ Not under the lock: it describes the scene's objects, and one of those
  // may ask this server which scenes there are.
  using Directory = PhSceneRuntime::Directory;
  auto runtime = std::make_shared<PhSceneRuntime>(
      scene, loadsNext ? Directory::WhenLoaded : Directory::Now);
  const auto snapshot = runtime->lifecycleSnapshot();
  runtime->setModifiedCallback(
      [impl = _impl.get(), runtime = runtime.get(), sceneId = snapshot.sceneId](
          bool modified) { impl->notifyModified(runtime, sceneId, modified); },
      [impl = _impl.get()] { return !impl->modifiedChanged.empty(); });
  runtime->setStateCallback(
      [impl = _impl.get(), runtime = runtime.get(),
       sceneId = snapshot.sceneId](PhScene::SceneState state) {
        impl->notifyState(runtime, sceneId, state);
      });
  std::unique_lock lock(_impl->mutex);
  // Somebody else may have been quicker.
  if (_impl->find(name) != _impl->entries.end()) {
    return false;
  }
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
    auto it = _impl->find(name);
    if (it == _impl->entries.end()) {
      return false;
    }
    runtime = it->second.runtime;
    _impl->entries.erase(it);
  }

  if (runtime) {
    runtime->setModifiedCallback({});
    runtime->setStateCallback({});
    runtime->unload();
  }
  return true;
}

bool PhSceneServer::renameScene(const std::string &oldName,
                                const std::string &newName) {
  if (oldName.empty() || newName.empty() || oldName == newName)
    return false;

  std::unique_lock lock(_impl->mutex);
  auto it = _impl->find(oldName);
  if (it == _impl->entries.end() ||
      _impl->find(newName) != _impl->entries.end())
    return false;

  auto entry = std::move(it->second);
  _impl->entries.erase(it);
  const auto runtime = entry.runtime;
  _impl->entries.emplace(newName, std::move(entry));
  lock.unlock();

  if (runtime)
    runtime->runTaskSync([name = sceneNameForAsset(newName)](PhScene &scene) {
      scene.setName(name);
    });
  return true;
}

void PhSceneServer::followAssetMove(const std::string &from,
                                    const std::string &to) {
  namespace fs = std::filesystem;
  const fs::path fromKey = PhFilePath::fromUtf8(fileKey(from));
  std::vector<std::pair<std::string, std::string>> moves;
  {
    std::shared_lock lock(_impl->mutex);
    for (const auto &[name, entry] : _impl->entries) {
      const fs::path key = PhFilePath::fromUtf8(fileKey(name));
      if (key == fromKey) {
        moves.emplace_back(name, to);
        continue;
      }
      // A folder renamed or moved: the scenes under it go along.
      const fs::path rest = key.lexically_relative(fromKey);
      if (!rest.empty() && *rest.begin() != "..")
        moves.emplace_back(
            name, PhFilePath::toUtf8(PhFilePath::fromUtf8(fileKey(to)) / rest));
    }
  }
  for (const auto &[oldName, newName] : moves)
    renameScene(oldName, newName);
}

bool PhSceneServer::loadScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->load();
  return true;
}

bool PhSceneServer::unloadScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->unload();
  return true;
}

bool PhSceneServer::startScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->start();
  return true;
}

bool PhSceneServer::stopScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->stop();
  return true;
}

bool PhSceneServer::pauseScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->pause();
  return true;
}

bool PhSceneServer::resumeScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
  if (!runtime)
    return false;
  runtime->resume();
  return true;
}

bool PhSceneServer::stepScene(const std::string &sceneId) {
  auto runtime = findRuntimeForSceneId(sceneId);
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

void PhSceneServer::closeAllScenes() {
  std::vector<std::string> names;
  {
    std::shared_lock lock(_impl->mutex);
    for (const auto &[name, _] : _impl->entries)
      names.push_back(name);
  }
  for (const auto &name : names)
    unregisterScene(name);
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
  // Pointers first, so the step they arrive before sees them.
  _impl->pointers.update();
  std::vector<std::shared_ptr<PhSceneRuntime>> runtimes;
  {
    std::shared_lock lock(_impl->mutex);
    runtimes.reserve(_impl->entries.size());
    for (const auto &[_, entry] : _impl->entries)
      if (entry.runtime)
        runtimes.push_back(entry.runtime);
  }
  // On the real clock a scene waits for the ones it draws with, or takes their
  // last picture; driven, they go first.
  if (PhShowClock::isDriven())
    sortUpstreamFirst(runtimes);
  for (auto &runtime : runtimes)
    runtime->update();
}

bool PhSceneServer::stepsRuntimes() const {
  std::shared_lock lock(_impl->mutex);
  return std::ranges::any_of(_impl->entries, [](const auto &each) {
    return each.second.runtime && !each.second.runtime->isThreaded();
  });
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
      .property("currentFps", &PhSceneInfo::currentFps)
      .property("stepMs", &PhSceneInfo::stepMs)
      .meta(PhMeta::Description,
            "What a step takes on average, in ms, over the last half second.")
      .property("longestStepMs", &PhSceneInfo::longestStepMs)
      .property("solveMs", &PhSceneInfo::solveMs)
      .meta(PhMeta::Description,
            "What its physics takes to solve a step on average, in ms, beside "
            "the steps.")
      .property("speed", &PhSceneInfo::speed)
      .meta(PhMeta::Description,
            "How fast it goes, 1 being real time: less, in slow motion, when "
            "its physics takes longer than there is.")
      .property("isLate", &PhSceneInfo::isLate)
      .meta(PhMeta::Description,
            "It does not keep up with its rate, or goes in slow motion.")
      .property("modified", &PhSceneInfo::modified)
      .property("plays", &PhSceneInfo::plays);

  PhType<PhSceneOpenedEvent>("SceneOpenedEvent")
      .module("Scene")
      .constructor<>()
      .property("assetPath", &PhSceneOpenedEvent::assetPath)
      .property("sceneId", &PhSceneOpenedEvent::sceneId)
      .property("isDocument", &PhSceneOpenedEvent::isDocument)
      .meta(PhMeta::Description,
            "Opened to be worked on or looked at, not by a Scene Flow that "
            "plays it.");
  PhType<PhSceneModifiedEvent>("SceneModifiedEvent")
      .module("Scene")
      .constructor<>()
      .property("assetPath", &PhSceneModifiedEvent::assetPath)
      .property("sceneId", &PhSceneModifiedEvent::sceneId)
      .property("modified", &PhSceneModifiedEvent::modified);
  PhType<PhSceneStateEvent>("SceneStateEvent")
      .module("Scene")
      .constructor<>()
      .property("assetPath", &PhSceneStateEvent::assetPath)
      .property("sceneId", &PhSceneStateEvent::sceneId)
      .property("state", &PhSceneStateEvent::state);

  PhType<PhSceneServer>("SceneServer")
      .module("Scene")
      .base<PhSubsystem>()
      .signal("opened", &PhSceneServer::opened)
      .signal("modifiedChanged", &PhSceneServer::modifiedChanged)
      .signal("stateChanged", &PhSceneServer::stateChanged)
      .method("getSceneId", &PhSceneServer::getSceneId)
      .meta(PhMeta::ReadOnly)
      .params({"name"})
      .method("hasSceneId", &PhSceneServer::hasSceneId)
      .meta(PhMeta::ReadOnly)
      .params({"sceneId"})
      .method("sceneCount", &PhSceneServer::sceneCount)
      .meta(PhMeta::ReadOnly)
      .method("findScene", &PhSceneServer::findScene)
      .meta(PhMeta::ReadOnly)
      .params({"sceneId"})
      .meta(
          PhMeta::Description,
          "The scene itself, for code that goes on to call it. Calls on it and "
          "its objects from another thread run on the scene's own thread.")
      .method("getObjectDirectory", &PhSceneServer::getObjectDirectory)
      .meta(PhMeta::ReadOnly)
      .params({"sceneId"})
      .meta(
          PhMeta::Description,
          "A scene's whole object tree in one call: id, parentId, name, kind, "
          "type, current properties, and for graph nodes their ports (the "
          "ids ConnectGraphCommand takes). Read from the snapshot the "
          "scene last published, not the live scene.")
      .method("sceneDependencies", &PhSceneServer::sceneDependencies)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Which open scene draws with which one's pictures (a 3D camera on "
            "a 2D layer, a render texture one scene draws and another shows), "
            "and whether the downstream scene waits for the upstream one's "
            "step (Wait) or takes its latest picture (Latest, with the "
            "reason).")
      .method("sceneInfos", &PhSceneServer::sceneInfos)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The open scenes: id, name, type, play state, frame rates. A "
            "scene's id is what getObjectDirectory and capture take.")
      .method("capture", &PhSceneServer::capture)
      .meta(PhMeta::ReadOnly)
      .params({"request"})
      .meta(
          PhMeta::Description,
          "See a live scene, unsaved edits and play state included. request: "
          "{ sceneId?, viewId?, position?, target?, fieldOfView?, region?, "
          "size? (longest side px, default 768), overlays? (grid, gizmos) }. "
          "3D looks through the editor's view (default), a camera / panoramic "
          "camera / projector id in viewId (what it sees or throws), or a "
          "free eye at position looking at target. 2D shows the editor's view "
          "(default), a world region { position: {x, y}, size: {x, y} }, or a "
          "canvas node id in viewId, at its own resolution (a free 2D scene: "
          "a 2D camera, or the node holding one, in viewId). Returns "
          "the image and how it was taken: the eye and lens in 3D, the world "
          "rectangle in 2D (+y up).")
      .method("unregisterScene", &PhSceneServer::unregisterScene)
      .params({"name"})
      .meta(PhMeta::Internal)
      .method("renameScene", &PhSceneServer::renameScene)
      .params({"oldName", "newName"})
      .meta(PhMeta::Internal)
      .method("openSceneAsset", &PhSceneServer::openSceneAsset)
      .params({"assetPath"})
      .meta(PhMeta::Description,
            "Open a scene asset (by its path, as AssetServer names it) and "
            "return the scene's id; one already open is handed back. With the "
            "editor running, it opens as a document too.")
      .method("openSceneAssetInBackground",
              &PhSceneServer::openSceneAssetInBackground)
      .params({"assetPath"})
      .meta(PhMeta::Description,
            "Open a scene asset without waiting for it: what it draws on "
            "(models, pictures) is read on loading threads first, then it "
            "opens as openSceneAsset does and the opened signal tells. Use "
            "getSceneId to find it afterwards.")
      .method("runSceneAsset", &PhSceneServer::runSceneAsset)
      .params({"assetPath"})
      .meta(PhMeta::Description,
            "Open a scene asset and run it as a show runs: on its own thread, "
            "playing if it was saved playing. Returns the scene's id.")
      .method("runLaunchScenes", &PhSceneServer::runLaunchScenes)
      .meta(PhMeta::Internal)
      .method("saveSceneAsset", &PhSceneServer::saveSceneAsset)
      .params({"assetPath"})
      .meta(PhMeta::Description,
            "Write an open scene (by its asset path, as sceneInfos names "
            "it) back to its file.")
      .method("isSceneModified", &PhSceneServer::isSceneModified)
      .meta(PhMeta::ReadOnly)
      .params({"assetPath"})
      .meta(PhMeta::Description,
            "Whether an open scene holds something its file does not: whether "
            "saveSceneAsset would write anything else. An edit undone, or a "
            "play session rewound on stop, is no change.")
      .method("modifiedScenes", &PhSceneServer::modifiedScenes)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The asset paths of the open scenes that hold something their "
            "file does not (see isSceneModified).")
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
