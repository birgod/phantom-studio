#pragma once

#include "core/PhColorSpace.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <vector>

// What light a picture's signal stands for, where PhColorSpace has no name for
// it: a curve for each channel, then a matrix. Every camera's log is of this
// shape, so a movie shot in one goes through this rather than through a 3D
// table, whose grid is too coarse for the saturated colours of a log.
struct PH_API PhLightCurve {
  // Over the signal from 0 to 1, evenly: how much each channel gives. In the
  // engine's units, but on the picture's own primaries.
  std::vector<PhRgbF> entries;
  // From those to the engine's linear light (BT.709, 1.0 reference white): a
  // row for each of its channels, the last of the four added as it is.
  std::array<std::array<float, 4>, 3> toLight{};

  // The light of a signal, clamped to 0-1 as the GPU does (yuv_resolve.hlsli).
  PhRgbF operator()(const PhRgbF &signal) const;

  // This for the same picture after its codes were taken for video range and
  // spread out, 16 to 235 of 255 becoming 0 to 1, where all of them were in
  // use. What lay outside is lost, and colours come out some 2% less
  // saturated in the signal, since chroma was spread by a little less.
  PhLightCurve ofExpanded() const;
};
