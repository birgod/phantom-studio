#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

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

// A rate as what it actually is: a ratio. The NTSC entries are 1000/1001 of an
// integer rate, and no floating-point number is equal to one of them -- 59.94
// is 59.940059940..., so a stream that declares 59.94 and a card running at
// 60000/1001 drift apart by a frame roughly every quarter of an hour.
//
// Anything that hands a rate to something outside the engine says it this way,
// because that is how those interfaces ask: NDI writes frame_rate_N /
// frame_rate_D into every frame, and DeckLink expresses scheduled playback in
// the mode's BMDTimeValue / BMDTimeScale.
struct PhFrameRatio {
  int numerator = 60;
  int denominator = 1;

  double toFps() const {
    return denominator > 0 ? static_cast<double>(numerator) /
                                 static_cast<double>(denominator)
                           : 0.0;
  }
};

// The exact ratio. Fps_Custom has no exact form to give -- it is a number
// somebody typed -- so it comes back as thousandths.
PH_API PhFrameRatio phFrameRateToRatio(PhFrameRate rate, float customFps);

// The ratio a number stands for: 59.94 is 60000/1001, 60 is 60/1, anything
// else in thousandths.
PH_API PhFrameRatio phFrameRatioFromFps(double fps);

// Resolve a frame rate to its actual frames-per-second. Fps_Custom returns the
// supplied customFps; every other entry ignores it.
//
// Derived from phFrameRateToRatio so there is one table, not two that can
// disagree.
PH_API float phFrameRateToFps(PhFrameRate rate, float customFps);

// The entry that is exactly `numerator` / `denominator` (240000/8008 is
// Fps_2997), compared as a ratio. Fps_Custom when none is, with the rate in
// `customFps` when given.
PH_API PhFrameRate phFrameRateFromRatio(int64_t numerator, int64_t denominator,
                                        float *customFps = nullptr);
