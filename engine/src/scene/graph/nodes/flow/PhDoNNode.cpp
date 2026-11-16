#include "scene/graph/nodes/flow/PhDoNNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhDoNNode::Impl {
  uint64_t lastInputRevision = 0;
  uint64_t lastResetRevision = 0;
  uint64_t pulseCount = 0;
  uint64_t blockedCount = 0;
  uint64_t resetCount = 0;
};

PhDoNNode::PhDoNNode() : _impl(std::make_unique<Impl>()) {
  setName("Do N");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addInput("count", "number")->setValue(1.0);
  addExecOutput("out");
}

PhDoNNode::~PhDoNNode() = default;

uint64_t PhDoNNode::pulseCount() const { return _impl->pulseCount; }
uint64_t PhDoNNode::blockedCount() const { return _impl->blockedCount; }
uint64_t PhDoNNode::resetCount() const { return _impl->resetCount; }

void PhDoNNode::process() {
  auto inputs = getInputs();
  auto outputs = getOutputs();
  if (inputs.size() < 3 || outputs.empty())
    return;

  const uint64_t resetRevision = inputs[1]->revision();
  if (resetRevision != 0 && resetRevision != _impl->lastResetRevision) {
    _impl->lastResetRevision = resetRevision;
    _impl->pulseCount = 0;
    ++_impl->resetCount;
  }

  const uint64_t inputRevision = inputs[0]->revision();
  if (inputRevision == 0 || inputRevision == _impl->lastInputRevision)
    return;
  _impl->lastInputRevision = inputRevision;

  const auto limit = static_cast<uint64_t>(
      std::max<int64_t>(0, inputs[2]->value().toInteger()));
  if (_impl->pulseCount >= limit) {
    ++_impl->blockedCount;
    return;
  }

  outputs.front()->setValue(++_impl->pulseCount);
}

void PhDoNNode::onStart() {
  _impl->lastInputRevision = 0;
  _impl->lastResetRevision = 0;
  _impl->pulseCount = 0;
  _impl->blockedCount = 0;
  _impl->resetCount = 0;
}

PH_REGISTRATION {
  PhType<PhDoNNode>("DoNNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("pulseCount", &PhDoNNode::pulseCount)
      .readonly_property("blockedCount", &PhDoNNode::blockedCount)
      .readonly_property("resetCount", &PhDoNNode::resetCount);
}
