#pragma once

#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <vector>

class PhGpuSampler;
class PhGpuTexture;

// What the opaque part of a view looks like, for what is drawn over it: a pass
// cannot sample the picture it draws into, so this is a copy, with smaller and
// smaller ones of itself for what blurs it. Linear light, the fog in it.
class PH_API PhSceneColor {
public:
  PhSceneColor();
  ~PhSceneColor();

  PhSceneColor(const PhSceneColor &) = delete;
  PhSceneColor &operator=(const PhSceneColor &) = delete;

  // `color`, or `area` of it alone. Outside any pass.
  bool take(PhGpuCommandBuffer &commands, PhGpuTexture &color,
            const PhGpuScissor *area = nullptr);

  // As large as what was taken last, all of it. Null before.
  PhGpuTexture *texture() const { return _taken; }

  // Smooth, and at its edges beyond them.
  static PhGpuSampler *sampler();

private:
  // Views of several sizes take turns; the one used last is last.
  std::vector<std::unique_ptr<PhGpuTexture>> _textures;
  PhGpuTexture *_taken = nullptr;
};
