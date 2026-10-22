#include "PhSensorDeviceResource.hpp"
#include "PhReflection.hpp"
#include <atomic>
#include <mutex>

struct PhSensorDeviceResource::Impl {
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhSensor>> sensors;
  uint64_t version = 0;
  std::atomic<bool> streaming{false};
};

PhSensorDeviceResource::PhSensorDeviceResource()
    : _impl(std::make_unique<Impl>()) {}

PhSensorDeviceResource::~PhSensorDeviceResource() = default;

std::vector<std::shared_ptr<PhSensor>>
PhSensorDeviceResource::getSensors() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->sensors;
}

std::shared_ptr<PhSensor>
PhSensorDeviceResource::findSensor(PhSensorType type,
                                   const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &sensor : _impl->sensors)
    if (sensor->type() == type && (name.empty() || sensor->name() == name))
      return sensor;
  return nullptr;
}

std::string PhSensorDeviceResource::getSensorListStr(PhSensorType type) const {
  std::string list;
  for (const auto &sensor : getSensors()) {
    if (sensor->type() != type)
      continue;
    if (!list.empty())
      list += '\n';
    list += sensor->name();
  }
  return list;
}

std::vector<std::string> PhSensorDeviceResource::getSensorNames() const {
  std::vector<std::string> names;
  for (const auto &sensor : getSensors())
    names.push_back(std::string(phSensorTypeName(sensor->type())) + "/" +
                    sensor->name());
  return names;
}

bool PhSensorDeviceResource::isStreaming() const { return _impl->streaming; }

uint64_t PhSensorDeviceResource::getSensorsVersion() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->version;
}

void PhSensorDeviceResource::setSensors(
    std::vector<std::shared_ptr<PhSensor>> sensors) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->sensors = std::move(sensors);
    ++_impl->version;
  }
  notifyPropertyChanged("sensorNames");
}

void PhSensorDeviceResource::setStreaming(bool streaming) {
  // Not notified: this is set from the driver's thread, and change callbacks
  // run on the caller's. The property panel reads it when it refreshes.
  _impl->streaming = streaming;
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's device type.
  PhType<PhSensorDeviceResource>("SensorDeviceResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Sensor")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .readonly_property("isStreaming", &PhSensorDeviceResource::isStreaming)
      .readonly_property("sensorNames", &PhSensorDeviceResource::getSensorNames)
      .meta(PhMeta::Transient, true);
}
