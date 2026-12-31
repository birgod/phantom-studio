#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;

// Where a view is sharp and how fast it stops being so, in its own pixels.
struct PhFocus {
  float metres = 0.0f; // along the view
  // The radius of the disc a point at infinity becomes; one at `d` metres is
  // spread by (1 - metres / d) of it.
  float farRadius = 0.0f;
  float maxRadius = 0.0f;
  float aspect = 1.0f; // of the disc, its width for its height
};

// Blurs a view by how far what it shows is from what is sharp. Before a lens
// bends it and before any tone curve: it is the light that a lens spreads, and
// a small bright thing becomes a bright disc.
//
// ⚠️ What wrote no depth -- particles, splats -- is blurred as what is behind
// it is.
class PH_API PhDepthOfField {
public:
  PhDepthOfField();
  ~PhDepthOfField();

  PhDepthOfField(const PhDepthOfField &) = delete;
  PhDepthOfField &operator=(const PhDepthOfField &) = delete;

  // `picture` (PhPostProcessChain::HdrFormat) in place. `metres` is
  // PhSceneDepth's of the same view. Outside any pass; false and the picture as
  // it was when the GPU would not.
  bool render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
              PhGpuTexture &metres, const PhFocus &focus);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
