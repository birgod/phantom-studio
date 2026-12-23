#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhGpuPoints.hpp"

#include <cstdint>
#include <memory>

class PhGpuBuffer;
class PhGpuCommandBuffer;

// Points on the GPU put in order by where they are, for a shader to find those
// near a place without going through all of them (point_grid.hlsli). The same
// points come out in the same order every time.
class PH_API PhPointGrid {
public:
  struct Source {
    PhGpuBuffer *buffer = nullptr;
    // How they lie there; of particles it says nothing.
    PhPointLayout layout = PhPointLayout::Full;
    uint32_t count = 0;
    // PhParticleSystem's, from `first` on round a ring of `slots`.
    bool particles = false;
    uint32_t first = 0;
    uint32_t slots = 0;
  };

  PhPointGrid();
  ~PhPointGrid();

  // To find what is within `reach` of any place. `room` points at a time are
  // expected, so that a count that changes every time makes nothing anew.
  // Outside any pass. False when the GPU would not.
  bool build(PhGpuCommandBuffer &commands, const Source &source, float reach,
             uint32_t room = 0);

  // What the shaders read, of the last build.
  PhGpuBuffer *points() const;
  PhGpuBuffer *places() const;
  uint32_t placeMask() const;

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
