#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"

#include <cstdint>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhWaterRipples;
class PhWaterWaves;

// Has particles that splashed off water float on it, where they are not in the
// air (particle_float.comp.hlsl). PhParticleSystem's, after each of their
// steps.
namespace PhParticleFloat {

struct Floating {
  PhGpuBuffer *particles = nullptr;
  uint32_t first = 0; // the slot of the oldest
  uint32_t slots = 1;
  uint32_t count = 0;
  PhVector3f gravity{0.0f, 0.0f, 0.0f};
  float step = 0.0f; // in seconds
  // From the space they move in to the water's.
  PhMatrix4f toWater = PhMatrix4f::Identity();
};

// A liquid's particles, in a grid of their reach.
struct Liquid {
  PhGpuBuffer *gridPoints = nullptr;
  PhGpuBuffer *gridPlaces = nullptr;
  uint32_t placeMask = 0;
  PhGpuBuffer *particles = nullptr;
  uint32_t first = 0;
  uint32_t slots = 1;
  float reach = 0.1f;
};

// A water surface as it is now, in its own space.
struct Surface {
  const PhWaterWaves *waves = nullptr;
  const PhWaterRipples *ripples = nullptr;
  PhVector2f size{1.0f, 1.0f};
};

// Both outside any pass; false when the GPU would not.
bool on(PhGpuCommandBuffer &commands, const Floating &floating,
        const Liquid &liquid);
bool on(PhGpuCommandBuffer &commands, const Floating &floating,
        const Surface &surface);

} // namespace PhParticleFloat
