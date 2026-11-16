#include "scene/graph/nodes/device/PhRfidReadNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhRfidReadNode::Impl {
  PhRfidTag tag;
  bool present = false;
};

PhRfidReadNode::PhRfidReadNode()
    : PhSensorNode(PhTagSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("RFID Read");
  addOutput("uid", "string");
  addOutput("cardType", "string");
  addOutput("present", "bool");
  addExecOutput("detected");
  addExecOutput("removed");
}

PhRfidReadNode::~PhRfidReadNode() = default;

void PhRfidReadNode::process() {
  // Every edge since the last step: an arrival and a departure between two
  // steps both reach the graph.
  int detected = 0, removed = 0;
  auto sensor = current<PhTagSensor>();
  if (takeNew(sensor)) {
    for (const auto &frame : sensor->since(lastTaken())) {
      _impl->tag = frame->tag;
      _impl->present = frame->present;
      ++(frame->present ? detected : removed);
    }
  }

  auto outs = getOutputs();
  outs[0]->setValue(PhVariant(_impl->tag.uid));
  outs[1]->setValue(PhVariant(_impl->tag.cardType));
  outs[2]->setValue(PhVariant(_impl->present));
  // Fired here rather than from the reader: the pins belong to the graph
  // thread, and this is the step the values above became visible on.
  if (detected > 0)
    trigger("detected");
  if (removed > 0)
    trigger("removed");
}

PH_REGISTRATION {
  PhType<PhRfidReadNode>("RfidReadNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhSensorNode>()
      .type_meta(PhMeta::Category, "Device");
}
