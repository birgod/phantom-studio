#include "scene/graph/nodes/device/PhGpioReadNode.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>

struct PhGpioReadNode::Impl {
  int pin = -1;
  PhPinPull pull = PhPinPull::None;
  bool activeLow = false;

  std::shared_ptr<PhPinAccess>
      access; // claimed at start, held so release matches
  int acquiredPin = -1;
  bool lastLevel = false; // last logical level, for edge detection
  bool hasLast = false;   // false until the first sample after start
  uint64_t risingPulse = 0;
  uint64_t fallingPulse = 0;
};

PhGpioReadNode::PhGpioReadNode() : _impl(std::make_unique<Impl>()) {
  setName("GPIO Read");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("level", "bool");
  addExecOutput("rising");
  addExecOutput("falling");
}

PhGpioReadNode::~PhGpioReadNode() = default;

int PhGpioReadNode::pin() const { return _impl->pin; }
void PhGpioReadNode::setPin(int pin) {
  if (_impl->pin == pin)
    return;
  _impl->pin = pin;
  notifyPropertyChanged("pin");
}

PhPinPull PhGpioReadNode::pull() const { return _impl->pull; }
void PhGpioReadNode::setPull(PhPinPull pull) {
  if (_impl->pull == pull)
    return;
  _impl->pull = pull;
  notifyPropertyChanged("pull");
}

bool PhGpioReadNode::activeLow() const { return _impl->activeLow; }
void PhGpioReadNode::setActiveLow(bool activeLow) {
  if (_impl->activeLow == activeLow)
    return;
  _impl->activeLow = activeLow;
  notifyPropertyChanged("activeLow");
}

void PhGpioReadNode::onStart() {
  _impl->hasLast = false;
  if (_impl->pin < 0)
    return;
  auto access = findAccess();
  if (!access)
    return;

  PhGpioConfig config;
  config.direction = PhPinDirection::Input;
  config.pull = _impl->pull;
  if (!access->acquireGpio(_impl->pin, config))
    return;
  _impl->access = std::move(access);
  _impl->acquiredPin = _impl->pin;
}

void PhGpioReadNode::onStop() {
  if (_impl->access)
    _impl->access->releaseGpio(_impl->acquiredPin);
  _impl->access.reset();
  _impl->acquiredPin = -1;
  _impl->hasLast = false;
}

void PhGpioReadNode::process() {
  if (!_impl->access)
    return;

  bool electrical = false;
  if (!_impl->access->readGpio(_impl->acquiredPin, electrical))
    return;
  const bool level = _impl->activeLow ? !electrical : electrical;

  // Edge pulses on a transition (skipped on the very first sample so a startup
  // level is not reported as an edge).
  if (_impl->hasLast && level != _impl->lastLevel) {
    if (level)
      ++_impl->risingPulse;
    else
      ++_impl->fallingPulse;
  }
  _impl->lastLevel = level;
  _impl->hasLast = true;

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(level));
  if (outs.size() > 1)
    outs[1]->setValue(_impl->risingPulse);
  if (outs.size() > 2)
    outs[2]->setValue(_impl->fallingPulse);
}

PH_REGISTRATION {
  PhType<PhGpioReadNode>("GpioReadNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhPinNode>()
      .type_meta(PhMeta::Category, "Device")
      .method("getPinListStr",
              static_cast<std::string (PhGpioReadNode::*)() const>(
                  &PhGpioReadNode::getPinListStr))
      .property(
          "pin", [](const PhGpioReadNode &n) { return n.pin(); },
          [](PhGpioReadNode &n, int v) { n.setPin(v); })
      .meta("options_method", "getPinListStr")
      .property(
          "pull",
          [](const PhGpioReadNode &n) { return static_cast<int>(n.pull()); },
          [](PhGpioReadNode &n, int v) {
            n.setPull(static_cast<PhPinPull>(v));
          })
      .meta(PhMeta::Enum, "PinPull")
      .property(
          "activeLow", [](const PhGpioReadNode &n) { return n.activeLow(); },
          [](PhGpioReadNode &n, bool v) { n.setActiveLow(v); });
}
