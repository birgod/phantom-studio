#include "PhEngine.hpp"

#include "ai/PhAiServer.hpp"
#include "ai/PhMcpServer.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/preview/PhPreviewServer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhSubsystem.hpp"
#include "cv/PhBoxTrackingServer.hpp"
#include "cv/PhFaceServer.hpp"
#include "cv/PhOpticalFlowServer.hpp"
#include "event/PhEventServer.hpp"
#include "font/PhFontSystem.hpp"
#include "gpu/PhGpuServer.hpp"
#include "input/PhInputServer.hpp"
#include "kinematics/PhKinematicsServer.hpp"
#include "ml/PhMlServer.hpp"
#include "network/PhNetworkServer.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "output/PhOutputServer.hpp"
#include "physics/PhPhysicsServer.hpp"
#include "plugin/PhPluginServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhDropServer.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneServer.hpp"
#include "scripting/PhConsoleServer.hpp"
#include "scripting/PhScriptingServer.hpp"
#include "serial/PhSerialServer.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "settings/PhSettingsServer.hpp"
#include "simd/PhSimd.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

namespace fs = std::filesystem;

namespace {

// phantom.toml: the little that has to be readable before any subsystem is up,
// which is only enough to find the project's assets. Everything else a project
// carries is a settings section, loaded once the type registry and the plugins
// are in place (see PhSettingsServer).
struct ProjectFile {
  std::string name = "MyProject";
  std::string assets = "assets";
};

bool readProjectFile(ProjectFile &out, const std::string &path) {
  const std::optional<PhArchive> project =
      PhArchiveFile::read(path, PhArchive::Format::TOML);
  if (!project)
    return false;
  if (const PhArchive *phantom = project->find("phantom"))
    if (const PhArchive *name = phantom->find("name"); name && name->isString())
      out.name = name->asString();
  if (const PhArchive *paths = project->find("paths"))
    if (const PhArchive *assets = paths->find("assets");
        assets && assets->isString())
      out.assets = assets->asString();
  return true;
}

bool writeProjectFile(const ProjectFile &in, const std::string &path) {
  PhArchive project = PhArchive::object();
  project["phantom"]["name"] = in.name;
  project["paths"]["assets"] = in.assets;
  return PhArchiveFile::write(path, std::move(project),
                              PhArchive::Format::TOML);
}

} // namespace

struct PhEngine::Impl {
  std::unordered_map<std::type_index, std::unique_ptr<PhSubsystem>> servers;
  bool initialized = false;
  bool running = false;

  // post(): run at the start of the next update().
  std::mutex postedMutex;
  std::vector<std::function<void()>> posted;

  std::string projectRoot;
  ProjectFile projectFile;

  std::vector<std::type_index> initializationOrder;

  void setupInitializationOrder() {
    initializationOrder.clear();
    initializationOrder.reserve(servers.size());

    auto addIfExists = [this](const std::type_index &idx) {
      if (servers.contains(idx))
        initializationOrder.push_back(idx);
    };

    // Plugins register types and implementations used by every subsystem.
    // Keep their shared libraries loaded until all plugin-owned objects have
    // been finalized and destroyed by the dependent subsystems.
    addIfExists(std::type_index(typeid(PhPluginServer)));
    // Right after plugins: every section type is registered by then, and every
    // other subsystem may read its settings while initializing.
    addIfExists(std::type_index(typeid(PhSettingsServer)));
    addIfExists(std::type_index(typeid(PhEventServer)));
    addIfExists(std::type_index(typeid(PhInputServer)));
    addIfExists(std::type_index(typeid(PhCommandServer)));
    addIfExists(std::type_index(typeid(PhNetworkServer)));
    addIfExists(std::type_index(typeid(PhSerialServer)));
    addIfExists(std::type_index(typeid(PhGpuServer)));
    addIfExists(std::type_index(typeid(PhResourceServer)));
    addIfExists(std::type_index(typeid(PhAssetServer)));
    addIfExists(std::type_index(typeid(PhDropServer)));
    addIfExists(std::type_index(typeid(PhPreviewServer)));
    addIfExists(std::type_index(typeid(PhPhysicsServer)));
    addIfExists(std::type_index(typeid(PhSceneServer)));
    addIfExists(std::type_index(typeid(PhOutputServer)));
    addIfExists(std::type_index(typeid(PhScriptingServer)));
    addIfExists(std::type_index(typeid(PhConsoleServer)));
    addIfExists(std::type_index(typeid(PhAiServer)));
    addIfExists(std::type_index(typeid(PhMcpServer)));

    for (const auto &[typeIdx, server] : servers) {
      if (std::find(initializationOrder.begin(), initializationOrder.end(),
                    typeIdx) == initializationOrder.end()) {
        initializationOrder.push_back(typeIdx);
      }
    }
  }
};

