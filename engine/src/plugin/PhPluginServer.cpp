#include "plugin/PhPluginServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhLog.hpp"
#include "core/PhProvided.hpp"
#include "core/PhProviderServer.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPlugin.hpp"
#include "plugin/PhPluginArchive.hpp"
#include "plugin/PhPluginSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "settings/PhSettingsServer.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <SDL3/SDL.h>
#include <toml++/toml.hpp>

#ifdef PH_PLATFORM_WINDOWS
#include <windows.h>
#else
#include <cerrno>
#include <csignal>

#include <unistd.h>
#endif
#ifdef PH_PLATFORM_LINUX
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

extern "C" {
typedef const PhPluginAbi *(*PluginAbiFunc)();
typedef PhPlugin *(*CreatePluginFunc)();
typedef void (*DestroyPluginFunc)(PhPlugin *);
}

namespace {

// Windows has no RPATH: a plugin's bundled dependencies are only found if the
// bundle's binary directory is one of the process's DLL search directories.
// SetDefaultDllDirectories opts the whole process into the safe search order,
// which is what makes AddDllDirectory take effect for plain LoadLibrary calls.
// Elsewhere $ORIGIN / @loader_path already cover it and this is a no-op.
void addLibrarySearchPath([[maybe_unused]] const fs::path &directory) {
#ifdef PH_PLATFORM_WINDOWS
  static const bool safeSearchOrder =
      SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) != 0;
  if (safeSearchOrder)
    AddDllDirectory(directory.wstring().c_str());
#endif
}

// Whether the process already holds a library by this file name. A bundle names
// its vendored copies by their soname / DLL name, so a match is the same
// library, there because the host links it or another plugin brought it.
//
// ⚠️ Preloading by absolute path would map a second copy beside it: the loader
// reuses a loaded library only when asked by name, never for a path to another
// file. Two copies have two sets of globals; MuJoCo 4 registers its decoders
// when it is mapped, and the second copy registering into the first one's table
// ended the process. Not answered on macOS, where an image is known by its
// install name rather than its file name.
bool alreadyMapped([[maybe_unused]] const fs::path &fileName) {
#if defined(PH_PLATFORM_WINDOWS)
  return GetModuleHandleW(fileName.wstring().c_str()) != nullptr;
#elif defined(PH_PLATFORM_LINUX)
  void *handle = dlopen(fileName.c_str(), RTLD_LAZY | RTLD_NOLOAD);
  if (handle)
    dlclose(handle);
  return handle != nullptr;
#else
  return false;
#endif
}

long currentProcessId() {
#ifdef PH_PLATFORM_WINDOWS
  return static_cast<long>(GetCurrentProcessId());
#else
  return static_cast<long>(::getpid());
#endif
}

// Whether that process is still on this machine. A pid nobody answers for is
// the only thing that makes a leftover marker evidence.
bool isProcessRunning(long pid) {
#ifdef PH_PLATFORM_WINDOWS
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (!process)
    return false;
  const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
  CloseHandle(process);
  return running;
#else
  // EPERM means it is there and belongs to someone else.
  return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

// One file per plugin, written just before its library is mapped and removed
// once that returned. A file still there after the process that wrote it is
// gone means it died in between -- the one failure a plugin system cannot
// report on its own, because nothing of ours runs afterwards.
//
// The markers sit under a directory named for that process, and a run only
// reads another process's directory once that process is gone. The cache is
// shared by every engine in this account: a parallel test run maps the same
// plugins at the same moment, and reading a live process's marker as evidence
// hands a strike to a plugin that is loading perfectly well.
fs::path loadMarkerDirectory(long pid) {
  return PhFilePath::resolve("cache://plugins/loading") /
         PhFilePath::fromUtf8(std::to_string(pid));
}

fs::path loadMarkerPath(const std::string &id) {
  return loadMarkerDirectory(currentProcessId()) / PhFilePath::fromUtf8(id);
}

// A plugin that left a marker once, but has not been held back yet.
//
// One marker is not proof of a bad plugin: the process being killed during
// startup -- a task manager, an OOM, a power cut -- leaves one for whichever
// plugin happened to be loading. Only a second consecutive failure is evidence
// about the plugin rather than about the machine.
fs::path suspectPath(const std::string &id) {
  return PhFilePath::resolve("cache://plugins/suspect") /
         PhFilePath::fromUtf8(id);
}

std::string describeDependency(const PhPluginDependency &dependency) {
  std::string text = dependency.id;
  if (!dependency.version.empty())
    text += " " + dependency.version;
  if (dependency.link)
    text += " (linked)";
  else if (dependency.optional)
    text += " (optional)";
  return text;
}

} // namespace

struct PhPluginServer::Impl {
  // Recovery: load nothing, or nothing of these.
  bool safeMode = false;
  std::unordered_set<std::string> disabledIds;
  struct Plugin {
    PhPluginManifest manifest;
    PhPluginInfo info;
    void *handle = nullptr;
    // Dependencies mapped before the module, in manifest order; released in
    // reverse.
    std::vector<void *> preloadHandles;
    std::shared_ptr<PhPlugin> instance;
    bool initialized = false;
  };

  // A vector, not a map: the order is the resolved dependency order, and the
  // reverse of it is the teardown order, so it has to be stable and observable.
  std::vector<Plugin> plugins;
  // Kept in step with `plugins` so plugins() can hand back a reference.
  std::vector<PhPluginInfo> infoView;
  // Reflected type name -> the plugin that registered it. Filled by comparing
  // the registry across each dlopen.
  std::unordered_map<std::string, std::string> typeOwners;

  static std::string idOf(const Plugin &plugin) { return plugin.info.id; }

