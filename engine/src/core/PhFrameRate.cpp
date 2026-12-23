#include "core/PhFrameRate.hpp"

#include "reflection/PhReflection.hpp"

#include <cmath>

PhFrameRatio phFrameRateToRatio(PhFrameRate rate, float customFps) {
  switch (rate) {
  case PhFrameRate::Fps_2398:
    return {24000, 1001};
  case PhFrameRate::Fps_24:
    return {24, 1};
  case PhFrameRate::Fps_25:
    return {25, 1};
  case PhFrameRate::Fps_2997:
    return {30000, 1001};
  case PhFrameRate::Fps_30:
    return {30, 1};
  case PhFrameRate::Fps_4795:
    return {48000, 1001};
  case PhFrameRate::Fps_48:
    return {48, 1};
  case PhFrameRate::Fps_50:
    return {50, 1};
  case PhFrameRate::Fps_5994:
    return {60000, 1001};
  case PhFrameRate::Fps_60:
    return {60, 1};
  case PhFrameRate::Fps_9590:
    return {96000, 1001};
  case PhFrameRate::Fps_96:
    return {96, 1};
  case PhFrameRate::Fps_100:
    return {100, 1};
  case PhFrameRate::Fps_11988:
    return {120000, 1001};
  case PhFrameRate::Fps_120:
    return {120, 1};
  case PhFrameRate::Fps_Custom:
    break;
  }
  // Thousandths: enough for anything a person types into the field, and honest
  // about being an approximation of one.
  return {static_cast<int>(std::lround(customFps * 1000.0f)), 1000};
}

PhFrameRatio phFrameRatioFromFps(double fps) {
  const int whole = static_cast<int>(std::lround(fps));
  if (std::abs(fps - whole) < 1e-9)
    return {whole, 1};
  const int ntsc = static_cast<int>(std::ceil(fps));
  if (std::abs(fps - ntsc * 1000.0 / 1001.0) < 0.006)
    return {ntsc * 1000, 1001};
  return {static_cast<int>(std::lround(fps * 1000.0)), 1000};
}

float phFrameRateToFps(PhFrameRate rate, float customFps) {
  return static_cast<float>(phFrameRateToRatio(rate, customFps).toFps());
}

PhFrameRate phFrameRateFromRatio(int64_t numerator, int64_t denominator,
                                 float *customFps) {
  if (numerator > 0 && denominator > 0)
    for (int i = 0; i < static_cast<int>(PhFrameRate::Fps_Custom); ++i) {
      const auto rate = static_cast<PhFrameRate>(i);
      const PhFrameRatio r = phFrameRateToRatio(rate, 0.0f);
      if (numerator * r.denominator == denominator * r.numerator)
        return rate;
    }
  if (customFps)
    *customFps = denominator > 0
                     ? static_cast<float>(static_cast<double>(numerator) /
                                          static_cast<double>(denominator))
                     : 0.0f;
  return PhFrameRate::Fps_Custom;
}

PH_REGISTRATION {
  PhEnum<PhFrameRate>("FrameRate")
      .module("Core")
      .value("Fps_2398", PhFrameRate::Fps_2398)
      .value("Fps_24", PhFrameRate::Fps_24)
      .value("Fps_25", PhFrameRate::Fps_25)
      .value("Fps_2997", PhFrameRate::Fps_2997)
      .value("Fps_30", PhFrameRate::Fps_30)
      .value("Fps_4795", PhFrameRate::Fps_4795)
      .value("Fps_48", PhFrameRate::Fps_48)
      .value("Fps_50", PhFrameRate::Fps_50)
      .value("Fps_5994", PhFrameRate::Fps_5994)
      .value("Fps_60", PhFrameRate::Fps_60)
      .value("Fps_9590", PhFrameRate::Fps_9590)
      .value("Fps_96", PhFrameRate::Fps_96)
      .value("Fps_100", PhFrameRate::Fps_100)
      .value("Fps_11988", PhFrameRate::Fps_11988)
      .value("Fps_120", PhFrameRate::Fps_120)
      .value("Fps_Custom", PhFrameRate::Fps_Custom);
}
