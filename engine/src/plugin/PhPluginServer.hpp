#pragma once

#include "PhPlugin.hpp"
#include "PhServer.hpp"
#include <SDL/SDL.h> // For SDL_LoadObject, etc.
#include <memory>
#include <string>
#include <unordered_map> // Use unordered_map instead of map

// Forward declaration for plugin handle
// SDL_RWops* is used as a generic handle for SDL_LoadObject

class PhPluginServer : public PhServer {
  PH_CLASS(PhPluginServer, PhServer)

public:
  PhPluginServer();
  ~PhPluginServer();

  // PhServer interface
  PH_METHOD_OVERRIDE(bool, initialize);
  PH_METHOD_OVERRIDE(void, finalize);

  // Plugin management methods
  PH_METHOD(void, loadPluginsFromDirectory, const std::string &directoryPath);
  PH_METHOD(std::shared_ptr<PhPlugin>, loadPlugin, const std::string &path);
  PH_METHOD(void, unloadPlugin, const std::string &path);

private:
  // Internal structure to hold plugin data
  struct LoadedPlugin {
    // path is now the key in the map, so no need to store it here
    void *handle = nullptr; // Use void* for SDL_LoadObject handle
    std::shared_ptr<PhPlugin> pluginInstance;
    // Function pointer to create plugin instance
    PhPlugin *(*createPlugin)() = nullptr;
    // Function pointer to destroy plugin instance
    void (*destroyPlugin)(PhPlugin *) = nullptr;
  };

  std::unordered_map<std::string, LoadedPlugin>
      _loadedPlugins; // Changed to unordered_map
};
