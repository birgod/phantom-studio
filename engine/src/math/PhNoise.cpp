#include "math/PhNoise.hpp"

#include <algorithm>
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

double PhNoise::smooth(double x, double y, double z, double w, uint64_t seed) {
  const double at[4] = {x, y, z, w};
  int64_t cell[4];
  double t[4], ease[4];
  for (int i = 0; i < 4; ++i) {
    const double whole = std::floor(at[i]);
    cell[i] = static_cast<int64_t>(whole);
    t[i] = at[i] - whole;
    ease[i] = t[i] * t[i] * t[i] * (t[i] * (t[i] * 6.0 - 15.0) + 10.0);
  }
  double sum = 0.0;
  for (int corner = 0; corner < 16; ++corner) {
    uint64_t bits = seed * 0xd6e8feb86659fd93ull + 0x9e3779b97f4a7c15ull;
    double weight = 1.0;
    double off[4];
    for (int i = 0; i < 4; ++i) {
      const int far = corner >> i & 1;
      bits =
          (bits ^ static_cast<uint64_t>(cell[i] + far)) * 0xbf58476d1ce4e5b9ull;
      bits ^= bits >> 29;
      weight *= far ? ease[i] : 1.0 - ease[i];
      off[i] = t[i] - far;
    }
    bits *= 0x94d049bb133111ebull;
    // One of the 32 ways from a middle to the edges of a cube of four
    // dimensions: three of them count, each one way or the other.
    const int out = static_cast<int>(bits >> 62);
    double slope = 0.0;
    for (int i = 0; i < 4; ++i)
      if (i != out)
        slope += bits >> (58 + i) & 1 ? off[i] : -off[i];
    sum += weight * slope;
  }
  // So steep that it comes to about 1.
  return std::clamp(sum * 0.98, -1.0, 1.0);
}