PhEngine &PhEngine::getInstance() {
  static PhEngine instance;
  return instance;
}

PhEngine::PhEngine() : _impl(std::make_unique<Impl>()) {}

PhEngine::~PhEngine() { finalize(); }

bool PhEngine::initialize() {
  if (_impl->initialized)
    return false;

  PhLog::initialize(
      PhFilePath::toUtf8(PhFilePath::userRoot() / "logs" / "phantom.log"));
  PH_LOG_INFO("PhEngine initializing");

  // Prime fontconfig quietly before anything else (e.g. Qt) parses the host
  // config with the bundled, older fontconfig and chatters version-skew noise.
  PhFontSystem::initialize();

  // Force the Windows system timer to 1ms (default, but pin it explicitly so a
  // stray "0" env/hint can't leave us on the ~15.6ms scheduler granularity).
  // This is process-wide via timeBeginPeriod, so it also tightens Qt's render
  // loop and timer cadence, not just SDL's own delays. No-op off Windows.
  SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "1");
  // And keep it, along with full speed, when no window of ours can be seen --
  // the editor in the tray, an output that is not a window (see the function).
  if (PhThread::exemptProcessFromBackgroundThrottling())
    PH_LOG_INFO("Background throttling: opted out");
  // The thread that starts the engine is the one that steps it: scenes with
  // no thread of their own are paced from here.
  PhThread::setCurrentThreadPunctual();

  // Never minimize a fullscreen output when it loses focus. Outputs are put
  // fullscreen with an explicit display mode (see PhWindow::placeOnDisplay),
  // which SDL treats as exclusive fullscreen, and its "auto" default minimizes
  // those on focus loss (on Windows) -- so clicking the editor made the output
  // on the projector vanish. An output is watched, not interacted with; it has
  // to stay up whichever window has focus.
  SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");

  // Whatever of an output is on screen before its first frame is, is black.
  // SDL's default paints a window's background once per process -- the first
  // erase of the first window -- and leaves every later one alone, which
  // Windows shows as white: the second output opened, or the part of the first
  // that going fullscreen added. Windows only.
  SDL_SetHint(SDL_HINT_WINDOWS_ERASE_BACKGROUND_MODE, "always");

  // Gamepads keep reporting while no window of SDL's has focus. Its default
  // drops their events whenever it has a window and that window is not in
  // front -- and an output window is never what has focus: with one open,
  // every pad went silent the moment the editor was clicked.
  SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

  // Closing the last output window ends nothing: an output belongs to the
  // show, and the show goes on (or stops) as it is told to. SDL's quit still
  // comes from SIGINT / SIGTERM, which the input server turns into
  // requestQuit().
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");

  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_CAMERA | SDL_INIT_GAMEPAD)) {
    PH_LOG_ERROR("SDL_Init failed: {}", SDL_GetError());
    PhLog::finalize();
    return false;
  }

  registerSubsystem(std::make_unique<PhSettingsServer>());
  registerSubsystem(std::make_unique<PhEventServer>());
  registerSubsystem(std::make_unique<PhInputServer>());
  registerSubsystem(std::make_unique<PhCommandServer>());
  registerSubsystem(std::make_unique<PhNetworkServer>());
  registerSubsystem(std::make_unique<PhSerialServer>());
  registerSubsystem(std::make_unique<PhGpuServer>());
  registerSubsystem(std::make_unique<PhAudioServer>());
  registerSubsystem(std::make_unique<PhResourceServer>());
  registerSubsystem(std::make_unique<PhAssetServer>());
  registerSubsystem(std::make_unique<PhDropServer>());
  registerSubsystem(std::make_unique<PhPreviewServer>());
  registerSubsystem(std::make_unique<PhPhysicsServer>());
  registerSubsystem(std::make_unique<PhKinematicsServer>());
  registerSubsystem(std::make_unique<PhCalibrationServer>());
  registerSubsystem(std::make_unique<PhFaceServer>());
  registerSubsystem(std::make_unique<PhOpticalFlowServer>());
  registerSubsystem(std::make_unique<PhBoxTrackingServer>());
  registerSubsystem(std::make_unique<PhSceneServer>());
  registerSubsystem(std::make_unique<PhOutputServer>());
  registerSubsystem(std::make_unique<PhScriptingServer>());
  registerSubsystem(std::make_unique<PhConsoleServer>());
  registerSubsystem(std::make_unique<PhMlServer>());
  registerSubsystem(std::make_unique<PhAiServer>());
  registerSubsystem(std::make_unique<PhMcpServer>());
  registerSubsystem(std::make_unique<PhPluginServer>());

  auto pluginServer = getSubsystem<PhPluginServer>();
  auto settingsServer = getSubsystem<PhSettingsServer>();
  if (!pluginServer || !settingsServer)
    return false;

  // Settings before plugins, out of the ordered pass below: which plugins load
  // is itself a setting, and the sections that answer it are engine-owned, so
  // they are readable without any plugin. Its initialize() is idempotent, so
  // the pass reaching it again costs nothing.
  if (!settingsServer->initialize())
    return false;
  // Phase A: map the plugin libraries only. Their PH_REGISTRATION runs here, so
  // plugin types and settings sections are in the registry while the servers
  // below initialize and read them.
  //
  // Shipped plugins first, then the user's own; an id already found wins, so
  // precedence is the order of these calls and not a version comparison nobody
  // could predict. Project-vendored plugins arrive with the project.
  //
  // Discovery is separate from loading because dependencies cannot be resolved
  // one root at a time: a user-installed plugin may depend on a shipped one.
  pluginServer->discoverPlugins("exe://plugins");
  pluginServer->discoverPlugins("user://plugins");
  pluginServer->loadDiscoveredPlugins();

  // The sections those plugins just registered, and their stored values.
  settingsServer->discoverSections();
  settingsServer->loadScope(PhSettingsScope::User);

  _impl->setupInitializationOrder();

  for (const auto &typeIdx : _impl->initializationOrder) {
    if (!_impl->servers[typeIdx]->initialize()) {
      finalize();
      return false;
    }
  }

  // Phase B: plugins go last, so one registering into a server (a physics
  // provider, a script language) always finds that server initialized.
  pluginServer->initializePlugins();

  _impl->initialized = true;
  PH_LOG_INFO("PhEngine initialized (SIMD: {})", phSimdTarget());
  return true;
}

