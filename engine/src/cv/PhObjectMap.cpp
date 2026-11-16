#include "cv/PhObjectMap.hpp"

#include <algorithm>
#include <cmath>

PhObjectMap::PhObjectMap(PhImage &image, PhVector2f low, PhVector2f high)
    : _image(image), _low(low) {
  const float across = std::max(high.x() - low.x(), high.y() - low.y());
  _scale = static_cast<float>(image.width() - 1) / std::max(across, 0.01f);
  _low = PhVector2f(0.5f * (low.x() + high.x()) - 0.5f * across,
                    0.5f * (low.y() + high.y()) - 0.5f * across);
  _across = across;
  image.fill(18, 20, 24, 255);
}

void PhObjectMap::grid() {
  const float step = _across > 40.0f ? 10.0f : _across > 15.0f ? 5.0f : 1.0f;
  for (float x = std::ceil(_low.x() / step) * step; x <= _low.x() + _across;
       x += step)
    line(PhVector2f(x, _low.y()), PhVector2f(x, _low.y() + _across), 44, 48,
         56);
  for (float z = std::ceil(_low.y() / step) * step; z <= _low.y() + _across;
       z += step)
    line(PhVector2f(_low.x(), z), PhVector2f(_low.x() + _across, z), 44, 48,
         56);
}

void PhObjectMap::put(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
  if (x < 0 || y < 0 || x >= _image.width() || y >= _image.height())
    return;
  uint8_t *out =
      _image.data() + (static_cast<size_t>(y) * _image.width() + x) * 4;
  out[0] = r;
  out[1] = g;
  out[2] = b;
  out[3] = 255;
}

void PhObjectMap::dot(const PhVector2f &point, int radius, uint8_t r, uint8_t g,
                      uint8_t b) {
  const int cx = pixelX(point.x());
  const int cy = pixelY(point.y());
  for (int y = -radius; y <= radius; ++y)
    for (int x = -radius; x <= radius; ++x)
      if (x * x + y * y <= radius * radius)
        put(cx + x, cy + y, r, g, b);
}

void PhObjectMap::line(const PhVector2f &a, const PhVector2f &b, uint8_t r,
                       uint8_t g, uint8_t blue) {
  const int x0 = pixelX(a.x());
  const int y0 = pixelY(a.y());
  const int x1 = pixelX(b.x());
  const int y1 = pixelY(b.y());
  const int steps = std::max({std::abs(x1 - x0), std::abs(y1 - y0), 1});
  for (int i = 0; i <= steps; ++i)
    put(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, r, g, blue);
}

int PhObjectMap::pixelX(float x) const {
  return static_cast<int>(std::lround((x - _low.x()) * _scale));
}

int PhObjectMap::pixelY(float z) const {
  return _image.height() - 1 -
         static_cast<int>(std::lround((z - _low.y()) * _scale));
}

void phObjectColour(int number, uint8_t rgb[3]) {
  const float hue =
      std::fmod(static_cast<float>(number) * 0.61803f, 1.0f) * 6.0f;
  const float x = 1.0f - std::abs(std::fmod(hue, 2.0f) - 1.0f);
  const int sector = static_cast<int>(hue);
  const float r = sector == 0 || sector == 5   ? 1.0f
                  : sector == 1 || sector == 4 ? x
                                               : 0.0f;
  const float g = sector == 1 || sector == 2   ? 1.0f
                  : sector == 0 || sector == 3 ? x
                                               : 0.0f;
  const float b = sector == 3 || sector == 4   ? 1.0f
                  : sector == 2 || sector == 5 ? x
                                               : 0.0f;
  rgb[0] = static_cast<uint8_t>(90.0f + 165.0f * r);
  rgb[1] = static_cast<uint8_t>(90.0f + 165.0f * g);
  rgb[2] = static_cast<uint8_t>(90.0f + 165.0f * b);
}
