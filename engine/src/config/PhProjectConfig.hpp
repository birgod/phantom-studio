#pragma once

#include <string>

// Bootstrap configuration: the minimum needed to locate a project before any
// subsystem is up. Everything else belongs in the settings layer, which is only
// readable once the type registry and plugins have been loaded.
struct PhProjectPaths {
  std::string assets = "assets";
};

struct PhProjectConfig {
  std::string name = "MyProject";
  PhProjectPaths paths;
};
