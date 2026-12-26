#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"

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

// motion_path.hlsli's `start` and `along`, rows x, y and w. False for a view
// that shows nothing.
bool phMotionPath(const PhViewMotion &motion, float start[3][4],
                  float along[3][4]);

// How far the things of a view that moved did, for the effects that go by it.
class PhMotionPicture {
public:
  PhMotionPicture();
  ~PhMotionPicture();

  PhMotionPicture(const PhMotionPicture &) = delete;
  PhMotionPicture &operator=(const PhMotionPicture &) = delete;

  // Outside of any pass. `draw` draws them (phDrawMeshMotion) into the one
  // that is open meanwhile. Null when the GPU would not.
  PhGpuTexture *render(PhGpuCommandBuffer &commands, int width, int height,
                       const std::function<void()> &draw);

private:
  std::unique_ptr<PhGpuTexture> _moved;
  std::unique_ptr<PhGpuTexture> _depth;
};
