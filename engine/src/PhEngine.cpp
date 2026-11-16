#include "PhEngine.hpp"

#include "ai/PhAiServer.hpp"
#include "ai/PhMcpServer.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/preview/PhPreviewServer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhProvided.hpp"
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
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <thread>
#include <typeindex>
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

namespace {

// Slots are handed out per type for the life of the process and never reused,
// so a slot a module cached (PhEngine::findSubsystem) stays the type's even
// across a plugin being unloaded and loaded again.
constexpr size_t kSlotCount = 256;

struct SlotTable {
  std::mutex mutex;
  std::unordered_map<std::type_index, size_t> slots;
};

// Never destroyed: ~PhEngine runs at exit and finalize() looks subsystems up,
// and a table made after the engine would already be gone by then.
SlotTable &slotTable() {
  static auto *table = new SlotTable;
  return *table;
}

// Read lock-free from any thread; written on the engine's thread.
std::array<std::atomic<PhSubsystem *>, kSlotCount> g_subsystems{};

} // namespace

struct PhEngine::Impl {
  struct Entry {
    const std::type_info *type;
    size_t slot;
    std::unique_ptr<PhSubsystem> subsystem;
    // The plugin that registered it; empty for the engine's own.
    std::string plugin;
  };
  // In the order they came up; they go down in the reverse.
  std::vector<Entry> subsystems;
  bool initialized = false;
  PhEngineConfig config;

  // post(): run at the start of the next update().
  std::mutex postedMutex;
  std::vector<std::function<void()>> posted;

  std::string projectRoot;
  ProjectFile projectFile;

  // Finalized here and destroyed after its slot is cleared, so nothing torn
  // down along with it finds it half gone.
  static void destroy(Entry &entry) {
    entry.subsystem->finalize();
    g_subsystems[entry.slot].store(nullptr, std::memory_order_release);
    entry.subsystem.reset();
  }
};

namespace {

// Video first and on its own: what has no display falls back to SDL's
// offscreen driver, which still gives the GPU a device (and outputs windows
// that show nowhere). The camera and pads come up apart, so missing one of
// them never costs the display.
void initializeSdl(PhEngineDisplay display) {
  bool video = false;
  if (display == PhEngineDisplay::Auto) {
    video = SDL_InitSubSystem(SDL_INIT_VIDEO);
    if (!video)
      PH_LOG_WARN("PhEngine: no display ({}); outputs open on SDL's "
                  "offscreen driver and show nowhere",
                  SDL_GetError());
  }
  if (!video) {
    // Over SDL_VIDEO_DRIVER too: a variable naming a driver that is not there
    // is exactly the case this is for.
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "offscreen",
                            SDL_HINT_OVERRIDE);
    video = SDL_InitSubSystem(SDL_INIT_VIDEO);
    if (!video)
      PH_LOG_WARN("PhEngine: no video at all ({}); no windows, no GPU",
                  SDL_GetError());
  }
  if (!SDL_InitSubSystem(SDL_INIT_CAMERA))
    PH_LOG_WARN("PhEngine: no cameras ({})", SDL_GetError());
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
    PH_LOG_WARN("PhEngine: no gamepads ({})", SDL_GetError());
}

} // namespace

PhEngine &PhEngine::getInstance() {
  static PhEngine instance;
  return instance;
}

PhEngine::PhEngine() : _impl(std::make_unique<Impl>()) {}

PhEngine::~PhEngine() { finalize(); }

