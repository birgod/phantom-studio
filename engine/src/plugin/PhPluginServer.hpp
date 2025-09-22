#pragma once

#include "PhPluginInterface.hpp"
#include "PhServer.hpp"
#include <memory>
#include <string>
#include <unordered_map>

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
  PH_METHOD(std::shared_ptr<PhPluginInterface>, loadPlugin,
            const std::string &path);
  PH_METHOD(void, unloadPlugin, const std::string &path);

private:
  // Internal structure to hold plugin data
  struct LoadedPlugin {
    // path is now the key in the map, so no need to store it here
    void *handle = nullptr; // Use void* for SDL_LoadObject handle
    std::shared_ptr<PhPluginInterface> pluginInstance;
    // Function pointer to create plugin instance
    PhPluginInterface *(*createPlugin)() = nullptr;
    // Function pointer to destroy plugin instance
    void (*destroyPlugin)(PhPluginInterface *) = nullptr;
  };

  std::unordered_map<std::string, LoadedPlugin>
      _loadedPlugins; // Changed to unordered_map
};
