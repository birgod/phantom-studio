#include "PhSensorOps.hpp"
#include "PhImage.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace PhSensorOps {

namespace {

// Scanner frame (x forward, y left, z up) -> scene (x right, y up, z forward).
PhMatrix4f scanToScene() {
  PhMatrix4f m = PhMatrix4f::Zero();
  m(0, 1) = -1.0f; // scene x = -left
  m(1, 2) = 1.0f;  // scene y = up
  m(2, 0) = 1.0f;  // scene z = forward
  m(3, 3) = 1.0f;
  return m;
}

PhColor colorAt(const PhImage &image, int x, int y) {
  const uint8_t *px =
      image.data() + (static_cast<size_t>(y) * image.width() + x) *
                         image.bytesPerPixel();
  switch (image.format()) {
  case PhPixelFormat::R8:
    return PhColor(px[0] / 255.0f, px[0] / 255.0f, px[0] / 255.0f, 1.0f);
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
    return PhColor(px[0] / 255.0f, px[1] / 255.0f, px[2] / 255.0f, 1.0f);
  case PhPixelFormat::BGR8:
  case PhPixelFormat::BGRA8:
    return PhColor(px[2] / 255.0f, px[1] / 255.0f, px[0] / 255.0f, 1.0f);
  default:
    return PhColor::White;
  }
}

bool colorUsable(const PhImage *color, const PhImage &depth) {
  if (!color || !color->isValid() || color->width() != depth.width() ||
      color->height() != depth.height())
    return false;
  switch (color->format()) {
  case PhPixelFormat::R8:
  case PhPixelFormat::RGB8:
  case PhPixelFormat::RGBA8:
  case PhPixelFormat::BGR8:
  case PhPixelFormat::BGRA8:
    return true;
  default:
    return false;
  }
}

// Google's Turbo colormap, as its published polynomial fit: perceptually
// smoother than jet and the usual choice for depth.
void turbo(float t, uint8_t *rgb) {
  t = std::clamp(t, 0.0f, 1.0f);
  const float t2 = t * t, t3 = t2 * t, t4 = t3 * t, t5 = t4 * t;
  const float r = 0.13572138f + 4.61539260f * t - 42.66032258f * t2 +
                  132.13108234f * t3 - 152.94239396f * t4 + 59.28637943f * t5;
  const float g = 0.09140261f + 2.19418839f * t + 4.84296658f * t2 -
                  14.18503333f * t3 + 4.27729857f * t4 + 2.82956604f * t5;
  const float b = 0.10667330f + 12.64194608f * t - 60.58204836f * t2 +
                  110.36276771f * t3 - 89.90310912f * t4 + 27.34824973f * t5;
  rgb[0] = static_cast<uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
  rgb[1] = static_cast<uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
  rgb[2] = static_cast<uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
}

} // namespace

PhPointCloud depthToPointCloud(const PhImage &depth,
                               const PhSensorIntrinsics &intrinsics,
                               const PhImage *color,
                               const PointCloudParams &params) {
  PhPointCloud cloud;
  if (!depth.isValid() || depth.format() != PhPixelFormat::R32F ||
      !intrinsics.isValid())
    return cloud;

  const int w = depth.width();
  const int h = depth.height();
  // Intrinsics describe the grid they were measured on; a depth image of
  // another size (resized after the fact) is scaled into it.
  const float sx = static_cast<float>(intrinsics.width) / w;
  const float sy = static_cast<float>(intrinsics.height) / h;
  const int stride = std::max(1, params.stride);
  const float minDepth = params.minDepth > 0.0f ? params.minDepth : 0.0f;
  const float maxDepth = params.maxDepth > 0.0f
                             ? params.maxDepth
                             : std::numeric_limits<float>::infinity();
  const bool scene = params.axes == PhSensorAxes::Scene;
  const bool colored = colorUsable(color, depth);

  const auto *values = reinterpret_cast<const float *>(depth.data());
  std::vector<PhPointCloud::Point> points;
  points.reserve(static_cast<size_t>(w / stride + 1) * (h / stride + 1));
  for (int y = 0; y < h; y += stride) {
    for (int x = 0; x < w; x += stride) {
      const float z = values[static_cast<size_t>(y) * w + x];
      if (!(z > 0.0f) || z < minDepth || z > maxDepth)
        continue;
      PhPointCloud::Point point;
      point.position = intrinsics.deproject((x + 0.5f) * sx, (y + 0.5f) * sy, z);
      if (scene)
        point.position.y() = -point.position.y();
      point.color = colored ? colorAt(*color, x, y) : PhColor::White;
      point.intensity = z;
      points.push_back(point);
    }
  }
  cloud.setPoints(points);
  cloud.setSensorToLocal(scene ? phSensorOpticalToScene()
                               : PhMatrix4f::Identity());
  return cloud;
}

