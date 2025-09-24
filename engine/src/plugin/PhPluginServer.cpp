#include "PhPluginServer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <filesystem>
#include <iostream>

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

// Define the function pointers for plugin creation/destruction
// These functions will be exported by the plugin DLLs
extern "C" {
typedef PhPluginInterface *(*CreatePluginFunc)();
typedef void (*DestroyPluginFunc)(PhPluginInterface *);
}

bool PhPluginServer::initialize() {
  std::cout << "PhPluginServer initialized." << std::endl;
  return true;
}

void PhPluginServer::finalize() {
  std::cout << "PhPluginServer finalizing..." << std::endl;
  // Unload all loaded plugins
  for (auto const &[path, loadedPlugin] : _loadedPlugins) { // Iterate map
    if (loadedPlugin.pluginInstance) {
      loadedPlugin.pluginInstance->finalize();
      if (loadedPlugin.destroyPlugin) {
        loadedPlugin.destroyPlugin(loadedPlugin.pluginInstance.get());
      }
    }
    if (loadedPlugin.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject*>(loadedPlugin.handle));
    }
  }
  _loadedPlugins.clear();
  std::cout << "PhPluginServer finalized." << std::endl;
}

void PhPluginServer::loadPluginsFromDirectory(
    const std::string &directoryPath) {
  std::cout << "Scanning for plugins in directory: " << directoryPath
            << std::endl;

#ifdef PH_PLATFORM_WINDOWS
  const std::string pluginExtension = ".dll";
#elif defined(PH_PLATFORM_LINUX)
  const std::string pluginExtension = ".so";
#elif defined(PH_PLATFORM_MACOS)
  const std::string pluginExtension = ".dylib";
#else
  const std::string pluginExtension = "";
#endif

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
  if (_loadedPlugins.count(path)) { // Use map lookup
    std::cerr << "Plugin already loaded: " << path << std::endl;
    return _loadedPlugins.at(path).pluginInstance;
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

  std::shared_ptr<PhPluginInterface> pluginInstance(
      rawPlugin, [destroyFunc](PhPluginInterface *p) { destroyFunc(p); });

  // Initialize the plugin
  if (!pluginInstance->initialize()) {
    std::cerr << "Failed to initialize plugin: " << path << std::endl;
    return nullptr;
  }

  // Store loaded plugin info
  _loadedPlugins[path] = {handle, pluginInstance, createFunc, destroyFunc};

  std::cout << "Plugin loaded and initialized: " << path << std::endl;
  return pluginInstance;
}

void PhPluginServer::unloadPlugin(const std::string &path) {
  std::cout << "Unloading plugin: " << path << std::endl;

  auto it = _loadedPlugins.find(path);
  if (it != _loadedPlugins.end()) {
    if (it->second.pluginInstance) {
      it->second.pluginInstance->finalize();
      it->second.pluginInstance.reset();
    }
    if (it->second.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject*>(it->second.handle));
    }
    _loadedPlugins.erase(it);
    std::cout << "Plugin unloaded: " << path << std::endl;
    return;
  }
  std::cerr << "Plugin not found or already unloaded: " << path << std::endl;
}
