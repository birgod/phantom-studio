#include "graph/nodes/flow/PhFlipFlopNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhFlipFlopNode::Impl {
  uint64_t lastInputRevision = 0;
  uint64_t lastResetRevision = 0;
  uint64_t aCount = 0;
  uint64_t bCount = 0;
  uint64_t resetCount = 0;
  bool nextIsA = true;
};

PhFlipFlopNode::PhFlipFlopNode() : _impl(std::make_unique<Impl>()) {
  setName("Flip Flop");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addExecOutput("a");
  addExecOutput("b");
}

PhFlipFlopNode::~PhFlipFlopNode() = default;

bool PhFlipFlopNode::nextIsA() const { return _impl->nextIsA; }
uint64_t PhFlipFlopNode::aCount() const { return _impl->aCount; }
uint64_t PhFlipFlopNode::bCount() const { return _impl->bCount; }
uint64_t PhFlipFlopNode::resetCount() const { return _impl->resetCount; }

void PhFlipFlopNode::process() {
  auto inputPorts = inputs();
  auto outputPorts = outputs();
  if (inputPorts.size() < 2 || outputPorts.size() < 2)
    return;

  const uint64_t resetRevision = inputPorts[1]->revision();
  if (resetRevision != 0 && resetRevision != _impl->lastResetRevision) {
    _impl->lastResetRevision = resetRevision;
    _impl->nextIsA = true;
    ++_impl->resetCount;
  }

  const uint64_t inputRevision = inputPorts[0]->revision();
  if (inputRevision == 0 || inputRevision == _impl->lastInputRevision)
    return;
  _impl->lastInputRevision = inputRevision;

  if (_impl->nextIsA) {
    outputPorts[0]->setValue(++_impl->aCount);
  } else {
    outputPorts[1]->setValue(++_impl->bCount);
  }
  _impl->nextIsA = !_impl->nextIsA;
}

void PhFlipFlopNode::onStart() {
  _impl->lastInputRevision = 0;
  _impl->lastResetRevision = 0;
  _impl->aCount = 0;
  _impl->bCount = 0;
  _impl->resetCount = 0;
  _impl->nextIsA = true;
}

PH_REGISTRATION {
  PhType<PhFlipFlopNode>("FlipFlopNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("nextIsA", &PhFlipFlopNode::nextIsA)
      .readonly_property("aCount", &PhFlipFlopNode::aCount)
      .readonly_property("bCount", &PhFlipFlopNode::bCount)
      .readonly_property("resetCount", &PhFlipFlopNode::resetCount);
}
