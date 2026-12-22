#pragma once

#include "reflection/PhApi.hpp"
#include "render/PhPostEffects.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// The light spilling out of the bright parts of a picture: what is above the
// threshold, shrunk by halves until it is a few pixels and widened back up
// through the same sizes, each mixed with the one below. That is a blur as wide
// as the picture for a third more pixels than its first, half-sized step.
//
// Holds the textures of one picture's size; the pipelines are shared.
class PH_API PhBloom {
public:
  struct Source {
    PhGpuTexture *texture = nullptr;
    // Multiplies the picture where the threshold is compared, so that it means
    // what is seen. The light comes out unexposed, as the picture is.
    float exposure = 1.0f;
    // The left edge goes on from the right one (a full panorama).
    bool wraps = false;
  };

  PhBloom();
  ~PhBloom();

  PhBloom(const PhBloom &) = delete;
  PhBloom &operator=(const PhBloom &) = delete;

  // Work out the light of `source` -- premultiplied, linear in a float texture
  // and a signal in any other. Opens render passes, so call it outside one.
  // Linear light in half the picture's size, without the intensity or the tint;
  // valid until the next call. Null when it cannot be made.
  PhGpuTexture *render(PhGpuCommandBuffer &cb, const Source &source,
                       const PhBloomSettings &settings);
  // What render()'s texture is read with.
  PhGpuSampler *sampler() const;

  // `picture` with its light over it, into `target`, both premultiplied and
  // of one format. Light over nothing covers it by as much as it shows.
  bool apply(PhGpuCommandBuffer &cb, PhGpuTexture &picture,
             PhGpuTexture &target, const PhBloomSettings &settings);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
