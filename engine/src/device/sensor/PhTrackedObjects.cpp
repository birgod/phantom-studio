#include "PhTrackedObjects.hpp"
#include "PhReflection.hpp"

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

PH_REGISTRATION {
  PhEnum<PhObjectMotion>("ObjectMotion")
      .module("Device")
      .value("Moving", PhObjectMotion::Moving)
      .value("Settling", PhObjectMotion::Settling)
      .value("Stopped", PhObjectMotion::Stopped);
}
