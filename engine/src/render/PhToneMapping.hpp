#pragma once

#include <cstdint>

// The curve that fits a scene's light into the display range.
//
// Its own header because both the post-process chain that applies it and the
// environment that authors it need the name, and neither should have to pull in
// the other.
enum class PhToneMapping : int32_t {
  // Clamp to the display range. Exact passthrough for content that was authored
  // in display space (video surfaces, unlit colour swatches).
  None = 0,
  Reinhard = 1,
  // Filmic: rolls highlights towards white instead of desaturating them.
  ACES = 2,
  // Khronos' PBR Neutral: colours come out as they are, up to a white wall.
  Neutral = 3,
  // The brighter a colour, the paler: a saturated lamp ends in white. Warmer,
  // and stronger, the two after it.
  AgX = 4,
  AgXGolden = 5,
  AgXPunchy = 6,
  // Gran Turismo 7's: straight in the middle, its hues held in the highlights.
  GT7 = 7,
};
