#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// Copies a texture into another, converting what it holds: linear light into
// a signal (toned down to fit SDR, then 2.2-encoded) or a signal into linear
// light, as the two textures' formats say (phHoldsLinearLight). Same kind into
// same kind is a straight copy. Scaled to fill, like a blit.
//
// What a blit cannot do: it converts formats, not colours, so an HDR canvas
// blitted into an RGBA8 texture would land as linear values read as a signal.
// Colour is taken as premultiplied -- a canvas's is -- and converted with its
// coverage divided out. It is left premultiplied unless asked for straight, for
// a destination read as a picture: what a layer or a material shows, a file.
class PH_API PhColorConvertBlit {
public:
  // Draws all of `source` over all of `destination` (any colour target),
  // opening and closing its own render pass. `source` needs Sampler usage.
  static bool draw(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &source,
                   PhGpuSampler &sourceSampler, PhGpuTexture &destination,
                   bool straight = false);

  // A linear, clamped sampler for `source`, for a caller that has none.
  static std::unique_ptr<PhGpuSampler> newSampler();
};