  Plugin *find(const std::string &id) {
    auto it = std::ranges::find(plugins, id, idOf);
    return it != plugins.end() ? &*it : nullptr;
  }

  const Plugin *find(const std::string &id) const {
    auto it = std::ranges::find(plugins, id, idOf);
    return it != plugins.end() ? &*it : nullptr;
  }

  void refreshInfoView() {
    infoView.clear();
    infoView.reserve(plugins.size());
    for (const auto &plugin : plugins)
      infoView.push_back(plugin.info);
  }

  static void fail(Plugin &plugin, PhPluginState state, std::string message) {
    plugin.info.state = state;
    plugin.info.statusMessage = std::move(message);
    PH_LOG_WARN("PhPluginServer: {} unavailable -- {}", plugin.info.id,
                plugin.info.statusMessage);
  }

  // Drops the plugin instance before unmapping anything: the shared_ptr's
  // deleter calls destroyPlugin, which lives in the library being unmapped.
  static void release(Plugin &plugin) {
    // Its assets and its paths go first: nothing may keep resolving into a
    // bundle whose code is about to be unmapped.
    if (auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>())
      assets->unmountPluginAssets(plugin.info.id);
    PhFilePath::clearPluginRoot(plugin.info.id);
    // Codecs found by reflection are objects of this module's classes; they go
    // before its code does, or their destructors run in unmapped memory.
    PhRefreshCodecs();
    stopWorkers(plugin);

    // ⚠️ And so do its types. The registry is process-global and outlives every
    // plugin, but a PhTypeInfo is little more than pointers into the module
    // that registered it -- its constructor, its property accessors -- so an
    // entry left behind is a call into an unmapped library the next time
    // anything walks the registry.
    //
    // That was a real crash and not a theoretical one: a second
    // PhEngine::initialize() had PhSettingsServer walk the registry for
    // PhSettings subclasses and construct one, and seven plugins register a
    // settings section. The constructor it called had been unmapped by the
    // first finalize.
    for (const std::string &type : plugin.info.providedTypes)
      PhTypeRegistry::unregisterType(type);
    // Descriptors are cached by type name, and some of those names just stopped
    // being types.
    PhAssetTypes::invalidate();

    plugin.instance.reset();
    if (plugin.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(plugin.handle));
      plugin.handle = nullptr;
    }
    for (auto it = plugin.preloadHandles.rbegin();
         it != plugin.preloadHandles.rend(); ++it)
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(*it));
    plugin.preloadHandles.clear();
  }

  // A device or processor of its types runs the module's code on a thread of
  // its own. Those stop before the plugin finalizes (so none runs on while the
  // engine is taken down around it) and again before it is unmapped (one
  // enabled since).
  static void stopWorkers(const Plugin &plugin) {
    PhSensorSourceResource::stopWorkersOf([&](const PhTypeInfo *type) {
      return type &&
             std::ranges::find(plugin.info.providedTypes, type->getName()) !=
                 plugin.info.providedTypes.end();
    });
  }

  static void finalizeOne(Plugin &plugin) {
    if (!plugin.initialized)
      return;
    plugin.initialized = false;
    stopWorkers(plugin);
    // The subsystems and providers it registered from initialize() go first,
    // last made first: they are its code, and its finalize() may take down
    // what they use.
    auto &engine = PhEngine::getInstance();
    engine.removeSubsystemsOf(plugin.info.id);
    if (auto *providers = engine.findSubsystem<PhProviderServer>())
      providers->removeAllOf(plugin.info.id);
    if (plugin.instance)
      plugin.instance->finalize();
    if (plugin.info.state == PhPluginState::Active)
      plugin.info.state = PhPluginState::Loaded;
  }

  // Ids whose load marker survived the previous run.
  std::unordered_set<std::string> crashed;
  // Type -> plugin as remembered from earlier runs. Consulted only for types
  // no loaded plugin claims, so a live answer always wins over a stale one.
  std::unordered_map<std::string, std::string> rememberedTypeOwners;

  void loadTypeMemory();
  void saveTypeMemory() const;

  bool isEnabled(const std::string &id, bool defaultEnabled) const;
  void quarantineCrashedPlugins();
  void resolve();
  void order();
  bool map(Plugin &plugin);
};

// Project list first, then this machine's override. Two levels because the two
// answer different questions: what the team's project needs, and what actually
// works here (see PLUGIN_DESIGN.md).
bool PhPluginServer::Impl::isEnabled(const std::string &id,
                                     bool defaultEnabled) const {
  bool enabled = defaultEnabled;
  if (const auto *project = PhSettingsServer::section<PhPluginSettings>())
    enabled = !project->isDisabled(id);
  if (const auto *local = PhSettingsServer::section<PhLocalPluginSettings>()) {
    const int override = local->overrideFor(id);
    if (override != 0)
      enabled = override > 0;
  }
  return enabled;
}

// The type -> plugin map as earlier runs recorded it.
//
// Only ever written from a live registry diff, so an entry cannot claim a type
// the engine itself provides. Entries for plugins that have since been removed
// simply linger; they are hints, and a plugin registering the type again
// overwrites them.
void PhPluginServer::Impl::loadTypeMemory() {
  PhFile file(
      PhFilePath::toUtf8(PhFilePath::resolve("cache://plugins/types.toml")));
  if (!file.open(PhFile::ReadOnly | PhFile::Text))
    return;

  try {
    const auto table = toml::parse(file.readAll());
    if (const auto *types = table["types"].as_table())
      for (const auto &[type, owner] : *types)
        if (auto id = owner.value<std::string>())
          rememberedTypeOwners[std::string(type.str())] = *id;
  } catch (const std::exception &) {
    // A damaged cache costs a diagnosis, not a start.
  }
}

