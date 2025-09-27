#pragma once

#include "PhObject.hpp"
#include "PhPluginInterface.hpp"
#include "PhServerInterface.hpp"
#include <memory>
#include <string>
#include <unordered_map>

class PH_API PhPluginServer : public PhServerInterface, public PhObject {
public:
  PhPluginServer() = default;
  virtual ~PhPluginServer() = default;

  bool initialize() override;
  void finalize() override;

  void loadPluginsFromDirectory(const std::string &directoryPath);
  std::shared_ptr<PhPluginInterface> loadPlugin(const std::string &path);
  void unloadPlugin(const std::string &path);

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

  std::unordered_map<std::string, LoadedPlugin> _loadedPlugins;
};
