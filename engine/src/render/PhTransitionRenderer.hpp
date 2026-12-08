#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhTransition.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuSampler;

// Draws a transition between two premultiplied pictures as a quad, into the
// render pass that is open. Knows nothing of where the pictures came from.
class PH_API PhTransitionRenderer {
public:
  PhTransitionRenderer();
  ~PhTransitionRenderer();

  PhTransitionRenderer(const PhTransitionRenderer &) = delete;
  PhTransitionRenderer &operator=(const PhTransitionRenderer &) = delete;

  // `mvp` places the unit quad (0,0)-(1,1); texture v runs up it, the way a
  // 2D render target is laid out. `progress` is 0 (all `from`) to 1 (all
  // `to`), already eased. `colorFormat` is the open pass's; the pictures are
  // converted to what it takes (linear light or a signal) when they hold the
  // other, `from` and `to` being taken to hold the same.
  void draw(PhGpuCommandBuffer &cb, const PhMatrix4f &mvp, PhTransition kind,
            PhGpuTexture &from, PhGpuTexture &to, PhGpuSampler &sampler,
            float progress, float opacity,
            PhGpuTextureFormat colorFormat = PhGpuTextureFormat::RGBA8);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
