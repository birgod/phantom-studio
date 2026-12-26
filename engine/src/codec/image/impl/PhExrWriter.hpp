#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhFrameRate.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// Something else that a picture has at each point, in the file as `name`.
struct PhExrChannel {
  std::string name;
  bool isWhole = false;           // floats rather than halves
  const uint8_t *first = nullptr; // at the first point,
  size_t stride = 0;              // and so many bytes on at the next
  // Where there are any, what is at a point is a uint16_t: which of these
  // floats the file has there.
  const float *values = nullptr;
};

// An OpenEXR file of half floats, ZIP-compressed: linear light on BT.709
// primaries, 1.0 white, which is what the format takes a picture to be unless
// it says otherwise. The colour is scaled by the alpha beside it.
struct PhExrPicture {
  const uint8_t *halves = nullptr; // RGBA16F, tightly packed
  int width = 0;
  int height = 0;
  bool alpha = false;     // keep the fourth channel
  PhFrameRatio frameRate; // of the sequence it is in; 0 for none
  std::vector<PhExrChannel> others = {};
  // What else the file says of itself, by names of up to 31 bytes.
  std::vector<std::pair<std::string, std::string>> texts = {};
};

// Empty when it could not be compressed.
PH_API PhByteArray phEncodeExr(const PhExrPicture &picture);
