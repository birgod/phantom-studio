#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Whether the engine looks for the machine's display.
enum class PhEngineDisplay : uint8_t {
  // The machine's, and SDL's offscreen driver when it has none: windows (an
  // output) open but are seen nowhere, and the GPU still works.
  Auto,
  // Never the machine's: the offscreen driver from the start.
  Off,
};

// How much the engine needs a GPU.
enum class PhEngineGpu : uint8_t {
  // Not starting without one.
  Required,
  // One if it can be had; without, scenes step and nothing draws.
  Optional,
  // None, not even looked for.
  Off,
};

// What a front end asks of the engine it starts (PhEngine::initialize). The
// environment is read in one place, fromEnvironment(), so a launch flag and a
// variable mean the same thing and nothing else reads either.
struct PH_API PhEngineConfig {
  // Settings, logs and cache of this machine; empty for the user's own.
  std::string userDir;
  // Recovery for a build that will not start: no plugins at all, or all but
  // these.
  bool safeMode = false;
  std::vector<std::string> disabledPlugins;
  PhEngineDisplay display = PhEngineDisplay::Auto;
  PhEngineGpu gpu = PhEngineGpu::Optional;
  // The graphics API's validation layer: every call checked on the CPU.
  bool gpuValidation = false;
  // Each open scene on a thread of its own; false steps them all in update().
  bool sceneThreads = true;
  // Database passwords for this run, by credential name (--db-password) or by
  // variable (PH_DB_PASSWORD_<NAME>, credentialVariable()). Over the
  // machine's settings, for a machine set up by its launch (a container, a
  // service). Not reflected: nothing reads them back out.
  std::map<std::string, std::string> databasePasswords;

  // PH_USER_DIR, PH_SAFE_MODE=1, PH_DISABLE_PLUGINS=A,B, PH_DISPLAY=off,
  // PH_GPU=required|optional|off, PH_GPU_VALIDATION=1, PH_SCENE_THREADED=0,
  // PH_DB_PASSWORD_<NAME>=<password>.
  static PhEngineConfig fromEnvironment();
  // "name=password", as --db-password gives it. False when it has no '='.
  bool addDatabasePassword(std::string_view given);
  // The variable that gives `credential`'s password: upper case, anything
  // but a letter or digit an underscore ("museum-db" ->
  // PH_DB_PASSWORD_MUSEUM_DB).
  static std::string credentialVariable(std::string_view credential);
};
