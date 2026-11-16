#include "device/sensor/PhTrackedObjects.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>

std::shared_ptr<PhPointCloud> phSensorPoints(const PhObjectFrame &frame,
                                             const PhSensorViewParams &) {
  auto cloud = std::make_shared<PhPointCloud>();
  std::vector<PhPointCloud::Point> points;
  points.reserve(frame.objects.size());
  for (const PhTrackedObject &object : frame.objects) {
    PhPointCloud::Point point;
    point.position = object.position;
    point.intensity = object.seen ? 1.0f : 0.5f;
    points.push_back(point);
  }
  cloud->setPoints(points);
  return cloud;
}

std::optional<double> phTrackedObjectValue(const PhTrackedObject &object,
                                           std::string_view name) {
  if (name == "id")
    return object.id;
  if (name == "x")
    return object.position.x();
  if (name == "y")
    return object.position.y();
  if (name == "z")
    return object.position.z();
  if (name == "vx")
    return object.velocity.x();
  if (name == "vz")
    return object.velocity.z();
  if (name == "width")
    return object.width;
  if (name == "depth")
    return object.depth;
  if (name == "height")
    return object.height;
  if (name == "radius")
    return 0.5 * std::max(object.width, object.depth);
  if (name == "motion")
    return static_cast<int>(object.motion);
  if (name == "seen")
    return object.seen ? 1.0 : 0.0;
  if (name == "age")
    return object.age;
  if (name == "zone")
    return object.zone;
  if (name == "u")
    return object.spot.x();
  if (name == "v")
    return object.spot.y();
  if (name == "dwell")
    return object.dwell;
  if (name == "dwelling")
    return object.dwelling ? 1.0 : 0.0;
  return std::nullopt;
}

PH_REGISTRATION {
  PhEnum<PhObjectMotion>("ObjectMotion")
      .module("Device")
      .value("Moving", PhObjectMotion::Moving)
      .value("Settling", PhObjectMotion::Settling)
      .value("Stopped", PhObjectMotion::Stopped);
}
