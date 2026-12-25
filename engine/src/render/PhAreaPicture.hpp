#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;

// The picture a surface light shines with, made ready for the shading: a place
// lit from far off, or a rough one, sees a wide part of it at once, and reads
// it from a smaller and smoother one.
//
// All its sizes lie in one tile of the cookie atlas, as linear light; alpha is
// how much of a pixel is the surface. The largest is half as wide as the tile
// and in its corner; right of it, from the top, are the others, each half as
// large as the one before.
class PH_API PhAreaPicture {
public:
  // lighting.hlsli counts as many.
  static constexpr int Levels = 10;

  PhAreaPicture();
  ~PhAreaPicture();

  PhAreaPicture(const PhAreaPicture &) = delete;
  PhAreaPicture &operator=(const PhAreaPicture &) = delete;

  // Draws them into the square of `size` pixels at `x`, `y` of `atlas`, of a
  // `round` surface without the picture's corners. `clears` the whole of it
  // first. False when nothing was drawn.
  bool draw(PhGpuCommandBuffer &commandBuffer, PhGpuTexture &picture,
            PhGpuTexture &atlas, int x, int y, int size, bool round,
            bool clears);

  // Gives up its textures.
  void invalidate();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
