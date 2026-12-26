#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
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
  // Without a step before to go by, at the first one or a cut, nothing is
  // blurred: where things are is only noted for the next.
  bool isKnown = true;
  // Whether the camera moved, or only what it sees may have.
  bool isCameras = true;
  // The moment before, for what is seen (PhMotionTrack).
  double previousTime = 0.0;
};

// Draws a view out along the way the camera moved: near things further than far
// ones, by how far each is. Before a lens bends it and before any tone curve.
//
// What moved by itself goes its own way where `drawMoved` says how far. ⚠️ What
// wrote no depth is drawn out as what is behind it is.
class PH_API PhMotionBlur {
public:
  PhMotionBlur();
  ~PhMotionBlur();

  PhMotionBlur(const PhMotionBlur &) = delete;
  PhMotionBlur &operator=(const PhMotionBlur &) = delete;

  // As PhDepthOfField::render. `drawMoved` draws the things that moved
  // (phDrawMeshMotion) into the pass that is open meanwhile; none when empty.
  bool render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
              PhGpuTexture &metres, const PhViewMotion &motion,
              const std::function<void()> &drawMoved = {});

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
