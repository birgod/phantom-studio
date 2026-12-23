#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

// A float as an IEEE half (what a GPU reads as half / f16tof32), rounded to
// the nearest; too large is infinity, too small zero.
PH_API uint16_t phFloatToHalf(float value);

// And back, exactly.
PH_API float phHalfToFloat(uint16_t half);
