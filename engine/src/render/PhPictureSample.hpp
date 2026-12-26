#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <optional>

// One of the pictures a frame is the mean of (PhMovieRender): 3D cameras draw
// each a part of a pixel to one side, and none of them is smoothed over time or
// drawn out along its movement, for the mean is both.
//
// Of the whole process, and set between two steps of it: only where the scenes
// have no threads.
struct PH_API PhPictureSample {
  // How far to the side, in pixels, half of one at most.
  PhVector2f offset{0.0f, 0.0f};
  // Whether they are of several moments.
  bool moves = false;

  static const std::optional<PhPictureSample> &current();
  static void set(const std::optional<PhPictureSample> &sample);

  // Of the `index`th of `count`, even over the pixel. The mean of all of them
  // is about its middle.
  static PhVector2f offsetOf(uint32_t index, uint32_t count);
};
