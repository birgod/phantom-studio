#include "PhActuatorNode.hpp"
#include "PhDeviceResource.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"

struct PhActuatorNode::Impl {
  PhResourceClaim<PhDeviceResource> device;
  std::string actuator;

  // What was last sent, and to which actuator: a changed value, or the same
  // value to an actuator met for the first time, is a command.
  const PhActuator *sentTo = nullptr;
  float sent = 0.0f;
};

PhActuatorNode::PhActuatorNode() : _impl(std::make_unique<Impl>()) {
  setName("Actuator");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("value", "float");
  addOutput("target", "float");
  addOutput("feedback", "float");
  addOutput("hasFeedback", "bool");
}

PhActuatorNode::~PhActuatorNode() = default;

PhSharedRef<PhDeviceResource> PhActuatorNode::device() const {
  return _impl->device.shared();
}

void PhActuatorNode::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  _impl->sentTo = nullptr;
  notifyPropertyChanged("device");
}

const std::string &PhActuatorNode::actuator() const { return _impl->actuator; }

void PhActuatorNode::setActuator(const std::string &name) {
  if (_impl->actuator == name)
    return;
  _impl->actuator = name;
  _impl->sentTo = nullptr;
  notifyPropertyChanged("actuator");
}

std::string PhActuatorNode::getActuatorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getActuatorListStr() : std::string{};
}

// The device is driven while a loaded graph uses it, as every device runs for
// the nodes that use it -- and stops, safe, with the last of them.
void PhActuatorNode::onLoad() {
  _impl->sentTo = nullptr;
  _impl->device.setActive(true);
}

void PhActuatorNode::onUnload() { _impl->device.setActive(false); }

void PhActuatorNode::process() {
  auto *device = _impl->device.get();
  // Looked up each time, since a device's actuators change with its settings.
  const auto actuator =
      device ? device->findActuator(_impl->actuator) : nullptr;

  auto ins = getInputs();
  if (actuator && !ins.empty()) {
    const PhVariant &value = ins[0]->value();
    if (value.isValid()) {
      const float wanted = static_cast<float>(value.toReal());
      if (actuator.get() != _impl->sentTo || wanted != _impl->sent ||
          actuator->needsRenewing(wanted)) {
        actuator->command(wanted);
        _impl->sentTo = actuator.get();
        _impl->sent = wanted;
      }
    }
  }

  auto outs = getOutputs();
  const bool hasTarget = actuator && actuator->hasTarget();
  const bool hasFeedback = actuator && actuator->hasFeedback();
  if (outs.size() > 0)
    outs[0]->setValue(hasTarget ? PhVariant(actuator->target()) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(hasFeedback ? PhVariant(actuator->feedback())
                                  : PhVariant());
  if (outs.size() > 2)
    outs[2]->setValue(PhVariant(hasFeedback));
}

PH_REGISTRATION {
  PhType<PhActuatorNode>("ActuatorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Device")
      .property("device", &PhActuatorNode::device, &PhActuatorNode::setDevice)
      .meta(PhMeta::Description, "The device asset whose actuator to command.")
      .method("getActuatorListStr", &PhActuatorNode::getActuatorListStr)
      .property(
          "actuator", [](const PhActuatorNode &n) { return n.actuator(); },
          [](PhActuatorNode &n, const std::string &v) { n.setActuator(v); })
      .meta("options_method", "getActuatorListStr")
      .meta(PhMeta::Description,
            "Which of the device's actuators. Empty is the first one.");
}
