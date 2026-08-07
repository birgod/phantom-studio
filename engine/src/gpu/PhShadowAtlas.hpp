#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>

class PhGpuTexture;
class PhGpuSampler;

// Depth maps for the lights that cast shadows, packed into tiles of one
// texture.
//
// One texture rather than one per light: a material samples shadows for every
// light it shades, and a sampler per light would put a hard ceiling on the
// count and burn a binding slot each. A tile index costs nothing.
class PH_API PhShadowAtlas {
public:
  // Lights that can cast at once. Raising it means smaller tiles, not more
  // memory, so it is a sharpness/count trade rather than a budget.
  static constexpr uint32_t MaxShadowCasters = 4;

  PhShadowAtlas();
  ~PhShadowAtlas();

  PhShadowAtlas(const PhShadowAtlas &) = delete;
  PhShadowAtlas &operator=(const PhShadowAtlas &) = delete;

  // Create the atlas if it does not exist yet. Cheap once it does.
  bool ensureCreated();

  // Give up every tile. Called once per frame before the casters are collected,
  // since which lights cast can change between frames.
  void resetAllocation();
  // Take the next free tile. Returns false when they are all taken.
  bool allocateTile(uint32_t &tileIndex);

  // The tile's rectangle in the atlas, in pixels and in uv.
  void tileViewport(uint32_t tileIndex, int &x, int &y, int &size) const;
  void tileUvRect(uint32_t tileIndex, float &u, float &v, float &extent) const;

  PhGpuTexture *depthTexture() const;
  // A throwaway colour target. The depth pass reuses the pipeline the projector
  // occlusion maps use, and that one declares a colour attachment; nothing ever
  // reads this.
  PhGpuTexture *colorTexture() const;
  PhGpuSampler *sampler() const;
  int size() const;
  bool isValid() const;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
