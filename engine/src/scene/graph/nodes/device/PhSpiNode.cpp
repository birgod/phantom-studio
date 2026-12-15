#include "scene/graph/nodes/device/PhSpiNode.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
#include <string>

struct PhSpiNode::Impl {
  int bus = 0;
  int cs = 0;
  int mode = 0;
  int speedHz = 1000000;

  std::shared_ptr<PhPinAccess>
      access; // claimed at start, held so release matches
  int acquiredBus = -1;
  int acquiredCs = -1;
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

void PhSpiNode::onStart() {
  auto access = findAccess();
  if (!access)
    return;
  PhSpiConfig config;
  config.bus = _impl->bus;
  config.cs = _impl->cs;
  config.mode = _impl->mode;
  config.speedHz = _impl->speedHz;
  if (!access->acquireSpi(config))
    return;
  _impl->access = std::move(access);
  _impl->acquiredBus = _impl->bus;
  _impl->acquiredCs = _impl->cs;
}

void PhSpiNode::onStop() {
  if (_impl->access)
    _impl->access->releaseSpi(_impl->acquiredBus, _impl->acquiredCs);
  _impl->access.reset();
  _impl->acquiredBus = -1;
  _impl->acquiredCs = -1;
}

void PhSpiNode::process() {
  bool success = false;
  std::string rx;
  if (_impl->access) {
    std::string tx;
    auto ins = getInputs();
    if (ins.size() >= 2) {
      const PhVariant &value = ins[1]->value();
      if (value.isValid())
        tx = value.toString();
    }
    success = _impl->access->spiTransfer(_impl->acquiredBus, _impl->acquiredCs,
                                         tx, rx);
  }

  if (!success)
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;

  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(rx));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(success));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhSpiNode>("SpiNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhPinNode>()
      .type_meta(PhMeta::Category, "Device")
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