void PhPluginServer::Impl::saveTypeMemory() const {
  // What this run saw, laid over what earlier runs did: a plugin absent today
  // keeps its entry, which is the whole point.
  toml::table types;
  for (const auto &[type, owner] : rememberedTypeOwners)
    types.insert_or_assign(type, owner);
  for (const auto &[type, owner] : typeOwners)
    types.insert_or_assign(type, owner);
  if (types.empty())
    return;

  toml::table root;
  root.insert_or_assign("types", std::move(types));

  std::ostringstream text;
  text << root;

  const auto path = PhFilePath::resolve("cache://plugins/types.toml");
  std::error_code error;
  fs::create_directories(path.parent_path(), error);

  PhFile file(PhFilePath::toUtf8(path));
  if (file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text))
    file.write(text.str());
}

// A marker a finished process left behind means that run died while mapping
// that plugin. Held back and recorded, so the next start is not the same crash
// again; the panel offers to try it once more.
void PhPluginServer::Impl::quarantineCrashedPlugins() {
  std::error_code error;
  const auto directory = PhFilePath::resolve("cache://plugins/loading");
  fs::directory_iterator iterator(directory, error);
  if (error)
    return;

  auto *settings = PhSettingsServer::section<PhLocalPluginSettings>();
  bool recorded = false;

  for (const auto &run : fs::directory_iterator(directory, error)) {
    // Anything but a process directory is from an older layout; it says
    // nothing about any process, so it only has to stop piling up.
    if (!run.is_directory(error)) {
      fs::remove(run.path(), error);
      continue;
    }
    const std::string name = PhFilePath::toUtf8(run.path().filename());
    long pid = 0;
    const auto [end, parsed] =
        std::from_chars(name.data(), name.data() + name.size(), pid);
    // A run still going is mapping these right now -- not evidence.
    if (parsed != std::errc() || end != name.data() + name.size() ||
        isProcessRunning(pid))
      continue;

    for (const auto &entry : fs::directory_iterator(run.path(), error)) {
      const std::string id = PhFilePath::toUtf8(entry.path().filename());
      const auto suspect = suspectPath(id);

      // First strike: remembered, but the plugin still gets to run. A single
      // interrupted startup is far more often the machine than the plugin.
      if (!fs::exists(suspect, error)) {
        fs::create_directories(suspect.parent_path(), error);
        {
          std::ofstream(suspect) << id;
        }
        PH_LOG_WARN("PhPluginServer: {} did not finish loading last run -- "
                    "trying it once more",
                    id);
        continue;
      }

      // Second strike in a row: it is the plugin.
      fs::remove(suspect, error);
      crashed.insert(id);
      PH_LOG_WARN("PhPluginServer: {} failed to load twice running -- holding "
                  "it back",
                  id);
      if (settings && !settings->isQuarantined(id)) {
        settings->quarantined.push_back(id);
        recorded = true;
      }
    }
    fs::remove_all(run.path(), error);
  }

  if (recorded)
    if (auto *server =
            PhEngine::getInstance().findSubsystem<PhSettingsServer>())
      server->saveScope(PhSettingsScope::User);
}

// Settles every discovered plugin into a state. Anything that cannot run keeps
// its entry with the reason, so nothing disappears without an explanation.
void PhPluginServer::Impl::resolve() {
  const auto platform = PhPluginManifest::platformTag();
  const auto *localSettings =
      PhSettingsServer::section<PhLocalPluginSettings>();

  for (auto &plugin : plugins) {
    if (plugin.info.state != PhPluginState::Discovered)
      continue;

    // Recovery first: these answer to nothing else, because the whole point is
    // to start when the ordinary rules have led somewhere unstartable.
    if (safeMode) {
      plugin.info.enabled = false;
      plugin.info.state = PhPluginState::Disabled;
      plugin.info.statusMessage = "safe mode";
      continue;
    }
    if (disabledIds.contains(plugin.info.id)) {
      plugin.info.enabled = false;
      plugin.info.state = PhPluginState::Disabled;
      plugin.info.statusMessage = "disabled by PH_DISABLE_PLUGINS";
      continue;
    }
    if (crashed.contains(plugin.info.id) ||
        (localSettings && localSettings->isQuarantined(plugin.info.id))) {
      plugin.info.enabled = false;
      plugin.info.state = PhPluginState::Disabled;
      plugin.info.statusMessage = "held back after it failed to finish loading";
      // The one state nobody chose, and it lasts until someone clears it. Said
      // every start, because what it takes away -- a file format, a physics
      // backend -- goes missing somewhere far from here and says nothing.
      PH_LOG_WARN("PhPluginServer: {} is held back after failing to load twice "
                  "-- Settings > Plugins offers to try it again",
                  plugin.info.id);
      continue;
    }

    plugin.info.enabled =
        isEnabled(plugin.info.id, plugin.manifest.defaultEnabled);
    if (!plugin.info.enabled) {
      plugin.info.state = PhPluginState::Disabled;
      plugin.info.statusMessage = "turned off";
      continue;
    }

    if (!plugin.manifest.libraryFor(platform)) {
      fail(plugin, PhPluginState::Unsupported,
           std::format("ships no binary for {}", platform));
      continue;
    }

    // Cheap ABI check, straight from the manifest: refusing here means the
    // module is never mapped at all.
    if (!plugin.manifest.api.empty() &&
        plugin.manifest.api != std::to_string(PH_PLUGIN_ABI_EPOCH)) {
      fail(plugin, PhPluginState::Incompatible,
           std::format("built for plugin API {}, this engine is {}",
                       plugin.manifest.api, PH_PLUGIN_ABI_EPOCH));
    }
  }

  // Dependencies, to a fixed point: a plugin whose dependency turned out to be
  // unresolvable is unresolvable too.
  bool changed = true;
  while (changed) {
    changed = false;
    for (auto &plugin : plugins) {
      if (plugin.info.state != PhPluginState::Discovered)
        continue;

      for (const auto &dependency : plugin.manifest.depends) {
        const Plugin *other = find(dependency.id);
        const bool usable =
            other && (other->info.state == PhPluginState::Discovered ||
                      other->info.state == PhPluginState::Loaded ||
                      other->info.state == PhPluginState::Active);

        if (!usable) {
          if (dependency.optional)
            continue;
          fail(plugin, PhPluginState::Unresolved,
               other ? std::format("requires {}, which is {}", dependency.id,
                                   other->info.statusMessage)
                     : std::format("requires {}, which is not installed",
                                   dependency.id));
          changed = true;
          break;
        }

        if (!PhPluginManifest::satisfies(other->manifest.version,
                                         dependency.version)) {
          if (dependency.optional)
            continue;
          fail(plugin, PhPluginState::Unresolved,
               std::format("requires {} {}, found {}", dependency.id,
                           dependency.version, other->manifest.version));
          changed = true;
          break;
        }
      }
    }
  }
}

