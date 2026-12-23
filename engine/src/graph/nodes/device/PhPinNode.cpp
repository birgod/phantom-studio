#include "graph/nodes/device/PhPinNode.hpp"

#include "core/PhLog.hpp"
#include "device/pin/PhPinAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

struct PhPinNode::Impl {
  PhRef<PhSensorSourceResource> device;
};

PhPinNode::PhPinNode() : _impl(std::make_unique<Impl>()) {}

PhPinNode::~PhPinNode() = default;

PhRef<PhSensorSourceResource> PhPinNode::device() const {
  return _impl->device.shared();
}

void PhPinNode::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

std::string PhPinNode::pinOptions() const {
  return pinOptionsFor(PhPinUse::Any);
}

std::string PhPinNode::pwmPinOptions() const {
  return pinOptionsFor(PhPinUse::Pwm);
}

std::string PhPinNode::analogPinOptions() const {
  return pinOptionsFor(PhPinUse::Analog);
}

std::string PhPinNode::pinOptionsFor(PhPinUse use) const {
  auto *device = _impl->device.get();
  auto access = device ? device->findService<PhPinAccess>() : nullptr;
  return access ? phPinOptions(access->pins(), use) : std::string{};
}

std::shared_ptr<PhPinAccess> PhPinNode::findAccess() const {
  auto *device = _impl->device.get();
  auto access = device ? device->findService<PhPinAccess>() : nullptr;
  // A node that cannot drive anything says so: a pin that silently stays low
  // looks exactly like wiring that is wrong.
  if (!access)
    PH_LOG_WARN("pin: '{}' has {}", name(),
                device ? "a device with no pins" : "no pin header device");
  return access;
}

PH_REGISTRATION {
  // No constructor: what can be placed is one of the derived nodes.
  PhType<PhPinNode>("PinNode")
      .module("Graph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .property("device", &PhPinNode::device, &PhPinNode::setDevice)
      .meta(PhMeta::Description,
            "The pin header: a device asset that offers pins.");
}
