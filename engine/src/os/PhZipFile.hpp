#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <optional>
#include <string>

// One file out of a zip archive, for formats that are one with a name of their
// own (a GDTF fixture). `archive` is a path as PhFilePath::resolve takes it.
// Nothing when it is no archive, has no such file (whatever its case), or when
// it would be larger than `most` unpacked: what an archive claims of itself is
// not to fill the memory.
PH_API std::optional<std::string>
phReadFromZip(const std::string &archive, const std::string &name, size_t most);