#pragma once

#include <chrono>
#include <cstdint>

// The one clock everything that happens is timed on: when a sensor took its
// sample, a block of sound was heard, a frame was drawn and shown. Steady, so
// it never jumps as the time of day does, and the same across threads, so any
// two of its times can be compared.
struct PhHostClock {
  // Nanoseconds. Only differences mean anything.
  static int64_t now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }
};
