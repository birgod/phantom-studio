#include "graph/nodes/device/PhPublishValuesNode.hpp"

#include "graph/PhChannels.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhGraphValuesResource.hpp"

#include <utility>

struct PhPublishValuesNode::Impl {
  PhRef<PhGraphValuesResource> device;
};

PhPublishValuesNode::PhPublishValuesNode() : _impl(std::make_unique<Impl>()) {
  setName("Publish Values");
  // What does not change is as much a part of a recording as what does.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  setInputNames("value");
}

PhPublishValuesNode::~PhPublishValuesNode() {
  if (auto device = _impl->device.shared())
    device->withdraw(this);
}

PhRef<PhGraphValuesResource> PhPublishValuesNode::device() const {
  return _impl->device;
}
void PhPublishValuesNode::setDevice(PhRef<PhGraphValuesResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  if (auto before = _impl->device.shared())
    before->withdraw(this);
  _impl->device = std::move(device);
  notifyPropertyChanged("device");
}

void PhPublishValuesNode::process() {
  PhMergeChannelsNode::process();
  const auto device = _impl->device.shared();
  const auto channels = findOutput("out")->value().getAs<PhChannels>();
  if (device && channels)
    device->publish(this, *channels->names(), channels->values());
}

void PhPublishValuesNode::onStop() {
  if (auto device = _impl->device.shared())
    device->withdraw(this);
  PhMergeChannelsNode::onStop();
}

PH_REGISTRATION {
  PhType<PhPublishValuesNode>("PublishValuesNode")
      .module("Graph")
      .constructor<>()
      .base<PhMergeChannelsNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Publish Values")
      .typeMeta(PhMeta::Description,
                "Makes numbers of this graph a sensor, each step: a fader, a "
                "finger, a level. A Sensor Recorder records them, and Values "
                "Sensor reads them, here or from a recording.")
      .property("device", &PhPublishValuesNode::device,
                &PhPublishValuesNode::setDevice)
      .meta(PhMeta::Description,
            "The Graph Values asset they are published by. Several nodes may "
            "share one.");
}
