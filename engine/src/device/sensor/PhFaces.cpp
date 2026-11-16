#include "device/sensor/PhFaces.hpp"

#include "reflection/PhReflection.hpp"

std::shared_ptr<PhPointCloud> phSensorPoints(const PhFaceFrame &frame,
                                             const PhSensorViewParams &) {
  auto cloud = std::make_shared<PhPointCloud>();
  std::vector<PhPointCloud::Point> points;
  points.reserve(frame.faces.size());
  for (const PhFace &face : frame.faces) {
    if (!face.hasHead)
      continue;
    PhPointCloud::Point point;
    point.position = face.headPosition;
    point.intensity = face.person.empty() ? 0.5f : 1.0f;
    points.push_back(point);
  }
  cloud->setPoints(points);
  return cloud;
}

PH_REGISTRATION {
  PhEnum<PhFaceLandmarks>("FaceLandmarks")
      .module("Device")
      .value("None", PhFaceLandmarks::None)
      .value("EyeCorners5", PhFaceLandmarks::EyeCorners5)
      .value("Points5", PhFaceLandmarks::Points5)
      .value("Ibug68", PhFaceLandmarks::Ibug68);
}
