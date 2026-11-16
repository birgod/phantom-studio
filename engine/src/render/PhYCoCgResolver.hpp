#pragma once

#include "reflection/PhApi.hpp"

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// Turns a scaled-YCoCg texture (Hap Q's BC3 payload) into ordinary RGB.
//
// Applied once when the frame is uploaded rather than at every sample: the
// frames arrive at video rate but are read by every material, shadow and
// preview that touches the texture, and only the upload side knows the frame
// was YCoCg at all.
//
// Knows nothing about nodes or resources -- a source texture, a destination
// colour target, and the pass between them.
class PH_API PhYCoCgResolver {
public:
  // Draws `source` into `destination` (which must be a colour target), opening
  // and closing its own render pass. `source` needs Sampler usage.
  //
  // `alpha` carries Hap Q Alpha's second plane (a BC4 texture): pass it and its
  // sampler together, or both null for a frame that has no separate alpha.
  static bool resolve(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &source,
                      PhGpuSampler &sourceSampler, PhGpuTexture &destination,
                      PhGpuTexture *alpha = nullptr,
                      PhGpuSampler *alphaSampler = nullptr);
};
