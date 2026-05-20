#pragma once

#include "PhApi.hpp"
#include "PhProjectConfig.hpp"
#include <string>

// TOML-based backend for loading and saving project configuration files.
// Paths can be absolute, relative to the CWD, or virtual PhFile paths.
class PH_API PhConfigBackend {
public:
  static bool loadProject(PhProjectConfig &cfg, const std::string &path);
  static bool saveProject(const PhProjectConfig &cfg, const std::string &path);

  static bool loadEngine(PhEngineConfig &cfg, const std::string &path);
  static bool saveEngine(const PhEngineConfig &cfg, const std::string &path);

  static bool loadPlugin(PhPluginConfig &cfg, const std::string &path);
  static bool savePlugin(const PhPluginConfig &cfg, const std::string &path);
};
