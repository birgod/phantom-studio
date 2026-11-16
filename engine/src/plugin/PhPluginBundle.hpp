#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// Where a plugin's own files are, asked from its code: the folder of the
// module `address` (any function of the plugin's) was loaded from,
// <bundle>/bin/<platform>, and the bundle itself. Found from the code rather
// than asked of a plugin server, so they answer whichever server loaded it.
// Empty when that code is not in a bundle (a test executable).
PH_API std::string phModuleDirOf(const void *address);
PH_API std::string phBundleDirOf(const void *address);
