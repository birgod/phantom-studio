#include "PhSensors.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhReflection.hpp"

PhSensor::PhSensor(std::string kind, std::string name)
    : _kind(std::move(kind)), _name(std::move(name)) {}

PhSensor::~PhSensor() = default;

PhMatrix4f PhSensor::toDevice() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _toDevice;
}

void PhSensor::setToDevice(const PhMatrix4f &pose) {
  std::lock_guard<std::mutex> lock(_mutex);
  _toDevice = pose;
}

uint64_t PhSensor::frameCount() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _frameCount;
}

uint64_t PhSensor::admit(PhSensorStamp &stamp) {
  if (stamp.hostTimeNs == 0)
    stamp.hostTimeNs = PhFrameStamp::now();
  return ++_frameCount;
}

// ── Views (PhSensor.hpp) ─────────────────────────────────────────────────
// Points in each sensor's own frame (the Optical axes), which is what the 3D
// view places with the sensor's pose.

std::shared_ptr<const PhImage> phSensorPicture(const PhCameraFrame &frame,
                                               const PhSensorViewParams &) {
  if (!frame.image)
    return nullptr;
  if (frame.image->format() == PhPixelFormat::RGBA8)
    return frame.image;
  return PhImageOps::convert(*frame.image, PhPixelFormat::RGBA8);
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

// Shared sensor enums, reflected once for every sensor node's and component's
// editor.
PH_REGISTRATION {
  PhEnum<PhSensorAxes>("SensorAxes")
      .module("Sensor")
      .value("Optical", PhSensorAxes::Optical)
      .value("Scene", PhSensorAxes::Scene);
  PhEnum<PhSensorDistortion>("SensorDistortion")
      .module("Sensor")
      .value("None", PhSensorDistortion::None)
      .value("BrownConrady", PhSensorDistortion::BrownConrady)
      .value("InverseBrownConrady", PhSensorDistortion::InverseBrownConrady)
      .value("KannalaBrandt4", PhSensorDistortion::KannalaBrandt4);
}
