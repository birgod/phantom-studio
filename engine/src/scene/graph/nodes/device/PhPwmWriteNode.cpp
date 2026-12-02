#include "scene/graph/nodes/device/PhPwmWriteNode.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhPwmWriteNode::Impl {
  int pin = -1;
  int frequencyHz = 1000;

  std::shared_ptr<PhPinAccess>
      access; // claimed at start, held so release matches
  int acquiredPin = -1;
};

PhPwmWriteNode::PhPwmWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("PWM Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("duty", "number");
  addOutput("duty", "number");
}

PhPwmWriteNode::~PhPwmWriteNode() = default;

int PhPwmWriteNode::pin() const { return _impl->pin; }
void PhPwmWriteNode::setPin(int pin) {
  if (_impl->pin == pin)
    return;
  _impl->pin = pin;
  notifyPropertyChanged("pin");
}

int PhPwmWriteNode::frequency() const { return _impl->frequencyHz; }
void PhPwmWriteNode::setFrequency(int frequencyHz) {
  if (_impl->frequencyHz == frequencyHz)
    return;
  _impl->frequencyHz = frequencyHz;
  if (_impl->access)
    _impl->access->setPwmFrequency(_impl->acquiredPin, frequencyHz);
  notifyPropertyChanged("frequency");
}

void PhPwmWriteNode::onStart() {
  if (_impl->pin < 0)
    return;
  auto access = findAccess();
  if (!access)
    return;

  PhPwmConfig config;
  config.frequencyHz = _impl->frequencyHz;
  config.duty = 0.0f; // start off
  if (!access->acquirePwm(_impl->pin, config))
    return;
  _impl->access = std::move(access);
  _impl->acquiredPin = _impl->pin;
}

void PhPwmWriteNode::onStop() {
  if (_impl->access)
    _impl->access->releasePwm(_impl->acquiredPin);
  _impl->access.reset();
  _impl->acquiredPin = -1;
}

void PhPwmWriteNode::process() {
  if (!_impl->access)
    return;

  float duty = 0.0f;
  auto ins = getInputs();
  if (!ins.empty()) {
    const PhVariant &value = ins[0]->value();
    if (value.isValid())
      duty = static_cast<float>(value.toReal()); // tolerate double/int upstream
  }
  duty = std::clamp(duty, 0.0f, 1.0f);
  _impl->access->setPwmDuty(_impl->acquiredPin, duty);

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(duty));
}

PH_REGISTRATION {
  PhType<PhPwmWriteNode>("PwmWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhPinNode>()
      .type_meta(PhMeta::Category, "Device")
      .method("getPwmPinListStr",
              static_cast<std::string (PhPwmWriteNode::*)() const>(
                  &PhPwmWriteNode::getPwmPinListStr))
      .property(
          "pin", [](const PhPwmWriteNode &n) { return n.pin(); },
          [](PhPwmWriteNode &n, int v) { n.setPin(v); })
      .meta("options_method", "getPwmPinListStr")
      .property(
          "frequency", [](const PhPwmWriteNode &n) { return n.frequency(); },
          [](PhPwmWriteNode &n, int v) { n.setFrequency(v); });
}
