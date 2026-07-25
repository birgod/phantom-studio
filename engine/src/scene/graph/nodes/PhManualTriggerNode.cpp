#include "PhManualTriggerNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"

struct PhManualTriggerNode::Impl {
  uint64_t pulseCount = 0;
};

PhManualTriggerNode::PhManualTriggerNode() : _impl(std::make_unique<Impl>()) {
  setName("Manual Trigger");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addExecOutput("trigger");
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
  PhType<PhManualTriggerNode>("PhManualTriggerNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("pulseCount", &PhManualTriggerNode::pulseCount);
}
