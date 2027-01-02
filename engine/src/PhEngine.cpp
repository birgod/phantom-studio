#include "PhEngine.hpp"

#include "ai/PhAiServer.hpp"
#include "ai/PhMcpServer.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetSourceServer.hpp"
#include "asset/preview/PhPreviewServer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/plugin/PhAudioPluginServer.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhProvided.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhSubsystem.hpp"
#include "cv/PhFlowModel.hpp"
#include "device/webcamera/PhWebCameraDevices.hpp"
#include "event/PhEventServer.hpp"
#include "gpu/PhGpuServer.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "input/PhInputServer.hpp"
#include "kinematics/PhKinematicsProvider.hpp"
#include "ml/PhMlBackend.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhShowGroupServer.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhThread.hpp"
#include "output/PhMovieRenderServer.hpp"
#include "output/PhOutputServer.hpp"
#include "plugin/PhExportedApp.hpp"
#include "plugin/PhPluginServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/PhDropServer.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/prefab/PhPartLibrary.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "scripting/PhScriptPackageServer.hpp"
#include "scripting/PhScriptingServer.hpp"
#include "serial/PhSerialServer.hpp"
#include "settings/PhSettingsServer.hpp"
#include "simd/PhSimd.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include <SDL3/SDL.h>

namespace {

// Slots are handed out per type for the life of the process and never reused,
// so a slot a module cached (PhEngine::findSubsystem) stays the type's even
// across a plugin being unloaded and loaded again.
constexpr size_t kSlotCount = 256;

struct SlotTable {
  std::mutex mutex;
  // By name: a plugin's type_info goes with the plugin.
  std::unordered_map<std::string, size_t> slots;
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

  std::unique_ptr<PhProject> project;
  PhSignal<PhProjectEvent> projectClosing;
  PhSignal<PhProjectEvent> projectOpened;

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

PhEngine &PhEngine::instance() {
  static PhEngine instance;
  return instance;
}

PhEngine::PhEngine() : _impl(std::make_unique<Impl>()) {}

PhEngine::~PhEngine() { finalize(); }

bool PhEngine::initialize(const PhEngineConfig &config) {
  if (const PhEngineState state = _state.load();
      state != PhEngineState::Stopped)
    return state == PhEngineState::Running;
  _state.store(PhEngineState::Starting);
  _impl->config = config;

  if (!config.userDir.empty()) {
    const auto dir =
        std::filesystem::absolute(PhFilePath::fromUtf8(config.userDir));
    PhFilePath::setUserRoot(dir);
    PhFilePath::setCacheRoot(dir / "cache");
  }
  PhLog::initialize(
      PhFilePath::toUtf8(PhFilePath::localRoot() / "logs" / "phantom.log"));
  PH_LOG_INFO("PhEngine initializing");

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
  // quit().
  // An application of its own is its windows, as any other program is.
  const bool isApplication = !config.application.empty();
  SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, isApplication ? "1" : "0");
  if (isApplication)
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_NAME_STRING,
                               config.application.c_str());
  if (!config.applicationId.empty())
    SDL_SetAppMetadataProperty(SDL_PROP_APP_METADATA_IDENTIFIER_STRING,
                               config.applicationId.c_str());