bool PhEngine::initialize(const PhEngineConfig &config) {
  if (_impl->initialized)
    return false;
  _impl->config = config;

  if (!config.userDir.empty()) {
    const auto dir =
        std::filesystem::absolute(PhFilePath::fromUtf8(config.userDir));
    PhFilePath::setUserRoot(dir);
    PhFilePath::setCacheRoot(dir / "cache");
  }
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

  initializeSdl(config.display);

  // The order they come up in, and the reverse of the order they go down.
  // Plugins first: the libraries stay mapped until everything they made has
  // been destroyed by the servers after them. Settings right after, so every
  // server may read its section while initializing.
  registerSubsystem(std::make_unique<PhPluginServer>(config));
  registerSubsystem(std::make_unique<PhSettingsServer>());
  registerSubsystem(std::make_unique<PhEventServer>());
  registerSubsystem(std::make_unique<PhInputServer>());
  registerSubsystem(std::make_unique<PhCommandServer>());
  registerSubsystem(std::make_unique<PhNetworkServer>());
  registerSubsystem(std::make_unique<PhSerialServer>());
  registerSubsystem(std::make_unique<PhGpuServer>(config));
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
  registerSubsystem(std::make_unique<PhMlServer>());
  registerSubsystem(std::make_unique<PhSceneServer>(config));
  registerSubsystem(std::make_unique<PhOutputServer>());
  registerSubsystem(std::make_unique<PhScriptingServer>());
  registerSubsystem(std::make_unique<PhConsoleServer>());
  registerSubsystem(std::make_unique<PhAiServer>());
  registerSubsystem(std::make_unique<PhMcpServer>());

  auto &plugins = getSubsystem<PhPluginServer>();
  auto &settings = getSubsystem<PhSettingsServer>();

  // Settings before plugins, out of the ordered pass below: which plugins load
  // is itself a setting, and the sections that answer it are engine-owned, so
  // they are readable without any plugin. Its initialize() is idempotent, so
  // the pass reaching it again costs nothing.
  if (!settings.initialize()) {
    finalize();
    return false;
  }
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
  plugins.discoverPlugins("exe://plugins");
  plugins.discoverPlugins("user://plugins");
  plugins.loadDiscoveredPlugins();

  // The sections those plugins just registered, and their stored values.
  settings.discoverSections();
  settings.loadScope(PhSettingsScope::User);

  for (auto &entry : _impl->subsystems) {
    if (!entry.subsystem->initialize()) {
      PH_LOG_ERROR("PhEngine: {} did not initialize", entry.type->name());
      finalize();
      return false;
    }
  }
  // From here on a subsystem registered (by a plugin) comes up as it arrives.
  _impl->initialized = true;

  // Phase B: plugins go last, so one registering into a server (a physics
  // provider, a script language) always finds that server initialized.
  plugins.initializePlugins();

  PH_LOG_INFO("PhEngine initialized (SIMD: {})", phSimdTarget());
  return true;
}

void PhEngine::finalize() {
  if (!_impl || (!_impl->initialized && _impl->subsystems.empty()))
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
  if (auto *os = findSubsystem<PhOutputServer>())
    os->clear();

  if (auto *ss = findSubsystem<PhSceneServer>()) {
    ss->shutdownAllRuntimes();
    ss->unloadAllScenes();
  }

  // Mirror of Phase B: plugins hand back what they registered -- their own
  // subsystems included -- before the servers holding it are torn down. The
  // libraries stay mapped until PhPluginServer itself finalizes, which comes
  // last below.
  if (auto *ps = findSubsystem<PhPluginServer>())
    ps->finalizePlugins();

  _impl->initialized = false;
  while (!_impl->subsystems.empty()) {
    Impl::destroy(_impl->subsystems.back());
    _impl->subsystems.pop_back();
  }

  if (wasInitialized) {
    SDL_Quit();
    PhLog::finalize();
  }
}

size_t PhEngine::slotOf(const std::type_info &type) {
  auto &table = slotTable();
  const std::lock_guard lock(table.mutex);
  const auto [it, added] =
      table.slots.try_emplace(std::type_index(type), table.slots.size());
  if (it->second >= kSlotCount) {
    PH_LOG_CRITICAL("PhEngine: more than {} subsystem types", kSlotCount);
    std::abort();
  }
  return it->second;
}

PhSubsystem *PhEngine::subsystemAt(size_t slot) const {
  return g_subsystems[slot].load(std::memory_order_acquire);
}

void PhEngine::missingSubsystem(const std::type_info &type) {
  PH_LOG_CRITICAL("PhEngine: no {} -- getSubsystem() is for code that runs "
                  "inside an initialized engine; findSubsystem() may be null",
                  type.name());
  std::abort();
}

bool PhEngine::add(const std::type_info &type,
                   std::unique_ptr<PhSubsystem> subsystem) {
  if (!_impl || !subsystem)
    return false;
  const size_t slot = slotOf(type);
  auto it = std::ranges::find(_impl->subsystems, slot, &Impl::Entry::slot);
  if (it != _impl->subsystems.end()) {
    // Swapping one out from under a running engine would leave whoever holds
    // it with a destroyed object.
    if (_impl->initialized) {
      PH_LOG_ERROR("PhEngine: {} is already registered", type.name());
      return false;
    }
    it->subsystem = std::move(subsystem);
    g_subsystems[slot].store(it->subsystem.get(), std::memory_order_release);
    return true;
  }
  if (_impl->initialized && !subsystem->initialize()) {
    PH_LOG_ERROR("PhEngine: {} did not initialize", type.name());
    return false;
  }
  g_subsystems[slot].store(subsystem.get(), std::memory_order_release);
  _impl->subsystems.push_back(
      {&type, slot, std::move(subsystem), PhProvided::current()});
  return true;
}

void PhEngine::removeSubsystemsOf(const std::string &pluginId) {
  if (!_impl || pluginId.empty())
    return;
  auto &subsystems = _impl->subsystems;
  for (auto it = subsystems.rbegin(); it != subsystems.rend();) {
    if (it->plugin != pluginId) {
      ++it;
      continue;
    }
    Impl::destroy(*it);
    it = std::make_reverse_iterator(subsystems.erase(std::next(it).base()));
  }
}

