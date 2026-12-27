#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PhGpuTexture;
class PhGpuSampler;

// Depth maps rendered from something that shines, packed into tiles of one
// texture. Both kinds of viewpoint live here: a light asking what it reaches,
// and a projector asking what it can see.
//
// They are the same question, so they are the same map. One texture rather than
// one per viewpoint: a surface consults every light that shades it and every
// projector that covers it, and a sampler each would put a hard ceiling on the
// count and burn a binding slot per map. A tile index costs nothing.
class PH_API PhShadowAtlas {
public:
  // Maps one frame can hold. Past this, the extra lights shade without shadows
  // and the extra projectors project without occlusion.
  static constexpr uint32_t MaxMaps = 16;
  // Each map is this many pixels square, whatever the grid. Tiles are added by
  // growing the atlas rather than by subdividing it, so a scene does not lose
  // shadow sharpness for having gained a projector -- and the memory is the
  // same as the one-texture-per-viewpoint arrangement it replaces.
  static constexpr int TileSize = 1024;

  PhShadowAtlas();
  ~PhShadowAtlas();

  PhShadowAtlas(const PhShadowAtlas &) = delete;
  PhShadowAtlas &operator=(const PhShadowAtlas &) = delete;

  // Size the atlas for `mapCount` maps and give up every tile. Grows to the
  // next square that fits; never shrinks within a session, since a scene that
  // needed the tiles once usually needs them again. Returns false when the
  // atlas cannot be created at all.
  bool beginFrame(uint32_t mapCount);

  // Take the next free tile. Returns false when they are all taken.
  bool allocateTile(uint32_t &tileIndex);

  // The tile's rectangle in the atlas, in pixels and in uv.
  void tileViewport(uint32_t tileIndex, int &x, int &y, int &size) const;
  void tileUvRect(uint32_t tileIndex, float &u, float &v, float &extent) const;

  // How many tiles the atlas currently holds. Part of what a caller hashes to
  // decide whether the maps it rendered last frame are still there: growing the
  // atlas builds a new texture and loses them.
  uint32_t tileCapacity() const;
  // Tiles along one edge. The shading needs it to step from one of a point
  // light's six faces to the next.
  uint32_t tilesPerSide() const;

  PhGpuTexture *depthTexture() const;
  // A throwaway colour target. The depth pass reuses the pipeline the mesh
  // renderer draws depth with, and that one declares a colour attachment;
  // nothing ever reads this.
  PhGpuTexture *colorTexture() const;
  PhGpuSampler *sampler() const;
  // A second depth texture of the same size, for what is kept of the maps; made
  // when it is first asked for, null where it cannot be. It goes when the atlas
  // grows.
  PhGpuTexture *keptTexture();
  int size() const;
  bool isValid() const;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
