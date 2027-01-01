#pragma once

#include "gpu/PhGpuCommandBuffer.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhGpuSampler;
class PhGpuTexture;

// `depth`, a D32F some pass has stored, into `target` (R32F, at least its
// size) as metres along the view, one texel to one texel; 0 where nothing was
// drawn. `viewProjection` and `eye` are what it was drawn with. Only `area`
// when it is given, the rest of the target kept. Opens its own pass.
PH_API bool phDrawDepthMetres(PhGpuCommandBuffer &commands, PhGpuTexture &depth,
                              PhGpuTexture &target,
                              const PhMatrix4f &viewProjection,
                              const PhVector3f &eye,
                              const PhGpuScissor *area = nullptr);

// All of `depth`, a D32F some pass has stored, over the depth of the pass that
// is open, whatever the size of the two. That pass has an RGBA8 colour, which
// stays as it is.
PH_API bool phStretchDepth(PhGpuCommandBuffer &commands, PhGpuTexture &depth);

// How far the opaque part of a view is, for what is drawn over it: a pass
// cannot sample the depth it is testing against, so this is a copy.
class PH_API PhSceneDepth {
public:
  PhSceneDepth();
  ~PhSceneDepth();

  PhSceneDepth(const PhSceneDepth &) = delete;
  PhSceneDepth &operator=(const PhSceneDepth &) = delete;

  // As phDrawDepthMetres. Outside any pass.
  bool take(PhGpuCommandBuffer &commands, PhGpuTexture &depth,
            const PhMatrix4f &viewProjection, const PhVector3f &eye,
            const PhGpuScissor *area = nullptr);

  // ⚠️ It may be larger than the depth taken: read by pixel, not by uv.
  PhGpuTexture *texture() const { return _texture.get(); }

  // Nearest: a blend of a near surface and the one behind it is neither.
  static PhGpuSampler *sampler();

private:
  std::unique_ptr<PhGpuTexture> _texture;
};