// Dependencies before dependents. A cycle cannot be ordered, so everything in
// it is reported rather than picked apart arbitrarily.
void PhPluginServer::Impl::order() {
  std::vector<Plugin> ordered;
  ordered.reserve(plugins.size());
  std::vector<std::string> placed;

  auto isPlaced = [&placed](const std::string &id) {
    return std::ranges::find(placed, id) != placed.end();
  };

  std::vector<Plugin> remaining = std::move(plugins);
  plugins.clear();

  while (!remaining.empty()) {
    bool progressed = false;
    for (auto it = remaining.begin(); it != remaining.end();) {
      bool ready = true;
      for (const auto &dependency : it->manifest.depends) {
        const bool present =
            std::ranges::any_of(remaining, [&](const Plugin &candidate) {
              return candidate.info.id == dependency.id;
            });
        if (present && !isPlaced(dependency.id))
          ready = false;
      }

      if (ready) {
        placed.push_back(it->info.id);
        ordered.push_back(std::move(*it));
        it = remaining.erase(it);
        progressed = true;
      } else {
        ++it;
      }
    }

    if (!progressed) {
      for (auto &plugin : remaining) {
        if (plugin.info.state == PhPluginState::Discovered)
          fail(plugin, PhPluginState::Unresolved,
               "its dependencies form a cycle");
        ordered.push_back(std::move(plugin));
      }
      break;
    }
  }

  plugins = std::move(ordered);
}

// Maps one plugin's libraries and constructs it. Everything that can be decided
// without mapping has already been decided by resolve().
bool PhPluginServer::Impl::map(Plugin &plugin) {
  const auto platform = PhPluginManifest::platformTag();
  const PhPluginLibrary *library = plugin.manifest.libraryFor(platform);
  if (!library)
    return false;

  const auto root = PhFilePath::resolve(plugin.info.bundleDir);
  addLibrarySearchPath((root / library->module).parent_path());

  // Preloads first, by absolute path and in the order the manifest gives: the
  // deterministic answer where the platform's own search cannot reach.
  // One already in the process is taken by name instead, which holds a
  // reference to that copy rather than mapping another.
  for (const auto &name : library->preload) {
    const fs::path file = root / name;
    const bool shared = alreadyMapped(file.filename());
    if (shared)
      PH_LOG_DEBUG("PhPluginServer: {} uses the {} already in the process",
                   plugin.info.id, file.filename().string());
    const auto path = PhFilePath::toUtf8(shared ? file.filename() : file);
    if (SDL_SharedObject *handle = SDL_LoadObject(path.c_str()))
      plugin.preloadHandles.push_back(handle);
    else
      PH_LOG_WARN("PhPluginServer: {} cannot preload '{}': {}", plugin.info.id,
                  name, SDL_GetError());
  }

  // Mapping the module runs its PH_REGISTRATION, so whatever appears in the
  // registry between here and there is this plugin's. Compared as a set of
  // names: the registry is keyed by type_index and does not enumerate in
  // registration order.
  std::unordered_set<std::string> typesBefore;
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes())
    if (type)
      typesBefore.insert(type->getName());

  // From here until the module is mapped, a crash is attributable: the marker
  // is on disk and nothing of ours would run to remove it.
  std::error_code markerError;
  const auto marker = loadMarkerPath(plugin.info.id);
  fs::create_directories(marker.parent_path(), markerError);
  {
    std::ofstream(marker) << plugin.info.id;
  }

  const auto modulePath = PhFilePath::toUtf8(root / library->module);
  SDL_SharedObject *handle = SDL_LoadObject(modulePath.c_str());
  if (!handle) {
    fail(plugin, PhPluginState::Failed, SDL_GetError());
    fs::remove(marker, markerError);
    release(plugin);
    return false;
  }
  plugin.handle = handle;

  // Before anything else in the module is touched: a mismatch here means the
  // types we are about to share with it do not have the layout it expects.
  auto abiFunc = (PluginAbiFunc)SDL_LoadFunction(handle, "phantomPluginAbi");
  const PhPluginAbi *abi = abiFunc ? abiFunc() : nullptr;
  if (!abi) {
    fail(plugin, PhPluginState::Incompatible,
         "exports no ABI descriptor; rebuild it against this engine");
    fs::remove(marker, markerError);
    release(plugin);
    return false;
  }
  if (abi->epoch != PH_PLUGIN_ABI_EPOCH ||
      std::string(abi->buildConfig) != PH_BUILD_CONFIG_TAG ||
      std::string(abi->compiler) != PH_COMPILER_TAG) {
    fail(plugin, PhPluginState::Incompatible,
         std::format("built as API {} {}/{}, this engine is API {} {}/{}",
                     abi->epoch, abi->buildConfig, abi->compiler,
                     PH_PLUGIN_ABI_EPOCH, PH_BUILD_CONFIG_TAG,
                     PH_COMPILER_TAG));
    fs::remove(marker, markerError);
    release(plugin);
    return false;
  }

  auto createFunc = (CreatePluginFunc)SDL_LoadFunction(handle, "createPlugin");
  auto destroyFunc =
      (DestroyPluginFunc)SDL_LoadFunction(handle, "destroyPlugin");
  if (!createFunc || !destroyFunc) {
    fail(plugin, PhPluginState::Failed, "exports no plugin entry point");
    fs::remove(marker, markerError);
    release(plugin);
    return false;
  }

  PhPlugin *raw = createFunc();
  if (!raw) {
    fail(plugin, PhPluginState::Failed, "created no plugin");
    fs::remove(marker, markerError);
    release(plugin);
    return false;
  }

  plugin.instance = std::shared_ptr<PhPlugin>(
      raw, [destroyFunc](PhPlugin *p) { destroyFunc(p); });
  plugin.info.state = PhPluginState::Loaded;
  fs::remove(marker, markerError);
  // It loaded: whatever happened before was not this plugin.
  fs::remove(suspectPath(plugin.info.id), markerError);
  plugin.info.statusMessage.clear();

  // The bundle becomes reachable as plugin://<id>/... only once the plugin is
  // really there, so a path cannot resolve into a plugin that failed to load.
  PhFilePath::setPluginRoot(plugin.info.id, root);

  // Types registered while this module was mapping belong to it. Recorded
  // rather than declared, so it stays true as the plugin changes.
  for (PhTypeInfo *type : PhTypeRegistry::getAllTypes()) {
    if (!type)
      continue;
    const std::string &name = type->getName();
    if (!typesBefore.contains(name)) {
      typeOwners[name] = plugin.info.id;
      plugin.info.providedTypes.push_back(name);
    }
  }
  std::ranges::sort(plugin.info.providedTypes);

  PH_LOG_INFO("PhPluginServer: loaded {} {}", plugin.info.id,
              plugin.info.version);
  return true;
}

