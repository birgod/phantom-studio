#pragma once

#include "reflection/PhApi.hpp"

#include <string>

// What this build is. Stamped in by CMake (see the top-level CMakeLists), and
// reflected, so the About dialog, a log header and an AI asking what it is
// driving all read the same answer rather than each carrying its own copy.
class PH_API PhVersion {
public:
  // "Phantom Studio"
  static std::string name();
  static std::string version();
  // Short commit the binaries were built from, or "unknown" outside a checkout.
  static std::string commit();
  // Version and commit joined by '#': the one string worth pasting into a bug
  // report.
  static std::string full();
  static std::string copyright();
};
