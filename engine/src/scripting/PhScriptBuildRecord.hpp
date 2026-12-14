#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <string>
#include <vector>

// What a compiled language's build was made from, in a form that does not
// depend on where the project is: a line per source -- its path relative to
// `root`, then the SHA-256 of its contents -- sorted. Kept beside the build,
// it says where that build can be used without building again: an export
// running where the language's toolchain is not installed.
PH_API std::string
phScriptSourceRecord(const std::filesystem::path &root,
                     const std::vector<std::filesystem::path> &sources);
