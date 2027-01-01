#pragma once

#include "math/PhMatrix.hpp"
#include "render/PhParticleSettings.hpp"

#include <cstdint>
#include <memory>

class PhGpuBuffer;
class PhGpuCommandBuffer;

// Has particles born of others on the GPU, a step at a time
// (particle_events.comp.hlsl): how many follows from what became of those,
// which nothing else knows. PhParticleSystem's, for one born of another.
class PhParticleEvents {
public:
  struct Others {
    PhGpuBuffer *particles = nullptr;
    // particle_notes.hlsli, or of a Splash how fast each is whipped up.
    PhGpuBuffer *notes = nullptr;
    uint32_t first = 0; // the slot of the oldest
    uint32_t slots = 1;
    uint32_t count = 0;
  };
  struct New {
    PhGpuBuffer *particles = nullptr;
    PhGpuBuffer *trails = nullptr;
    PhGpuBuffer *notes = nullptr;
    uint32_t slots = 1;
    uint32_t trailPoints = 0;
    bool noted = false;
  };
  struct Birth {
    PhMatrix4f fromOthers = PhMatrix4f::Identity();
    PhMatrix4f emitter = PhMatrix4f::Identity();
    PhParticleEvent event = PhParticleEvent::Alive;
    uint32_t seed = 0;
    bool colored = true;
    // How many at each event, or a second while one of the others lives, or is
    // whipped up three times as fast as `splashFrom`.
    float count = 0.0f;
    float inherit = 0.0f; // of their velocity
    float speedScale = 1.0f;
    float step = 0.0f; // in seconds
    // Of a Splash: how fast where the first come, and how far from what does.
    float splashFrom = 0.0f;
    float splashReach = 0.0f;
  };

  PhParticleEvents();
  ~PhParticleEvents();

  // None alive, and the next is the first, of no more than `others` at a time.
  // Outside any pass, as bear() too; false when the GPU would not.
  bool clear(PhGpuCommandBuffer &commands, uint32_t others, const New &born);
  // Those that come of the step the others have just gone.
  bool bear(PhGpuCommandBuffer &commands, const Others &others, const New &born,
            const PhParticleSettings &settings, const Birth &birth);

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
