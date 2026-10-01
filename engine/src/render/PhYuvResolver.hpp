#pragma once

#include "PhApi.hpp"
#include "PhImage.hpp"

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// Turns a YUV frame (NV12: an R8 luma texture and a half-size RG8 chroma
// texture) into ordinary RGB, with the matrix and range the frame declares.
//
// Applied once when the frame is uploaded, like PhYCoCgResolver: the frame is
// read by every material and preview that touches the texture, and only the
// upload side knows it was YUV at all. Converting here rather than on the CPU
// is also what keeps the upload small -- 12 bits a pixel instead of 32.
class PH_API PhYuvResolver {
public:
  // Draws into `destination` (an RGBA8 colour target), opening and closing its
  // own render pass. Both sources need Sampler usage.
  static bool resolve(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &luma,
                      PhGpuSampler &lumaSampler, PhGpuTexture &chroma,
                      PhGpuSampler &chromaSampler,
                      const PhYuvEncoding &encoding,
                      PhGpuTexture &destination);
};
