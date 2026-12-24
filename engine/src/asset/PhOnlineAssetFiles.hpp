#pragma once

#include "asset/PhAssetSource.hpp"

#include <filesystem>
#include <stop_token>
#include <string>

// What a folder or a file for something of this name may be called on every
// system.
PH_API std::string phAssetFileName(const std::string &name);

// What PhAssetSourceServer does with the files of a variant once they are
// here. Neither needs the main thread.

// Whether a path somebody else gave stays in the folder it is for, on every
// system.
bool phStaysInside(const std::string &path);

// Takes out of the archives of `variant`, which are in `archives`, what
// `source` wants of them, into `folder`, and deletes them. The variant's files
// are then those. False, with `error`, when one is broken or has nothing of
// use.
bool phUnpackArchives(const PhAssetSource &source,
                      const std::filesystem::path &archives,
                      const std::filesystem::path &folder,
                      const std::stop_token &stop,
                      PhOnlineAssetVariant &variant, std::string &error);

// Makes one picture of the maps the PBR material takes together: roughness and
// metalness, and the opacity in the alpha of the base colour. Those they are
// made of are deleted, and no longer the variant's.
bool phCombineMaps(const std::filesystem::path &folder,
                   PhOnlineAssetVariant &variant, std::string &error);
