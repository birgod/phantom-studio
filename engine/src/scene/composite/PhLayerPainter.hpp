#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuUploads.hpp"
#include "math/PhMatrix.hpp"
#include "render/PhPictureMix.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "render/PhVectorRenderer2d.hpp"

#include <deque>
#include <memory>
#include <unordered_map>
#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhLayer;

// Draws layers over one another. One that is drawn as one with all in it
// (PhLayer::isDrawnAsOne) becomes a picture of its own first, of the part of
// what is drawn into that it needs and pixel on pixel with it, and that is put
// out of focus, cut out by its matte, faded and blended with what is under it.
// What is made of paths (PhLayerComponent::drawPaths2d) is drawn in one pass
// with all that lies between, but for what needs one without a stencil.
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

// What each layer is painted over with, so that the picture tells how much of
// each is seen where; one that is not among them is black. What is in front of
// another hides it by as much as there is of it, however it is blended, and a
// glow is nothing that hides. A matte cuts as it does otherwise.
struct Covers {
  std::unordered_map<const PhLayer *, PhPictureMix::Paint> paints;
};

// Draws `nodes`, back to front, whose world `ortho` takes to the target's NDC.
// Runs the renderOffscreen2d and upload2d of all it draws first. Outside of any
// pass. With `covers`, only after the same nodes were drawn without in this
// step: what those made is drawn once more.
bool draw(PhGpuCommandBuffer &commands, const Target &target,
          const PhMatrix4f &ortho, const std::vector<PhLayer *> &nodes,
          Tools &tools, const Covers *covers = nullptr);

} // namespace PhLayerPainter
