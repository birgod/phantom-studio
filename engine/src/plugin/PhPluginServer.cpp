#include "PhPluginServer.hpp"
#include "PhFilePath.hpp"
#include "PhLog.hpp"
#include "PhPlugin.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <vector>

#ifdef PH_PLATFORM_WINDOWS
#include <windows.h>
#endif

namespace fs = std::filesystem;

extern "C" {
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

} // namespace

struct PhPluginServer::Impl {
  struct LoadedPlugin {
    PhPluginManifest manifest;
    std::string bundleDir;
    void *handle = nullptr;
    // Dependencies mapped before the module, in manifest order; released in
    // reverse.
    std::vector<void *> preloadHandles;
    std::shared_ptr<PhPlugin> pluginInstance;
    bool initialized = false;
  };

  // A vector, not a map: load order is the teardown order (reversed) and will
  // become the dependency order, so it has to be stable and observable.
  std::vector<LoadedPlugin> loadedPlugins;
  // Kept in step with loadedPlugins so manifests() can hand back a reference.
  std::vector<PhPluginManifest> manifestView;

  static std::string idOf(const LoadedPlugin &plugin) {
    return plugin.manifest.id;
  }

  LoadedPlugin *find(const std::string &id) {
    auto it = std::ranges::find(loadedPlugins, id, idOf);
    return it != loadedPlugins.end() ? &*it : nullptr;
  }

  const LoadedPlugin *find(const std::string &id) const {
    auto it = std::ranges::find(loadedPlugins, id, idOf);
    return it != loadedPlugins.end() ? &*it : nullptr;
  }

  void refreshManifestView() {
    manifestView.clear();
    manifestView.reserve(loadedPlugins.size());
    for (const auto &plugin : loadedPlugins)
      manifestView.push_back(plugin.manifest);
  }

  // Drops the plugin instance before unmapping anything: the shared_ptr's
  // deleter calls destroyPlugin, which lives in the library being unmapped.
  static void release(LoadedPlugin &plugin) {
    plugin.pluginInstance.reset();
    if (plugin.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(plugin.handle));
      plugin.handle = nullptr;
    }
    for (auto it = plugin.preloadHandles.rbegin();
         it != plugin.preloadHandles.rend(); ++it)
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(*it));
    plugin.preloadHandles.clear();
  }

  static void finalizeOne(LoadedPlugin &plugin) {
    if (!plugin.initialized)
      return;
    plugin.initialized = false;
    if (plugin.pluginInstance)
      plugin.pluginInstance->finalize();
  }
};

PhPluginServer::PhPluginServer() : _impl(std::make_unique<Impl>()) {}

// Not defaulted: a server destroyed without an explicit finalize() (a test, a
// tool) still has to finalize its plugins and unmap their libraries in order.
PhPluginServer::~PhPluginServer() { PhPluginServer::finalize(); }

bool PhPluginServer::initialize() { return true; }

void PhPluginServer::finalize() {
  // Plugins normally finalize earlier (PhEngine calls finalizePlugins() before
  // any subsystem goes down); this catches a server driven standalone.
  finalizePlugins();

  for (auto it = _impl->loadedPlugins.rbegin();
       it != _impl->loadedPlugins.rend(); ++it)
    Impl::release(*it);
  _impl->loadedPlugins.clear();
  _impl->manifestView.clear();
}

void PhPluginServer::loadPluginsFromDirectory(const std::string &rootPath) {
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

  // Collected and sorted, so load order does not depend on the order the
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
  for (const auto &bundle : bundles)
    loadBundle(PhFilePath::toUtf8(bundle));
}

