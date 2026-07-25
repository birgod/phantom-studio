#include "PhPwmWriteNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhPeripheral.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"
#include <algorithm>

struct PhPwmWriteNode::Impl {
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
    _impl->server->setPwmFrequency(_impl->pin, frequencyHz);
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

  PhPwmConfig config;
  config.frequencyHz = _impl->frequencyHz;
  config.duty = 0.0f; // start off
  _impl->acquired = server->acquirePwm(_impl->pin, config);
}

void PhPwmWriteNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releasePwm(_impl->pin);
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
  _impl->server->setPwmDuty(_impl->pin, duty);

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(duty));
}

PH_REGISTRATION {
  PhType<PhPwmWriteNode>("PhPwmWriteNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "pin", [](const PhPwmWriteNode &n) { return n.pin(); },
          [](PhPwmWriteNode &n, int v) { n.setPin(v); })
      .property_meta(PhMeta::Widget, "gpioPin")
      .property(
          "frequency", [](const PhPwmWriteNode &n) { return n.frequency(); },
          [](PhPwmWriteNode &n, int v) { n.setFrequency(v); });
}
