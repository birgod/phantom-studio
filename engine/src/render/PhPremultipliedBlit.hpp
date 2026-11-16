#pragma once

#include "reflection/PhApi.hpp"

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// Draws a texture into another the way a UI compositor wants a picture:
// scaled to fit, clamped to display range, colour premultiplied by alpha.
//
// What a texture goes through on its way to a panel of the editor, where
// Qt Quick blends it over whatever is behind. A plain blit would do for an
// opaque picture; one with transparency would come out too bright wherever it
// is partly see-through, since the compositor takes the colour as already
// multiplied.
//
// Knows nothing about resources or panels -- a source, a destination colour
// target, and the pass between them.
class PH_API PhPremultipliedBlit {
public:
  // Draws all of `source` over all of `destination` (an RGBA8 colour target),
  // opening and closing its own render pass. `source` needs Sampler usage, in
  // any format a sampler reads.
  static bool draw(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &source,
                   PhGpuSampler &sourceSampler, PhGpuTexture &destination);
};
