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
};
