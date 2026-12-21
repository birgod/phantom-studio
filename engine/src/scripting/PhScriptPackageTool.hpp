#pragma once

#include "os/PhProcess.hpp"
#include "reflection/PhApi.hpp"
#include "scripting/PhScriptPackage.hpp"

#include <chrono>
#include <cstddef>
#include <stop_token>
#include <string>
#include <vector>

// What a PhScriptPackageBackend does the same way whatever its tool is.

// What a run of a package tool said.
struct PH_API PhScriptToolResult {
  int code = -1;
  std::string output; // its last lines
  bool stopped = false;
};

struct PH_API PhScriptToolOptions {
  // Over this process's.
  std::vector<PhProcess::EnvVar> environment;
  std::vector<std::string> unset;
  // Where it runs. Empty: here.
  std::string directory;
  // Lines of what it said to keep, the last ones; 0 for all.
  size_t keepLines = 30;
  // Ended once it took longer; 0 for never.
  std::chrono::seconds timeout{0};
};

// Runs `program args...` until it ends or `stop` is asked, which ends it and
// all it started.
PH_API PhScriptToolResult phRunScriptTool(const std::string &program,
                                          const std::vector<std::string> &args,
                                          std::stop_token stop,
                                          const PhScriptToolOptions &options);

// A sync that did not work, said in the log as well. `language` as a person
// calls it.
PH_API PhScriptPackageStatus phScriptPackagesFailed(const std::string &language,
                                                    std::string message,
                                                    std::string output = {});

// Has the scripts of `language` build again: they depend on what was just
// fetched only then. Any thread.
PH_API void phRebuildScripts(const std::string &language);
