#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

// Randomness that is worked out rather than drawn: the same number gives the
// same one every time and on every machine. Another seed gives another of it.
class PH_API PhNoise {
public:
  // 0 to 1, for one number unlike for the next.
  static double random(double x, uint64_t seed = 0);
  // -1 to 1, on a smooth way from each whole number to the next.
  static double smooth(double x, uint64_t seed = 0);
  // -1 to 1 and 0 at the whole numbers, smooth in space and as `w` goes on.
  static double smooth(double x, double y, double z, double w,
                       uint64_t seed = 0);
};
