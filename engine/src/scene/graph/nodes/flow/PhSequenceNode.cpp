#include "scene/graph/nodes/flow/PhSequenceNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhSequenceNode::Impl {
  uint64_t pulseCount = 0;
};

PhSequenceNode::PhSequenceNode() : _impl(std::make_unique<Impl>()) {
  setName("Sequence");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecOutput("first");
  addExecOutput("second");
}

PhSequenceNode::~PhSequenceNode() = default;

uint64_t PhSequenceNode::pulseCount() const { return _impl->pulseCount; }

void PhSequenceNode::process() {
  ++_impl->pulseCount;
  for (auto *output : getOutputs())
    if (output && output->isExec())
      output->setValue(_impl->pulseCount);
}

void PhSequenceNode::onStart() { _impl->pulseCount = 0; }

PH_REGISTRATION {
  PhType<PhSequenceNode>("SequenceNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("pulseCount", &PhSequenceNode::pulseCount);
}