  // What an input method makes of the keys is drawn by the text field it is
  // typed into (PhTextFieldLayerComponent), not in a box over the show; its
  // choices are the system's to show.
  SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "composition");

  initializeSdl(config.display);

  // The order they come up in, and the reverse of the order they go down.
  // Plugins first: the libraries stay mapped until everything they made has
  // been destroyed by the servers after them. Settings right after, so every
  // server may read its section while initializing.
  registerSubsystem(std::make_unique<PhPluginServer>(config));
  registerSubsystem(std::make_unique<PhSettingsServer>());
  // Before every server that keeps something of a provider's.
  registerSubsystem(std::make_unique<PhProviderServer>());
  registerSubsystem(std::make_unique<PhEventServer>());
  registerSubsystem(std::make_unique<PhInputServer>());
  registerSubsystem(std::make_unique<PhCommandServer>());
  registerSubsystem(std::make_unique<PhNetworkServer>());
  registerSubsystem(std::make_unique<PhSerialServer>());
  registerSubsystem(std::make_unique<PhGpuServer>(config));
  registerSubsystem(std::make_unique<PhAudioServer>());
  registerSubsystem(std::make_unique<PhAudioPluginServer>());
  registerSubsystem(std::make_unique<PhResourceServer>());
  registerSubsystem(std::make_unique<PhAssetServer>());
  registerSubsystem(std::make_unique<PhAssetSourceServer>());
  registerSubsystem(std::make_unique<PhDropServer>());
  registerSubsystem(std::make_unique<PhPreviewServer>());
  registerSubsystem(std::make_unique<PhPrefabServer>());
  registerSubsystem(std::make_unique<PhPartLibrary>());
  registerSubsystem(std::make_unique<PhSceneServer>(config));
  registerSubsystem(std::make_unique<PhSceneDirector>());
  registerSubsystem(std::make_unique<PhGraphRunServer>());
  registerSubsystem(std::make_unique<PhOutputServer>());
  registerSubsystem(std::make_unique<PhMovieRenderServer>());
  // After what it tells the others of.
  registerSubsystem(std::make_unique<PhShowGroupServer>());
  registerSubsystem(std::make_unique<PhScriptingServer>());
  registerSubsystem(std::make_unique<PhScriptPackageServer>());
  registerSubsystem(std::make_unique<PhAiServer>());
  registerSubsystem(std::make_unique<PhMcpServer>());

  auto &plugins = getSubsystem<PhPluginServer>();
  auto &settings = getSubsystem<PhSettingsServer>();

  // Settings before plugins, out of the ordered pass below: which plugins load
  // is itself a setting, and the sections that answer it are engine-owned, so
  // they are readable without any plugin. Its initialize() is idempotent, so
  // the pass reaching it again costs nothing.
  if (isApplication)
    settings.setUserDefaults(std::string(PhFilePath::ExePrefix) +
                             PhExportedApp::kUserDefaults);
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
  if (!isApplication) {
    plugins.applyPendingInstalls();
    plugins.discoverPlugins("local://plugins");
  }
  plugins.loadDiscoveredPlugins();

  // The sections those plugins just registered, with their stored values.
  settings.discoverSections();

  for (auto &entry : _impl->subsystems) {
    if (!entry.subsystem->initialize()) {
      PH_LOG_ERROR("PhEngine: {} did not initialize", entry.type->name());
      finalize();
      return false;
    }
  }
  // From here on a subsystem registered (by a plugin) comes up as it arrives.
  _impl->initialized = true;

  // Before any scene is read that refers to it.
  PhPbrMaterial3dResource::plain();

  // The engine's own providers, ahead of any plugin's.
  auto &providers = getSubsystem<PhProviderServer>();
  providers.add(phCreateBuiltinMlBackend());
  providers.add(phCreateDlsKinematicsProvider());
  providers.setDefault(std::string(PhKinematicsProvider::kKind), "dls");
  providers.add(phCreateModelFlowProvider());

  // Phase B: plugins go last, so one registering into a server (a physics
  // provider, a script language) always finds that server initialized.
  plugins.initializePlugins();

  PH_LOG_INFO("PhEngine initialized (SIMD: {})", phSimdTarget());
  // Unless quit() came while it was starting: that still holds.
  PhEngineState starting = PhEngineState::Starting;
  _state.compare_exchange_strong(starting, PhEngineState::Running);
  return true;
}

