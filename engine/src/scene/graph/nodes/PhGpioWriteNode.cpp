#include "PhGpioWriteNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"

struct PhGpioWriteNode::Impl {
  int pin = -1;
  bool activeLow = false;
  PhPeripheralServer *injected = nullptr;

  PhPeripheralServer *server = nullptr;
  bool acquired = false;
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

void PhGpioWriteNode::setPeripheralServer(PhPeripheralServer *server) {
  _impl->injected = server;
}

void PhGpioWriteNode::onStart() {
  PhPeripheralServer *server =
      _impl->injected
          ? _impl->injected
          : PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!server || _impl->pin < 0)
    return;
  _impl->server = server;

  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = _impl->activeLow; // off: high when active-low
  _impl->acquired = server->acquireGpio(_impl->pin, config);
  _impl->lastLevel = false;
}

void PhGpioWriteNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releaseGpio(_impl->pin);
  _impl->server = nullptr;
  _impl->acquired = false;
}

void PhGpioWriteNode::process() {
  if (!_impl->server || !_impl->acquired)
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
  _impl->server->writeGpio(_impl->pin, electrical);

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(level));
}

PH_REGISTRATION {
  PhType<PhGpioWriteNode>("PhGpioWriteNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "pin", [](const PhGpioWriteNode &n) { return n.pin(); },
          [](PhGpioWriteNode &n, int v) { n.setPin(v); })
      .property_meta(PhMeta::Widget, "gpioPin")
      .property(
          "activeLow", [](const PhGpioWriteNode &n) { return n.activeLow(); },
          [](PhGpioWriteNode &n, bool v) { n.setActiveLow(v); });
}
