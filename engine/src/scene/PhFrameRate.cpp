#include "PhFrameRate.hpp"
#include "PhReflection.hpp"

float phFrameRateToFps(PhFrameRate rate, float customFps) {
  switch (rate) {
  case PhFrameRate::Fps_2398:
    return 24000.0f / 1001.0f;
  case PhFrameRate::Fps_24:
    return 24.0f;
  case PhFrameRate::Fps_25:
    return 25.0f;
  case PhFrameRate::Fps_2997:
    return 30000.0f / 1001.0f;
  case PhFrameRate::Fps_30:
    return 30.0f;
  case PhFrameRate::Fps_4795:
    return 48000.0f / 1001.0f;
  case PhFrameRate::Fps_48:
    return 48.0f;
  case PhFrameRate::Fps_50:
    return 50.0f;
  case PhFrameRate::Fps_5994:
    return 60000.0f / 1001.0f;
  case PhFrameRate::Fps_60:
    return 60.0f;
  case PhFrameRate::Fps_9590:
    return 96000.0f / 1001.0f;
  case PhFrameRate::Fps_96:
    return 96.0f;
  case PhFrameRate::Fps_100:
    return 100.0f;
  case PhFrameRate::Fps_11988:
    return 120000.0f / 1001.0f;
  case PhFrameRate::Fps_120:
    return 120.0f;
  case PhFrameRate::Fps_Custom:
    return customFps;
  }
  return customFps;
}

PH_REGISTRATION {
  PhEnum<PhFrameRate>("PhFrameRate")
      .module("Phantom.Scene")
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