void PhEngine::finalize() {
  if (!_impl || (!_impl->initialized && _impl->subsystems.empty())) {
    _state.store(PhEngineState::Stopped);
    return;
  }
  _state.store(PhEngineState::Quitting);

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

  if (auto *director = findSubsystem<PhSceneDirector>())
    director->clear();
  if (auto *ss = findSubsystem<PhSceneServer>()) {
    ss->shutdownAllRuntimes();
    ss->unloadAllScenes();
  }

  // And the runs: their nodes may be a plugin's.
  if (auto *ws = findSubsystem<PhGraphRunServer>())
    ws->clear();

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
  _impl->project.reset();

  if (wasInitialized) {
    SDL_Quit();
    PhLog::finalize();
  }
  _state.store(PhEngineState::Stopped);
}

size_t PhEngine::slotOf(const std::type_info &type) {
  auto &table = slotTable();
  const std::lock_guard lock(table.mutex);
  const auto [it, added] =
      table.slots.try_emplace(type.name(), table.slots.size());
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

PhEngineState PhEngine::state() const { return _state.load(); }

const PhEngineConfig &PhEngine::config() const { return _impl->config; }

void PhEngine::post(std::function<void()> task) {
  if (!_impl || !task)
    return;
  {
    const std::lock_guard lock(_impl->postedMutex);
    _impl->posted.push_back(std::move(task));
  }
  wake();
}

// A signal handler may change it.
static_assert(std::atomic<PhEngineState>::is_always_lock_free);

namespace {
// The longest run() sleeps: how late it sees a quit asked from a signal.
constexpr auto kIdleWait = std::chrono::milliseconds(100);
// How often it steps while something has to be polled.
constexpr auto kPollWait = std::chrono::milliseconds(1);
// Between two while an audio plugin's window is open: it draws from there.
constexpr auto kWindowWait = std::chrono::milliseconds(15);

struct MainLoopWake {
  std::mutex mutex;
  std::condition_variable woke;
  std::atomic<bool> woken{false};
  // Sleeping in SDL rather than on `woke`: a wake has to be an SDL event.
  std::atomic<bool> inSdlWait{false};
  std::atomic<uint32_t> sdlEvent{0};
  // setWakeHandler(); under `mutex`.
  std::function<void()> handler;
};

// Immortal: woken by threads that may outlive the statics.
MainLoopWake &mainLoopWake() {
  static auto *wake = new MainLoopWake;
  return *wake;
}

bool sdlHasWindows() {
  int count = 0;
  SDL_Window **windows = SDL_GetWindows(&count);
  SDL_free(windows);
  return count > 0;
}

// Until wake(), `wait`, or the engine stops running. With a window, SDL waits
// on the window system too, so its input wakes the loop the moment it comes;
// without one SDL only polls, and the loop waits on its own.
void sleepUntilWoken(const PhEngine &engine, std::chrono::milliseconds wait) {
  auto &w = mainLoopWake();
  if (SDL_WasInit(SDL_INIT_EVENTS) && sdlHasWindows()) {
    if (w.sdlEvent.load() == 0)
      w.sdlEvent.store(SDL_RegisterEvents(1));
    // ⚠️ Set before woken is read, as wake() sets woken before it reads this:
    // one of the two sees the other, so no wake falls between.
    w.inSdlWait.store(true);
    if (!w.woken.load() && engine.state() == PhEngineState::Running)
      SDL_WaitEventTimeout(nullptr, static_cast<Sint32>(wait.count()));
    w.inSdlWait.store(false);
    return;
  }
  std::unique_lock lock(w.mutex);
  w.woke.wait_for(lock, wait, [&] {
    return w.woken.load() || engine.state() != PhEngineState::Running;
  });
}
} // namespace

void PhEngine::wake() {
  auto &w = mainLoopWake();
  if (w.woken.exchange(true))
    return;
  {
    // Between the sleeper's look at woken and its wait, or this would be lost.
    const std::lock_guard lock(w.mutex);
    if (w.handler)
      w.handler();
  }
  w.woke.notify_one();
  if (w.inSdlWait.load())
    if (const uint32_t type = w.sdlEvent.load(); type != 0) {
      SDL_Event event{};
      event.type = type;
      SDL_PushEvent(&event);
    }
}

void PhEngine::quit() {
  PhEngineState state = _state.load();
  while (
      (state == PhEngineState::Starting || state == PhEngineState::Running) &&
      !_state.compare_exchange_weak(state, PhEngineState::Quitting)) {
  }
}

void PhEngine::setWakeHandler(std::function<void()> handler) {
  auto &w = mainLoopWake();
  const std::lock_guard lock(w.mutex);
  w.handler = std::move(handler);
}

std::chrono::milliseconds PhEngine::updateInterval() const {
  const bool polled = _impl && _impl->initialized &&
                      (getSubsystem<PhSceneServer>().stepsRuntimes() ||
                       getSubsystem<PhInputServer>().hasGamepads());
  if (polled)
    return kPollWait;
  return _impl && _impl->initialized &&
                 (getSubsystem<PhAudioPluginServer>().isBusy() ||
                  getSubsystem<PhSceneDirector>().isBusy())
             ? kWindowWait
             : kIdleWait;
}

void PhEngine::run() {
  while (state() == PhEngineState::Running) {
    update();
    sleepUntilWoken(*this, updateInterval());
  }
}

void PhEngine::update() {
  // Before the step, so a wake during it is heard: run() steps again instead
  // of sleeping, and the wake handler is called again.
  mainLoopWake().woken.store(false);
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
  PhWebCameraDevices::update();
  getSubsystem<PhResourceServer>().processQueuedReloads();
  getSubsystem<PhResourceServer>().keepWithinBudget();
  // Before the scenes, which may want a plugin that was found just now.
  getSubsystem<PhAudioPluginServer>().update();
  getSubsystem<PhShowGroupServer>().update();
  getSubsystem<PhPrefabServer>().update();
  // Before they step: what it starts makes its first step in this update.
  getSubsystem<PhSceneDirector>().update();
  getSubsystem<PhSceneServer>().updateRuntimes();
  getSubsystem<PhGraphRunServer>().update();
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

std::vector<std::string> PhEngine::subsystemTypeNames() const {
  std::vector<std::string> names;
  if (!_impl)
    return names;
  // An unreflected one is listed by its C++ name, which resolves to nothing:
  // it cannot be reached by name, and that should show.
  for (const auto &entry : _impl->subsystems) {
    PhTypeInfo *type = PhTypeRegistry::findType(entry.type);
    names.push_back(type ? type->name() : std::string(entry.type->name()));
  }
  std::ranges::sort(names);
  return names;
}

PhVariant PhEngine::getSubsystem(const std::string &typeName) const {
  PhTypeInfo *typeInfo = PhTypeRegistry::findType(typeName);
  if (!typeInfo || !_impl)
    return {};
  const auto it =
      std::ranges::find_if(_impl->subsystems, [&](const Impl::Entry &entry) {
        return std::type_index(*entry.type) == typeInfo->typeIndex();
      });
  if (it == _impl->subsystems.end())
    return {};
  // The most-derived address: a reflected accessor casts down from it.
  return PhVariant::fromRawPtr(dynamic_cast<void *>(it->subsystem.get()),
                               &typeInfo->typeInfo());
}

PhProject *PhEngine::openProject(const std::string &folderOrFile,
                                 PhUnsavedChanges unsaved) {
  if (!_impl || !_impl->initialized) {
    PH_LOG_ERROR("PhEngine: a project opens in a started engine");
    return nullptr;
  }
  auto project = std::make_unique<PhProject>();
  if (!project->read(folderOrFile))
    return nullptr;
  if (_impl->project) {
    settleUnsavedChanges(unsaved);
    closeOpenProject();
  }

  // The roots move only now that there is a project to move them to.
  PhFilePath::setProjectRoot(PhFilePath::fromUtf8(project->root()));
  PhFilePath::setAssetsRoot(PhFilePath::fromUtf8(project->assetsRoot()));

  _impl->project = std::move(project);

  // Project settings only become readable now; the User scope was already
  // applied when the settings server initialized.
  getSubsystem<PhSettingsServer>().loadScope(PhSettingsScope::Project);
  // What it uses and did not have: before the assets, some of which may be in
  // a plugin's formats. And what it does not use goes, now that nothing of the
  // last project is left and nothing of this one is there yet.
  getSubsystem<PhPluginServer>().applyProjectSettings();

  auto &assets = getSubsystem<PhAssetServer>();
  assets.scanDirectory(_impl->project->assetsRoot());
  assets.preloadAll();

  // The project's script classes become types now, so they are offered
  // everywhere a native component is. Nothing is executed by describing them.
  getSubsystem<PhScriptingServer>().discoverProjectScripts();

  _impl->projectOpened.notify({_impl->project->name(), _impl->project->root()});
  return _impl->project.get();
}

bool PhEngine::closeProject(PhUnsavedChanges unsaved) {
  if (!_impl || !_impl->project)
    return false;
  settleUnsavedChanges(unsaved);
  closeOpenProject();
  // As before any project was open: the roots back where the engine started.
  PhFilePath::setProjectRoot({});
  PhFilePath::setAssetsRoot({});
  getSubsystem<PhSettingsServer>().loadScope(PhSettingsScope::Project);
  getSubsystem<PhScriptingServer>().discoverProjectScripts();
  return true;
}

void PhEngine::settleUnsavedChanges(PhUnsavedChanges unsaved) {
  if (unsaved == PhUnsavedChanges::Discard)
    return;
  auto &scenes = getSubsystem<PhSceneServer>();
  auto &assets = getSubsystem<PhAssetServer>();
  std::vector<std::string> paths = scenes.modifiedScenes();
  std::ranges::copy(assets.modifiedAssets(), std::back_inserter(paths));
  if (paths.empty())
    return;
  const auto named = [&] {
    std::string list;
    for (const auto &path : paths)
      list += (list.empty() ? "" : ", ") + PhFilePath::shorten(path);
    return list;
  };
  if (unsaved == PhUnsavedChanges::Refuse)
    throw std::runtime_error("the project has unsaved changes (" + named() +
                             "): save them first, or say Save or Discard");
  std::vector<std::string> failed;
  for (const auto &path : scenes.modifiedScenes())
    if (!scenes.saveSceneAsset(path))
      failed.push_back(path);
  assets.saveAssets();
  std::ranges::copy(assets.modifiedAssets(), std::back_inserter(failed));
  if (!failed.empty()) {
    paths = std::move(failed);
    throw std::runtime_error("could not save " + named());
  }
}

void PhEngine::closeOpenProject() {
  const PhProjectEvent event{_impl->project->name(), _impl->project->root()};
  _impl->projectClosing.notify(event);
  // Scenes before their assets: a scene still running holds what it draws.
  getSubsystem<PhSceneDirector>().clear();
  getSubsystem<PhSceneServer>().closeAllScenes();
  getSubsystem<PhGraphRunServer>().clear();
  getSubsystem<PhPrefabServer>().clear();
  // The project's assets go before another's are found, or they would be
  // saved into it.
  getSubsystem<PhAssetServer>().unloadProjectAssets();
  _impl->project.reset();
}

PhProject *PhEngine::project() const {
  return _impl ? _impl->project.get() : nullptr;
}

std::string PhEngine::createProject(const std::string &folder,
                                    const std::string &name,
                                    const std::string &templateId) {
  std::string error;
  if (!PhProject::create(folder, name, templateId, &error))
    throw std::runtime_error(error);
  // As opening it will name it.
  PhProject made;
  made.read(folder);
  return made.root();
}

std::vector<PhProjectTemplate> PhEngine::projectTemplates() const {
  return PhProject::templates();
}

std::vector<PhRecentProject> PhEngine::recentProjects() const {
  return PhRecentProjects::list();
}

bool PhEngine::hasUnsavedChanges() const {
  if (!project())
    return false;
  return !getSubsystem<PhSceneServer>().modifiedScenes().empty() ||
         !getSubsystem<PhAssetServer>().modifiedAssets().empty();
}

PhSignal<PhProjectEvent> &PhEngine::projectClosing() {
  return _impl->projectClosing;
}

PhSignal<PhProjectEvent> &PhEngine::projectOpened() {
  return _impl->projectOpened;
}

PH_REGISTRATION {
  PhEnum<PhEngineState>("EngineState")
      .module("Core")
      .value("Stopped", PhEngineState::Stopped)
      .value("Starting", PhEngineState::Starting)
      .value("Running", PhEngineState::Running)
      .value("Quitting", PhEngineState::Quitting);

  // No module, and the source layout says why: this file is engine/src/, not
  // engine/src/core/. It is the thing the modules hang off rather than one of
  // them, so a script reaches it as PhEngine.PhEngine -- the one name that
  // needs no module to say where it came from.
  PhType<PhEngine>("Engine")
      .singletonInstance(&PhEngine::instance)
      .method("initialize", &PhEngine::initialize)
      .params({"config"})
      .meta(PhMeta::Internal)
      .method("config", &PhEngine::config)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What the engine was started with: this machine's settings "
            "folder, plugins held back, and whether there is a display and a "
            "GPU.")
      .method("finalize", &PhEngine::finalize)
      .meta(PhMeta::Internal)
      .method("update", &PhEngine::update)
      .meta(PhMeta::Internal)
      .method("state", &PhEngine::state)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Stopped, Starting (plugins loading), Running, or Quitting (asked "
            "to stop, or going down).")
      .method("project", &PhEngine::project)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The project open (its name, folder and assets folder); null "
            "while none is.")
      .signal("projectClosing", &PhEngine::projectClosing)
      .signal("projectOpened", &PhEngine::projectOpened)
      .method("openProject", &PhEngine::openProject)
      .params({"folderOrFile", "unsaved"})
      .meta(PhMeta::ChangesProject)
      .meta(PhMeta::Description,
            "Opens the project in this folder (or its phantom.toml), closing "
            "the one open. unsaved says what becomes of its unsaved changes: "
            "Refuse fails naming them, Save writes them, Discard drops them "
            "(hasUnsavedChanges tells whether there are any). Null when "
            "there is no project there.")
      .method("closeProject", &PhEngine::closeProject)
      .params({"unsaved"})
      .meta(PhMeta::ChangesProject)
      .meta(PhMeta::Description,
            "Closes the project open, its scenes with it; unsaved as for "
            "openProject. False when none is open.")
      .method("createProject", &PhEngine::createProject)
      .params({"folder", "name", "templateId"})
      .meta(PhMeta::ChangesProject)
      .meta(PhMeta::Description,
            "Makes folder a new project (made if it is not there, and the "
            "project's own: not the one that projects are kept in) from a "
            "template (projectTemplates; empty for none) and returns its "
            "root. It is not opened: openProject does that. Fails when the "
            "folder already holds a project.")
      .method("projectTemplates", &PhEngine::projectTemplates)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What createProject can start from: the empty project, the "
            "engine's templates and those of the plugins loaded.")
      .method("recentProjects", &PhEngine::recentProjects)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The projects opened in the editor, latest first, and whether "
            "each is still there.")
      .method("hasUnsavedChanges", &PhEngine::hasUnsavedChanges)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Whether an open scene or an asset of the project holds what its "
            "file does not: what closing it now would lose.")
      .method("subsystemTypeNames", &PhEngine::subsystemTypeNames)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The subsystems running, by name: the engine's own and those "
            "plugins brought.")
      .method<PhVariant(const std::string &) const>("getSubsystem",
                                                    &PhEngine::getSubsystem)
      .params({"typeName"})
      .meta(PhMeta::ReadOnly)
      // What it hands back is the subsystem the name picks out. The signature
      // can only say PhVariant, so without this a script author gets no
      // completion on the result and no idea which names are valid.
      .meta(PhMeta::ReturnsTypeNamedBy, "Subsystem")
      .typeMeta(PhMeta::Description, "Core engine singleton");
}
