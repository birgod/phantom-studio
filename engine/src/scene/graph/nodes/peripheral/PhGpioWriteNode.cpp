#include "PhGpioWriteNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhLog.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"
#include <string>

struct PhGpioWriteNode::Impl {
  std::string device;   // authored: "" is the only device there is
  std::string deviceId; // resolved at start, held so release matches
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

const std::string &PhGpioWriteNode::device() const { return _impl->device; }
void PhGpioWriteNode::setDevice(const std::string &deviceId) {
  if (_impl->device == deviceId)
    return;
  _impl->device = deviceId;
  notifyPropertyChanged("device");
}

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
  _impl->deviceId = server->resolveDevice(_impl->device);
  if (_impl->deviceId.empty()) {
    // Which header this drives is not something to guess at: on a machine with
    // two of them, an unnamed one is neither.
    PH_LOG_WARN("peripheral: '{}' resolved no pin header from '{}' -- name one "
                "when more than one is attached",
                getName(), _impl->device);
    return;
  }

  PhGpioConfig config;
  config.direction = PhPinDirection::Output;
  config.initialLevel = _impl->activeLow; // off: high when active-low
  _impl->acquired = server->acquireGpio(_impl->deviceId, _impl->pin, config);
  _impl->lastLevel = false;
}

void PhGpioWriteNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releaseGpio(_impl->deviceId, _impl->pin);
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
  _impl->server->writeGpio(_impl->deviceId, _impl->pin, electrical);

  auto outs = getOutputs();
  if (!outs.empty())
    outs[0]->setValue(PhVariant(level));
}

PH_REGISTRATION {
  PhType<PhGpioWriteNode>("GpioWriteNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "device", [](const PhGpioWriteNode &n) { return n.device(); },
          [](PhGpioWriteNode &n, const std::string &v) { n.setDevice(v); })
      .meta(PhMeta::Widget, "peripheralDevice")
      .property(
          "pin", [](const PhGpioWriteNode &n) { return n.pin(); },
          [](PhGpioWriteNode &n, int v) { n.setPin(v); })
      .meta(PhMeta::Widget, "gpioPin")
      .meta(PhMeta::WidgetSource, "device")
      .property(
          "activeLow", [](const PhGpioWriteNode &n) { return n.activeLow(); },
          [](PhGpioWriteNode &n, bool v) { n.setActiveLow(v); });
}
