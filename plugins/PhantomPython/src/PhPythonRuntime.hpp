#pragma once

#include <filesystem>
#include <string>
#include <vector>

// The Python scripts run in, settled before the interpreter starts.
//
// The interpreter is the one the plugin was linked with: the one it carries
// (runtime/<platform>/, preloaded before the module), so its home is wherever
// that library was mapped from; or the system's, which finds its own.
// PythonSettings can add the packages of an installation or virtual
// environment of the same version -- builds of one version share an ABI, so
// what pip installed there, compiled extensions included, imports here.
struct PhPythonRuntime {
  // Its prefix, the folder Lib/ is in; empty leaves it to Python.
  std::filesystem::path home;
  // What sys.executable reports, for pip and subprocesses; may be empty.
  std::filesystem::path executable;
  // Package folders added once the interpreter is up, as site directories.
  std::vector<std::string> sitePackages;
  // Which one, for the log.
  std::string description;

  // `installation` is the setting. False with `why` when it names nothing
  // usable.
  static bool find(const std::string &installation, PhPythonRuntime &runtime,
                   std::string &why);
};
