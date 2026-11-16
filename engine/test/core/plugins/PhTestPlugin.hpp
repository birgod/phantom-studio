#pragma once

#include <plugin/PhPlugin.hpp>

#include <cstdlib>
#include <fstream>
#include <string>

// Shared body of the plugins PhPluginServerTest loads for real.
//
// They report through a file named by PH_TEST_PLUGIN_LOG rather than through
// symbols, because that is the only channel that survives the library boundary
// the test is there to exercise.
namespace PhTestPlugin {

inline void record(const std::string &event) {
  const char *path = std::getenv("PH_TEST_PLUGIN_LOG");
  if (!path)
    return;
  std::ofstream file(path, std::ios::app);
  file << event << '\n';
}

} // namespace PhTestPlugin
