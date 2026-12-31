#pragma once

#include "core/PhVectorPath.hpp"
#include "core/PhVectorPicture.hpp"

#include <cstdint>

// What gradient2d.hlsli works a gradient's colours out from. The numbers it
// has no use for are the shader's that includes it.
struct PhGradientBlock2d {
  static constexpr int kMostStops = 32;

  float rowX[4]{}, rowY[4]{}; // to the gradient's places
  float focal[4]{};           // its middle and radius; the opacity
  int32_t how[4]{};           // linear, radial or angular; spread; how many
                              // colours
  float moved[4]{};           // how far on the colours are
  float at[kMostStops]{};
  float colors[kMostStops][4]{};

  // Its colours, where they start and what it does past them.
  void setPaint(const PhVectorPaint &paint);
  // From the shader's places to the gradient's.
  void setPlaces(const PhVectorTransform &toGradient);
};
static_assert(sizeof(PhGradientBlock2d) == 80 + 5 * 4 * 32);
