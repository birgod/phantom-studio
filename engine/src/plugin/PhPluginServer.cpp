#include "plugin/PhPluginServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhAssetTypeDesc.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhCallerStop.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhProvided.hpp"
#include "core/PhProviderServer.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPlugin.hpp"
#include "plugin/PhPluginArchive.hpp"
#include "plugin/PhPluginInstalls.hpp"
#include "plugin/PhPluginSettings.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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

constexpr const char *kHeldBack = "held back after it failed to finish loading";
constexpr const char *kKeptOffHere = "kept off on this machine";
constexpr const char *kNotUsed = "not used by this project";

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
  // PhEngineConfig's, until read into `project`.
  std::string startedFor;
  bool startedForLast = false;
  // The plugins the project of this run uses: the one open, the one the
  // engine was started for until then, and the last one open after it. With
  // none, a legacy (opt-out) list that turns nothing off: everything runs.
  PhPluginSettings project;
  // Asked for by path (loadPluginsFromDirectory, loadBundle): they run
  // whatever the project says.
  std::unordered_set<std::string> requested;
  // What the project uses, as resolve() last found it: listed, asked for by
  // path, or needed by one of those. `neededBy` says who pulled in the ones
  // that were not listed themselves.
  std::unordered_set<std::string> wanted;
  std::unordered_map<std::string, std::vector<std::string>> neededBy;
  // Running and not wanted, but not going either: resident ones, what they
  // need, and what a wanted plugin running may use (an optional dependency).
  std::unordered_set<std::string> kept;
  // Set aside, or taken up again, since the settings were last applied.
  std::vector<std::string> movedAside;
  // The settings have moved since they were last applied.
  bool settingsMoved = false;
  uint64_t settingsConnection = 0;
  PhSignal<PhPluginsChangedEvent> changed;
  PhSignal<PhPluginsStoppingEvent> stopping;
  std::unique_ptr<PhPluginInstalls> installs;

  struct Plugin {
    PhPluginManifest manifest;
    PhPluginInfo info;
    void *handle = nullptr;
    // Dependencies mapped before the module, in manifest order; released in
    // reverse.
    std::vector<void *> preloadHandles;
    std::shared_ptr<PhPlugin> instance;
    bool initialized = false;
    // A new copy installed beside the running one.
    bool replacementWaits = false;
    // Running and not used: its types are not offered (setAsideUnused).
    bool setAside = false;
    // The last statusMessage logged: the settings are looked at again and
    // again, and say the same.
    std::string logged;
  };

  // A vector, not a map: the order is the resolved dependency order, and the
  // reverse of it is the teardown order, so it has to be stable and observable.
  std::vector<Plugin> plugins;
  // Kept in step with `plugins` so plugins() can hand back a reference.
  std::vector<PhPluginInfo> infoView;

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
    if (isNews(plugin))
      PH_LOG_WARN("PhPluginServer: {} unavailable -- {}", plugin.info.id,
                  plugin.info.statusMessage);
  }
  static bool isNews(Plugin &plugin) {
    if (plugin.logged == plugin.info.statusMessage)
      return false;
    plugin.logged = plugin.info.statusMessage;
    return true;
  }

  // Drops the plugin instance before unmapping anything: the shared_ptr's
  // deleter calls destroyPlugin, which lives in the library being unmapped.
  static void release(Plugin &plugin) {
    if (!plugin.handle && plugin.preloadHandles.empty())
      return;
    // Its assets and its paths go first: nothing may keep resolving into a
    // bundle whose code is about to be unmapped.
    if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
      assets->unmountPluginAssets(plugin.info.id);
    PhFilePath::clearPluginRoot(plugin.info.id);
    // Codecs found by reflection are objects of this module's classes; they go
    // before its code does, or their destructors run in unmapped memory.
    PhRefreshCodecs();
    stopWorkers(plugin);

    // Its settings sections are objects of its classes, and its types are
    // pointers into its code. ⚠️ Left in the registry, they are what the next
    // PhEngine::initialize() of the process constructs sections from.
    if (auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>())
      settings->forgetSectionsOf(plugin.info.id);
    PhRegistrationBlock::withdraw(plugin.info.id);
    plugin.setAside = false;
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
      return type && type->owner() == plugin.info.id;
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
    auto &engine = PhEngine::instance();
    engine.removeSubsystemsOf(plugin.info.id);
    if (auto *providers = engine.findSubsystem<PhProviderServer>())
      providers->removeAllOf(plugin.info.id);
    if (plugin.instance)
      plugin.instance->finalize();
    if (plugin.info.state == PhPluginState::Active)
      plugin.info.state = PhPluginState::Loaded;
  }

  // Held back after a crash, where no settings section is there to say so.
  std::unordered_set<std::string> crashed;
  // Type -> plugin as remembered from earlier runs. Consulted only for types
  // no loaded plugin claims, so a live answer always wins over a stale one.
  std::unordered_map<std::string, std::string> rememberedTypeOwners;

  void loadTypeMemory();
  void saveTypeMemory() const;

  // Fills `wanted`, `neededBy` and `kept` from the project and `requested`.
  void decideWanted();
  // Why it is not to run; empty when it is.
  std::string reasonOff(const Plugin &plugin) const;
  void quarantineCrashedPlugins();
  void resolve();
  void order();
  bool map(Plugin &plugin);
  // Resolves and maps what is to run; with `unloadUnused`, unloads first what
  // is running and is not to. Returns the ones unloaded.
  std::vector<std::string> load(bool unloadUnused);
  std::vector<std::string> unloadUnused();
  void setAsideUnused();
  // Those that began to run.
  std::vector<std::string> initializeLoaded();
  void apply(bool unloadUnused);
};

