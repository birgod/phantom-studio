#pragma once

#include "core/PhImage.hpp"
#include "reflection/PhApi.hpp"

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// Turns a YUV frame into ordinary RGB, with the matrix and range the frame
// declares: NV12 (an R8 luma texture and a half-size RG8 chroma texture) or
// UYVY (an RGBA8 texture of one texel a pair of pixels).
//
// Applied once when the frame is uploaded, like PhYCoCgResolver: the frame is
// read by every material and preview that touches the texture, and only the
// upload side knows it was YUV at all. Converting here rather than on the CPU
// is also what keeps the upload small -- 12 or 16 bits a pixel instead of 32.
class PH_API PhYuvResolver {
public:
  // Draws into `destination` (an RGBA8 colour target), opening and closing its
  // own render pass. Both sources need Sampler usage.
  static bool resolve(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &luma,
                      PhGpuSampler &lumaSampler, PhGpuTexture &chroma,
                      PhGpuSampler &chromaSampler,
                      const PhYuvEncoding &encoding, PhGpuTexture &destination);

  // The same for UYVY. `pairs` is read texel by texel, so its sampler's filter
  // does not matter; `destination` is the picture's size.
  static bool resolveUyvy(PhGpuCommandBuffer &commandBuffer,
                          PhGpuTexture &pairs, PhGpuSampler &sampler,
                          const PhYuvEncoding &encoding,
                          PhGpuTexture &destination);
};
