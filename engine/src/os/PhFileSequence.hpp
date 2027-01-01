#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// Files that are one thing over time, numbered at the end of their names:
// smoke.0001.vdb, smoke.0002.vdb, ...
//
// Numbers alone do not make one: cloud_1.vdb to cloud_5.vdb are five clouds. It
// takes three digits or more, as programs write them, or Many files.
struct PH_API PhFileSequence {
  static constexpr size_t Many = 10;

  // In the order of their numbers. What is missing between them is not there.
  std::vector<std::string> files;

  bool isOne() const { return files.size() > 1; }

  // The one that the file at `path` is in, whichever of it that is; that file
  // alone when it is in none. Empty when there is no such file.
  static PhFileSequence of(const std::string &path);
};