void PhEngine::finalize() {
  if (!_impl || (!_impl->initialized && _impl->servers.empty()))
    return;

  const bool wasInitialized = _impl->initialized;
  if (wasInitialized)
    PH_LOG_INFO("PhEngine finalizing");

  // What was posted for an update that will not come: dropped before the
  // servers its tasks would touch go.
  {
    const std::lock_guard lock(_impl->postedMutex);
    _impl->posted.clear();
  }

  // Outputs go first, while what they show is still whole. Unloading a scene
  // draws it once more on the way out -- with its textures already released,
  // so every picture is the renderer's white stand-in -- and an output still
  // up would put that frame on the projector as the last thing it shows.
  if (auto *os = getSubsystem<PhOutputServer>())
    os->clear();

  if (auto *ss = getSubsystem<PhSceneServer>()) {
    ss->shutdownAllRuntimes();
    ss->unloadAllScenes();
  }

  if (wasInitialized)
    stop();

  // Mirror of Phase B: plugins hand back what they registered before the
  // servers holding it are torn down. The libraries stay mapped until
  // PhPluginServer itself finalizes, which the order below puts last.
  if (auto *ps = getSubsystem<PhPluginServer>())
    ps->finalizePlugins();

  if (_impl->initializationOrder.empty())
    _impl->setupInitializationOrder();

  for (auto it = _impl->initializationOrder.rbegin();
       it != _impl->initializationOrder.rend(); ++it) {
    auto serverIt = _impl->servers.find(*it);
    if (serverIt != _impl->servers.end())
      serverIt->second->finalize();
  }

  _impl->servers.clear();
  _impl->initializationOrder.clear();
  _impl->initialized = false;

  if (wasInitialized) {
    SDL_Quit();
    PhLog::finalize();
  }
}

void PhEngine::registerSubsystemInternal(std::type_index typeIdx,
                                         std::unique_ptr<PhSubsystem> server) {
  if (!_impl || _impl->initialized)
    return;
  _impl->servers[typeIdx] = std::move(server);
}

