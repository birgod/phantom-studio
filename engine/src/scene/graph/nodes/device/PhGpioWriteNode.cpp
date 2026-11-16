#include "scene/graph/nodes/device/PhGpioWriteNode.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhGpioWriteNode::Impl {
  int pin = -1;
  bool activeLow = false;

  std::shared_ptr<PhPinAccess>
      access; // claimed at start, held so release matches
  int acquiredPin = -1;
  bool lastLevel = false;
};

PhGpioWriteNode::PhGpioWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("GPIO Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("level", "bool");
  addOutput("state", "bool");
}

PhGpioWriteNode::~PhGpioWriteNode() = default;

int PhGpioWriteNode::pin() const { return _impl->pin; }
void PhGpioWriteNode::setPin(int pin) {
  if (_impl->pin == pin)
    return;
  _impl->pin = pin;
  notifyPropertyChanged("pin");
}

bool PhGpioWriteNode::activeLow() const { return _impl->activeLow; }
void PhGpioWriteNode::setActiveLow(bool activeLow) {
  if (_impl->activeLow == activeLow)
    return;
  _impl->activeLow = activeLow;
  notifyPropertyChanged("activeLow");
}

void PhGpioWriteNode::onStart() {
  if (_impl->pin < 0)
    return;
  auto access = findAccess();
  if (!access)
    return;

  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = _impl->activeLow; // off: high when active-low
  if (!access->acquireGpio(_impl->pin, config))
    return;
  _impl->access = std::move(access);
  _impl->acquiredPin = _impl->pin;
  _impl->lastLevel = false;
}

void PhGpioWriteNode::onStop() {
  if (_impl->access)
    _impl->access->releaseGpio(_impl->acquiredPin);
  _impl->access.reset();
  _impl->acquiredPin = -1;
}

void PhGpioWriteNode::process() {
  if (!_impl->access)
    return;

  bool level = false;
  auto ins = getInputs();
  if (!ins.empty()) {
    const PhVariant &value = ins[0]->value();
    if (value.isValid())
      level = value.toBool();
  }
  _impl->lastLevel = level;

  const bool electrical = _impl->activeLow ? !level : level;
  _impl->access->writeGpio(_impl->acquiredPin, electrical);

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(level));
}

PH_REGISTRATION {
  PhType<PhGpioWriteNode>("GpioWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhPinNode>()
      .type_meta(PhMeta::Category, "Device")
      .method("getPinListStr",
              static_cast<std::string (PhGpioWriteNode::*)() const>(
                  &PhGpioWriteNode::getPinListStr))
      .property(
          "pin", [](const PhGpioWriteNode &n) { return n.pin(); },
          [](PhGpioWriteNode &n, int v) { n.setPin(v); })
      .meta("options_method", "getPinListStr")
      .property(
          "activeLow", [](const PhGpioWriteNode &n) { return n.activeLow(); },
          [](PhGpioWriteNode &n, bool v) { n.setActiveLow(v); });
}
