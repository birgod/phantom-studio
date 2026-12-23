#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PhImage;
class PhVideoFramePool;

// Pixels as a system hands over what is on its screen: four bytes each, red or
// blue first, and the fourth nothing to go by.
struct PhScreenPixels {
  const uint8_t *data = nullptr;
  int width = 0;
  int height = 0;
  int stride = 0; // bytes from a row to the next
  bool blueFirst = true;
};

// What is left out at each edge, in pixels.
struct PhScreenCrop {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
  bool operator==(const PhScreenCrop &) const = default;
};

// An RGBA8 picture of them, opaque, from `pool`. Of a crop that would leave
// nothing a pixel stays. Null when there are no pixels.
PH_API std::shared_ptr<PhImage> phScreenPicture(const PhScreenPixels &pixels,
                                                const PhScreenCrop &crop,
                                                PhVideoFramePool &pool);
