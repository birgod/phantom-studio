#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhGpuTexture;

// How a view moved while it was looked through.
struct PhViewMotion {
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  PhVector3f eye{0.0f, 0.0f, 0.0f};
  PhMatrix4f previous = PhMatrix4f::Identity(); // the view-projection before
  // What part of the way from there to here is seen in one picture.
  float share = 0.0f;
  // The furthest a point is drawn out to either side, in pixels.
  float maxRadius = 0.0f;
  bool multisampled = false; // the picture, unlike its depth
};

// Draws a view out along the way the camera moved: near things further than far
// ones, by how far each is. Before a lens bends it and before any tone curve.
//
// ⚠️ Only the camera's own movement. What moves in front of a still camera is
// sharp, and what wrote no depth is drawn out as what is behind it is.
class PH_API PhMotionBlur {
public:
  PhMotionBlur();
  ~PhMotionBlur();

  PhMotionBlur(const PhMotionBlur &) = delete;
  PhMotionBlur &operator=(const PhMotionBlur &) = delete;

  // As PhDepthOfField::render.
  bool render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
              PhGpuTexture &metres, const PhViewMotion &motion);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
