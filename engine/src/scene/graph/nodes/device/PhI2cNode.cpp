#include "scene/graph/nodes/device/PhI2cNode.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
#include <string>

struct PhI2cNode::Impl {
  int bus = 1;
  int address = 0x00;
  int readLength = 0;

  std::shared_ptr<PhPinAccess>
      access; // claimed at start, held so release matches
  int acquiredBus = -1;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhI2cNode::PhI2cNode() : _impl(std::make_unique<Impl>()) {
  setName("I2C");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("tx", "string");
  addOutput("rx", "string");
  addOutput("success", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhI2cNode::~PhI2cNode() = default;

int PhI2cNode::bus() const { return _impl->bus; }
void PhI2cNode::setBus(int bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  notifyPropertyChanged("bus");
}

int PhI2cNode::address() const { return _impl->address; }
void PhI2cNode::setAddress(int address) {
  if (_impl->address == address)
    return;
  _impl->address = address;
  notifyPropertyChanged("address");
}

int PhI2cNode::readLength() const { return _impl->readLength; }
void PhI2cNode::setReadLength(int length) {
  if (_impl->readLength == length)
    return;
  _impl->readLength = length;
  notifyPropertyChanged("readLength");
}

void PhI2cNode::onStart() {
  auto access = findAccess();
  if (!access)
    return;
  PhI2cConfig config;
  config.bus = _impl->bus;
  config.address = _impl->address;
  if (!access->acquireI2c(config))
    return;
  _impl->access = std::move(access);
  _impl->acquiredBus = _impl->bus;
}

void PhI2cNode::onStop() {
  if (_impl->access)
    _impl->access->releaseI2c(_impl->acquiredBus);
  _impl->access.reset();
  _impl->acquiredBus = -1;
}

void PhI2cNode::process() {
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
    success = _impl->access->i2cTransfer(
        _impl->acquiredBus, _impl->address, tx, rx,
        static_cast<size_t>(_impl->readLength < 0 ? 0 : _impl->readLength));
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
  PhType<PhI2cNode>("I2cNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhPinNode>()
      .type_meta(PhMeta::Category, "Device")
      .property(
          "bus", [](const PhI2cNode &n) { return n.bus(); },
          [](PhI2cNode &n, int v) { n.setBus(v); })
      .property(
          "address", [](const PhI2cNode &n) { return n.address(); },
          [](PhI2cNode &n, int v) { n.setAddress(v); })
      .property(
          "readLength", [](const PhI2cNode &n) { return n.readLength(); },
          [](PhI2cNode &n, int v) { n.setReadLength(v); });
}
