#pragma once

#include "core/PhImage.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>

// An object tracker's picture of its plane from above, for the preview: x to
// the right, z upwards, the area given in the middle and whatever does not fill
// it around.
class PH_API PhObjectMap {
public:
  PhObjectMap(PhImage &image, PhVector2f low, PhVector2f high);

  // Lines every metre (or five, or ten, as the area grows).
  void grid();
  void dot(const PhVector2f &point, int radius, uint8_t r, uint8_t g,
           uint8_t b);
  void line(const PhVector2f &a, const PhVector2f &b, uint8_t r, uint8_t g,
            uint8_t blue);

private:
  void put(int x, int y, uint8_t r, uint8_t g, uint8_t b);
  int pixelX(float x) const;
  int pixelY(float z) const;

  PhImage &_image;
  PhVector2f _low;
  float _across = 1.0f;
  float _scale = 1.0f;
};

// A colour of its own for anything numbered, the same every time.
PH_API void phObjectColour(int number, uint8_t rgb[3]);
