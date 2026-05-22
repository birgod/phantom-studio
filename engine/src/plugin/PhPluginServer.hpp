#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>

class PhPlugin;

class PH_API PhPluginServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPluginServer();
  ~PhPluginServer() override;

  // Delete copy/move to avoid DLL boundary issues
  PhPluginServer(const PhPluginServer &) = delete;
  PhPluginServer &operator=(const PhPluginServer &) = delete;
  PhPluginServer(PhPluginServer &&) = delete;
  PhPluginServer &operator=(PhPluginServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void loadPluginsFromDirectory(const std::string &directoryPath);
  std::shared_ptr<PhPlugin> loadPlugin(const std::string &path);
  void unloadPlugin(const std::string &path);
};
