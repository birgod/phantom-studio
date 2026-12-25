#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct PhPackKey;

struct PH_API PhPackedProject {
  size_t files = 0;
  // What stays a file of its own, from the project and with '/'.
  std::vector<std::string> loose;
  std::string error; // nothing was taken away when there is one
};

// Moves the files of an exported project into one pack: its scenes and
// settings, the compiled shaders, and the sources of assets whose type reads
// them packed (PhMeta::PacksSource). A movie, a model or a script stays where
// it is, as does whatever such a file or a property names by its path: who
// opens a path may not know of packs.
//
// `project` is the copy that is shipped, `assets` the folder in it. With a key
// the pack is encrypted; what stays beside it is not.
PH_API PhPackedProject phPackProject(const std::filesystem::path &project,
                                     const std::filesystem::path &assets,
                                     const std::filesystem::path &pack,
                                     const PhPackKey *key = nullptr);
