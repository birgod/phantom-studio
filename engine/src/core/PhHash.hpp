#pragma once

#include <cstdint>
#include <cstring>

// Small hash combiners for building change-detection signatures (e.g. deciding
// whether a cached GPU render is still valid for its inputs). Not stable across
// runs or builds: use these to compare values within one process, never to
// serialize.
namespace PhHash {

inline void combine(uint64_t &seed, uint64_t value) {
  seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

// Hashes the bit patterns, so values that compare equal but differ in bits
// (-0.0 vs 0.0, distinct NaNs) hash apart. That only ever costs a redundant
// recompute, never a missed one.
inline void combineFloats(uint64_t &seed, const float *values, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    uint32_t bits = 0;
    std::memcpy(&bits, &values[i], sizeof(bits));
    combine(seed, bits);
  }
}

} // namespace PhHash
