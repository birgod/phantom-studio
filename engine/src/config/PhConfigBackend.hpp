#pragma once

#include "PhApi.hpp"
#include "PhProjectConfig.hpp"
#include <string>

// TOML-based backend for loading and saving phantom.toml.
// Paths can be absolute, relative to the CWD, or virtual PhFile paths.
class PH_API PhConfigBackend {
public:
  static bool loadProject(PhProjectConfig &cfg, const std::string &path);
  static bool saveProject(const PhProjectConfig &cfg, const std::string &path);
};
