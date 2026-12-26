#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;
struct PhViewMotion;

// Draws a view out along the way the camera moved: near things further than far
// ones, by how far each is. Before a lens bends it and before any tone curve.
//
// What moved by itself goes its own way where `moved` says how far. ⚠️ What
// wrote no depth is drawn out as what is behind it is.
class PH_API PhMotionBlur {
public:
  PhMotionBlur();
  ~PhMotionBlur();

  PhMotionBlur(const PhMotionBlur &) = delete;
  PhMotionBlur &operator=(const PhMotionBlur &) = delete;

  // As PhDepthOfField::render. `moved` is PhMotionPicture's, or null when
  // nothing did.
  bool render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
              PhGpuTexture &metres, const PhViewMotion &motion,
              PhGpuTexture *moved = nullptr);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
