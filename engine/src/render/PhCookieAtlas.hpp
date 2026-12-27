#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PhGpuTexture;
class PhGpuSampler;

// The images the scene's light sources project, packed into tiles of one
// texture -- a projector's frame, a gobo cut into a lamp.
//
// One texture for the same reason the shadow maps share one: a surface is
// shaded by every source that reaches it, and a sampler per source would cap
// how many there can be. The surface shaders are already near the end of their
// binding slots, so this is the only shape that fits.
//
// Filled by blitting each source's texture into its tile, which resamples it to
// the square. That is not a distortion: a tile is indexed by where a point
// falls within the source's own frustum, 0..1 on each axis, and the aspect
// ratio lives in the projection matrix that decides what falls where.
class PH_API PhCookieAtlas {
public:
  static constexpr uint32_t MaxCookies = 64;
  static constexpr int TileSize = 1024;
  // How often a tile is halved, where that is asked for.
  static constexpr uint32_t SmallerLevels = 5;

  PhCookieAtlas();
  ~PhCookieAtlas();

  PhCookieAtlas(const PhCookieAtlas &) = delete;
  PhCookieAtlas &operator=(const PhCookieAtlas &) = delete;

  // Size the atlas for `cookieCount` images and give up every tile. Grows to
  // the next square that fits and never shrinks within a session. `smaller`:
  // with SmallerLevels, which whoever fills it has made.
  bool beginFrame(uint32_t cookieCount, bool smaller = false);

  bool allocateTile(uint32_t &tileIndex);

  void tileViewport(uint32_t tileIndex, int &x, int &y, int &size) const;
  void tileUvRect(uint32_t tileIndex, float &u, float &v, float &extent) const;

  uint32_t tileCapacity() const;

  PhGpuTexture *texture() const;
  PhGpuSampler *sampler() const;
  int size() const;
  bool isValid() const;

  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
