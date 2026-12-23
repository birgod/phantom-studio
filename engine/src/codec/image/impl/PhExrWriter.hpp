#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhFrameRate.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>

// An OpenEXR file of half floats, ZIP-compressed: linear light on BT.709
// primaries, 1.0 white, which is what the format takes a picture to be unless
// it says otherwise. The colour is scaled by the alpha beside it.
struct PhExrPicture {
  const uint8_t *halves = nullptr; // RGBA16F, tightly packed
  int width = 0;
  int height = 0;
  bool alpha = false;     // keep the fourth channel
  PhFrameRatio frameRate; // of the sequence it is in; 0 for none
};

// Empty when it could not be compressed.
PH_API PhByteArray phEncodeExr(const PhExrPicture &picture);
