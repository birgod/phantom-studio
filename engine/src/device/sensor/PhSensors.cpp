#include "PhSensors.hpp"
#include "PhFrameStamp.hpp"
#include "PhReflection.hpp"

PhSensor::PhSensor(PhSensorType type, std::string name)
    : _type(type), _name(std::move(name)) {}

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

const char *phSensorTypeName(PhSensorType type) {
  switch (type) {
  case PhSensorType::Camera:
    return "Camera";
  case PhSensorType::Depth:
    return "Depth";
  case PhSensorType::Imu:
    return "Imu";
  case PhSensorType::Range:
    return "Range";
  case PhSensorType::Lidar:
    return "Lidar";
  case PhSensorType::Tag:
    return "Tag";
  }
  return "Unknown";
}

// Shared sensor enums, reflected once for every sensor node's and component's
// editor.
PH_REGISTRATION {
  PhEnum<PhSensorType>("SensorType")
      .module("Sensor")
      .value("Camera", PhSensorType::Camera)
      .value("Depth", PhSensorType::Depth)
      .value("Imu", PhSensorType::Imu)
      .value("Range", PhSensorType::Range)
      .value("Lidar", PhSensorType::Lidar)
      .value("Tag", PhSensorType::Tag);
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