// The project's list (or, for a project from before it, everything it did not
// turn off), what was asked for by path, and what those need. This machine's
// own refusals come after, in reasonOff(): they answer another question --
// what works here -- and a plugin needed but refused shows up as the reason
// what needs it cannot run.
void PhPluginServer::Impl::decideWanted() {
  wanted.clear();
  neededBy.clear();
  kept.clear();
  std::vector<std::string> pending;
  for (const auto &plugin : plugins)
    if (requested.contains(plugin.info.id) ||
        project.isEnabled(plugin.info.id)) {
      wanted.insert(plugin.info.id);
      pending.push_back(plugin.info.id);
    }
  while (!pending.empty()) {
    const std::string id = std::move(pending.back());
    pending.pop_back();
    const Plugin *plugin = find(id);
    if (!plugin)
      continue;
    for (const auto &dependency : plugin->manifest.depends) {
      if (dependency.optional || !find(dependency.id))
        continue;
      auto &by = neededBy[dependency.id];
      if (std::ranges::find(by, id) == by.end())
        by.push_back(id);
      if (wanted.insert(dependency.id).second)
        pending.push_back(dependency.id);
    }
  }
  // Listed itself: nobody had to bring it.
  for (const auto &plugin : plugins)
    if (requested.contains(plugin.info.id) || project.isEnabled(plugin.info.id))
      neededBy.erase(plugin.info.id);

  // What runs and stays whatever the project says: a resident plugin, what a
  // wanted one running uses optionally, and everything those depend on.
  const auto keep = [&](const Plugin &plugin) {
    if (plugin.handle && kept.insert(plugin.info.id).second)
      pending.push_back(plugin.info.id);
  };
  for (const auto &plugin : plugins) {
    if (!plugin.handle)
      continue;
    if (plugin.manifest.resident)
      keep(plugin);
    if (wanted.contains(plugin.info.id))
      for (const auto &dependency : plugin.manifest.depends)
        if (const Plugin *other = find(dependency.id);
            other && dependency.optional && !wanted.contains(dependency.id))
          keep(*other);
  }
  while (!pending.empty()) {
    const std::string id = std::move(pending.back());
    pending.pop_back();
    if (const Plugin *plugin = find(id))
      for (const auto &dependency : plugin->manifest.depends)
        if (const Plugin *other = find(dependency.id))
          keep(*other);
  }
}

// The type -> plugin map as earlier runs recorded it.
//
// Only ever written from what the plugins registered, so an entry cannot claim
// a type the engine itself provides. Entries for plugins that have since been
// removed simply linger; they are hints, and a plugin registering the type
// again overwrites them.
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
  for (const auto &plugin : plugins)
    for (const auto &type : plugin.info.providedTypes)
      types.insert_or_assign(type, plugin.info.id);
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
      PH_LOG_WARN("PhPluginServer: {} failed to load twice running -- holding "
                  "it back",
                  id);
      if (!settings) {
        crashed.insert(id);
      } else if (!settings->isQuarantined(id)) {
        settings->quarantined.push_back(id);
        recorded = true;
      }
    }
    fs::remove_all(run.path(), error);
  }

  if (recorded)
    if (auto *server = PhEngine::instance().findSubsystem<PhSettingsServer>())
      server->saveScope(PhSettingsScope::User);
}

std::string PhPluginServer::Impl::reasonOff(const Plugin &plugin) const {
  const std::string &id = plugin.info.id;
  // Recovery first: these answer to nothing else, because the whole point is
  // to start when the ordinary rules have led somewhere unstartable.
  if (safeMode)
    return "safe mode";
  if (disabledIds.contains(id))
    return "disabled by PH_DISABLE_PLUGINS";
  const auto *local = PhSettingsServer::section<PhLocalPluginSettings>();
  if (crashed.contains(id) || (local && local->isQuarantined(id)))
    return kHeldBack;
  if (local && local->isDisabled(id))
    return kKeptOffHere;
  if (!wanted.contains(id))
    return project.isLegacy() ? "turned off" : kNotUsed;
  return {};
}

