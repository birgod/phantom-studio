#include "PhDeviceResource.hpp"
#include "PhReflection.hpp"
#include <atomic>
#include <mutex>

struct PhDeviceResource::Impl {
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhSensor>> sensors;
  std::vector<std::shared_ptr<PhActuator>> actuators;
  std::vector<std::shared_ptr<PhDeviceService>> services;
  uint64_t version = 0;
  std::atomic<bool> streaming{false};
};

PhDeviceResource::PhDeviceResource() : _impl(std::make_unique<Impl>()) {}

PhDeviceResource::~PhDeviceResource() = default;

std::vector<std::shared_ptr<PhSensor>> PhDeviceResource::getSensors() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->sensors;
}

std::shared_ptr<PhSensor>
PhDeviceResource::findSensor(const std::string &kind,
                             const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &sensor : _impl->sensors)
    if (sensor->kind() == kind && (name.empty() || sensor->name() == name))
      return sensor;
  return nullptr;
}

std::string PhDeviceResource::getSensorListStr(const std::string &kind) const {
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

std::vector<std::string> PhDeviceResource::getSensorNames() const {
  std::vector<std::string> names;
  for (const auto &sensor : getSensors())
    names.push_back(sensor->kind() + "/" + sensor->name());
  return names;
}

std::vector<std::shared_ptr<PhActuator>>
PhDeviceResource::getActuators() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->actuators;
}

std::shared_ptr<PhActuator>
PhDeviceResource::findActuator(const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &actuator : _impl->actuators)
    if (name.empty() || actuator->name() == name)
      return actuator;
  return nullptr;
}

std::string PhDeviceResource::getActuatorListStr() const {
  std::string list;
  for (const auto &actuator : getActuators()) {
    if (!list.empty())
      list += '\n';
    list += actuator->name();
  }
  return list;
}

std::vector<std::string> PhDeviceResource::getActuatorNames() const {
  std::vector<std::string> names;
  for (const auto &actuator : getActuators())
    names.push_back(std::string(phActuatorTypeName(actuator->type())) + "/" +
                    actuator->name());
  return names;
}

bool PhDeviceResource::commandActuator(const std::string &name, float value) {
  const auto actuator = findActuator(name);
  if (!actuator || name.empty())
    return false;
  actuator->command(value);
  return true;
}

std::vector<std::shared_ptr<PhDeviceService>>
PhDeviceResource::getServices() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->services;
}

std::shared_ptr<PhDeviceService>
PhDeviceResource::findService(const std::string &kind,
                              const std::string &name) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  for (const auto &service : _impl->services)
    if (service->kind() == kind && (name.empty() || service->name() == name))
      return service;
  return nullptr;
}

std::vector<std::string> PhDeviceResource::getServiceNames() const {
  std::vector<std::string> names;
  for (const auto &service : getServices())
    names.push_back(service->kind() + "/" + service->name());
  return names;
}

bool PhDeviceResource::isStreaming() const { return _impl->streaming; }

uint64_t PhDeviceResource::getSensorsVersion() const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->version;
}

void PhDeviceResource::setSensors(
    std::vector<std::shared_ptr<PhSensor>> sensors) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->sensors = std::move(sensors);
    ++_impl->version;
  }
  notifyPropertyChanged("sensorNames");
}

void PhDeviceResource::setActuators(
    std::vector<std::shared_ptr<PhActuator>> actuators) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->actuators = std::move(actuators);
    ++_impl->version;
  }
  notifyPropertyChanged("actuatorNames");
}

void PhDeviceResource::setServices(
    std::vector<std::shared_ptr<PhDeviceService>> services) {
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->services = std::move(services);
    ++_impl->version;
  }
  notifyPropertyChanged("serviceNames");
}

void PhDeviceResource::setStreaming(bool streaming) {
  // Not notified: this is set from the driver's thread, and change callbacks
  // run on the caller's. The property panel reads it when it refreshes.
  _impl->streaming = streaming;
}

PH_REGISTRATION {
  // No constructor: what can be created is a plugin's device type.
  PhType<PhDeviceResource>("DeviceResource")
      .module("Resource")
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .readonly_property("isStreaming", &PhDeviceResource::isStreaming)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isSimulated", &PhDeviceResource::isSimulated)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("sensorNames", &PhDeviceResource::getSensorNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .readonly_property("actuatorNames", &PhDeviceResource::getActuatorNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true)
      .method("commandActuator", &PhDeviceResource::commandActuator)
      .params({"name", "value"})
      .readonly_property("serviceNames", &PhDeviceResource::getServiceNames)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient, true);
}
