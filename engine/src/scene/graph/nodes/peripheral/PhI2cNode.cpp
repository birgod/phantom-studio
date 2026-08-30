#include "PhI2cNode.hpp"
#include "PhEngine.hpp"
#include "PhGraphPort.hpp"
#include "PhLog.hpp"
#include "PhPeripheral.hpp"
#include "PhPeripheralServer.hpp"
#include "PhReflection.hpp"
#include <cstdint>
#include <string>

struct PhI2cNode::Impl {
  std::string device;   // authored: "" is the only device there is
  std::string deviceId; // resolved at start, held so release matches
  int bus = 1;
  int address = 0x00;
  int readLength = 0;
  PhPeripheralServer *injected = nullptr;

  PhPeripheralServer *server = nullptr;
  bool acquired = false;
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

const std::string &PhI2cNode::device() const { return _impl->device; }
void PhI2cNode::setDevice(const std::string &deviceId) {
  if (_impl->device == deviceId)
    return;
  _impl->device = deviceId;
  notifyPropertyChanged("device");
}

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

void PhI2cNode::setPeripheralServer(PhPeripheralServer *server) {
  _impl->injected = server;
}

void PhI2cNode::onStart() {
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
  PhI2cConfig config;
  config.bus = _impl->bus;
  config.address = _impl->address;
  _impl->acquired = server->acquireI2c(_impl->deviceId, config);
}

void PhI2cNode::onStop() {
  if (_impl->server && _impl->acquired)
    _impl->server->releaseI2c(_impl->deviceId, _impl->bus);
  _impl->server = nullptr;
  _impl->acquired = false;
}

void PhI2cNode::process() {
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
    success = _impl->server->i2cTransfer(
        _impl->deviceId, _impl->bus, _impl->address, tx, rx,
        static_cast<size_t>(_impl->readLength < 0 ? 0 : _impl->readLength));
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
  PhType<PhI2cNode>("I2cNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property(
          "device", [](const PhI2cNode &n) { return n.device(); },
          [](PhI2cNode &n, const std::string &v) { n.setDevice(v); })
      .meta(PhMeta::Widget, "peripheralDevice")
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
