#pragma once

#include <cstdint>

// How one picture replaces another.
//
// Its own header because the switcher that authors it and the renderer that
// draws it both need the name, and neither should pull in the other.
enum class PhTransition : int32_t {
  // At once. No second picture is ever drawn.
  Cut = 0,
  // Mixed over the duration.
  Crossfade = 1,
  // Grain by grain, in no order.
  Dissolve = 2,
  // Behind an edge that crosses the picture.
  Wipe = 3,
  // The new one comes in over the old.
  Slide = 4,
  // The new one comes in and the old goes out before it.
  Push = 5,
  // Behind a circle that opens from the middle.
  Iris = 6,
  // Through a colour in between.
  Dip = 7,
  // Where another picture is dark first, and where it is bright last.
  Pattern = 8,
};
