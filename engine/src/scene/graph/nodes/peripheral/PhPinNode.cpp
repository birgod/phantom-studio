#include "PhPinNode.hpp"
#include "PhDeviceResource.hpp"
#include "PhLog.hpp"
#include "PhPinAccess.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhPinNode::Impl {
  PhResourceRef<PhDeviceResource> device;
};

PhPinNode::PhPinNode() : _impl(std::make_unique<Impl>()) {}

PhPinNode::~PhPinNode() = default;

PhSharedRef<PhDeviceResource> PhPinNode::device() const {
  return _impl->device.shared();
}

void PhPinNode::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  notifyPropertyChanged("device");
}

std::string PhPinNode::getPinListStr() const {
  auto *device = _impl->device.get();
  auto access = device ? device->findService<PhPinAccess>() : nullptr;
  return access ? phPinListStr(access->pins()) : std::string{};
}

std::string PhPinNode::getPwmPinListStr() const {
  auto *device = _impl->device.get();
  auto access = device ? device->findService<PhPinAccess>() : nullptr;
  return access ? phPinListStr(access->pins(), true) : std::string{};
}

// The header is in use while a loaded graph uses it, as every device is for
// the nodes that read or drive it.
void PhPinNode::onLoad() { _impl->device.setActive(true); }
void PhPinNode::onUnload() { _impl->device.setActive(false); }

std::shared_ptr<PhPinAccess> PhPinNode::findAccess() const {
  auto *device = _impl->device.get();
  auto access = device ? device->findService<PhPinAccess>() : nullptr;
  // A node that cannot drive anything says so: a pin that silently stays low
  // looks exactly like wiring that is wrong.
  if (!access)
    PH_LOG_WARN("pin: '{}' has {}", getName(),
                device ? "a device with no pins" : "no pin header device");
  return access;
}

PH_REGISTRATION {
  // No constructor: what can be placed is one of the derived nodes.
  PhType<PhPinNode>("PinNode")
      .module("SceneGraph")
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Peripheral")
      .property("device", &PhPinNode::device, &PhPinNode::setDevice)
      .meta(PhMeta::Description,
            "The pin header: a device asset that offers pins.");
}
