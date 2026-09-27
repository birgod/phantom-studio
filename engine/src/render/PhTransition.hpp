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
};
