#include "device/actuator/PhActuator.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>

PhActuator::PhActuator(PhActuatorType type, std::string name,
                       PhActuatorRange range)
    : _type(type), _name(std::move(name)), _range(range) {}

PhActuator::~PhActuator() = default;

PhActuatorRange PhActuator::range() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _range;
}

void PhActuator::setRange(PhActuatorRange range) {
  std::lock_guard<std::mutex> lock(_mutex);
  _range = range;
}

PhActuatorMotion PhActuator::motion() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _motion;
}

void PhActuator::setMotion(PhActuatorMotion motion) {
  std::lock_guard<std::mutex> lock(_mutex);
  _motion = motion;
}

PhMatrix4f PhActuator::toDevice() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _toDevice;
}

void PhActuator::setToDevice(const PhMatrix4f &pose) {
  std::lock_guard<std::mutex> lock(_mutex);
  _toDevice = pose;
}

float PhActuator::clamp(float value) const {
  switch (_type) {
  case PhActuatorType::Switch:
    return value >= 0.5f ? 1.0f : 0.0f;
  case PhActuatorType::Level:
    value = std::clamp(value, 0.0f, 1.0f);
    break;
  default:
    break;
  }
  if (_range.isLimited())
    value = std::clamp(value, _range.min, _range.max);
  return value;
}

float PhActuator::command(float value) {
  // Held across storing and applying, so two threads commanding at once
  // leave the device where the stored target says it is.
  std::lock_guard<std::mutex> apply(_applyMutex);
  Handler handler;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (std::isnan(value))
      return _target;
    _target = clamp(value);
    _hasTarget = true;
    _released = false;
    ++_commandCount;
    value = _target;
    handler = _handler;
  }
  if (handler)
    handler(value);
  return value;
}

void PhActuator::release() {
  std::lock_guard<std::mutex> apply(_applyMutex);
  std::lock_guard<std::mutex> lock(_mutex);
  _hasTarget = false;
  _released = true;
  ++_commandCount;
}

bool PhActuator::released() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _released;
}

bool PhActuator::hasTarget() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _hasTarget;
}

float PhActuator::target() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _target;
}

uint64_t PhActuator::commandCount() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _commandCount;
}

bool PhActuator::hasFeedback() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _hasFeedback;
}

float PhActuator::feedback() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _feedback;
}

bool PhActuator::hasPosition() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _hasPosition;
}

float PhActuator::position() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _position;
}

void PhActuator::setHandler(Handler handler) {
  std::lock_guard<std::mutex> apply(_applyMutex);
  std::lock_guard<std::mutex> lock(_mutex);
  _handler = std::move(handler);
}

void PhActuator::setFeedback(float value) {
  std::lock_guard<std::mutex> lock(_mutex);
  _feedback = value;
  _hasFeedback = true;
}

void PhActuator::setPosition(float value) {
  std::lock_guard<std::mutex> lock(_mutex);
  _position = value;
  _hasPosition = true;
}

void PhActuator::reset() {
  std::lock_guard<std::mutex> lock(_mutex);
  _hasTarget = false;
  _released = false;
  _target = 0.0f;
  _hasFeedback = false;
  _feedback = 0.0f;
  _hasPosition = false;
  _position = 0.0f;
}

const char *phActuatorTypeName(PhActuatorType type) {
  switch (type) {
  case PhActuatorType::Position:
    return "Position";
  case PhActuatorType::Velocity:
    return "Velocity";
  case PhActuatorType::Effort:
    return "Effort";
  case PhActuatorType::Level:
    return "Level";
  case PhActuatorType::Switch:
    return "Switch";
  }
  return "Unknown";
}

PH_REGISTRATION {
  // Stored in scenes by name, so new kinds are appended, never inserted.
  PhEnum<PhActuatorType>("ActuatorType")
      .module("Actuator")
      .value("Position", PhActuatorType::Position)
      .value("Velocity", PhActuatorType::Velocity)
      .value("Effort", PhActuatorType::Effort)
      .value("Level", PhActuatorType::Level)
      .value("Switch", PhActuatorType::Switch);
  PhEnum<PhActuatorMotion>("ActuatorMotion")
      .module("Actuator")
      .value("Rotary", PhActuatorMotion::Rotary)
      .value("Linear", PhActuatorMotion::Linear);
}
