#include "math/PhNoise.hpp"

#include <bit>
#include <cmath>

double PhNoise::random(double x, uint64_t seed) {
  // -0 is 0.
  uint64_t bits = std::bit_cast<uint64_t>(x + 0.0) + 0x9e3779b97f4a7c15ull +
                  seed * 0xd6e8feb86659fd93ull;
  bits = (bits ^ (bits >> 30)) * 0xbf58476d1ce4e5b9ull;
  bits = (bits ^ (bits >> 27)) * 0x94d049bb133111ebull;
  bits ^= bits >> 31;
  return static_cast<double>(bits >> 11) * 0x1.0p-53;
}

double PhNoise::smooth(double x, uint64_t seed) {
  const double cell = std::floor(x);
  const double t = x - cell;
  const double ease = t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
  return std::lerp(random(cell, seed), random(cell + 1.0, seed), ease) * 2.0 -
         1.0;
}
