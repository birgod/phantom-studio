#include "PhSensorNode.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhDeviceResource.hpp"

struct PhSensorNode::Impl {
  std::string kind;
  PhResourceRef<PhDeviceResource> device;
  std::string sensor;

  const PhSensor *takenSensor = nullptr; // identity only
  uint64_t takenCount = 0;
  uint64_t previousCount = 0;
};

PhSensorNode::PhSensorNode(std::string kind)
    : _impl(std::make_unique<Impl>()) {
  _impl->kind = std::move(kind);
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
}

PhSensorNode::~PhSensorNode() = default;

const std::string &PhSensorNode::sensorKind() const { return _impl->kind; }

PhSharedRef<PhDeviceResource> PhSensorNode::device() const {
  return _impl->device.shared();
}

void PhSensorNode::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  _impl->takenSensor = nullptr;
  notifyPropertyChanged("device");
}

const std::string &PhSensorNode::sensor() const { return _impl->sensor; }

void PhSensorNode::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  _impl->takenSensor = nullptr;
  notifyPropertyChanged("sensor");
}

std::string PhSensorNode::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(_impl->kind) : std::string();
}

// The device streams while a loaded graph uses it, as a webcam does for the
// WebCam Image node.
void PhSensorNode::onLoad() { _impl->device.setActive(true); }
void PhSensorNode::onUnload() { _impl->device.setActive(false); }

std::shared_ptr<PhSensor> PhSensorNode::currentSensor() const {
  auto *device = _impl->device.get();
  return device ? device->findSensor(_impl->kind, _impl->sensor) : nullptr;
}

bool PhSensorNode::takeNew(const std::shared_ptr<PhSensor> &sensor) {
  if (!sensor)
    return false;
  const uint64_t count = sensor->frameCount();
  if (sensor.get() == _impl->takenSensor && count == _impl->takenCount)
    return false;
  // A sensor met for the first time while it is already running offers only
  // its newest sample: its history is the past of whoever looked before, and
  // replaying it would report a card tapped an hour ago as tapped now.
  _impl->previousCount = sensor.get() == _impl->takenSensor ? _impl->takenCount
                         : count > 0                         ? count - 1
                                                             : 0;
  _impl->takenSensor = sensor.get();
  _impl->takenCount = count;
  return count > 0;
}

uint64_t PhSensorNode::lastTaken() const { return _impl->previousCount; }

PH_REGISTRATION {
  PhType<PhSensorNode>("SensorNode")
      .module("SceneGraph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Sensor")
      .property("device", &PhSensorNode::device, &PhSensorNode::setDevice)
      .method("getSensorListStr", &PhSensorNode::getSensorListStr)
      .property(
          "sensor", [](const PhSensorNode &n) { return n.sensor(); },
          [](PhSensorNode &n, const std::string &v) { n.setSensor(v); })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first one.");
}