PhPluginServer::PhPluginServer(const PhEngineConfig &config)
    : _impl(std::make_unique<Impl>()) {
  _impl->safeMode = config.safeMode;
  _impl->disabledIds = {config.disabledPlugins.begin(),
                        config.disabledPlugins.end()};
}

// Not defaulted: a server destroyed without an explicit finalize() (a test, a
// tool) still has to finalize its plugins and unmap their libraries in order.
PhPluginServer::~PhPluginServer() { PhPluginServer::finalize(); }

bool PhPluginServer::initialize() { return true; }

void PhPluginServer::finalize() {
  // Plugins normally finalize earlier (PhEngine calls finalizePlugins() before
  // any subsystem goes down); this catches a server driven standalone.
  finalizePlugins();

  for (auto it = _impl->plugins.rbegin(); it != _impl->plugins.rend(); ++it)
    Impl::release(*it);
  _impl->plugins.clear();
  _impl->infoView.clear();
}

void PhPluginServer::discoverPlugins(const std::string &rootPath) {
  const auto resolvedPath = PhFilePath::resolve(rootPath);
  std::error_code error;
  fs::directory_iterator iterator(resolvedPath, error);
  if (error) {
    if (error != std::errc::no_such_file_or_directory) {
      PH_LOG_WARN("PhPluginServer: cannot scan plugin root '{}': {}",
                  PhFilePath::toUtf8(resolvedPath), error.message());
    }
    return;
  }

  // Collected and sorted, so discovery does not depend on the order the
  // filesystem happens to hand back directory entries.
  std::vector<fs::path> bundles;
  const fs::directory_iterator end;
  while (iterator != end) {
    const auto &entry = *iterator;
    std::error_code entryError;
    if (entry.is_directory(entryError) && !entryError &&
        fs::exists(entry.path() / "plugin.toml", entryError)) {
      bundles.push_back(entry.path());
    }

    iterator.increment(error);
    if (error) {
      PH_LOG_WARN("PhPluginServer: stopped scanning plugin root '{}': {}",
                  PhFilePath::toUtf8(resolvedPath), error.message());
      break;
    }
  }

  std::ranges::sort(bundles);
  for (const auto &bundle : bundles) {
    const auto dir = PhFilePath::toUtf8(bundle);
    std::string error;
    auto manifest = PhPluginManifest::load(dir, &error);
    if (!manifest.isValid()) {
      PH_LOG_WARN("PhPluginServer: '{}' has no usable manifest: {}", dir,
                  error);
      continue;
    }

    if (const auto *existing = _impl->find(manifest.id)) {
      PH_LOG_INFO("PhPluginServer: {} already found in '{}', ignoring '{}'",
                  manifest.id, existing->info.bundleDir, dir);
      continue;
    }

    Impl::Plugin plugin;
    plugin.info.id = manifest.id;
    plugin.info.name = manifest.name;
    plugin.info.version = manifest.version;
    plugin.info.author = manifest.author;
    plugin.info.description = manifest.description;
    plugin.info.category = manifest.category;
    plugin.info.bundleDir = dir;
    plugin.info.defaultEnabled = manifest.defaultEnabled;
    plugin.info.licenses = manifest.licenses;
    if (!manifest.icon.empty())
      plugin.info.icon = PhFilePath::toUtf8(bundle / manifest.icon);
    for (const auto &dependency : manifest.depends)
      plugin.info.depends.push_back(describeDependency(dependency));
    plugin.manifest = std::move(manifest);

    _impl->plugins.push_back(std::move(plugin));
  }

  _impl->refreshInfoView();
}

