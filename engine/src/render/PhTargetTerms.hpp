#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>

// What a 2D shader is told of the texture it draws into: 1 for linear light, 0
// for a signal of 8 bits, where whatever has values between their steps is
// dithered (dither.hlsli), and 2 for one that holds them.
inline int32_t phTargetTerms(PhGpuTextureFormat format) {
  if (phHoldsLinearLight(format))
    return 1;
  return phIsFinerThan8Bits(format) ? 2 : 0;
}

// What an SDR picture is drawn into: 16 bits a channel, or 8 on a GPU that
// cannot draw into those.
PH_API PhGpuTextureFormat phSignalTargetFormat();
