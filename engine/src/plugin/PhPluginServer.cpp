#include "PhPluginServer.hpp"
#include "PhPluginInterface.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <filesystem>
#include <iostream>
#include <unordered_map>

// Function pointer types for plugin creation/destruction
extern "C" {
typedef PhPluginInterface *(*CreatePluginFunc)();
typedef void (*DestroyPluginFunc)(PhPluginInterface *);
}

struct PhPluginServer::Impl {
  // Internal structure to hold plugin data
  struct LoadedPlugin {
    void *handle = nullptr; // SDL_SharedObject*
    std::shared_ptr<PhPluginInterface> pluginInstance;
    CreatePluginFunc createPlugin = nullptr;
    DestroyPluginFunc destroyPlugin = nullptr;
  };

  std::unordered_map<std::string, LoadedPlugin> loadedPlugins;

  // Helper methods
  std::string getPlatformExtension() const;
  void unloadAllPlugins();
};

// --- Constructor & Destructor ---
PhPluginServer::PhPluginServer() : _impl(std::make_unique<Impl>()) {}

PhPluginServer::~PhPluginServer() = default;

// --- Interface Implementation ---
bool PhPluginServer::initialize() {
  std::cout << "PhPluginServer initialized." << std::endl;
  return true;
}

void PhPluginServer::finalize() {
  std::cout << "PhPluginServer finalizing..." << std::endl;
  _impl->unloadAllPlugins();
  std::cout << "PhPluginServer finalized." << std::endl;
}

// --- Plugin Management ---
void PhPluginServer::loadPluginsFromDirectory(
    const std::string &directoryPath) {
  std::cout << "Scanning for plugins in directory: " << directoryPath
            << std::endl;

  const std::string pluginExtension = _impl->getPlatformExtension();
  if (pluginExtension.empty()) {
    std::cerr << "Unsupported platform for dynamic library loading."
              << std::endl;
    return;
  }

  for (const auto &entry : std::filesystem::directory_iterator(directoryPath)) {
    if (entry.is_regular_file() &&
        entry.path().extension() == pluginExtension) {
      loadPlugin(entry.path().string());
    }
  }
}

std::shared_ptr<PhPluginInterface>
PhPluginServer::loadPlugin(const std::string &path) {
  std::cout << "Loading plugin: " << path << std::endl;

  // Check if already loaded
  if (_impl->loadedPlugins.count(path)) {
    std::cerr << "Plugin already loaded: " << path << std::endl;
    return _impl->loadedPlugins.at(path).pluginInstance;
  }

  // Load the shared library
  SDL_SharedObject *handle = SDL_LoadObject(path.c_str());
  if (!handle) {
    std::cerr << "Failed to load plugin " << path << ": " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  // Get function pointers for creating and destroying the plugin
  CreatePluginFunc createFunc =
      (CreatePluginFunc)SDL_LoadFunction(handle, "createPlugin");
  DestroyPluginFunc destroyFunc =
      (DestroyPluginFunc)SDL_LoadFunction(handle, "destroyPlugin");

  if (!createFunc || !destroyFunc) {
    std::cerr << "Failed to find createPlugin/destroyPlugin functions in "
              << path << ": " << SDL_GetError() << std::endl;
    SDL_UnloadObject(handle);
    return nullptr;
  }

  // Create plugin instance
  PhPluginInterface *rawPlugin = createFunc();
  if (!rawPlugin) {
    std::cerr << "Failed to create plugin instance for " << path << std::endl;
    SDL_UnloadObject(handle);
    return nullptr;
  }

  // Wrap in shared_ptr with custom deleter
  std::shared_ptr<PhPluginInterface> pluginInstance(
      rawPlugin, [destroyFunc](PhPluginInterface *p) {
        if (p)
          destroyFunc(p);
      });

  // Initialize the plugin
  if (!pluginInstance->initialize()) {
    std::cerr << "Failed to initialize plugin: " << path << std::endl;
    SDL_UnloadObject(handle);
    return nullptr;
  }

  // Store loaded plugin info
  _impl->loadedPlugins[path] = {handle, pluginInstance, createFunc,
                                destroyFunc};

  std::cout << "Plugin loaded and initialized: " << path << std::endl;
  return pluginInstance;
}

void PhPluginServer::unloadPlugin(const std::string &path) {
  std::cout << "Unloading plugin: " << path << std::endl;

  auto it = _impl->loadedPlugins.find(path);
  if (it != _impl->loadedPlugins.end()) {
    if (it->second.pluginInstance) {
      it->second.pluginInstance->finalize();
      it->second.pluginInstance.reset();
    }
    if (it->second.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(it->second.handle));
    }
    _impl->loadedPlugins.erase(it);
    std::cout << "Plugin unloaded: " << path << std::endl;
    return;
  }
  std::cerr << "Plugin not found or already unloaded: " << path << std::endl;
}

// --- Helper Methods Implementation ---
std::string PhPluginServer::Impl::getPlatformExtension() const {
#ifdef PH_PLATFORM_WINDOWS
  return ".dll";
#elif defined(PH_PLATFORM_LINUX)
  return ".so";
#elif defined(PH_PLATFORM_MACOS)
  return ".dylib";
#else
  return "";
#endif
}

void PhPluginServer::Impl::unloadAllPlugins() {
  // Unload all loaded plugins
  for (auto const &[path, loadedPlugin] : loadedPlugins) {
    if (loadedPlugin.pluginInstance) {
      loadedPlugin.pluginInstance->finalize();
      if (loadedPlugin.destroyPlugin) {
        loadedPlugin.destroyPlugin(loadedPlugin.pluginInstance.get());
      }
    }
    if (loadedPlugin.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(loadedPlugin.handle));
    }
  }
  loadedPlugins.clear();
}

// --- Registration ---
PH_REGISTRATION {
  PhType<PhPluginServer>("PhPluginServer")
      .constructor<>()
      .base_class<PhServerInterface>()
      .base_class<PhObject>()
      .method("initialize", &PhPluginServer::initialize)
      .method("finalize", &PhPluginServer::finalize)
      .method("loadPluginsFromDirectory",
              &PhPluginServer::loadPluginsFromDirectory)
      .method("loadPlugin", &PhPluginServer::loadPlugin)
      .method("unloadPlugin", &PhPluginServer::unloadPlugin);
}