void PhPluginServer::loadDiscoveredPlugins() {
  _impl->loadTypeMemory();
  _impl->quarantineCrashedPlugins();
  _impl->resolve();
  _impl->order();

  for (auto &plugin : _impl->plugins) {
    if (plugin.info.state != PhPluginState::Discovered)
      continue;
    _impl->map(plugin);
  }

  // Every marker this run wrote has been removed by now; the directory that
  // held them would otherwise outlive the process and name a pid forever.
  std::error_code markerError;
  fs::remove(loadMarkerDirectory(currentProcessId()), markerError);

  _impl->saveTypeMemory();
  // Descriptors cached before these types existed describe a world without
  // them -- a codec's formats, for one.
  PhAssetTypes::invalidate();
  _impl->refreshInfoView();
}

void PhPluginServer::loadPluginsFromDirectory(const std::string &rootPath) {
  discoverPlugins(rootPath);
  loadDiscoveredPlugins();
}

std::shared_ptr<PhPlugin>
PhPluginServer::loadBundle(const std::string &bundleDir) {
  const auto manifest = PhPluginManifest::load(bundleDir);
  if (!manifest.isValid())
    return nullptr;

  if (auto *existing = _impl->find(manifest.id))
    return existing->instance;

  // Discovering the parent directory would pull in its siblings; this is the
  // one-bundle path, so hand it the bundle's own parent and let the id filter
  // do the rest.
  const auto parent = PhFilePath::resolve(bundleDir).parent_path();
  discoverPlugins(PhFilePath::toUtf8(parent));
  loadDiscoveredPlugins();

  auto *plugin = _impl->find(manifest.id);
  return plugin ? plugin->instance : nullptr;
}

void PhPluginServer::unloadPlugin(const std::string &id) {
  auto it = std::ranges::find(_impl->plugins, id, Impl::idOf);
  if (it == _impl->plugins.end())
    return;

  Impl::finalizeOne(*it);
  Impl::release(*it);
  for (const auto &type : it->info.providedTypes)
    _impl->typeOwners.erase(type);
  _impl->plugins.erase(it);
  _impl->refreshInfoView();
}

namespace {

// Beside the bundles, where discovery passes them by (no plugin.toml).
constexpr const char *kInstalling = ".installing";
constexpr const char *kPending = ".pending";

bool samePath(const fs::path &a, const fs::path &b) {
  std::error_code error;
  return fs::equivalent(a, b, error);
}

} // namespace

PhPluginInstall PhPluginServer::install(const std::string &archive) {
  PhPluginInstall result;
  const fs::path root = PhFilePath::resolve("user://plugins");
  const fs::path staging = root / kInstalling;
  std::error_code error;
  fs::remove_all(staging, error);
  fs::create_directories(staging, error);
  if (error) {
    result.message = std::format("cannot write to {}: {}",
                                 PhFilePath::toUtf8(root), error.message());
    return result;
  }
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{staging};

  std::string why;
  const std::string id =
      phUnpackPluginArchive(PhFilePath::fromUtf8(archive), staging, why);
  if (id.empty()) {
    result.message = std::format("{} is not a plugin: {}", archive, why);
    return result;
  }
  result.id = id;
  const fs::path unpacked = staging / PhFilePath::fromUtf8(id);
  const auto manifest =
      PhPluginManifest::load(PhFilePath::toUtf8(unpacked), &why);
  if (!manifest.isValid()) {
    result.message = std::format("{} has no usable plugin.toml: {}", id, why);
    return result;
  }
  if (manifest.id != id) {
    result.message = std::format("the archive's folder is {}, but its "
                                 "plugin.toml names {}",
                                 id, manifest.id);
    return result;
  }
  const std::string platform = PhPluginManifest::platformTag();
  if (!manifest.libraryFor(platform)) {
    result.message = std::format("{} {} ships no binary for {}", manifest.name,
                                 manifest.version, platform);
    return result;
  }

  const fs::path target = root / PhFilePath::fromUtf8(id);
  if (auto *existing = _impl->find(id)) {
    const fs::path bundle = PhFilePath::fromUtf8(existing->info.bundleDir);
    if (!samePath(bundle.parent_path(), root)) {
      result.message =
          std::format("{} comes with the application ({}), which is the copy "
                      "that loads",
                      id, existing->info.bundleDir);
      return result;
    }
    if (existing->handle) {
      const fs::path pending = root / kPending / PhFilePath::fromUtf8(id);
      fs::remove_all(pending, error);
      fs::create_directories(pending.parent_path(), error);
      fs::rename(unpacked, pending, error);
      if (error) {
        result.message = std::format("cannot set {} aside for the next "
                                     "start: {}",
                                     id, error.message());
        return result;
      }
      result.succeeded = true;
      result.restartRequired = true;
      result.bundle = PhFilePath::toUtf8(target);
      result.message =
          std::format("{} {} replaces the running {} on the "
                      "next start",
                      manifest.name, manifest.version, existing->info.version);
      return result;
    }
    // Discovered and never mapped: nothing of it runs, so it goes.
    _impl->plugins.erase(std::ranges::find(_impl->plugins, id, Impl::idOf));
    _impl->refreshInfoView();
  }

  fs::remove_all(target, error);
  fs::rename(unpacked, target, error);
  if (error) {
    result.message = std::format("cannot move {} into {}: {}", id,
                                 PhFilePath::toUtf8(root), error.message());
    return result;
  }
  result.succeeded = true;
  result.bundle = PhFilePath::toUtf8(target);

  discoverPlugins(PhFilePath::toUtf8(root));
  loadDiscoveredPlugins();
  initializePlugins();
  const PhPluginInfo *info = pluginInfo(id);
  result.message = info && info->isActive()
                       ? std::format("{} {} is installed and running",
                                     manifest.name, manifest.version)
                       : std::format("{} {} is installed, and not running: {}",
                                     manifest.name, manifest.version,
                                     info ? info->statusMessage : "not found");
  PH_LOG_INFO("PhPluginServer: {}", result.message);
  return result;
}

