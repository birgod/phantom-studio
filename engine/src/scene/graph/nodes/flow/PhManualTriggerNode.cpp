#include "scene/graph/nodes/flow/PhManualTriggerNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhManualTriggerNode::Impl {
  uint64_t pulseCount = 0;
};

PhManualTriggerNode::PhManualTriggerNode() : _impl(std::make_unique<Impl>()) {
  setName("Manual Trigger");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addExecOutput("fired");
}

PhManualTriggerNode::~PhManualTriggerNode() = default;

uint64_t PhManualTriggerNode::pulseCount() const { return _impl->pulseCount; }

void PhManualTriggerNode::process() {
  ++_impl->pulseCount;
  auto outputs = getOutputs();
  if (!outputs.empty())
    outputs.front()->setValue(_impl->pulseCount);
}

void PhManualTriggerNode::onStart() { _impl->pulseCount = 0; }

PH_REGISTRATION {
  PhType<PhManualTriggerNode>("ManualTriggerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("pulseCount", &PhManualTriggerNode::pulseCount);
}