PhPointCloud depthToPointCloud(const PhDepthFrame &frame,
                               const PointCloudParams &params) {
  if (!frame.depth)
    return {};
  PointCloudParams effective = params;
  if (effective.minDepth <= 0.0f)
    effective.minDepth = frame.minRange;
  if (effective.maxDepth <= 0.0f)
    effective.maxDepth = frame.maxRange;
  PhPointCloud cloud = depthToPointCloud(*frame.depth, frame.intrinsics,
                                         frame.color.get(), effective);
  cloud.setTimestampNs(static_cast<uint64_t>(frame.stamp.deviceTimeNs != 0
                                                 ? frame.stamp.deviceTimeNs
                                                 : frame.stamp.hostTimeNs));
  return cloud;
}

PhPointCloud lidarToPointCloud(const PhLidarFrame &frame, PhSensorAxes axes) {
  const bool scene = axes == PhSensorAxes::Scene;
  const PhMatrix4f toAxes = scene ? scanToScene() : PhMatrix4f::Identity();
  const float maxRange = frame.maxRange > 0.0f
                             ? frame.maxRange
                             : std::numeric_limits<float>::infinity();
  std::vector<PhPointCloud::Point> points;
  if (frame.points) {
    // A 3D scanner: its frame is the scanner's, so only the axes change.
    const PhPointCloud &cloud = *frame.points;
    points.reserve(cloud.getPointCount());
    PhVector3f p;
    for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
      if (!cloud.readPosition(i, p))
        continue;
      PhPointCloud::Point point;
      const auto q = toAxes * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
      point.position = PhVector3f(q(0), q(1), q(2));
      if (!cloud.readColor(i, point.color))
        point.color = PhColor::White;
      if (!cloud.readIntensity(i, point.intensity))
        point.intensity = p.norm();
      points.push_back(point);
    }
  } else {
    points.reserve(frame.ranges.size());
    for (size_t i = 0; i < frame.ranges.size(); ++i) {
      const float range = frame.ranges[i];
      if (!(range > 0.0f) || range < frame.minRange || range > maxRange)
        continue;
      const float angle =
          frame.angleMin + frame.angleIncrement * static_cast<float>(i);
      const float forward = range * std::cos(angle);
      const float left = range * std::sin(angle);
      PhPointCloud::Point point;
      point.position = scene ? PhVector3f(-left, 0.0f, forward)
                             : PhVector3f(forward, left, 0.0f);
      point.intensity =
          i < frame.intensities.size() ? frame.intensities[i] : range;
      points.push_back(point);
    }
  }
  PhPointCloud cloud;
  cloud.setPoints(points);
  cloud.setSensorToLocal(toAxes);
  cloud.setTimestampNs(static_cast<uint64_t>(frame.stamp.deviceTimeNs != 0
                                                 ? frame.stamp.deviceTimeNs
                                                 : frame.stamp.hostTimeNs));
  return cloud;
}

std::shared_ptr<PhImage> colorizeDepth(const PhImage &depth, float minDepth,
                                       float maxDepth) {
  if (!depth.isValid() || depth.format() != PhPixelFormat::R32F)
    return nullptr;
  const int w = depth.width();
  const int h = depth.height();
  const size_t count = static_cast<size_t>(w) * h;
  const auto *values = reinterpret_cast<const float *>(depth.data());

  if (minDepth <= 0.0f || maxDepth <= minDepth) {
    float lo = std::numeric_limits<float>::infinity();
    float hi = 0.0f;
    for (size_t i = 0; i < count; ++i)
      if (values[i] > 0.0f) {
        lo = std::min(lo, values[i]);
        hi = std::max(hi, values[i]);
      }
    if (minDepth <= 0.0f)
      minDepth = std::isfinite(lo) ? lo : 0.0f;
    if (maxDepth <= minDepth)
      maxDepth = hi > minDepth ? hi : minDepth + 1.0f;
  }
  const float scale = 1.0f / (maxDepth - minDepth);

  auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::RGBA8);
  uint8_t *dst = out->data();
  for (size_t i = 0; i < count; ++i, dst += 4) {
    const float z = values[i];
    if (!(z > 0.0f)) {
      dst[0] = dst[1] = dst[2] = dst[3] = 0;
      continue;
    }
    turbo(1.0f - (z - minDepth) * scale, dst);
    dst[3] = 255;
  }
  return out;
}

} // namespace PhSensorOps
