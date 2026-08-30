#include "PhPwmWriteNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhLog.hpp"
#include "PhPeripheral.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <string>

struct PhPwmWriteNode::Impl {
  std::string device;   // authored: "" is the only device there is
  std::string deviceId; // resolved at start, held so release matches
  int pin = -1;
  int frequencyHz = 1000;
  PhPeripheralServer *injected = nullptr;

  PhPeripheralServer *server = nullptr;
  bool acquired = false;
};

PhPwmWriteNode::PhPwmWriteNode() : _impl(std::make_unique<Impl>()) {
  setName("PWM Write");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("duty", "float");
  addOutput("duty", "float");
}

PhPwmWriteNode::~PhPwmWriteNode() = default;

const std::string &PhPwmWriteNode::device() const { return _impl->device; }
void PhPwmWriteNode::setDevice(const std::string &deviceId) {
  if (_impl->device == deviceId)
    return;
  _impl->device = deviceId;
  notifyPropertyChanged("device");
}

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
  if (_impl->server && _impl->acquired)
    _impl->server->setPwmFrequency(_impl->deviceId, _impl->pin, frequencyHz);
  notifyPropertyChanged("frequency");
}

void PhPwmWriteNode::setPeripheralServer(PhPeripheralServer *server) {
  _impl->injected = server;
}

void PhPwmWriteNode::onStart() {
  PhPeripheralServer *server =
      _impl->injected
          ? _impl->injected
          : PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!server || _impl->pin < 0)
    return;
  _impl->server = server;
  _impl->deviceId = server->resolveDevice(_impl->device);
  if (_impl->deviceId.empty()) {
    // Which header this drives is not something to guess at: on a machine with
    // two of them, an unnamed one is neither.
    PH_LOG_WARN("peripheral: '{}' resolved no pin header from '{}' -- name one "
                "when more than one is attached",
                getName(), _impl->device);
    return;
  }

  PhPwmConfig config;
  config.frequencyHz = _impl->frequencyHz;
  config.duty = 0.0f; // start off
  _impl->acquired = server->acquirePwm(_impl->deviceId, _impl->pin, config);
}

void PhPwmWriteNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releasePwm(_impl->deviceId, _impl->pin);
  _impl->server = nullptr;
  _impl->acquired = false;
}

void PhPwmWriteNode::process() {
  if (!_impl->server || !_impl->acquired)
    return;

  float duty = 0.0f;
  auto ins = getInputs();
  if (!ins.empty()) {
    const PhVariant &value = ins[0]->value();
    if (value.isValid())
      duty = static_cast<float>(value.toReal()); // tolerate double/int upstream
  }
  duty = std::clamp(duty, 0.0f, 1.0f);
  _impl->server->setPwmDuty(_impl->deviceId, _impl->pin, duty);

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(duty));
}

PH_REGISTRATION {
  PhType<PhPwmWriteNode>("PwmWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "device", [](const PhPwmWriteNode &n) { return n.device(); },
          [](PhPwmWriteNode &n, const std::string &v) { n.setDevice(v); })
      .meta(PhMeta::Widget, "peripheralDevice")
      .property(
          "pin", [](const PhPwmWriteNode &n) { return n.pin(); },
          [](PhPwmWriteNode &n, int v) { n.setPin(v); })
      .meta(PhMeta::Widget, "gpioPin")
      .meta(PhMeta::WidgetSource, "device")
      .property(
          "frequency", [](const PhPwmWriteNode &n) { return n.frequency(); },
          [](PhPwmWriteNode &n, int v) { n.setFrequency(v); });
}
