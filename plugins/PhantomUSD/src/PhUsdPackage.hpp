#pragma once

#include <filesystem>
#include <string>

// A folder nobody else has, for a package on its way; the caller makes it, and
// takes it away again.
std::filesystem::path phUsdFreshFolder();

// Makes a .usdz of a folder. The stage to open goes first in one: `root`, from
// the folder.
bool phUsdPack(const std::filesystem::path &folder,
               const std::filesystem::path &root, const std::string &package);
