#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// Says to whoever is at this machine that something went wrong, in a window of
// the system's own, and waits until it is closed. For a program started with a
// double click, whose log nobody has open: works before the engine is up and
// after it failed to come up. False when there is nowhere to show it.
PH_API bool phShowError(const std::string &title, const std::string &text);