std::shared_ptr<PhPlugin>
PhPluginServer::loadBundle(const std::string &bundleDir) {
  std::string error;
  const auto manifest = PhPluginManifest::load(bundleDir, &error);
  if (!manifest.isValid()) {
    PH_LOG_WARN("PhPluginServer: '{}' has no usable manifest: {}", bundleDir,
                error);
    return nullptr;
  }

  if (auto *existing = _impl->find(manifest.id)) {
    // A later search root shadowing an earlier one. Explicit and logged rather
    // than resolved by comparing versions, which nobody can predict.
    PH_LOG_INFO("PhPluginServer: '{}' already loaded from '{}', ignoring '{}'",
                manifest.id, existing->bundleDir, bundleDir);
    return existing->pluginInstance;
  }

  const auto platform = PhPluginManifest::platformTag();
  const PhPluginLibrary *library = manifest.libraryFor(platform);
  if (!library) {
    PH_LOG_INFO("PhPluginServer: '{}' ships no binary for {}", manifest.id,
                platform);
    return nullptr;
  }

  const auto root = PhFilePath::resolve(bundleDir);
  addLibrarySearchPath((root / library->module).parent_path());

  Impl::LoadedPlugin loaded;
  loaded.manifest = manifest;
  loaded.bundleDir = PhFilePath::toUtf8(root);

  // Preloads first, by absolute path and in the order the manifest gives: the
  // deterministic answer where the platform's own search cannot reach.
  for (const auto &name : library->preload) {
    const auto path = PhFilePath::toUtf8(root / name);
    if (SDL_SharedObject *handle = SDL_LoadObject(path.c_str())) {
      loaded.preloadHandles.push_back(handle);
    } else {
      PH_LOG_WARN("PhPluginServer: '{}' cannot preload '{}': {}", manifest.id,
                  name, SDL_GetError());
    }
  }

  const auto modulePath = PhFilePath::toUtf8(root / library->module);
  SDL_SharedObject *handle = SDL_LoadObject(modulePath.c_str());
  if (!handle) {
    PH_LOG_WARN("PhPluginServer: '{}' cannot load '{}': {}", manifest.id,
                library->module, SDL_GetError());
    Impl::release(loaded);
    return nullptr;
  }
  loaded.handle = handle;

  auto createFunc = (CreatePluginFunc)SDL_LoadFunction(handle, "createPlugin");
  auto destroyFunc =
      (DestroyPluginFunc)SDL_LoadFunction(handle, "destroyPlugin");
  if (!createFunc || !destroyFunc) {
    PH_LOG_WARN("PhPluginServer: '{}' exports no plugin entry point",
                manifest.id);
    Impl::release(loaded);
    return nullptr;
  }

  PhPlugin *rawPlugin = createFunc();
  if (!rawPlugin) {
    PH_LOG_WARN("PhPluginServer: '{}' created no plugin", manifest.id);
    Impl::release(loaded);
    return nullptr;
  }

  loaded.pluginInstance = std::shared_ptr<PhPlugin>(
      rawPlugin, [destroyFunc](PhPlugin *p) { destroyFunc(p); });

  auto instance = loaded.pluginInstance;
  _impl->loadedPlugins.push_back(std::move(loaded));
  _impl->refreshManifestView();
  PH_LOG_INFO("PhPluginServer: loaded {} {}", manifest.id, manifest.version);
  return instance;
}

void PhPluginServer::unloadPlugin(const std::string &id) {
  auto it = std::ranges::find(_impl->loadedPlugins, id, Impl::idOf);
  if (it == _impl->loadedPlugins.end())
    return;

  Impl::finalizeOne(*it);
  Impl::release(*it);
  _impl->loadedPlugins.erase(it);
  _impl->refreshManifestView();
}

void PhPluginServer::initializePlugins() {
  for (auto &plugin : _impl->loadedPlugins) {
    if (plugin.initialized || !plugin.pluginInstance)
      continue;
    if (plugin.pluginInstance->initialize()) {
      plugin.initialized = true;
    } else {
      // Left loaded on purpose: its types are already in the registry, and
      // unmapping the library would leave them pointing at freed code.
      PH_LOG_WARN("PhPluginServer: '{}' failed to initialize",
                  plugin.manifest.id);
    }
  }
}

void PhPluginServer::finalizePlugins() {
  for (auto it = _impl->loadedPlugins.rbegin();
       it != _impl->loadedPlugins.rend(); ++it)
    Impl::finalizeOne(*it);
}

size_t PhPluginServer::loadedPluginCount() const {
  return _impl->loadedPlugins.size();
}

bool PhPluginServer::isLoaded(const std::string &id) const {
  return _impl->find(id) != nullptr;
}

const std::vector<PhPluginManifest> &PhPluginServer::manifests() const {
  return _impl->manifestView;
}

const PhPluginManifest *
PhPluginServer::manifestOf(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin ? &plugin->manifest : nullptr;
}

std::string PhPluginServer::bundleDir(const std::string &id) const {
  const auto *plugin = _impl->find(id);
  return plugin ? plugin->bundleDir : std::string{};
}

PH_REGISTRATION {
  PhType<PhPluginServer>("PhPluginServer")
      .module("Plugin")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhPluginServer::initialize)
      .method("finalize", &PhPluginServer::finalize)
      .method("loadPluginsFromDirectory",
              &PhPluginServer::loadPluginsFromDirectory)
      .method("loadBundle", &PhPluginServer::loadBundle)
      .method("unloadPlugin", &PhPluginServer::unloadPlugin)
      .method("initializePlugins", &PhPluginServer::initializePlugins)
      .method("finalizePlugins", &PhPluginServer::finalizePlugins)
      .method("loadedPluginCount", &PhPluginServer::loadedPluginCount)
      .method("isLoaded", &PhPluginServer::isLoaded)
      .method("bundleDir", &PhPluginServer::bundleDir);
}
