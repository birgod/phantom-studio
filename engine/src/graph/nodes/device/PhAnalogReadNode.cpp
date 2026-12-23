#include "graph/nodes/device/PhAnalogReadNode.hpp"

#include "device/pin/PhPinAccess.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhAnalogReadNode::Impl {
  int pin = -1;

  std::shared_ptr<PhPinAccess>
      access; // claimed at start, held so release matches
  int acquiredPin = -1;
};

PhAnalogReadNode::PhAnalogReadNode() : _impl(std::make_unique<Impl>()) {
  setName("Analog Read");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("value", "number");
}

PhAnalogReadNode::~PhAnalogReadNode() = default;

int PhAnalogReadNode::pin() const { return _impl->pin; }
void PhAnalogReadNode::setPin(int pin) {
  if (_impl->pin == pin)
    return;
  _impl->pin = pin;
  notifyPropertyChanged("pin");
}

void PhAnalogReadNode::onStart() {
  if (_impl->pin < 0)
    return;
  auto access = findAccess();
  if (!access || !access->acquireAnalog(_impl->pin))
    return;
  _impl->access = std::move(access);
  _impl->acquiredPin = _impl->pin;
}

void PhAnalogReadNode::onStop() {
  if (_impl->access)
    _impl->access->releaseAnalog(_impl->acquiredPin);
  _impl->access.reset();
  _impl->acquiredPin = -1;
}

void PhAnalogReadNode::process() {
  float level = 0.0f;
  if (_impl->access && _impl->access->readAnalog(_impl->acquiredPin, level))
    outputs()[0]->setValue(PhVariant(level));
}

PH_REGISTRATION {
  PhType<PhAnalogReadNode>("AnalogReadNode")
      .module("Graph")
      .constructor<>()
      .base<PhPinNode>()
      .typeMeta(PhMeta::Category, "Device")
      .method("analogPinOptions", &PhAnalogReadNode::analogPinOptions)
      .property("pin", &PhAnalogReadNode::pin, &PhAnalogReadNode::setPin)
      .meta(PhMeta::OptionsMethod, "analogPinOptions")
      .meta(PhMeta::Description, "A pin that measures a voltage: A0.");
}