bool PhEngine::isInitialized() const { return _impl && _impl->initialized; }

const PhEngineConfig &PhEngine::getConfig() const { return _impl->config; }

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
  getSubsystem<PhInputServer>().update();
  getSubsystem<PhResourceServer>().processRuntimeSafePoint();
  getSubsystem<PhSceneServer>().updateRuntimes();
  // Which scene draws with which one's pictures, worked out again whenever a
  // scene has published something new. Here because it looks inside
  // materials, and those are edited on this thread.
  PhSceneBoard::refreshDependencies();
  // Present canvas outputs on the main thread (SDL window requirement).
  getSubsystem<PhOutputServer>().present();
  // Drain main-thread thumbnail jobs (GPU renders of shared resources).
  getSubsystem<PhPreviewServer>().update();
  // Which assets now need saving, for whoever shows it.
  getSubsystem<PhAssetServer>().update();
}

std::vector<std::string> PhEngine::getSubsystemTypeNames() const {
  std::vector<std::string> names;
  if (!_impl)
    return names;
  // An unreflected one is listed by its C++ name, which resolves to nothing:
  // it cannot be reached by name, and that should show.
  for (const auto &entry : _impl->subsystems) {
    PhTypeInfo *type = PhTypeRegistry::getType(entry.type);
    names.push_back(type ? type->getName() : std::string(entry.type->name()));
  }
  std::ranges::sort(names);
  return names;
}

PhVariant PhEngine::getSubsystem(const std::string &typeName) const {
  PhTypeInfo *typeInfo = PhTypeRegistry::getTypeByName(typeName);
  if (!typeInfo || !_impl)
    return {};
  const auto it =
      std::ranges::find_if(_impl->subsystems, [&](const Impl::Entry &entry) {
        return std::type_index(*entry.type) == typeInfo->getTypeIndex();
      });
  if (it == _impl->subsystems.end())
    return {};
  // The most-derived address: a reflected accessor casts down from it.
  return PhVariant::fromRawPtr(dynamic_cast<void *>(it->subsystem.get()),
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
  if (auto *settings = findSubsystem<PhSettingsServer>())
    settings->loadScope(PhSettingsScope::Project);

  if (auto *as = findSubsystem<PhAssetServer>()) {
    // The project open until now goes first, or it would be saved into this
    // one.
    as->unloadProjectAssets();
    as->scanDirectory(assetsRoot);
    if (auto *rs = findSubsystem<PhResourceServer>())
      as->preloadAll();
  }

  _impl->projectRoot = PhFilePath::toUtf8(projectDir);
  _impl->projectFile = project;

  // The project's script classes become types now, so they are offered
  // everywhere a native component is. Nothing is executed by describing them.
  if (auto *scripting = findSubsystem<PhScriptingServer>())
    scripting->discoverProjectScripts();

  return true;
}

bool PhEngine::save(const std::string &phantomTomlPath) const {
  const fs::path projectDir =
      fs::absolute(PhFile::resolvePath(phantomTomlPath)).parent_path();
  PhFilePath::setProjectRoot(projectDir);

  if (auto *settings = findSubsystem<PhSettingsServer>())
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
      .params({"config"})
      .meta(PhMeta::Internal, true)
      .method("getConfig", &PhEngine::getConfig)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "What the engine was started with: this machine's settings "
            "folder, plugins held back, and whether there is a display and a "
            "GPU.")
      .method("finalize", &PhEngine::finalize)
      .meta(PhMeta::Internal, true)
      .method("update", &PhEngine::update)
      .meta(PhMeta::Internal, true)
      .method("isInitialized", &PhEngine::isInitialized)
      .meta(PhMeta::ReadOnly, true)
      .method("getProjectName", &PhEngine::getProjectName)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The name the open project declares; empty when none is open.")
      .method("getProjectRoot", &PhEngine::getProjectRoot)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The folder of the open project (where phantom.toml is); empty "
            "when none is open.")
      .method("getSubsystemTypeNames", &PhEngine::getSubsystemTypeNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The subsystems running, by name: the engine's own and those "
            "plugins brought.")
      .method("getSubsystem",
              static_cast<PhVariant (PhEngine::*)(const std::string &) const>(
                  &PhEngine::getSubsystem))
      .params({"typeName"})
      .meta(PhMeta::ReadOnly, true)
      // What it hands back is the subsystem the name picks out. The signature
      // can only say PhVariant, so without this a script author gets no
      // completion on the result and no idea which names are valid.
      .meta(PhMeta::ReturnsTypeNamedBy, "Subsystem")
      .type_meta("version", 1.0)
      .type_meta(PhMeta::Description, "Core engine singleton");
}
