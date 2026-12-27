#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhGaussianSplatResource;

// Draws Gaussian splats in the Transparent pass: each a quad covering its
// projection, blended over the others farthest first. The order comes from a
// thread of its own, sorted for where the camera was a moment ago; a draw
// never waits for it.
//
// Owned by a component and used from its render3d; the GPU objects are made
// on first draw and kept until release(). One order for whichever view drew
// last: two views of one set of splats a frame each blend in the other's.
class PH_API PhGaussianSplatDraw3d {
public:
  struct Style {
    // How much bigger than they are the splats are drawn (1).
    float scale = 1.0f;
    // The highest degree of spherical harmonics evaluated: 0 is one colour
    // from anywhere, the cheapest.
    int shDegree = 3;
  };

  PhGaussianSplatDraw3d();
  ~PhGaussianSplatDraw3d();

  PhGaussianSplatDraw3d(const PhGaussianSplatDraw3d &) = delete;
  PhGaussianSplatDraw3d &operator=(const PhGaussianSplatDraw3d &) = delete;

  // In the content phase, before any frame is recorded: the splats onto the
  // GPU, the order buffer made, and the sorter's newest order into it. A draw
  // uploads nothing (PhGaussianSplatResource::takeDraw says why).
  void prepare(PhGaussianSplatResource &splats);
  // A sort asked for whose order has not reached the GPU yet: the picture
  // should be drawn again once it has (PhComponent3d::hasLiveContent).
  bool waiting() const;

  // Nothing until prepare() has run for these splats.
  void draw(const PhRender3dContext &context, PhGaussianSplatResource &splats,
            const PhMatrix4f &model, const Style &style);

  // Into a view's masks (PhDepthRender3dContext::forMarks), likewise.
  void drawMarks(const PhDepthRender3dContext &context,
                 PhGaussianSplatResource &splats, const PhMatrix4f &model,
                 const Style &style);

  // Let the GPU objects and the sorting thread go; the next draw remakes
  // them.
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
