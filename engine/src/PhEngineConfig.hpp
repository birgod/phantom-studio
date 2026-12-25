#pragma once

#include "network/PhShowGroup.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <optional>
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
  // The project this run is for, when that is known before it opens (its folder
  // or its phantom.toml), or the one this person had open last. Nothing is
  // opened here: the plugins it turned off are left out from the start, because
  // one that is loaded stays.
  std::string project;
  bool lastProject = false;
  PhEngineDisplay display = PhEngineDisplay::Auto;
  PhEngineGpu gpu = PhEngineGpu::Optional;
  // The graphics API's validation layer: every call checked on the CPU.
  bool gpuValidation = false;
  // Each open scene on a thread of its own; false steps them all in update().
  bool sceneThreads = true;
  // Secrets for this run (a database's password, a webhook's key), by name
  // (--secret) or by variable (PH_SECRET_<NAME>, secretVariable()). Over the
  // machine's settings, for a machine set up by its launch (a container, a
  // service). Not reflected: nothing reads them back out.
  std::map<std::string, std::string> secrets;

  // This machine among several that play one show (PhShowGroup), over its
  // settings: what it is called, what it does, and where its leader is.
  std::string machine;
  std::optional<PhShowRole> showRole;
  std::string showLeader;

  // What the application is called that this run is, when it is one of its own
  // (an export: PhExportedApp) and not a tool of Phantom Studio's. Its windows
  // then go by this name and are listed by the desktop, the last of them
  // closing ends it, and it has the plugins it came with and none that were
  // installed on this machine.
  std::string application;
  // What the desktop knows its windows by (PhExportedApp::identifier).
  std::string applicationId;

  // PH_USER_DIR, PH_SAFE_MODE=1, PH_DISABLE_PLUGINS=A,B, PH_DISPLAY=off,
  // PH_GPU=required|optional|off, PH_GPU_VALIDATION=1, PH_SCENE_THREADED=0,
  // PH_SECRET_<NAME>=<secret>, PH_MACHINE.
  static PhEngineConfig fromEnvironment();
  // "name=secret", as --secret gives it. False when it has no '='.
  bool addSecret(std::string_view given);
  // The one called `name`, a flag before a variable.
  std::optional<std::string> secret(const std::string &name) const;
  // The variable that gives the secret called `name`: upper case, anything
  // but a letter or digit an underscore ("museum-db" -> PH_SECRET_MUSEUM_DB).
  static std::string secretVariable(std::string_view name);
};
