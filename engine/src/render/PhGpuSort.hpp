#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

class PhGpuBuffer;
class PhGpuCommandBuffer;

// Sorts on the GPU, for what is drawn from there: an order the CPU never
// learns.
struct PH_API PhGpuSort {
  // A pair is two uint32: a key, then a value.
  static constexpr uint32_t PairSize = 8;

  // The first `count` pairs of a Storage buffer in ascending order of key, of
  // value where keys are equal. Outside any pass. False when the GPU would not.
  static bool sort(PhGpuCommandBuffer &commands, PhGpuBuffer &pairs,
                   uint32_t count);
};
