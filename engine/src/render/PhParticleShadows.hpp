#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;
struct PhGpuScissor;

// Particles without a mesh that are in the way of light: how many and where
// only the GPU knows.
struct PhParticleCaster {
  // Draws them as the light sees them (PhParticleSystem::View::forShadow, and
  // `ends` its shadowEnds) into the pass that is open, `size` pixels across and
  // down.
  std::function<void(PhGpuCommandBuffer &commands,
                     const PhMatrix4f &viewProjection,
                     const PhVector3f &position, int size, PhGpuTexture *ends)>
      draw;
  uint32_t layers = 0xffffffffu; // that they are in
};

// What they hide of a light, for one of its depth views: where the first of
// them begins and the last one ends, and how much hides up to the ends of four
// parts of the way between.
class PH_API PhParticleShadows {
public:
  PhParticleShadows();
  ~PhParticleShadows();

  // `draw` draws them all, twice, in passes on `size` pixels each way that this
  // opens. False when there is nothing to draw with. Outside of a pass.
  bool gather(PhGpuCommandBuffer &commands, int size,
              const std::function<void(PhGpuCommandBuffer &,
                                       PhGpuTexture *ends)> &draw);
  // Of what was gathered last into two parts of an RGBA16F, cleared before if
  // so.
  bool put(PhGpuCommandBuffer &commands, PhGpuTexture &into,
           const PhGpuScissor &parts, const PhGpuScissor &ends, bool clears);

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
