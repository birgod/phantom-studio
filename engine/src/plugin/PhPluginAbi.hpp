#pragma once

// What a plugin was built against, compiled into the plugin itself.
//
// A plugin and the engine share C++ types across the library boundary, so a
// module built against a different engine, a different build config or a
// different compiler is not merely stale -- loading it is undefined behaviour
// that surfaces as an unexplainable crash somewhere else entirely. Every plugin
// exports this through PH_REGISTER_PLUGIN, PhPluginServer reads it before
// trusting anything else in the module, and a mismatch becomes a readable
// refusal instead.

// Bumped whenever the engine changes something a plugin can see: a virtual in a
// base plugins derive from, a layout in a struct they pass, the reflection
// registration protocol. Must match the `api` in plugin.toml.
#define PH_PLUGIN_ABI_EPOCH 1

#if defined(NDEBUG)
#define PH_BUILD_CONFIG_TAG "release"
#else
#define PH_BUILD_CONFIG_TAG "debug"
#endif

// Enough to tell apart the mismatches that actually break: a different standard
// library, a different MSVC runtime. Not a full toolchain fingerprint.
#if defined(_MSC_VER) && !defined(__clang__)
#define PH_COMPILER_TAG "msvc"
#elif defined(__clang__)
#define PH_COMPILER_TAG "clang"
#elif defined(__GNUC__)
#define PH_COMPILER_TAG "gcc"
#else
#define PH_COMPILER_TAG "unknown"
#endif

#ifndef PH_APP_VERSION
#define PH_APP_VERSION "0.0.0"
#endif

// Plain C layout with only pointers and an int: it has to stay readable even
// when the C++ ABI it is reporting on is the thing that does not match.
extern "C" struct PhPluginAbi {
  int epoch;
  const char *engineVersion;
  const char *buildConfig;
  const char *compiler;
};
