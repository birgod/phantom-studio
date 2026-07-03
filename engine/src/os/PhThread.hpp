#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <string_view>

// Cross-platform thread utilities. Ownership and lifecycle use std::jthread
// directly; these helpers cover the platform-specific bits STL does not.
// Name/priority act on the calling thread, so invoke them from inside the
// thread body (required on macOS, race-free everywhere).
namespace PhThread {

enum class Priority { Low, Normal, High };

PH_API void setCurrentThreadName(std::string_view name);
PH_API void setCurrentThreadPriority(Priority priority);
PH_API uint32_t hardwareConcurrency();

} // namespace PhThread
