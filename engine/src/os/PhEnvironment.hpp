#pragma once

#include "reflection/PhApi.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The process's environment variables, in UTF-8 on every system.
//
// An empty value is no value: Windows' C runtime keeps no empty variables, so
// get() reads one as unset everywhere and set() with "" unsets.
//
// ⚠️ Not safe against another thread reading or writing the environment at
// the same time, a library's getenv() included: change it before the threads
// that read it start.
class PH_API PhEnvironment {
public:
  static std::optional<std::string> get(std::string_view name);
  // For this process and what it starts from now on. On Windows the system's
  // copy too, which LoadLibrary searches PATH in.
  static void set(std::string_view name, std::string_view value);
  static void unset(std::string_view name);
  // Puts on PATH, after what is there, the folders command line tools are
  // installed to. A program started from the desktop is not given them -- on
  // macOS it has the system's alone -- and a tool looks there for the others it
  // runs, as gopls does for go.
  static void addToolFolders();
  // Every variable as name and value, in no set order.
  static std::vector<std::pair<std::string, std::string>> all();
};
