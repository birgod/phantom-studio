#include "scene/graph/nodes/device/PhRfidAccessNode.hpp"

#include "core/PhLog.hpp"
#include "device/rfid/PhRfidAccess.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

struct PhRfidAccessNode::Impl {
  PhRef<PhSensorSourceResource> device;
  PhRfidKey key;

  // Snapshot taken on the graph thread, read by the worker.
  std::shared_ptr<PhRfidAccess> jobAccess;
  PhRfidKeyBytes jobKey;
  PhRfidTag jobTag;
};

PhRfidAccessNode::PhRfidAccessNode() : _impl(std::make_unique<Impl>()) {}

PhRfidAccessNode::~PhRfidAccessNode() = default;

PhRef<PhSensorSourceResource> PhRfidAccessNode::device() const {
  return _impl->device.shared();
}

void PhRfidAccessNode::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

const std::string &PhRfidAccessNode::keyName() const { return _impl->key.name; }
void PhRfidAccessNode::setKeyName(const std::string &name) {
  if (_impl->key.name == name)
    return;
  _impl->key.name = name;
  notifyPropertyChanged("keyName");
}

PhRfidKeyKind PhRfidAccessNode::keyKind() const { return _impl->key.kind; }
void PhRfidAccessNode::setKeyKind(PhRfidKeyKind kind) {
  if (_impl->key.kind == kind)
    return;
  _impl->key.kind = kind;
  notifyPropertyChanged("keyKind");
}

// The reader runs while a loaded graph uses it, as every device does for the
// nodes that read it.
void PhRfidAccessNode::onLoad() { PhAsyncGraphNode::onLoad(); }

void PhRfidAccessNode::onUnload() { PhAsyncGraphNode::onUnload(); }

bool PhRfidAccessNode::snapshotAccess() {
  auto *device = _impl->device.get();
  _impl->jobAccess = device ? device->findService<PhRfidAccess>() : nullptr;
  // A node that cannot do its job says so. Silence here is what "I tapped the
  // card and nothing was written" looks like from the outside.
  if (!_impl->jobAccess) {
    PH_LOG_WARN("rfid: '{}' has {}", getName(),
                device ? "a device with no RFID access" : "no reader device");
    return false;
  }
  // Resolved here, on the graph thread: the settings are the graph thread's to
  // read, and the worker must never be handed a name to look up.
  _impl->jobKey = phRfidResolveKey(_impl->key);
  _impl->jobTag = PhRfidTag{};
  _impl->jobAccess->currentTag(_impl->jobTag);
  return true;
}

const PhRfidTag &PhRfidAccessNode::snapshotTag() const { return _impl->jobTag; }

const PhRfidKeyBytes &PhRfidAccessNode::snapshotKey() const {
  return _impl->jobKey;
}

bool PhRfidAccessNode::onReader(const std::function<void(PhRfidReader &)> &fn) {
  return _impl->jobAccess && _impl->jobAccess->run(fn);
}

PH_REGISTRATION {
  PhType<PhRfidAccessNode>("RfidAccessNode")
      .module("SceneGraph")
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::LiveOnly, true)
      .property("device", &PhRfidAccessNode::device,
                &PhRfidAccessNode::setDevice)
      .meta(PhMeta::Description, "The reader: an RFID reader device asset.")
      .property(
          "keyName", [](const PhRfidAccessNode &n) { return n.keyName(); },
          [](PhRfidAccessNode &n, const std::string &v) { n.setKeyName(v); })
      .meta(PhMeta::Description,
            "Names a key in the RFID settings. Empty uses the factory default.")
      .property(
          "keyKind",
          [](const PhRfidAccessNode &n) {
            return static_cast<int>(n.keyKind());
          },
          [](PhRfidAccessNode &n, int v) {
            n.setKeyKind(static_cast<PhRfidKeyKind>(v));
          })
      .meta(PhMeta::Enum, "RfidKeyKind");
}
