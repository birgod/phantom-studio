#include "graph/nodes/flow/PhOnceNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhOnceNode::Impl {
  uint64_t lastInputRevision = 0;
  uint64_t lastResetRevision = 0;
  uint64_t pulseCount = 0;
  uint64_t blockedCount = 0;
  uint64_t resetCount = 0;
  bool armed = true;
};

PhOnceNode::PhOnceNode() : _impl(std::make_unique<Impl>()) {
  setName("Once");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addExecOutput("out");
}

PhOnceNode::~PhOnceNode() = default;

bool PhOnceNode::armed() const { return _impl->armed; }
uint64_t PhOnceNode::pulseCount() const { return _impl->pulseCount; }
uint64_t PhOnceNode::blockedCount() const { return _impl->blockedCount; }
uint64_t PhOnceNode::resetCount() const { return _impl->resetCount; }

void PhOnceNode::process() {
  auto inputPorts = inputs();
  auto outputPorts = outputs();
  if (inputPorts.size() < 2 || outputPorts.empty())
    return;

  const uint64_t resetRevision = inputPorts[1]->revision();
  if (resetRevision != 0 && resetRevision != _impl->lastResetRevision) {
    _impl->lastResetRevision = resetRevision;
    _impl->armed = true;
    ++_impl->resetCount;
  }

  const uint64_t inputRevision = inputPorts[0]->revision();
  if (inputRevision == 0 || inputRevision == _impl->lastInputRevision)
    return;
  _impl->lastInputRevision = inputRevision;

  if (!_impl->armed) {
    ++_impl->blockedCount;
    return;
  }

  _impl->armed = false;
  outputPorts.front()->setValue(++_impl->pulseCount);
}

void PhOnceNode::onStart() {
  _impl->lastInputRevision = 0;
  _impl->lastResetRevision = 0;
  _impl->pulseCount = 0;
  _impl->blockedCount = 0;
  _impl->resetCount = 0;
  _impl->armed = true;
}

PH_REGISTRATION {
  PhType<PhOnceNode>("OnceNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("armed", &PhOnceNode::armed)
      .readonly_property("pulseCount", &PhOnceNode::pulseCount)
      .readonly_property("blockedCount", &PhOnceNode::blockedCount)
      .readonly_property("resetCount", &PhOnceNode::resetCount);
}
