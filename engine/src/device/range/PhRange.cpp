#include "device/range/PhRange.hpp"

#include "reflection/PhReflection.hpp"

#include <cmath>
#include <limits>
#include <thread>

bool PhLidar::pump(std::chrono::milliseconds timeout) {
  std::this_thread::sleep_for(timeout);
  return true;
}

namespace PhRangeOps {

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

} // namespace PhRangeOps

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
      PhRangeOps::scanToPointCloud(frame, PhSensorAxes::Optical));
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhPointCloudFrame &frame,
                                             const PhSensorViewParams &) {
  return std::make_shared<PhPointCloud>(
      PhRangeOps::cloudToPointCloud(frame, PhSensorAxes::Optical));
}

PH_REGISTRATION {
  PhEnum<PhLidarInput>("LidarInput")
      .module("Sensor")
      .value("Network", PhLidarInput::Network)
      .value("Capture", PhLidarInput::Capture);
}
