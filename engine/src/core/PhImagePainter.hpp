#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Marks drawn straight onto RGBA8 pixels, for pictures made on the CPU: what a
// calibration found on a camera's frame, a plot of a lens.
struct PhImagePainter {
  uint8_t *pixels;
  int width;
  int height;

  using Colour = std::array<uint8_t, 3>;

  void put(int x, int y, const Colour &colour) const {
    if (x < 0 || y < 0 || x >= width || y >= height)
      return;
    uint8_t *p = pixels + (static_cast<size_t>(y) * width + x) * 4;
    std::copy(colour.begin(), colour.end(), p);
    p[3] = 255;
  }

  void rectangle(int left, int top, int right, int bottom,
                 const Colour &colour) const {
    for (int y = top; y < bottom; ++y)
      for (int x = left; x < right; ++x)
        put(x, y, colour);
  }

  void line(float ax, float ay, float bx, float by, int thickness,
            const Colour &colour) const {
    const float length = std::hypot(bx - ax, by - ay);
    const int steps = std::max(1, static_cast<int>(std::ceil(length)));
    for (int i = 0; i <= steps; ++i) {
      const float t = static_cast<float>(i) / static_cast<float>(steps);
      const int x = static_cast<int>(std::lround(ax + (bx - ax) * t));
      const int y = static_cast<int>(std::lround(ay + (by - ay) * t));
      for (int dy = 0; dy < thickness; ++dy)
        for (int dx = 0; dx < thickness; ++dx)
          put(x + dx, y + dy, colour);
    }
  }

  void cross(float cx, float cy, int size, const Colour &colour) const {
    const int x = static_cast<int>(std::lround(cx));
    const int y = static_cast<int>(std::lround(cy));
    for (int i = -size; i <= size; ++i) {
      put(x + i, y, colour);
      put(x, y + i, colour);
    }
  }
};
