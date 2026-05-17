#pragma once

#include "PhEditorConfig.hpp"
#include <string>

class PhEditorConfigBackend {
public:
  static bool load(PhEditorConfig &cfg, const std::string &path);
  static bool save(const PhEditorConfig &cfg, const std::string &path);
};