PhSubsystem *PhEngine::getSubsystemInternal(std::type_index typeIdx) const {
  if (!_impl)
    return nullptr;
  auto it = _impl->servers.find(typeIdx);
  return it != _impl->servers.end() ? it->second.get() : nullptr;
}

bool PhEngine::isInitialized() const { return _impl && _impl->initialized; }

bool PhEngine::isRunning() const { return _impl && _impl->running; }

bool PhEngine::start() {
  if (!_impl || !_impl->initialized)
    return false;
  _impl->running = true;
  if (auto *rs = getSubsystem<PhResourceServer>()) {
    PH_LOG_INFO("PhEngine waiting for resources");
    rs->waitAll();
  }
  if (auto *ss = getSubsystem<PhSceneServer>())
    ss->startAllScenes();
  PH_LOG_INFO("PhEngine started");
  return true;
}

void PhEngine::stop() {
  if (!_impl || !_impl->running)
    return;
  _impl->running = false;
  if (auto *ss = getSubsystem<PhSceneServer>()) {
    ss->shutdownAllRuntimes();
    ss->unloadAllScenes();
  }
  if (auto *rs = getSubsystem<PhResourceServer>()) {
    rs->waitAll();
    rs->destroyAll();
  }
  PH_LOG_INFO("PhEngine stopped");
}

void PhEngine::post(std::function<void()> task) {
  if (!_impl || !task)
    return;
  const std::lock_guard lock(_impl->postedMutex);
  _impl->posted.push_back(std::move(task));
}

namespace {
// A plain atomic: a signal handler may set it.
std::atomic<bool> g_quitRequested{false};
static_assert(std::atomic<bool>::is_always_lock_free);
} // namespace

void PhEngine::requestQuit() {
  g_quitRequested.store(true, std::memory_order_relaxed);
}

bool PhEngine::isQuitRequested() {
  return g_quitRequested.load(std::memory_order_relaxed);
}

