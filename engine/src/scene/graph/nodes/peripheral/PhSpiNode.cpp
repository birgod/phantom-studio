#include "PhSpiNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhLog.hpp"
#include "PhPeripheral.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"
#include <cstdint>
#include <string>

struct PhSpiNode::Impl {
  std::string device;   // authored: "" is the only device there is
  std::string deviceId; // resolved at start, held so release matches
  int bus = 0;
  int cs = 0;
  int mode = 0;
  int speedHz = 1000000;
  PhPeripheralServer *injected = nullptr;

  PhPeripheralServer *server = nullptr;
  bool acquired = false;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhSpiNode::PhSpiNode() : _impl(std::make_unique<Impl>()) {
  setName("SPI");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("tx", "string");
  addOutput("rx", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhSpiNode::~PhSpiNode() = default;

const std::string &PhSpiNode::device() const { return _impl->device; }
void PhSpiNode::setDevice(const std::string &deviceId) {
  if (_impl->device == deviceId)
    return;
  _impl->device = deviceId;
  notifyPropertyChanged("device");
}

int PhSpiNode::bus() const { return _impl->bus; }
void PhSpiNode::setBus(int bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  notifyPropertyChanged("bus");
}

int PhSpiNode::chipSelect() const { return _impl->cs; }
void PhSpiNode::setChipSelect(int cs) {
  if (_impl->cs == cs)
    return;
  _impl->cs = cs;
  notifyPropertyChanged("chipSelect");
}

int PhSpiNode::mode() const { return _impl->mode; }
void PhSpiNode::setMode(int mode) {
  if (_impl->mode == mode)
    return;
  _impl->mode = mode;
  notifyPropertyChanged("mode");
}

int PhSpiNode::speed() const { return _impl->speedHz; }
void PhSpiNode::setSpeed(int speedHz) {
  if (_impl->speedHz == speedHz)
    return;
  _impl->speedHz = speedHz;
  notifyPropertyChanged("speed");
}

void PhSpiNode::setPeripheralServer(PhPeripheralServer *server) {
  _impl->injected = server;
}

void PhSpiNode::onStart() {
  PhPeripheralServer *server =
      _impl->injected
          ? _impl->injected
          : PhEngine::getInstance().getSubsystem<PhPeripheralServer>();
  if (!server)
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
  PhSpiConfig config;
  config.bus = _impl->bus;
  config.cs = _impl->cs;
  config.mode = _impl->mode;
  config.speedHz = _impl->speedHz;
  _impl->acquired = server->acquireSpi(_impl->deviceId, config);
}

void PhSpiNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releaseSpi(_impl->deviceId, _impl->bus, _impl->cs);
  _impl->server = nullptr;
  _impl->acquired = false;
}

void PhSpiNode::process() {
  bool success = false;
  std::string rx;
  if (_impl->server && _impl->acquired) {
    std::string tx;
    auto ins = getInputs();
    if (ins.size() >= 2) {
      const PhVariant &value = ins[1]->value();
      if (value.isValid())
        tx = value.toString();
    }
    success = _impl->server->spiTransfer(_impl->deviceId, _impl->bus, _impl->cs,
                                         tx, rx);
  }

  ++_impl->donePulse;
  if (!success)
    ++_impl->failedPulse;

  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(rx));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(success));
  if (outs.size() > 2)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhSpiNode>("SpiNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "device", [](const PhSpiNode &n) { return n.device(); },
          [](PhSpiNode &n, const std::string &v) { n.setDevice(v); })
      .meta(PhMeta::Widget, "peripheralDevice")
      .property(
          "bus", [](const PhSpiNode &n) { return n.bus(); },
          [](PhSpiNode &n, int v) { n.setBus(v); })
      .property(
          "chipSelect", [](const PhSpiNode &n) { return n.chipSelect(); },
          [](PhSpiNode &n, int v) { n.setChipSelect(v); })
      .property(
          "mode", [](const PhSpiNode &n) { return n.mode(); },
          [](PhSpiNode &n, int v) { n.setMode(v); })
      .property(
          "speed", [](const PhSpiNode &n) { return n.speed(); },
          [](PhSpiNode &n, int v) { n.setSpeed(v); });
}
