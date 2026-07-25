#include "PhGpioReadNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"
#include <cstdint>

struct PhGpioReadNode::Impl {
  int pin = -1;
  PhPinPull pull = PhPinPull::None;
  bool activeLow = false;
  PhPeripheralServer *injected = nullptr;

  PhPeripheralServer *server = nullptr;
  bool acquired = false;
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

void PhGpioReadNode::setPeripheralServer(PhPeripheralServer *server) {
  _impl->injected = server;
}

void PhGpioReadNode::onStart() {
  PhPeripheralServer *server =
      _impl->injected
          ? _impl->injected
          : PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!server || _impl->pin < 0)
    return;
  _impl->server = server;

  PhGpioConfig config;
  config.direction = PhPinDirection::Input;
  config.pull = _impl->pull;
  _impl->acquired = server->acquireGpio(_impl->pin, config);
  _impl->hasLast = false;
}

void PhGpioReadNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releaseGpio(_impl->pin);
  _impl->server = nullptr;
  _impl->acquired = false;
  _impl->hasLast = false;
}

void PhGpioReadNode::process() {
  if (!_impl->server || !_impl->acquired)
    return;

  bool electrical = false;
  if (!_impl->server->readGpio(_impl->pin, electrical))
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
  PhType<PhGpioReadNode>("PhGpioReadNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "pin", [](const PhGpioReadNode &n) { return n.pin(); },
          [](PhGpioReadNode &n, int v) { n.setPin(v); })
      .property_meta(PhMeta::Widget, "gpioPin")
      .property(
          "pull",
          [](const PhGpioReadNode &n) { return static_cast<int>(n.pull()); },
          [](PhGpioReadNode &n, int v) {
            n.setPull(static_cast<PhPinPull>(v));
          })
      .property_meta(PhMeta::Enum, "PinPull")
      .property(
          "activeLow", [](const PhGpioReadNode &n) { return n.activeLow(); },
          [](PhGpioReadNode &n, bool v) { n.setActiveLow(v); });
}
