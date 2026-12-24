#pragma once

#include "core/PhImage.hpp"
#include "core/PhLightCurve.hpp"
#include "reflection/PhApi.hpp"

class PhGpuCommandBuffer;
class PhGpuSampler;
class PhGpuTexture;

// A signal's light curve on the GPU: its entries as a row of an RGBA16F
// texture, and a sampler that filters between them.
struct PhLightCurveTexture {
  const PhLightCurve &curve;
  PhGpuTexture &entries;
  PhGpuSampler &sampler;
};

// Turns a YUV frame into ordinary RGB, with the matrix and range the frame
// declares: NV12 (an R8 luma texture and a half-size RG8 chroma texture), P010
// (the same in R16 and RG16), UYVY (an RGBA8 texture of one texel a pair of
// pixels) or v210 (an RGBA16 texture of two texels a group of six).
//
// Applied once when the frame is uploaded, like PhYCoCgResolver: the frame is
// read by every material and preview that touches the texture, and only the
// upload side knows it was YUV at all. Converting here rather than on the CPU
// is also what keeps the upload small -- 12 or 16 bits a pixel instead of 32.
//
// The destination's format says what it gets. RGBA8 is SDR, as the engine has
// always shown pictures: an SDR BT.709 signal exactly as it was, anything else
// through linear light, an HDR one toned down to fit (phToneMapToSdr). RGBA16F
// is the engine's linear light (PhColorTransfer::Linear), HDR kept as such.
// `space` is the signal's transfer and primaries (PhImage::colorSpace), and
// `light` what stands in for them where the signal has a curve of its own
// (PhImage::lightCurve): to SDR it is toned down as an HDR one is.
class PH_API PhYuvResolver {
public:
  // Draws into `destination` (an RGBA8 or RGBA16F colour target), opening and
  // closing its own render pass. Both sources need Sampler usage; R16 and
  // RG16 ones are P010's.
  static bool resolve(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &luma,
                      PhGpuSampler &lumaSampler, PhGpuTexture &chroma,
                      PhGpuSampler &chromaSampler,
                      const PhYuvEncoding &encoding, PhGpuTexture &destination,
                      const PhColorSpace &space = {},
                      const PhLightCurveTexture *light = nullptr);

  // The same for UYVY. `pairs` is read texel by texel, so its sampler's filter
  // does not matter; `destination` is the picture's size.
  static bool resolveUyvy(PhGpuCommandBuffer &commandBuffer,
                          PhGpuTexture &pairs, PhGpuSampler &sampler,
                          const PhYuvEncoding &encoding,
                          PhGpuTexture &destination,
                          const PhColorSpace &space = {},
                          const PhLightCurveTexture *light = nullptr);

  // And for v210: `groups` is the rows' bytes as RGBA16 (unorm), two texels
  // a group of six -- (width + 5) / 6 * 2 wide -- read texel by texel too.
  // Not a 32-bit unsigned texture: the GPU will not sample an integer one.
  static bool resolveV210(PhGpuCommandBuffer &commandBuffer,
                          PhGpuTexture &groups, PhGpuSampler &sampler,
                          const PhYuvEncoding &encoding,
                          PhGpuTexture &destination,
                          const PhColorSpace &space = {},
                          const PhLightCurveTexture *light = nullptr);

  // A frame that is RGB, for its light curve alone.
  static bool resolveRgb(PhGpuCommandBuffer &commandBuffer,
                         PhGpuTexture &picture, PhGpuSampler &sampler,
                         PhGpuTexture &destination,
                         const PhLightCurveTexture &light);
};
