#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>

enum class PhSimdBlendMode : uint8_t { Normal, Add, Multiply, Screen };

// `over` onto `dst` (both a row of `pixels` RGBA8 pixels), in place: each
// channel mixed by over's alpha times `opacity` (0..1), the colour through
// `mode`. What PhImageOps::blend does to each row.
PH_API void phSimdBlendRgba8(uint8_t *dst, const uint8_t *over, size_t pixels,
                             PhSimdBlendMode mode, float opacity);
