#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuUploads.hpp"
#include "math/PhMatrix.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "render/PhVectorRenderer2d.hpp"

#include <deque>
#include <memory>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhLayer;

// Draws layers over one another. One that is drawn as one with all in it
// (PhLayer::isDrawnAsOne) becomes a picture of its own first, as large as what
// is drawn into and pixel on pixel with it, and that is put out of focus, cut
// out by its matte, faded and blended with what is under it. What is made of
// paths (PhLayerComponent::drawPaths2d) and lies next to one another is drawn
// at once, in a pass with a stencil.
namespace PhLayerPainter {

struct Target {
  PhGpuTexture *picture = nullptr;
  // What is drawn on and then resolved into the picture; none without MSAA.
  PhGpuTexture *samples = nullptr;
  PhColor clear; // as both are built to be cleared to
};

// What drawing takes, kept by whoever draws for the next time.
struct Tools {
  std::unique_ptr<PhGpuUploads> uploads;
  PhVectorRenderer2d paths;
  std::deque<PhVectorCanvas2d> canvases;
};

// Draws `nodes`, back to front, whose world `ortho` takes to the target's NDC.
// Runs the renderOffscreen2d and upload2d of all it draws first. Outside of any
// pass.
bool draw(PhGpuCommandBuffer &commands, const Target &target,
          const PhMatrix4f &ortho, const std::vector<PhLayer *> &nodes,
          Tools &tools);

} // namespace PhLayerPainter
