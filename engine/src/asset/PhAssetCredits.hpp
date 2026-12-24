#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>

// The credits of what is in `folder` from asset sites, as text for a person:
// what it is called, by whom, where it is from and its licence (PhAssetOrigin
// of the .asset files). Empty when nothing there is from one. Reads files only:
// any thread.
PH_API std::string phAssetCredits(const std::filesystem::path &folder);
