#include "PhSensorOps.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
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

  // One pass, straight into the layout the GPU draws (PackedPoint): this runs
  // on every frame of a live depth camera, for up to a few hundred thousand
  // pixels, so nothing is built twice. A ray's x and y per unit depth depend
  // only on its column and its row, so they are worked out once each.
  // Pixel centres at whole coordinates (see PhSensorIntrinsics), carried
  // into the intrinsics' grid when the depth image is another size.
  std::vector<float> rayX, rayY;
  for (int x = 0; x < w; x += stride)
    rayX.push_back(((x + 0.5f) * sx - 0.5f - intrinsics.cx) / intrinsics.fx);
  for (int y = 0; y < h; y += stride)
    rayY.push_back(((y + 0.5f) * sy - 0.5f - intrinsics.cy) / intrinsics.fy *
                   (scene ? -1.0f : 1.0f));

  // Where r, g and b sit in a pixel of the colour image, and its size.
  int ri = 0, gi = 0, bi = 0, pixelBytes = 0;
  if (colored) {
    pixelBytes = color->bytesPerPixel();
    switch (color->format()) {
    case PhPixelFormat::R8:
      break;
    case PhPixelFormat::BGR8:
    case PhPixelFormat::BGRA8:
      ri = 2, gi = 1, bi = 0;
      break;
    default: // RGB8, RGBA8
      ri = 0, gi = 1, bi = 2;
      break;
    }
  }

  const auto *values = reinterpret_cast<const float *>(depth.data());
  PhByteArray data(rayX.size() * rayY.size() *
                   sizeof(PhPointCloud::PackedPoint));
  auto *out = reinterpret_cast<PhPointCloud::PackedPoint *>(data.data());
  uint32_t count = 0;
  for (size_t row = 0; row < rayY.size(); ++row) {
    const int y = static_cast<int>(row) * stride;
    const float *depthRow = values + static_cast<size_t>(y) * w;
    const uint8_t *colorRow =
        colored ? color->data() + static_cast<size_t>(y) * w * pixelBytes
                : nullptr;
    for (size_t col = 0; col < rayX.size(); ++col) {
      const int x = static_cast<int>(col) * stride;
      const float z = depthRow[x];
      if (!(z > 0.0f) || z < minDepth || z > maxDepth)
        continue;
      PhPointCloud::PackedPoint &point = out[count++];
      point.position = PhVector3f(rayX[col] * z, rayY[row] * z, z);
      if (colorRow) {
        const uint8_t *px = colorRow + static_cast<size_t>(x) * pixelBytes;
        point.color[0] = px[ri];
        point.color[1] = px[gi];
        point.color[2] = px[bi];
        point.color[3] = 255;
      } else {
        std::memset(point.color, 255, sizeof(point.color));
      }
      point.intensity = z;
    }
  }
  cloud.setPackedPoints(std::move(data), count);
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

namespace {

uint64_t stampNs(const PhSensorStamp &stamp) {
  return static_cast<uint64_t>(stamp.deviceTimeNs != 0 ? stamp.deviceTimeNs
                                                       : stamp.hostTimeNs);
}

} // namespace

PhPointCloud scanToPointCloud(const PhLaserScanFrame &frame,
                              PhSensorAxes axes) {
  const bool scene = axes == PhSensorAxes::Scene;
  const float maxRange = frame.maxRange > 0.0f
                             ? frame.maxRange
                             : std::numeric_limits<float>::infinity();
  std::vector<PhPointCloud::Point> points;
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
  PhPointCloud cloud;
  cloud.setPoints(points);
  cloud.setSensorToLocal(scene ? scanToScene() : PhMatrix4f::Identity());
  cloud.setTimestampNs(stampNs(frame.stamp));
  return cloud;
}

