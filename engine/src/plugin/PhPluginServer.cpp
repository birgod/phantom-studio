#include "PhPluginServer.hpp"
#include "PhFilePath.hpp"
#include "PhPlugin.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <filesystem>
#include <unordered_map>

extern "C" {
typedef PhPlugin *(*CreatePluginFunc)();
typedef void (*DestroyPluginFunc)(PhPlugin *);
}

struct PhPluginServer::Impl {
  struct LoadedPlugin {
    void *handle = nullptr;
    std::shared_ptr<PhPlugin> pluginInstance;
    CreatePluginFunc createPlugin = nullptr;
    DestroyPluginFunc destroyPlugin = nullptr;
  };

  std::unordered_map<std::string, LoadedPlugin> loadedPlugins;

  std::string getPlatformExtension() const;
  void unloadAllPlugins();
};

PhPluginServer::PhPluginServer() : _impl(std::make_unique<Impl>()) {}

PhPluginServer::~PhPluginServer() = default;

bool PhPluginServer::initialize() { return true; }

void PhPluginServer::finalize() { _impl->unloadAllPlugins(); }

void PhPluginServer::loadPluginsFromDirectory(
    const std::string &directoryPath) {
  const std::string pluginExtension = _impl->getPlatformExtension();
  if (pluginExtension.empty())
    return;

  for (const auto &entry : std::filesystem::directory_iterator(
           PhFilePath::resolve(directoryPath))) {
    if (entry.is_regular_file() &&
        entry.path().extension() == pluginExtension) {
      loadPlugin(PhFilePath::toUtf8(entry.path()));
    }
  }
}

std::shared_ptr<PhPlugin> PhPluginServer::loadPlugin(const std::string &path) {
  if (_impl->loadedPlugins.contains(path))
    return _impl->loadedPlugins.at(path).pluginInstance;

  SDL_SharedObject *handle = SDL_LoadObject(path.c_str());
  if (!handle)
    return nullptr;

  CreatePluginFunc createFunc =
      (CreatePluginFunc)SDL_LoadFunction(handle, "createPlugin");
  DestroyPluginFunc destroyFunc =
      (DestroyPluginFunc)SDL_LoadFunction(handle, "destroyPlugin");

  if (!createFunc || !destroyFunc) {
    SDL_UnloadObject(handle);
    return nullptr;
  }

  PhPlugin *rawPlugin = createFunc();
  if (!rawPlugin) {
    SDL_UnloadObject(handle);
    return nullptr;
  }

  std::shared_ptr<PhPlugin> pluginInstance(rawPlugin,
                                           [destroyFunc](PhPlugin *p) {
                                             if (p)
                                               destroyFunc(p);
                                           });

  if (!pluginInstance->initialize()) {
    SDL_UnloadObject(handle);
    return nullptr;
  }

  _impl->loadedPlugins[path] = {handle, pluginInstance, createFunc,
                                destroyFunc};
  return pluginInstance;
}

void PhPluginServer::unloadPlugin(const std::string &path) {
  auto it = _impl->loadedPlugins.find(path);
  if (it == _impl->loadedPlugins.end())
    return;

  if (it->second.pluginInstance) {
    it->second.pluginInstance->finalize();
    it->second.pluginInstance.reset();
  }
  if (it->second.handle) {
    SDL_UnloadObject(static_cast<SDL_SharedObject *>(it->second.handle));
  }
  _impl->loadedPlugins.erase(it);
}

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
  for (auto &[path, loadedPlugin] : loadedPlugins) {
    if (loadedPlugin.pluginInstance) {
      loadedPlugin.pluginInstance->finalize();
      loadedPlugin.pluginInstance.reset();
    }
    if (loadedPlugin.handle) {
      SDL_UnloadObject(static_cast<SDL_SharedObject *>(loadedPlugin.handle));
    }
  }
  loadedPlugins.clear();
}

PH_REGISTRATION {
  PhType<PhPluginServer>("PhPluginServer")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhPluginServer::initialize)
      .method("finalize", &PhPluginServer::finalize)
      .method("loadPluginsFromDirectory",
              &PhPluginServer::loadPluginsFromDirectory)
      .method("loadPlugin", &PhPluginServer::loadPlugin)
      .method("unloadPlugin", &PhPluginServer::unloadPlugin);
}
