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
// Ask that the calling thread's timers go off when they were set for. A
// thread that paces something by sleeping -- a scene its steps, an output its
// frames -- counts on a sleep ending on time, give or take what it then makes
// up by spinning. An OS that lets timers slip so as to wake the processor
// less often has to be told that this is not a thread to do it to: macOS,
// which otherwise wakes one some 3ms late, and within about 1ms when asked.
PH_API void setCurrentThreadTimersPrecise();
PH_API uint32_t hardwareConcurrency();

// Ask the OS not to throttle this process for looking idle: no visible window,
// none in front. A show is exactly that -- the editor in the tray, an output
// that is a stream rather than a window -- and still has to keep time. True
// when the OS took the request; false where there is nothing to ask.
PH_API bool exemptProcessFromBackgroundThrottling();

} // namespace PhThread
