#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhTransition.hpp"

#include <memory>
#include <optional>

class PhGpuCommandBuffer;
class PhGpuSampler;

// Which transition, and what it is like where there is a choice.
struct PhTransitionLook {
  PhTransition kind = PhTransition::Crossfade;
  // Which way it moves, in degrees counterclockwise from the right.
  float angle = 0.0f;
  // How wide the edge between the two is, for how wide the picture is.
  float softness = 0.0f;
  // What would be last is first.
  bool reverse = false;
  // How wide a grain of a Dissolve is, in pixels of the pictures.
  float grain = 4.0f;
  // How many Tiles there are down the picture.
  int tiles = 6;
  // What a Dip goes through, as seen on screen.
  PhColor color{0.0f, 0.0f, 0.0f, 1.0f};
  // The picture of a Pattern; without one it is a Crossfade.
  PhGpuTexture *pattern = nullptr;

  bool operator==(const PhTransitionLook &) const = default;
};

// Draws a transition between two premultiplied pictures as a quad, into the
// render pass that is open. Knows nothing of where the pictures came from.
class PH_API PhTransitionRenderer {
public:
  // `samples` of the passes it draws into: as many as those 2D layers are
  // drawn into have, unless told.
  explicit PhTransitionRenderer(std::optional<PhGpuSampleCount> samples = {});
  ~PhTransitionRenderer();

  PhTransitionRenderer(const PhTransitionRenderer &) = delete;
  PhTransitionRenderer &operator=(const PhTransitionRenderer &) = delete;

  // `mvp` places the unit quad (0,0)-(1,1); texture v runs up it, the way a
  // 2D render target is laid out. `progress` is 0 (all `from`) to 1 (all
  // `to`), already eased. `colorFormat` is the open pass's; the pictures are
  // converted to what it takes (linear light or a signal) when they hold the
  // other, `from` and `to` being taken to hold the same.
  void draw(PhGpuCommandBuffer &cb, const PhMatrix4f &mvp,
            const PhTransitionLook &look, PhGpuTexture &from, PhGpuTexture &to,
            PhGpuSampler &sampler, float progress, float opacity,
            PhGpuTextureFormat colorFormat = PhGpuTextureFormat::RGBA8);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
