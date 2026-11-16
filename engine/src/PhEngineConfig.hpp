#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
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

  // PH_USER_DIR, PH_SAFE_MODE=1, PH_DISABLE_PLUGINS=A,B, PH_DISPLAY=off,
  // PH_GPU=required|optional|off, PH_GPU_VALIDATION=1, PH_SCENE_THREADED=0.
  static PhEngineConfig fromEnvironment();
};
