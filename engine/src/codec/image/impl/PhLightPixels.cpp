#include "codec/image/impl/PhLightPixels.hpp"

#include "math/PhHalf.hpp"
#include "os/PhParallel.hpp"

#include <algorithm>
#include <cmath>

namespace {
constexpr uint16_t kLargest = 0x7bff; // 65504

bool isNumber(uint16_t half) { return (half & 0x7c00) != 0x7c00; }

// The nearest there is a half for: the sun is brighter than the largest, and
// one pixel of infinity would be all of what is averaged with it.
uint16_t nearest(float value) {
  if (std::isnan(value))
    return 0;
  const uint16_t half = phFloatToHalf(value);
  return isNumber(half) ? half
                        : static_cast<uint16_t>((half & 0x8000) | kLargest);
}
} // namespace

bool phLightPictureFits(int64_t width, int64_t height) {
  constexpr int64_t kSide = 32768, kPixels = 16384LL * 16384;
  return width > 0 && height > 0 && width <= kSide && height <= kSide &&
         width * height <= kPixels;
}

void PhLightPixels::setPrimaries(const PhHdrMasteringPrimaries &primaries) {
  const auto &[red, green, blue, white] = primaries;
  const double area = (green.x - red.x) * (blue.y - red.y) -
                      (blue.x - red.x) * (green.y - red.y);
  if (!(std::abs(area) > 1e-4) || !(white.y > 1e-4))
    return;
  const auto m = phPrimariesToBt709(primaries);
  // BT.709's own, to the digits files give them in: nothing to do.
  float off = 0.0f;
  for (size_t i = 0; i < m.size(); ++i)
    off = std::max(off, std::abs(m[i] - (i % 4 == 0 ? 1.0f : 0.0f)));
  if (off > 1e-3f)
    _toBt709 = m;
}

void PhLightPixels::finish(uint16_t *halves, int width, int height) const {
  phParallelRows(width, height, [&](int first, int last) {
    const size_t end = static_cast<size_t>(last) * width;
    for (size_t i = static_cast<size_t>(first) * width; i < end; ++i) {
      uint16_t *const p = halves + i * 4;
      if (grey)
        p[1] = p[2] = p[0];
      if (!isNumber(p[3]))
        p[3] = kPhHalfOne;
      const bool scaled = scaledByAlpha && p[3] != kPhHalfOne;
      if (!_toBt709 && !scaled && isNumber(p[0]) && isNumber(p[1]) &&
          isNumber(p[2]))
        continue;
      float rgb[3];
      for (int c = 0; c < 3; ++c)
        rgb[c] =
            phHalfToFloat(isNumber(p[c]) ? p[c] : nearest(phHalfToFloat(p[c])));
      // Light where nothing covers (a glow) has no colour to go back to: it
      // stays as it is, unseen.
      if (const float alpha = phHalfToFloat(p[3]);
          scaled && alpha > 0.0f && alpha < 1.0f)
        for (float &value : rgb)
          value /= alpha;
      if (_toBt709) {
        const auto &m = *_toBt709;
        const float r = rgb[0], g = rgb[1], b = rgb[2];
        for (size_t c = 0; c < 3; ++c)
          rgb[c] = m[c * 3] * r + m[c * 3 + 1] * g + m[c * 3 + 2] * b;
      }
      for (int c = 0; c < 3; ++c)
        p[c] = nearest(rgb[c]);
    }
  });
}