PhPointCloud cloudToPointCloud(const PhPointCloudFrame &frame,
                               PhSensorAxes axes) {
  const bool scene = axes == PhSensorAxes::Scene;
  const PhMatrix4f toAxes = scene ? scanToScene() : PhMatrix4f::Identity();
  const float maxRange = frame.maxRange > 0.0f
                             ? frame.maxRange
                             : std::numeric_limits<float>::infinity();
  std::vector<PhPointCloud::Point> points;
  if (frame.points) {
    const PhPointCloud &cloud = *frame.points;
    points.reserve(cloud.getPointCount());
    PhVector3f p;
    for (uint32_t i = 0; i < cloud.getPointCount(); ++i) {
      if (!cloud.readPosition(i, p))
        continue;
      const float distance = p.norm();
      if (distance < frame.minRange || distance > maxRange)
        continue;
      PhPointCloud::Point point;
      const auto q = toAxes * PhVector4f(p.x(), p.y(), p.z(), 1.0f);
      point.position = PhVector3f(q(0), q(1), q(2));
      if (!cloud.readColor(i, point.color))
        point.color = PhColor::White;
      if (!cloud.readIntensity(i, point.intensity))
        point.intensity = distance;
      points.push_back(point);
    }
  }
  PhPointCloud cloud;
  cloud.setPoints(points);
  cloud.setSensorToLocal(toAxes);
  cloud.setTimestampNs(stampNs(frame.stamp));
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

// ── Views (PhSensor.hpp) ─────────────────────────────────────────────────
// Points in each sensor's own frame (the Optical axes above), which is what
// the 3D view places with the sensor's pose.

std::shared_ptr<const PhImage> phSensorPicture(const PhCameraFrame &frame,
                                               const PhSensorViewParams &) {
  if (!frame.image)
    return nullptr;
  if (frame.image->format() == PhPixelFormat::RGBA8)
    return frame.image;
  return PhImageOps::convert(*frame.image, PhPixelFormat::RGBA8);
}

std::shared_ptr<const PhImage>
phSensorPicture(const PhDepthFrame &frame, const PhSensorViewParams &params) {
  if (!frame.depth)
    return nullptr;
  return PhSensorOps::colorizeDepth(*frame.depth, params.minDepth,
                                    params.maxDepth);
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhDepthFrame &frame,
                                             const PhSensorViewParams &params) {
  PhSensorOps::PointCloudParams points;
  points.stride = params.stride;
  points.minDepth = params.minDepth;
  points.maxDepth = params.maxDepth;
  points.axes = PhSensorAxes::Optical;
  return std::make_shared<PhPointCloud>(
      PhSensorOps::depthToPointCloud(frame, points));
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhRangeFrame &frame,
                                             const PhSensorViewParams &) {
  auto cloud = std::make_shared<PhPointCloud>();
  if (frame.range > 0.0f) {
    PhPointCloud::Point hit;
    hit.position = PhVector3f(0.0f, 0.0f, frame.range);
    hit.intensity = frame.range;
    cloud->setPoints({hit});
  }
  return cloud;
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhLaserScanFrame &frame,
                                             const PhSensorViewParams &) {
  return std::make_shared<PhPointCloud>(
      PhSensorOps::scanToPointCloud(frame, PhSensorAxes::Optical));
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhPointCloudFrame &frame,
                                             const PhSensorViewParams &) {
  return std::make_shared<PhPointCloud>(
      PhSensorOps::cloudToPointCloud(frame, PhSensorAxes::Optical));
}
std::shared_ptr<PhPointCloud> phSensorPoints(const PhSkeletonFrame &frame,
                                             const PhSensorViewParams &) {
  auto cloud = std::make_shared<PhPointCloud>();
  std::vector<PhPointCloud::Point> points;
  points.reserve(frame.positions.size());
  for (size_t j = 0; j < frame.positions.size(); ++j) {
    if (j < frame.confidence.size() && frame.confidence[j] <= 0.0f)
      continue;
    PhPointCloud::Point point;
    point.position = frame.positions[j];
    point.intensity = j < frame.confidence.size() ? frame.confidence[j] : 1.0f;
    points.push_back(point);
  }
  cloud->setPoints(std::move(points));
  return cloud;
}
