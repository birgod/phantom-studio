#pragma once

#include "render/PhEdgeBlend.hpp"
#include "render/PhOutputSignal.hpp"

// Where one source lands inside its target: which part of the source is shown
// (crop) and where in the target image it is placed (dst), plus the soft-edge
// blend applied there. All rects are normalized 0..1.
//
// One type rather than eight loose floats because this is the thing an output
// actually configures -- it is what the editor edits, what gets serialized, and
// what a video wall varies per tile while everything else stays equal.
struct PhOutputLayout {
  // Normalized source crop. Default = whole source. For video-wall tiling each
  // output shows a sub-region of one shared canvas, so the tiles share a single
  // render.
  float cropX = 0.0f;
  float cropY = 0.0f;
  float cropW = 1.0f;
  float cropH = 1.0f;

  // Normalized placement within the target image. Default = the whole target.
  // Outputs sharing a target composite into it, each at its dst rect.
  float dstX = 0.0f;
  float dstY = 0.0f;
  float dstW = 1.0f;
  float dstH = 1.0f;

  // Soft-edge blend for multi-projector overlap. Default off.
  PhEdgeBlend blend;

  // What of the picture goes out: all of it, or the fill or the key of it for
  // an external keyer.
  PhOutputSignal signal = PhOutputSignal::Picture;
};
