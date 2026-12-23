#pragma once

#include <algorithm>

// By how much a compressor turns a sound down, from how loud it is.
struct PhAudioReduction {
  struct Settings {
    float threshold = 0.0f; // decibels
    float ratio = 1.0f;     // how many decibels past it are left as one
    float knee = 0.0f;      // over how many decibels around it that sets in
    // How much of the way is gone each frame, down and back (phApproach).
    double attack = 1.0;
    double release = 1.0;
  };

  double value = 0.0; // decibels, 0 or below

  // Audio thread, once a frame, with its level in decibels.
  double next(float level, const Settings &s) {
    const float slope = 1.0f / std::max(1.0f, s.ratio) - 1.0f;
    const float over = level - s.threshold;
    float wanted = 0.0f;
    if (2.0f * over > s.knee)
      wanted = slope * over;
    else if (s.knee > 0.0f && 2.0f * over > -s.knee)
      wanted = slope * (over + s.knee / 2.0f) * (over + s.knee / 2.0f) /
               (2.0f * s.knee);
    value += (wanted - value) * (wanted < value ? s.attack : s.release);
    return value;
  }
};
