#include "graph/nodes/flow/PhManualTriggerNode.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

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
  auto outputPorts = outputs();
  if (!outputPorts.empty())
    outputPorts.front()->setValue(_impl->pulseCount);
}

void PhManualTriggerNode::startRun(const PhVariant &) {
  process();
  if (auto *ownerGraph = graph())
    ownerGraph->routePulses(*this);
}

void PhManualTriggerNode::onStart() { _impl->pulseCount = 0; }

PH_REGISTRATION {
  PhType<PhManualTriggerNode>("ManualTriggerNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta(PhMeta::StartsRuns)
      .type_meta(PhMeta::Description, "Fires when its button is pressed. In a "
                                      "OneShot Graph Scene each press "
                                      "starts a run.")
      .readonly_property("pulseCount", &PhManualTriggerNode::pulseCount);
}
