#include "PhRealsenseRegistration.hpp"

#include <core/PhImage.hpp>

#include <algorithm>
#include <cmath>

namespace {

bool undistorted(const rs2_intrinsics &k) {
  return std::ranges::all_of(k.coeffs, [](float c) { return c == 0.0f; });
}

} // namespace

std::optional<PhRealsenseColorRegistration>
PhRealsenseColorRegistration::make(const rs2::video_stream_profile &depth,
                                   const rs2::video_stream_profile &color) {
  const rs2_intrinsics d = depth.get_intrinsics();
  const rs2_intrinsics c = color.get_intrinsics();
  if (!undistorted(d) || !undistorted(c))
    return std::nullopt;
  PhRealsenseColorRegistration registration;
  registration._color = c;
  registration._toColor = depth.get_extrinsics_to(color);
  registration._width = d.width;
  registration._height = d.height;
  // Pixel centres at whole coordinates, as librealsense and OpenCV have them.
  for (int x = 0; x < d.width; ++x)
    registration._rayX.push_back((x - d.ppx) / d.fx);
  for (int y = 0; y < d.height; ++y)
    registration._rayY.push_back((y - d.ppy) / d.fy);
  return registration;
}

bool PhRealsenseColorRegistration::process(const rs2::depth_frame &depth,
                                           const rs2::video_frame &color,
                                           float depthScale, PhImage &metres,
                                           PhImage &registered) const {
  if (depth.get_width() != _width || depth.get_height() != _height ||
      color.get_width() != _color.width ||
      color.get_height() != _color.height || metres.width() != _width ||
      metres.height() != _height || registered.width() != _width ||
      registered.height() != _height)
    return false;
  const auto *depthBytes = static_cast<const uint8_t *>(depth.get_data());
  const int depthStride = depth.get_stride_in_bytes();
  const auto *colorBytes = static_cast<const uint8_t *>(color.get_data());
  const int colorStride = color.get_stride_in_bytes();
  auto *out = reinterpret_cast<float *>(metres.data());
  uint8_t *rgb = registered.data();
  const float *r = _toColor.rotation; // column-major: to = R * from + t
  const float *t = _toColor.translation;
  const float maxU = static_cast<float>(_color.width);
  const float maxV = static_cast<float>(_color.height);

  for (int y = 0; y < _height; ++y) {
    const auto *row =
        reinterpret_cast<const uint16_t *>(depthBytes + y * depthStride);
    const float ry = _rayY[y];
    // The row's share of the colour-frame point, per metre of depth.
    const float bx = r[3] * ry + r[6];
    const float by = r[4] * ry + r[7];
    const float bz = r[5] * ry + r[8];
    float *outRow = out + static_cast<size_t>(y) * _width;
    uint8_t *rgbRow = rgb + static_cast<size_t>(y) * _width * 3;
    for (int x = 0; x < _width; ++x) {
      uint8_t *px = rgbRow + x * 3;
      const uint16_t raw = row[x];
      const float z = static_cast<float>(raw) * depthScale;
      outRow[x] = z;
      px[0] = px[1] = px[2] = 0;
      if (raw == 0)
        continue;
      const float rx = _rayX[x];
      const float cz = (r[2] * rx + bz) * z + t[2];
      if (cz <= 0.0f)
        continue;
      const float cx = (r[0] * rx + bx) * z + t[0];
      const float cy = (r[1] * rx + by) * z + t[1];
      // Nearest colour pixel, centres at whole coordinates.
      const float u = std::floor(cx / cz * _color.fx + _color.ppx + 0.5f);
      const float v = std::floor(cy / cz * _color.fy + _color.ppy + 0.5f);
      if (u < 0.0f || v < 0.0f || u >= maxU || v >= maxV)
        continue;
      const uint8_t *src = colorBytes + static_cast<int>(v) * colorStride +
                           static_cast<int>(u) * 3;
      px[0] = src[0];
      px[1] = src[1];
      px[2] = src[2];
    }
  }
  return true;
}
