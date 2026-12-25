#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>
#include <vector>

struct PhPackKey;

struct PH_API PhPackedProject {
  size_t files = 0;
  // How many pictures were compressed for the GPU, those of models too.
  size_t compressed = 0;
  // What stays a file of its own, from the project and with '/'.
  std::vector<std::string> loose;
  // What only a model was read from and is in that now (a .bin, its textures):
  // taken away.
  std::vector<std::string> inModels;
  std::string error; // nothing was taken away when there is one
};

// Moves the files of an exported project into one pack: its scenes and
// settings, the compiled shaders, and the sources of assets whose type reads
// them packed (PhMeta::PacksSource). A movie or a script stays where it is, as
// does whatever such a file or a property names by its path: who opens a path
// may not know of packs.
//
// Models, and with `compressesPictures` the pictures of surfaces, are in it as
// the engine and the GPU take them (PhProjectCook). A model that comes in
// variants, or that a plugin reads in its own way (a VRM), stays where it is.
//
// One whose licence asks that nobody can take it out (PhAssetOrigin::
// isProtected) is in the pack, or there is none and `error` names it.
//
// `project` is the copy that is shipped, `assets` the folder in it. With a key
// the pack is encrypted; what stays beside it is not.
PH_API PhPackedProject phPackProject(const std::filesystem::path &project,
                                     const std::filesystem::path &assets,
                                     const std::filesystem::path &pack,
                                     const PhPackKey *key = nullptr,
                                     bool compressesPictures = true);
