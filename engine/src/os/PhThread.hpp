#pragma once

#include "reflection/PhApi.hpp"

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
// What the calling thread last asked for.
PH_API Priority currentThreadPriority();
// Ask that the calling thread be on time: that a sleep of its ends when it was
// set to, and that the thread is then run. A thread that paces something by
// sleeping -- a scene its steps, an output its frames -- counts on both, give
// or take what it makes up by spinning at the end. Windows and Linux give
// both unasked. macOS gives neither: it lets a thread's timers slip to wake
// the processor less often, and a thread of ordinary priority waits its turn
// behind whatever else of ordinary priority is running (see the definition).
PH_API void setCurrentThreadPunctual();
PH_API uint32_t hardwareConcurrency();
// How many threads one heavy computation in the background -- an inference: a
// transcription, a voice -- should spread over, when no one has said: a
// quarter of the machine, so two at once still leave the scenes their cores.
PH_API uint32_t backgroundComputeThreads();

// Ask the OS not to throttle this process for looking idle: no visible window,
// none in front. A show is exactly that -- the editor in the tray, an output
// that is a stream rather than a window -- and still has to keep time. True
// when the OS took the request; false where there is nothing to ask.
PH_API bool exemptProcessFromBackgroundThrottling();

} // namespace PhThread