// Settles every plugin into a state, by the settings as they are now. Anything
// that cannot run keeps its entry with the reason, so nothing disappears
// without an explanation.
void PhPluginServer::Impl::resolve() {
  const auto platform = PhPluginManifest::platformTag();
  if (PhEngine::instance().project())
    if (const auto *open = PhSettingsServer::section<PhPluginSettings>())
      project = *open;
  decideWanted();

  for (auto &plugin : plugins) {
    const std::string &id = plugin.info.id;
    const std::string off = reasonOff(plugin);
    plugin.info.enabled = wanted.contains(id);
    const auto by = neededBy.find(id);
    plugin.info.neededBy =
        by != neededBy.end() ? by->second : std::vector<std::string>{};
    plugin.info.resident = plugin.manifest.resident;
    // What is alive may be made of its code: it stays as it is until a
    // project opens (unloadUnused), or the process ends.
    const bool staysUntilExit = plugin.manifest.resident || kept.contains(id);
    plugin.info.reopenRequired =
        plugin.handle && !off.empty() && !staysUntilExit;
    plugin.info.restartRequired =
        plugin.handle &&
        ((!off.empty() && staysUntilExit) || plugin.replacementWaits);
    if (plugin.handle)
      continue;

    if (!off.empty()) {
      plugin.info.state = PhPluginState::Disabled;
      plugin.info.statusMessage = off;
      // The one state nobody chose, and it lasts until someone clears it. Said
      // every start, because what it takes away -- a file format, a physics
      // backend -- goes missing somewhere far from here and says nothing.
      if (off != kHeldBack)
        plugin.logged.clear();
      else if (isNews(plugin))
        PH_LOG_WARN("PhPluginServer: {} is held back after failing to load "
                    "twice -- Settings > Plugins offers to try it again",
                    plugin.info.id);
      continue;
    }

    // Turning it off and on again is how to ask for another try.
    if (plugin.info.state == PhPluginState::Unsupported ||
        plugin.info.state == PhPluginState::Incompatible ||
        plugin.info.state == PhPluginState::Failed)
      continue;
    plugin.info.state = PhPluginState::Discovered;
    plugin.info.statusMessage.clear();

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

// Dependencies before dependents, after what is loaded already: plugins are
// unmapped in the reverse of this order, so it has to be the order they were
// mapped in. A cycle cannot be ordered, so everything in
// it is reported rather than picked apart arbitrarily.
void PhPluginServer::Impl::order() {
  std::vector<Plugin> ordered;
  ordered.reserve(plugins.size());
  std::vector<std::string> placed;

  auto isPlaced = [&placed](const std::string &id) {
    return std::ranges::find(placed, id) != placed.end();
  };

  std::vector<Plugin> remaining;
  for (auto &plugin : plugins) {
    if (!plugin.handle) {
      remaining.push_back(std::move(plugin));
      continue;
    }
    placed.push_back(plugin.info.id);
    ordered.push_back(std::move(plugin));
  }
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

  // From here until the module is mapped, a crash is attributable: the marker
  // is on disk and nothing of ours would run to remove it.
  std::error_code markerError;
  const auto marker = loadMarkerPath(plugin.info.id);
  fs::create_directories(marker.parent_path(), markerError);
  {
    std::ofstream(marker) << plugin.info.id;
  }

  const auto refuse = [&](PhPluginState state, std::string message) {
    fail(plugin, state, std::move(message));
    fs::remove(marker, markerError);
    release(plugin);
    return false;
  };

  const auto modulePath = PhFilePath::toUtf8(root / library->module);
  SDL_SharedObject *handle = nullptr;
  {
    // What it registers is kept for it, and runs below once it is known to fit.
    PhRegistrationBlock::Scope scope(plugin.info.id);
    handle = SDL_LoadObject(modulePath.c_str());
  }
  if (!handle)
    return refuse(PhPluginState::Failed, SDL_GetError());
  plugin.handle = handle;

  // Before anything else in the module is touched: a mismatch here means the
  // types we are about to share with it do not have the layout it expects.
  auto abiFunc = (PluginAbiFunc)SDL_LoadFunction(handle, "phantomPluginAbi");
  const PhPluginAbi *abi = abiFunc ? abiFunc() : nullptr;
  if (!abi)
    return refuse(PhPluginState::Incompatible,
                  "exports no ABI descriptor; rebuild it against this engine");
  if (abi->epoch != PH_PLUGIN_ABI_EPOCH ||
      std::string(abi->buildConfig) != PH_BUILD_CONFIG_TAG ||
      std::string(abi->compiler) != PH_COMPILER_TAG)
    return refuse(
        PhPluginState::Incompatible,
        std::format("built as API {} {}/{}, this engine is API {} {}/{}",
                    abi->epoch, abi->buildConfig, abi->compiler,
                    PH_PLUGIN_ABI_EPOCH, PH_BUILD_CONFIG_TAG, PH_COMPILER_TAG));

  auto createFunc = (CreatePluginFunc)SDL_LoadFunction(handle, "createPlugin");
  auto destroyFunc =
      (DestroyPluginFunc)SDL_LoadFunction(handle, "destroyPlugin");
  if (!createFunc || !destroyFunc)
    return refuse(PhPluginState::Failed, "exports no plugin entry point");

  if (std::string refusal = PhRegistrationBlock::run(plugin.info.id);
      !refusal.empty())
    return refuse(PhPluginState::Failed, std::move(refusal));
  PhPlugin *raw = createFunc();
  if (!raw)
    return refuse(PhPluginState::Failed, "created no plugin");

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

  plugin.info.providedTypes.clear();
  for (const PhTypeInfo *type : PhTypeRegistry::allTypes())
    if (type->owner() == plugin.info.id)
      plugin.info.providedTypes.push_back(type->name());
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
  _impl->startedFor = config.project;
  _impl->startedForLast = config.lastProject;
  _impl->installs = std::make_unique<PhPluginInstalls>(
      [this](const std::string &archive) { return install(archive); });
}

// Not defaulted: a server destroyed without an explicit finalize() (a test, a
// tool) still has to finalize its plugins and unmap their libraries in order.
PhPluginServer::~PhPluginServer() { PhPluginServer::finalize(); }

bool PhPluginServer::initialize() {
  auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
  if (!settings || _impl->settingsConnection != 0)
    return true;
  // On the next update: a toggle is several values set one after the other,
  // and the code that sets them may be a plugin's.
  _impl->settingsConnection =
      settings->changed().connect([impl = _impl.get()](const auto &event) {
        if (event.type != PhTypeRegistry::getType<PhPluginSettings>() &&
            event.type != PhTypeRegistry::getType<PhLocalPluginSettings>())
          return;
        if (std::exchange(impl->settingsMoved, true))
          return;
        PhEngine::instance().post([] {
          auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
          if (plugins && plugins->_impl->settingsMoved)
            plugins->applySettings();
        });
      });
  return true;
}

void PhPluginServer::finalize() {
  _impl->installs->stopAll();
  if (auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
      settings && _impl->settingsConnection != 0)
    settings->changed().disconnect(_impl->settingsConnection);
  _impl->settingsConnection = 0;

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

void PhPluginServer::loadDiscoveredPlugins() { _impl->load(false); }

std::vector<std::string> PhPluginServer::Impl::load(bool unloadingUnused) {
  if (std::exchange(startedForLast, false) && startedFor.empty())
    if (const auto *recent = PhSettingsServer::section<PhRecentProjects>();
        recent && !recent->roots.empty())
      startedFor = recent->roots.front();
  if (!startedFor.empty())
    project = PhPluginSettings::of(std::exchange(startedFor, {}));

  loadTypeMemory();
  quarantineCrashedPlugins();
  resolve();
  // Before anything is mapped: a plugin going may hold a type, or a name,
  // that one coming registers too.
  std::vector<std::string> stopped;
  if (unloadingUnused)
    stopped = unloadUnused();
  // Settled again without them: one that went only because what it needs
  // did says so.
  if (!stopped.empty())
    resolve();
  setAsideUnused();
  order();

  bool mapped = false;
  for (auto &plugin : plugins)
    if (plugin.info.state == PhPluginState::Discovered)
      mapped |= map(plugin);
  refreshInfoView();
  if (!mapped)
    return stopped;

  // Every marker this run wrote has been removed by now; the directory that
  // held them would otherwise outlive the process and name a pid forever.
  std::error_code markerError;
  fs::remove(loadMarkerDirectory(currentProcessId()), markerError);

  saveTypeMemory();
  // Descriptors cached before these types existed describe a world without
  // them -- a codec's formats, for one.
  PhAssetTypes::invalidate();
  return stopped;
}

// What runs and resolve() found is not to: dependents first, the reverse of
// the order they were mapped in. Each keeps its entry, back to the state it
// would have had had it never been loaded, so turning it on again maps it
// again.
std::vector<std::string> PhPluginServer::Impl::unloadUnused() {
  // Not to run, and anything running that cannot run without one of those
  // (one this machine keeps off, under a plugin the project uses).
  std::unordered_set<std::string> goes;
  for (const auto &plugin : plugins)
    if (plugin.handle && !kept.contains(plugin.info.id) &&
        !reasonOff(plugin).empty())
      goes.insert(plugin.info.id);
  for (bool grew = !goes.empty(); grew;) {
    grew = false;
    for (const auto &plugin : plugins)
      if (plugin.handle && !kept.contains(plugin.info.id) &&
          !goes.contains(plugin.info.id) &&
          std::ranges::any_of(plugin.manifest.depends,
                              [&](const PhPluginDependency &dependency) {
                                return !dependency.optional &&
                                       goes.contains(dependency.id);
                              }))
        grew = goes.insert(plugin.info.id).second || grew;
  }
  std::vector<Plugin *> going;
  for (auto it = plugins.rbegin(); it != plugins.rend(); ++it)
    if (goes.contains(it->info.id))
      going.push_back(&*it);
  if (going.empty())
    return {};

  PhPluginsStoppingEvent event;
  for (const Plugin *plugin : going) {
    event.plugins.push_back(plugin->info.id);
    std::ranges::copy(plugin->info.providedTypes,
                      std::back_inserter(event.types));
  }
  stopping.notify(event);

  std::vector<std::string> stopped;
  for (Plugin *plugin : going) {
    finalizeOne(*plugin);
    release(*plugin);
    plugin->replacementWaits = false;
    plugin->info.reopenRequired = false;
    plugin->info.restartRequired = false;
    plugin->info.state = PhPluginState::Disabled;
    plugin->info.statusMessage = reasonOff(*plugin);
    plugin->logged.clear();
    PH_LOG_INFO("PhPluginServer: unloaded {} -- {}", plugin->info.id,
                plugin->info.statusMessage);
    stopped.push_back(plugin->info.id);
  }
  refreshInfoView();
  return stopped;
}

// What runs and is not to -- resident, needed by one that stays, or turned off
// with the project open -- keeps its types and has them no longer offered: no
// menu, no importer, no codec, no stub of them; its assets stay mounted and
// leave the browser. What of them exists runs on. Taken up again as the
// project uses it again.
void PhPluginServer::Impl::setAsideUnused() {
  bool moved = false;
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  for (auto &plugin : plugins) {
    const bool aside = plugin.handle && !reasonOff(plugin).empty();
    if (aside == plugin.setAside)
      continue;
    plugin.setAside = aside;
    PhRegistrationBlock::setAside(plugin.info.id, aside);
    if (assets)
      assets->setPluginAssetsOffered(plugin.info.id, !aside);
    PH_LOG_INFO("PhPluginServer: {} {}", plugin.info.id,
                aside ? "is set aside -- running, its types not offered"
                      : "is taken up again");
    movedAside.push_back(plugin.info.id);
    moved = true;
  }
  if (!moved)
    return;
  // Codecs and descriptors are made from what is offered.
  PhRefreshCodecs();
  PhAssetTypes::invalidate();
}

void PhPluginServer::Impl::apply(bool unloadingUnused) {
  settingsMoved = false;
  movedAside.clear();
  std::vector<std::string> stopped = load(unloadingUnused);
  if (auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>())
    settings->discoverSections();
  auto started = initializeLoaded();
  changed.notify({std::move(started), std::move(stopped),
                  std::exchange(movedAside, {})});
}

void PhPluginServer::applySettings() { _impl->apply(false); }

void PhPluginServer::applyProjectSettings() {
  _impl->apply(true);
  // Where nobody was asked (missingFor): it runs, and may not do as the project
  // expects.
  for (const auto &[id, range] : _impl->project.versions)
    if (const auto *plugin = _impl->find(id);
        plugin && _impl->wanted.contains(id) &&
        !PhPluginManifest::satisfies(plugin->manifest.version, range))
      PH_LOG_WARN("PhPluginServer: the project needs {} {}, and this machine "
                  "has {}",
                  id, range, plugin->manifest.version);
}

PhSignal<PhPluginsChangedEvent> &PhPluginServer::changed() {
  return _impl->changed;
}

PhSignal<PhPluginsStoppingEvent> &PhPluginServer::stopping() {
  return _impl->stopping;
}

void PhPluginServer::loadPluginsFromDirectory(const std::string &rootPath) {
  discoverPlugins(rootPath);
  const fs::path root = PhFilePath::resolve(rootPath);
  for (const auto &plugin : _impl->plugins) {
    std::error_code error;
    if (fs::equivalent(
            PhFilePath::fromUtf8(plugin.info.bundleDir).parent_path(), root,
            error))
      _impl->requested.insert(plugin.info.id);
  }
  loadDiscoveredPlugins();
}

std::shared_ptr<PhPlugin>
PhPluginServer::loadBundle(const std::string &bundleDir) {
  const auto manifest = PhPluginManifest::load(bundleDir);
  if (!manifest.isValid())
    return nullptr;

  _impl->requested.insert(manifest.id);
  if (auto *existing = _impl->find(manifest.id); existing && existing->handle)
    return existing->instance;

  // Discovering the parent directory would pull in its siblings; this is the
  // one-bundle path, so hand it the bundle's own parent and let the id filter
  // do the rest.
  if (!_impl->find(manifest.id)) {
    const auto parent = PhFilePath::resolve(bundleDir).parent_path();
    discoverPlugins(PhFilePath::toUtf8(parent));
  }
  loadDiscoveredPlugins();

  auto *plugin = _impl->find(manifest.id);
  return plugin ? plugin->instance : nullptr;
}

std::shared_ptr<PhPlugin>
PhPluginServer::loadOnly(const std::string &bundleDir) {
  // As a project that lists none would have it.
  _impl->project = {};
  _impl->project.format = PhPluginSettings::kFormat;
  return loadBundle(bundleDir);
}

void PhPluginServer::unloadPlugin(const std::string &id) {
  auto it = std::ranges::find(_impl->plugins, id, Impl::idOf);
  if (it == _impl->plugins.end())
    return;

  Impl::finalizeOne(*it);
  Impl::release(*it);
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

// Unpacked by a person, not the application's own copy: another can go over it.
bool isInstalledHere(const std::string &bundleDir) {
  return samePath(PhFilePath::fromUtf8(bundleDir).parent_path(),
                  PhFilePath::resolve("local://plugins"));
}

} // namespace

PhPluginInstall PhPluginServer::install(const std::string &archive) {
  PhPluginInstall result;
  const fs::path root = PhFilePath::resolve("local://plugins");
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
    if (!isInstalledHere(existing->info.bundleDir)) {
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
      existing->replacementWaits = true;
      existing->info.restartRequired = true;
      _impl->refreshInfoView();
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
  applySettings();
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
  return phFetchPluginCatalog({}, PhCallerStop::token());
}

PhPluginInstall PhPluginServer::installReleased(const std::string &id,
                                                int waitMs) {
  return _impl->installs->install(id, waitMs);
}

bool PhPluginServer::stopInstalling(const std::string &id) {
  return _impl->installs->stop(id);
}

void PhPluginServer::applyPendingInstalls() {
  const fs::path root = PhFilePath::resolve("local://plugins");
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

void PhPluginServer::initializePlugins() { _impl->initializeLoaded(); }

std::vector<std::string> PhPluginServer::Impl::initializeLoaded() {
  std::vector<std::string> started;
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();

  for (auto &plugin : plugins) {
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
      started.push_back(plugin.info.id);
    } else {
      // Left mapped on purpose: its types are already in the registry, and
      // unmapping the library would leave them pointing at freed code.
      fail(plugin, PhPluginState::Failed, "initialize() failed");
    }
  }
  refreshInfoView();
  return started;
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
  // "Foo/Editor" is Foo's editor module.
  if (const PhTypeInfo *type = PhTypeRegistry::findType(typeName))
    return type->owner().substr(0, type->owner().find('/'));
  // Nobody has it: fall back to what earlier runs saw. This is the answer to
  // "which plugin is this scene missing".
  auto remembered = _impl->rememberedTypeOwners.find(typeName);
  return remembered != _impl->rememberedTypeOwners.end() ? remembered->second
                                                         : std::string{};
}

bool PhPluginServer::adoptLegacyProject() {
  const PhProject *open = PhEngine::instance().project();
  auto *section = PhSettingsServer::section<PhPluginSettings>();
  auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
  if (!open || !section || !settings || !section->isLegacy())
    return false;

  // What the export would ship is what the project is found to use. A plugin
  // there only because another one needs it is left to come with that one.
  std::vector<std::string> used;
  for (const PhExportPlugin &plugin : phPlanExport().plugins)
    if (!std::ranges::all_of(plugin.reasons, [](const std::string &reason) {
          return reason.starts_with("needed by ");
        }))
      used.push_back(plugin.id);
  std::ranges::sort(used);

  section->enabled = used;
  section->disabled.clear();
  section->format = PhPluginSettings::kFormat;
  settings->saveScope(PhSettingsScope::Project);
  std::string list;
  for (const auto &id : used)
    list += (list.empty() ? "" : ", ") + id;
  PH_LOG_INFO("PhPluginServer: {} now lists the plugins it uses: {}",
              open->name(), list.empty() ? std::string("none") : list);
  applyProjectSettings();
  return true;
}

bool PhPluginServer::isUsedByProject(const std::string &id) const {
  return _impl->wanted.contains(id);
}

bool PhPluginServer::isSetAside(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin && plugin->setAside;
}

std::vector<PhMissingPlugin>
PhPluginServer::missingFor(const std::string &project) const {
  const PhPluginSettings settings = PhPluginSettings::of(project);
  if (settings.isLegacy())
    return {};
  const auto platform = PhPluginManifest::platformTag();
  const auto *local = PhSettingsServer::section<PhLocalPluginSettings>();

  // In the order they were reached: what the project lists, then what those
  // need.
  std::vector<PhMissingPlugin> missing;
  std::unordered_set<std::string> seen;
  struct Step {
    std::string id;
    std::string by;
    std::string version;
  };
  std::vector<Step> pending;
  for (auto it = settings.enabled.rbegin(); it != settings.enabled.rend(); ++it)
    pending.push_back({*it, {}, settings.versionOf(*it)});

  const auto note = [&](const Step &step, bool notInstalled,
                        std::string reason) {
    auto it = std::ranges::find(missing, step.id, &PhMissingPlugin::id);
    if (it == missing.end()) {
      missing.push_back({.id = step.id,
                         .notInstalled = notInstalled,
                         .reason = std::move(reason)});
      it = std::prev(missing.end());
    }
    if (!step.by.empty() &&
        std::ranges::find(it->neededBy, step.by) == it->neededBy.end())
      it->neededBy.push_back(step.by);
    return it;
  };
  // Every range one is held to, those of plugins that need it included.
  std::unordered_map<std::string, std::vector<std::string>> ranges;

  while (!pending.empty()) {
    const Step step = std::move(pending.back());
    pending.pop_back();
    if (auto &held = ranges[step.id];
        !step.version.empty() &&
        std::ranges::find(held, step.version) == held.end())
      held.push_back(step.version);
    const Impl::Plugin *plugin = _impl->find(step.id);
    if (!plugin) {
      note(step, true, "not installed");
      continue;
    }
    if (!PhPluginManifest::satisfies(plugin->manifest.version, step.version)) {
      const std::string needs =
          std::format("{} needs {}, this machine has {}",
                      step.by.empty() ? "the project" : step.by, step.version,
                      plugin->manifest.version);
      if (plugin->replacementWaits)
        note(step, false,
             needs + "; the copy installed since takes its place on the next "
                     "start");
      else if (!isInstalledHere(plugin->info.bundleDir))
        note(step, false, needs + ", which comes with the application");
      else
        note(step, false, needs)->outdated = true;
    }
    if (!seen.insert(step.id).second)
      continue;

    std::string reason;
    if (_impl->safeMode)
      reason = "safe mode";
    else if (_impl->disabledIds.contains(step.id))
      reason = "disabled by PH_DISABLE_PLUGINS";
    else if (!plugin->manifest.libraryFor(platform))
      reason = std::format("ships no binary for {}", platform);
    else if (_impl->crashed.contains(step.id) ||
             (local && local->isQuarantined(step.id)))
      reason = kHeldBack;
    else if (local && local->isDisabled(step.id))
      reason = kKeptOffHere;
    else if (plugin->info.state == PhPluginState::Incompatible ||
             plugin->info.state == PhPluginState::Failed)
      reason = plugin->info.statusMessage;
    if (!reason.empty())
      note(step, false, std::move(reason));

    for (const auto &dependency : plugin->manifest.depends)
      if (!dependency.optional) {
        pending.push_back({dependency.id, step.id, dependency.version});
        if (const std::string range = settings.versionOf(dependency.id);
            !range.empty())
          pending.push_back({dependency.id, {}, range});
      }
  }
  for (PhMissingPlugin &plugin : missing)
    for (const std::string &range : ranges[plugin.id])
      plugin.range += (plugin.range.empty() ? "" : ", ") + range;
  return missing;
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
      .meta(PhMeta::Description, "Why it failed, or what became of the plugin")
      .property("downloading", &PhPluginInstall::downloading)
      .meta(PhMeta::Description,
            "Neither yet: it is on its way, and is waited for by calling "
            "installReleased again")
      .property("received", &PhPluginInstall::received)
      .property("total", &PhPluginInstall::total)
      .meta(PhMeta::Description, "Bytes, 0 when the release does not say");

  PhType<PhPluginsChangedEvent>("PluginsChangedEvent")
      .module("Plugin")
      .constructor<>()
      .property("started", &PhPluginsChangedEvent::started)
      .meta(PhMeta::Description, "Ids of the plugins that began to run")
      .property("stopped", &PhPluginsChangedEvent::stopped)
      .meta(PhMeta::Description,
            "Ids of the plugins unloaded, the project not using them")
      .property("offeringChanged", &PhPluginsChangedEvent::offeringChanged)
      .meta(PhMeta::Description,
            "Ids of the plugins still running whose types stopped being "
            "offered, the project not using them, or are offered again");

  PhType<PhPluginsStoppingEvent>("PluginsStoppingEvent")
      .module("Plugin")
      .constructor<>()
      .property("plugins", &PhPluginsStoppingEvent::plugins)
      .property("types", &PhPluginsStoppingEvent::types)
      .meta(PhMeta::Description,
            "The reflected types they registered, about to leave the "
            "registry");

  PhType<PhMissingPlugin>("MissingPlugin")
      .module("Plugin")
      .constructor<>()
      .property("id", &PhMissingPlugin::id)
      .property("neededBy", &PhMissingPlugin::neededBy)
      .meta(PhMeta::Description,
            "The plugins the project lists that need it; empty when it lists "
            "it")
      .property("notInstalled", &PhMissingPlugin::notInstalled)
      .property("outdated", &PhMissingPlugin::outdated)
      .meta(PhMeta::Description,
            "Here in a version that does not fit, and one that does can be "
            "installed over it")
      .property("range", &PhMissingPlugin::range)
      .meta(PhMeta::Description, "The versions that fit; empty for any")
      .property("reason", &PhMissingPlugin::reason);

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
      .base<PhSubsystem>()
      .signal("changed", &PhPluginServer::changed)
      .signal("stopping", &PhPluginServer::stopping)
      .method("initialize", &PhPluginServer::initialize)
      .method("finalize", &PhPluginServer::finalize)
      .method("discoverPlugins", &PhPluginServer::discoverPlugins)
      .meta(PhMeta::Internal)
      .method("loadDiscoveredPlugins", &PhPluginServer::loadDiscoveredPlugins)
      .meta(PhMeta::Internal)
      .method("loadPluginsFromDirectory",
              &PhPluginServer::loadPluginsFromDirectory)
      .meta(PhMeta::Internal)
      .method("loadBundle", &PhPluginServer::loadBundle)
      .meta(PhMeta::Internal)
      .method("unloadPlugin", &PhPluginServer::unloadPlugin)
      .meta(PhMeta::Internal)
      .method("install", &PhPluginServer::install)
      .params({"archive"})
      .meta(PhMeta::Description,
            "Installs a .phplugin (a plugin's bundle, zipped) into the user's "
            "plugins folder and loads it. When a copy of it is already "
            "running, the new one takes its place on the next start "
            "(restartRequired). A plugin the open project does not use is "
            "installed and stays off until it does.")
      .method("releasedPlugins", &PhPluginServer::releasedPlugins)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Waits)
      .meta(PhMeta::Description,
            "The plugins released with this build that run on this platform, "
            "read from the release's plugins.json. sameBuild false: they were "
            "built from another commit (a newer nightly) and may not load.")
      .method("installReleased", &PhPluginServer::installReleased)
      .meta(PhMeta::Waits)
      .params({"id", "waitMs"})
      .defaults({20000})
      .meta(PhMeta::Description,
            "Downloads a plugin releasedPlugins lists, checks its SHA-256 and "
            "installs it as install does. Waits up to waitMs (30000 at most): "
            "when it says downloading, call it again to go on waiting. On the "
            "engine's own thread (a script's) it waits to the end.")
      .method("stopInstalling", &PhPluginServer::stopInstalling)
      .params({"id"})
      .meta(PhMeta::Description,
            "Give up a download that installReleased began.")
      .method("applyPendingInstalls", &PhPluginServer::applyPendingInstalls)
      .meta(PhMeta::Internal)
      .method("initializePlugins", &PhPluginServer::initializePlugins)
      .meta(PhMeta::Internal)
      .method("finalizePlugins", &PhPluginServer::finalizePlugins)
      .meta(PhMeta::Internal)
      .method("loadedPluginCount", &PhPluginServer::loadedPluginCount)
      .meta(PhMeta::ReadOnly)
      .method("plugins", &PhPluginServer::plugins)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Every plugin this build discovered, whatever became of it. One "
            "that is not running keeps its entry with the reason in "
            "statusMessage, so this answers why something is unavailable as "
            "well as what the build has. providedTypes is what it really "
            "registered. The open project uses the ones in "
            "PluginSettings.enabled and what they need (enabled, neededBy). "
            "Turning one on starts it at once; one turned off runs on until a "
            "project is opened (reopenRequired), or until the next start for "
            "a resident one (restartRequired).")
      .method("missingFor", &PhPluginServer::missingFor)
      .meta(PhMeta::ReadOnly)
      .params({"project"})
      .meta(PhMeta::Description,
            "What a project (its folder or phantom.toml) uses that cannot run "
            "here: not installed, or installed and not runnable, with the "
            "reason. Empty for a project from before PluginSettings.enabled.")
      .method("isUsedByProject", &PhPluginServer::isUsedByProject)
      .meta(PhMeta::ReadOnly)
      .params({"id"})
      .method("applyProjectSettings", &PhPluginServer::applyProjectSettings)
      .meta(PhMeta::Internal)
      .method("adoptLegacyProject", &PhPluginServer::adoptLegacyProject)
      .meta(PhMeta::Internal)
      .method("planExport", &PhPluginServer::planExport)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What exporting the open project would ship: the plugins it "
            "needs and why each, the ones left out, and what to look at "
            "first. Writes nothing.")
      .method("exportProject", &PhPluginServer::exportProject)
      .params({"folder"})
      .meta(PhMeta::Description,
            "Writes the open project as a folder that runs on its own: the "
            "runtime (an application of its own, or PhantomRuntime as it is: "
            "ExportSettings.form), the plugins the project needs and a copy "
            "of the project, with files it only pointed at brought in. The "
            "folder must be empty, absent, or an earlier export. Reads the "
            "project as saved.")
      .method("pluginInfo", &PhPluginServer::pluginInfo)
      .meta(PhMeta::ReadOnly)
      .params({"id"})
      .method("isLoaded", &PhPluginServer::isLoaded)
      .meta(PhMeta::ReadOnly)
      .method("bundleDir", &PhPluginServer::bundleDir)
      .meta(PhMeta::ReadOnly)
      .method("extension", &PhPluginServer::extension)
      .meta(PhMeta::ReadOnly);
}
