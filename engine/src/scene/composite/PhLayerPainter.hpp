#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"

#include <vector>

class PhGpuCommandBuffer;
class PhGpuTexture;
class PhLayer;

// Draws layers over one another. One that is drawn as one with all in it
// (PhLayer::isDrawnAsOne) becomes a picture of its own first, as large as what
// is drawn into and pixel on pixel with it, and that is put out of focus, cut
// out by its matte, faded and blended with what is under it.
namespace PhLayerPainter {

struct Target {
  PhGpuTexture *picture = nullptr;
  // What is drawn on and then resolved into the picture; none without MSAA.
  PhGpuTexture *samples = nullptr;
  PhColor clear; // as both are built to be cleared to
};

// Draws `nodes`, back to front, whose world `ortho` takes to the target's NDC.
// Runs the renderOffscreen2d of all it draws first. Outside of any pass.
bool draw(PhGpuCommandBuffer &commands, const Target &target,
          const PhMatrix4f &ortho, const std::vector<PhLayer *> &nodes);

} // namespace PhLayerPainter
