#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhWaterRipples;
class PhWaterWaves;

// Where a water surface splashes: where something goes into it or a wave
// breaks (water_churn.comp.hlsl). Places all over it, as PhParticleSystem's
// particles lie, for others to be born of.
class PH_API PhWaterChurn {
public:
  static constexpr uint32_t MostCells = 256; // along a side

  PhWaterChurn();
  ~PhWaterChurn();
  PhWaterChurn(const PhWaterChurn &) = delete;
  PhWaterChurn &operator=(const PhWaterChurn &) = delete;

  // How many places there are along x and z of water of that size.
  static std::array<uint32_t, 2> cellsOf(const PhVector2f &size);

  // As the two are now, `seconds` after the start; after their prepare() and
  // outside any pass. False when the GPU would not.
  bool prepare(PhGpuCommandBuffer &commands, const PhVector2f &size,
               const PhWaterWaves &waves, const PhWaterRipples &ripples,
               double seconds);

  // PhParticleSystem::Particle each, in the water's own space; null before.
  PhGpuBuffer *places() const { return _places.get(); }
  // How fast each is whipped up, in metres a second: a float.
  PhGpuBuffer *stirred() const { return _stirred.get(); }
  void release();

private:
  std::unique_ptr<PhGpuBuffer> _places, _stirred, _none;
  uint32_t _count = 0;
  uint32_t _looks = 0;
};