PhPluginCatalog PhPluginServer::releasedPlugins() const {
  return phFetchPluginCatalog();
}

PhPluginInstall PhPluginServer::installReleased(const std::string &id) {
  PhPluginInstall result;
  result.id = id;
  const PhPluginCatalog catalog = phFetchPluginCatalog();
  if (!catalog.succeeded) {
    result.message = catalog.message;
    return result;
  }
  const auto offer = std::ranges::find(catalog.plugins, id, &PhPluginOffer::id);
  if (offer == catalog.plugins.end()) {
    result.message = std::format("{} offers no {} for {}", catalog.url, id,
                                 PhPluginManifest::platformTag());
    return result;
  }
  if (!catalog.sameBuild) {
    result.message = catalog.message;
    return result;
  }
  std::string error;
  const fs::path file = phDownloadPluginOffer(
      *offer, PhFilePath::resolve("cache://plugins/downloads"), error);
  if (file.empty()) {
    result.message = error;
    return result;
  }
  result = install(PhFilePath::toUtf8(file));
  std::error_code ignored;
  fs::remove(file, ignored);
  return result;
}

void PhPluginServer::applyPendingInstalls() {
  const fs::path root = PhFilePath::resolve("user://plugins");
  std::error_code error;
  fs::directory_iterator iterator(root / kPending, error);
  if (error)
    return;
  std::vector<fs::path> pending;
  for (const auto &entry : iterator)
    pending.push_back(entry.path());
  for (const auto &bundle : pending) {
    const fs::path target = root / bundle.filename();
    fs::remove_all(target, error);
    fs::rename(bundle, target, error);
    if (error)
      PH_LOG_WARN("PhPluginServer: cannot put the new {} in place: {}",
                  PhFilePath::toUtf8(bundle.filename()), error.message());
    else
      PH_LOG_INFO("PhPluginServer: {} replaced by the copy installed last run",
                  PhFilePath::toUtf8(bundle.filename()));
  }
  fs::remove(root / kPending, error);
}

void PhPluginServer::initializePlugins() {
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();

  for (auto &plugin : _impl->plugins) {
    if (plugin.initialized || plugin.info.state != PhPluginState::Loaded)
      continue;

    // Before initialize(), so a plugin can reference its own assets from it.
    // Not at load time: the AssetServer does not exist yet back then.
    if (assets && !plugin.manifest.assetRoot.empty()) {
      const auto root = PhFilePath::resolve(plugin.info.bundleDir) /
                        PhFilePath::fromUtf8(plugin.manifest.assetRoot);
      assets->mountPluginAssets(plugin.info.id, PhFilePath::toUtf8(root));
    }

    // What it registers by name is noted as its own (PhProvided).
    bool initialized = false;
    if (plugin.instance) {
      PhProvided::Scope scope(plugin.info.id);
      initialized = plugin.instance->initialize();
    }
    if (initialized) {
      plugin.initialized = true;
      plugin.info.state = PhPluginState::Active;
    } else {
      // Left mapped on purpose: its types are already in the registry, and
      // unmapping the library would leave them pointing at freed code.
      Impl::fail(plugin, PhPluginState::Failed, "initialize() failed");
    }
  }
  _impl->refreshInfoView();
}

void PhPluginServer::finalizePlugins() {
  for (auto it = _impl->plugins.rbegin(); it != _impl->plugins.rend(); ++it)
    Impl::finalizeOne(*it);
  _impl->refreshInfoView();
}

size_t PhPluginServer::loadedPluginCount() const {
  return static_cast<size_t>(
      std::ranges::count_if(_impl->plugins, [](const Impl::Plugin &plugin) {
        return plugin.handle != nullptr;
      }));
}

bool PhPluginServer::isLoaded(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin && plugin->handle != nullptr;
}

const std::vector<PhPluginInfo> &PhPluginServer::plugins() const {
  return _impl->infoView;
}

const PhPluginInfo *PhPluginServer::pluginInfo(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin ? &plugin->info : nullptr;
}

const PhPluginManifest *
PhPluginServer::manifestOf(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin ? &plugin->manifest : nullptr;
}

std::string PhPluginServer::bundleDir(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin ? plugin->info.bundleDir : std::string{};
}

std::string PhPluginServer::extension(const std::string &id,
                                      const std::string &name) const {
  const auto *plugin = _impl->find(id);
  return plugin ? plugin->manifest.extension(name) : std::string{};
}

std::string PhPluginServer::pluginForType(const std::string &typeName) const {
  auto it = _impl->typeOwners.find(typeName);
  if (it != _impl->typeOwners.end())
    return it->second;
  // Nothing loaded claims it: fall back to what earlier runs saw. This is the
  // answer to "which plugin is this scene missing".
  auto remembered = _impl->rememberedTypeOwners.find(typeName);
  return remembered != _impl->rememberedTypeOwners.end() ? remembered->second
                                                         : std::string{};
}

