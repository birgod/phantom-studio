#pragma once

#include "core/PhColorSpace.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <optional>

inline constexpr uint16_t kPhHalfOne = 0x3c00;

// As much as a texture of half floats could hold.
PH_API bool phLightPictureFits(int64_t width, int64_t height);

// What is left to do to the pixels of a picture of light, RGBA halves, once
// they are out of their file, for them to be what the engine takes: linear on
// BT.709 primaries, colour and alpha apart, and every one a number.
struct PhLightPixels {
  bool grey = false;          // red is all there is of the colour
  bool scaledByAlpha = false; // the colour is

  // Those the file says it is on. Impossible ones are left out of account.
  PH_API void setPrimaries(const PhHdrMasteringPrimaries &primaries);

  PH_API void finish(uint16_t *halves, int width, int height) const;

private:
  std::optional<std::array<float, 9>> _toBt709;
};
