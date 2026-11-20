#include "cv/PhDepthFilter.hpp"

#include <algorithm>
#include <cmath>

namespace {

bool isDepth(const PhImage &image) {
  return image.isValid() && image.format() == PhPixelFormat::R32F;
}

// Readings with fewer than `minSupport` of their 8 neighbours near them
// become 0, from `in` into `out` (both width x height).
void removeFlying(const float *in, float *out, int width, int height,
                  int minSupport, float tolerance) {
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const size_t at = static_cast<size_t>(y) * width + x;
      const float z = in[at];
      if (!(z > 0.0f) || minSupport <= 0) {
        out[at] = z > 0.0f ? z : 0.0f;
        continue;
      }
      const float near = tolerance * z;
      int support = 0;
      for (int dy = -1; dy <= 1; ++dy) {
        const int ny = y + dy;
        if (ny < 0 || ny >= height)
          continue;
        for (int dx = -1; dx <= 1; ++dx) {
          const int nx = x + dx;
          if ((dx == 0 && dy == 0) || nx < 0 || nx >= width)
            continue;
          const float n = in[static_cast<size_t>(ny) * width + nx];
          support += n > 0.0f && std::abs(n - z) <= near;
        }
      }
      out[at] = support >= minSupport ? z : 0.0f;
    }
  }
}

} // namespace

std::shared_ptr<PhImage>
PhDepthFilter::filter(const PhImage &depth,
                      const PhDepthFilterOptions &options) {
  if (!isDepth(depth))
    return nullptr;
  const int width = depth.width();
  const int height = depth.height();
  const size_t count = static_cast<size_t>(width) * height;
  if (width != _width || height != _height) {
    _width = width;
    _height = height;
    _held.assign(count, 0.0f);
    _missing.assign(count, 0);
  }

  auto out = std::make_shared<PhImage>(width, height, PhPixelFormat::R32F);
  auto *result = reinterpret_cast<float *>(out->data());
  removeFlying(reinterpret_cast<const float *>(depth.data()), result, width,
               height, options.minSupport, options.edgeTolerance);

  const float smoothing = std::clamp(options.smoothing, 0.0f, 1.0f);
  const int holdFrames = std::clamp(options.holdFrames, 0, 255);
  for (size_t i = 0; i < count; ++i) {
    const float z = result[i];
    float &held = _held[i];
    if (z > 0.0f) {
      if (held > 0.0f && std::abs(z - held) <= options.motionTolerance * z)
        held += smoothing * (z - held);
      else
        held = z;
      _missing[i] = 0;
    } else if (held > 0.0f && _missing[i] < holdFrames) {
      ++_missing[i];
    } else {
      held = 0.0f;
    }
    result[i] = held;
  }
  return out;
}

void PhDepthFilter::reset() {
  _width = 0;
  _height = 0;
  _held.clear();
  _missing.clear();
}

std::shared_ptr<PhImage> phRemoveFlyingPixels(const PhImage &depth,
                                              int minSupport, float tolerance) {
  if (!isDepth(depth))
    return nullptr;
  auto out = std::make_shared<PhImage>(depth.width(), depth.height(),
                                       PhPixelFormat::R32F);
  removeFlying(reinterpret_cast<const float *>(depth.data()),
               reinterpret_cast<float *>(out->data()), depth.width(),
               depth.height(), minSupport, tolerance);
  return out;
}