PhExportReport PhPluginServer::planExport() const { return phPlanExport(); }

PhExportReport PhPluginServer::exportProject(const std::string &folder) {
  return phExportProject(folder);
}

std::vector<std::string>
PhPluginServer::typesOf(const std::string &pluginId) const {
  const auto *plugin = _impl->find(pluginId);
  return plugin ? plugin->info.providedTypes : std::vector<std::string>{};
}

PH_REGISTRATION {
  PhType<PhPluginInstall>("PluginInstall")
      .module("Plugin")
      .constructor<>()
      .property("succeeded", &PhPluginInstall::succeeded)
      .property("id", &PhPluginInstall::id)
      .property("bundle", &PhPluginInstall::bundle)
      .meta(PhMeta::Description, "Where it was unpacked")
      .property("restartRequired", &PhPluginInstall::restartRequired)
      .meta(PhMeta::Description,
            "A copy was running: the new one loads on the next start")
      .property("message", &PhPluginInstall::message)
      .meta(PhMeta::Description, "Why it failed, or what became of the plugin");

  PhType<PhPluginOffer>("PluginOffer")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhPluginOffer::id)
      .property("name", &PhPluginOffer::name)
      .property("version", &PhPluginOffer::version)
      .property("description", &PhPluginOffer::description)
      .property("category", &PhPluginOffer::category)
      .property("url", &PhPluginOffer::url)
      .property("sha256", &PhPluginOffer::sha256)
      .property("size", &PhPluginOffer::size)
      .meta(PhMeta::Description, "Bytes to download");

  PhType<PhPluginCatalog>("PluginCatalog")
      .module("Plugin")
      .constructor<>()
      .property("succeeded", &PhPluginCatalog::succeeded)
      .property("url", &PhPluginCatalog::url)
      .property("message", &PhPluginCatalog::message)
      .property("sameBuild", &PhPluginCatalog::sameBuild)
      .meta(PhMeta::Description,
            "False when the plugins come from another commit than this build")
      .property("plugins", &PhPluginCatalog::plugins);

  PhType<PhPluginServer>("PluginServer")
      .module("Plugin")
      .constructor<>()
      .base_class<PhSubsystem>()
      .method("initialize", &PhPluginServer::initialize)
      .method("finalize", &PhPluginServer::finalize)
      .method("discoverPlugins", &PhPluginServer::discoverPlugins)
      .meta(PhMeta::Internal, true)
      .method("loadDiscoveredPlugins", &PhPluginServer::loadDiscoveredPlugins)
      .meta(PhMeta::Internal, true)
      .method("loadPluginsFromDirectory",
              &PhPluginServer::loadPluginsFromDirectory)
      .meta(PhMeta::Internal, true)
      .method("loadBundle", &PhPluginServer::loadBundle)
      .meta(PhMeta::Internal, true)
      .method("unloadPlugin", &PhPluginServer::unloadPlugin)
      .meta(PhMeta::Internal, true)
      .method("install", &PhPluginServer::install)
      .params({"archive"})
      .meta(PhMeta::Description,
            "Installs a .phplugin (a plugin's bundle, zipped) into the user's "
            "plugins folder and loads it. When a copy of it is already "
            "running, the new one takes its place on the next start "
            "(restartRequired). A plugin the project turned off is installed "
            "and stays off.")
      .method("releasedPlugins", &PhPluginServer::releasedPlugins)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The plugins released with this build that run on this platform, "
            "read from the release's plugins.json. sameBuild false: they were "
            "built from another commit (a newer nightly) and may not load.")
      .method("installReleased", &PhPluginServer::installReleased)
      .params({"id"})
      .meta(PhMeta::Description,
            "Downloads a plugin releasedPlugins lists, checks its SHA-256 and "
            "installs it as install does. Waits for the download.")
      .method("applyPendingInstalls", &PhPluginServer::applyPendingInstalls)
      .meta(PhMeta::Internal, true)
      .method("initializePlugins", &PhPluginServer::initializePlugins)
      .meta(PhMeta::Internal, true)
      .method("finalizePlugins", &PhPluginServer::finalizePlugins)
      .meta(PhMeta::Internal, true)
      .method("loadedPluginCount", &PhPluginServer::loadedPluginCount)
      .meta(PhMeta::ReadOnly, true)
      .method("plugins", &PhPluginServer::plugins)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Every plugin this build discovered, whatever became of it. One "
            "that is not running keeps its entry with the reason in "
            "statusMessage, so this answers why something is unavailable as "
            "well as what the build has. providedTypes is taken from the "
            "registry as the plugin loaded: what it really provides.")
      .method("planExport", &PhPluginServer::planExport)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "What exporting the open project would ship: the plugins it "
            "needs and why each, the ones left out, and what to look at "
            "first. Writes nothing.")
      .method("exportProject", &PhPluginServer::exportProject)
      .params({"folder"})
      .meta(PhMeta::Description,
            "Writes the open project as a folder that runs on its own: "
            "PhantomRuntime, the plugins the project needs and a copy of the "
            "project, with files it only pointed at brought in. The folder "
            "must be empty, absent, or an earlier export. Reads the project "
            "as saved.")
      .method("pluginInfo", &PhPluginServer::pluginInfo)
      .meta(PhMeta::ReadOnly, true)
      .params({"id"})
      .method("isLoaded", &PhPluginServer::isLoaded)
      .meta(PhMeta::ReadOnly, true)
      .method("bundleDir", &PhPluginServer::bundleDir)
      .meta(PhMeta::ReadOnly, true)
      .method("extension", &PhPluginServer::extension)
      .meta(PhMeta::ReadOnly, true);
}
