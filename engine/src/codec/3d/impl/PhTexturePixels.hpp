#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Reads a decoded texture as the GPU would, between its pixels.
class PhTexturePixels {
public:
  explicit PhTexturePixels(const Ph3dDecodeTexture &texture) : _of(texture) {}
  // Red, green and blue at the middle of a pixel of a picture so large.
  std::array<float, 3> at(int x, int y, int width, int height) const {
    const auto all = withAlpha(x, y, width, height);
    return {all[0], all[1], all[2]};
  }
  // And its alpha, 1 where it has none.
  std::array<float, 4> withAlpha(int x, int y, int width, int height) const {
    if (width == _of.width && height == _of.height)
      return pixel(x, y);
    const float u = (x + 0.5f) * _of.width / width - 0.5f;
    const float v = (y + 0.5f) * _of.height / height - 0.5f;
    const int left = static_cast<int>(std::floor(u));
    const int top = static_cast<int>(std::floor(v));
    std::array<float, 4> sum{};
    for (const int down : {0, 1})
      for (const int right : {0, 1}) {
        const float share = (right ? u - left : 1.0f - (u - left)) *
                            (down ? v - top : 1.0f - (v - top));
        const auto one = pixel(wrapped(left + right, _of.width, _of.wrapU),
                               wrapped(top + down, _of.height, _of.wrapV));
        for (size_t i = 0; i < sum.size(); ++i)
          sum[i] += one[i] * share;
      }
    return sum;
  }
  // All of it as one.
  std::array<float, 3> mean() const {
    std::array<double, 3> sum{};
    for (int y = 0; y < _of.height; ++y)
      for (int x = 0; x < _of.width; ++x) {
        const auto one = pixel(x, y);
        for (size_t i = 0; i < sum.size(); ++i)
          sum[i] += one[i];
      }
    const double all = static_cast<double>(_of.width) * _of.height;
    return {static_cast<float>(sum[0] / all), static_cast<float>(sum[1] / all),
            static_cast<float>(sum[2] / all)};
  }

private:
  // At most one beyond the edge.
  static int wrapped(int at, int size, PhTextureWrap wrap) {
    return wrap == PhTextureWrap::Repeat ? (at + size) % size
                                         : std::clamp(at, 0, size - 1);
  }
  std::array<float, 4> pixel(int x, int y) const {
    const uint8_t *from =
        _of.data.data() +
        (static_cast<size_t>(y) * _of.width + static_cast<size_t>(x)) *
            _of.channels;
    const bool gray = _of.channels < 3;
    return {from[0] / 255.0f, from[gray ? 0 : 1] / 255.0f,
            from[gray ? 0 : 2] / 255.0f,
            _of.channels % 2 == 0 ? from[_of.channels - 1] / 255.0f : 1.0f};
  }
  const Ph3dDecodeTexture &_of;
};
