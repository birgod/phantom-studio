#pragma once

#include "PhApi.hpp"

// Scene / timeline frame rate. Drop-frame entries (Fps_2398, Fps_2997, ...) are
// the exact NTSC 1000/1001 rates, resolved by phFrameRateToFps().
enum class PhFrameRate {
  Fps_2398,
  Fps_24,
  Fps_25,
  Fps_2997,
  Fps_30,
  Fps_4795,
  Fps_48,
  Fps_50,
  Fps_5994,
  Fps_60,
  Fps_9590,
  Fps_96,
  Fps_100,
  Fps_11988,
  Fps_120,
  Fps_Custom,
};

// Resolve a frame rate to its actual frames-per-second. Fps_Custom returns the
// supplied customFps; every other entry ignores it.
PH_API float phFrameRateToFps(PhFrameRate rate, float customFps);