void PhEngine::run() {
  while (!isQuitRequested()) {
    update();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void PhEngine::update() {
  if (!_impl || !_impl->initialized)
    return;
  std::vector<std::function<void()>> posted;
  {
    const std::lock_guard lock(_impl->postedMutex);
    posted.swap(_impl->posted);
  }
  for (auto &task : posted) {
    try {
      task();
    } catch (const std::exception &e) {
      PH_LOG_ERROR("PhEngine: a posted task threw: {}", e.what());
    } catch (...) {
      PH_LOG_ERROR("PhEngine: a posted task threw");
    }
  }
  if (auto *is = getSubsystem<PhInputServer>())
    is->update();
  if (auto *rs = getSubsystem<PhResourceServer>())
    rs->processRuntimeSafePoint();
  if (auto *ss = getSubsystem<PhSceneServer>())
    ss->updateRuntimes();
  // Which scene draws with which one's pictures, worked out again whenever a
  // scene has published something new. Here because it looks inside
  // materials, and those are edited on this thread.
  PhSceneBoard::refreshDependencies();
  // Present canvas outputs on the main thread (SDL window requirement).
  if (auto *os = getSubsystem<PhOutputServer>())
    os->present();
  // Drain main-thread thumbnail jobs (GPU renders of shared resources).
  if (auto *ts = getSubsystem<PhPreviewServer>())
    ts->update();
  // Which assets now need saving, for whoever shows it.
  if (auto *as = getSubsystem<PhAssetServer>())
    as->update();
}

size_t PhEngine::getSubsystemCount() const {
  return _impl ? _impl->servers.size() : 0;
}

std::vector<std::string> PhEngine::getSubsystemTypeNames() const {
  std::vector<std::string> names;
  if (!_impl)
    return names;

  for (PhTypeInfo *typeInfo : PhTypeRegistry::getAllTypes()) {
    if (!typeInfo)
      continue;
    if (_impl->servers.contains(typeInfo->getTypeIndex()))
      names.push_back(typeInfo->getName());
  }
  std::ranges::sort(names);
  return names;
}

bool PhEngine::hasSubsystem(const std::string &typeName) const {
  return getSubsystem(typeName).isValid();
}

PhVariant PhEngine::getSubsystem(const std::string &typeName) const {
  PhTypeInfo *typeInfo = PhTypeRegistry::getTypeByName(typeName);
  if (!typeInfo)
    return {};

  PhSubsystem *subsystem = getSubsystemInternal(typeInfo->getTypeIndex());
  if (!subsystem)
    return {};

  // The subsystem's own address, not its PhSubsystem base's: a server that
  // also derives from PhObject is not at the address of either base, and the
  // reflected accessors cast down from the most-derived object.
  return PhVariant::fromRawPtr(dynamic_cast<void *>(subsystem),
                               &typeInfo->getTypeInfo());
}

bool PhEngine::load(const std::string &phantomTomlPath) {
  const fs::path projectDir =
      fs::absolute(PhFile::resolvePath(phantomTomlPath)).parent_path();
  PhFilePath::setProjectRoot(projectDir);

  ProjectFile project;
  if (!readProjectFile(project, phantomTomlPath))
    return false;

  const std::string assetsRoot =
      PhFilePath::toUtf8(projectDir / PhFilePath::fromUtf8(project.assets));

  PhFilePath::setAssetsRoot(assetsRoot);

  // Project settings only become readable now; the User scope was already
  // applied when the settings server initialized.
  if (auto *settings = getSubsystem<PhSettingsServer>())
    settings->loadScope(PhSettingsScope::Project);

  if (auto *as = getSubsystem<PhAssetServer>()) {
    // The project open until now goes first, or it would be saved into this
    // one.
    as->unloadProjectAssets();
    as->scanDirectory(assetsRoot);
    if (auto *rs = getSubsystem<PhResourceServer>())
      as->preloadAll();
  }

  _impl->projectRoot = PhFilePath::toUtf8(projectDir);
  _impl->projectFile = project;

  // The project's script classes become types now, so they are offered
  // everywhere a native component is. Nothing is executed by describing them.
  if (auto *scripting = getSubsystem<PhScriptingServer>())
    scripting->discoverProjectScripts();

  return true;
}

bool PhEngine::save(const std::string &phantomTomlPath) const {
  const fs::path projectDir =
      fs::absolute(PhFile::resolvePath(phantomTomlPath)).parent_path();
  PhFilePath::setProjectRoot(projectDir);

  if (auto *settings = getSubsystem<PhSettingsServer>())
    settings->saveAll();

  return writeProjectFile(_impl->projectFile, phantomTomlPath);
}

bool PhEngine::createProject(const std::string &phantomTomlPath,
                             const std::string &name) {
  ProjectFile project;
  if (!name.empty())
    project.name = name;
  return writeProjectFile(project, phantomTomlPath);
}

std::string PhEngine::getProjectName() const {
  return _impl ? _impl->projectFile.name : std::string{};
}

std::string PhEngine::getProjectRoot() const {
  return _impl ? _impl->projectRoot : std::string{};
}

PH_REGISTRATION {
  // No module, and the source layout says why: this file is engine/src/, not
  // engine/src/core/. It is the thing the modules hang off rather than one of
  // them, so a script reaches it as PhEngine.PhEngine -- the one name that
  // needs no module to say where it came from.
  PhType<PhEngine>("Engine")
      .singleton_instance(&PhEngine::getInstance)
      .method("initialize", &PhEngine::initialize)
      .meta(PhMeta::Internal, true)
      .method("finalize", &PhEngine::finalize)
      .meta(PhMeta::Internal, true)
      .method("start", &PhEngine::start)
      .meta(PhMeta::Internal, true)
      .method("stop", &PhEngine::stop)
      .meta(PhMeta::Internal, true)
      .method("update", &PhEngine::update)
      .meta(PhMeta::Internal, true)
      .method("isInitialized", &PhEngine::isInitialized)
      .method("isRunning", &PhEngine::isRunning)
      .method("getSubsystemCount", &PhEngine::getSubsystemCount)
      .method("getSubsystemTypeNames", &PhEngine::getSubsystemTypeNames)
      .method("hasSubsystem", &PhEngine::hasSubsystem)
      .params({"typeName"})
      .method("getSubsystem",
              static_cast<PhVariant (PhEngine::*)(const std::string &) const>(
                  &PhEngine::getSubsystem))
      .params({"typeName"})
      // What it hands back is the subsystem the name picks out. The signature
      // can only say PhVariant, so without this a script author gets no
      // completion on the result and no idea which names are valid.
      .meta(PhMeta::ReturnsTypeNamedBy, "Subsystem")
      .type_meta("version", 1.0)
      .type_meta(PhMeta::Description, "Core engine singleton");
}
