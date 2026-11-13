#include "PhSensorSourceResource.hpp"
#include "PhReflection.hpp"
#include <atomic>
#include <mutex>

struct PhSensorSourceResource::Impl {
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhSensor>> sensors;
  std::vector<std::shared_ptr<PhActuator>> actuators;
  std::vector<std::shared_ptr<PhDeviceService>> services;
  uint64_t version = 0;
  std::atomic<bool> streaming{false};
};

PhSensorSourceResource::PhSensorSourceResource()
    : _impl(std::make_unique<Impl>()) {}

PhSensorSourceResource::~PhSensorSourceResource() = default;

std::vector<std::shared_ptr<PhSensor>>
PhSensorSourceResource::getSensors() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->sensors;
}

std::shared_ptr<PhSensor>
PhSensorSourceResource::findSensor(const std::string &kind,
                                   const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &sensor : _impl->sensors)
    if (sensor->kind() == kind && (name.empty() || sensor->name() == name))
      return sensor;
  return nullptr;
}

std::string
PhSensorSourceResource::getSensorListStr(const std::string &kind) const {
  std::string list;
  for (const auto &sensor : getSensors()) {
    if (sensor->kind() != kind)
      continue;
    if (!list.empty())
      list += '\n';
    list += sensor->name();
  }
  return list;
}

std::vector<std::string> PhSensorSourceResource::getSensorNames() const {
  std::vector<std::string> names;
  for (const auto &sensor : getSensors())
    names.push_back(sensor->kind() + "/" + sensor->name());
  return names;
}

std::vector<std::shared_ptr<PhActuator>>
PhSensorSourceResource::getActuators() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->actuators;
}

std::shared_ptr<PhActuator>
PhSensorSourceResource::findActuator(const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &actuator : _impl->actuators)
    if (name.empty() || actuator->name() == name)
      return actuator;
  return nullptr;
}

std::string PhSensorSourceResource::getActuatorListStr() const {
  std::string list;
  for (const auto &actuator : getActuators()) {
    if (!list.empty())
      list += '\n';
    list += actuator->name();
  }
  return list;
}

std::vector<std::string> PhSensorSourceResource::getActuatorNames() const {
  std::vector<std::string> names;
  for (const auto &actuator : getActuators())
    names.push_back(std::string(phActuatorTypeName(actuator->type())) + "/" +
                    actuator->name());
  return names;
}

bool PhSensorSourceResource::commandActuator(const std::string &name,
                                             float value) {
  const auto actuator = findActuator(name);
  if (!actuator || name.empty())
    return false;
  actuator->command(value);
  return true;
}

std::vector<std::shared_ptr<PhDeviceService>>
PhSensorSourceResource::getServices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->services;
}

std::shared_ptr<PhDeviceService>
PhSensorSourceResource::findService(const std::string &kind,
                                    const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &service : _impl->services)
    if (service->kind() == kind && (name.empty() || service->name() == name))
      return service;
  return nullptr;
}

std::vector<std::string> PhSensorSourceResource::getServiceNames() const {
  std::vector<std::string> names;
  for (const auto &service : getServices())
    names.push_back(service->kind() + "/" + service->name());
  return names;
}

bool PhSensorSourceResource::isStreaming() const { return _impl->streaming; }

uint64_t PhSensorSourceResource::getSensorsVersion() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->version;
}

void PhSensorSourceResource::setSensors(
    std::vector<std::shared_ptr<PhSensor>> sensors) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->sensors = std::move(sensors);
    ++_impl->version;
  }
  notifyPropertyChanged("sensorNames");
}

void PhSensorSourceResource::setActuators(
    std::vector<std::shared_ptr<PhActuator>> actuators) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->actuators = std::move(actuators);
    ++_impl->version;
  }
  notifyPropertyChanged("actuatorNames");
}

void PhSensorSourceResource::setServices(
    std::vector<std::shared_ptr<PhDeviceService>> services) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->services = std::move(services);
    ++_impl->version;
  }
  notifyPropertyChanged("serviceNames");
}

void PhSensorSourceResource::setStreaming(bool streaming) {
  // Not notified: this is set from the driver's thread, and change callbacks
  // run on the caller's. The property panel reads it when it refreshes.
  _impl->streaming = streaming;
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's device type.
  PhType<PhSensorSourceResource>("SensorSourceResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .readonly_property("isStreaming", &PhSensorSourceResource::isStreaming)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isSimulated", &PhSensorSourceResource::isSimulated)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("sensorNames", &PhSensorSourceResource::getSensorNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .readonly_property("actuatorNames",
                         &PhSensorSourceResource::getActuatorNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .method("commandActuator", &PhSensorSourceResource::commandActuator)
      .params({"name", "value"})
      .readonly_property("serviceNames",
                         &PhSensorSourceResource::getServiceNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}
