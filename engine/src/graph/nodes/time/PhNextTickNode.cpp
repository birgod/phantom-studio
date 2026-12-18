#include "graph/nodes/time/PhNextTickNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhNextTickNode::Impl {
  uint64_t lastInputRevision = 0;
  uint64_t pulseCount = 0;
  bool waiting = false;
};

PhNextTickNode::PhNextTickNode() : _impl(std::make_unique<Impl>()) {
  setName("Next Tick");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecOutput("out");
}

PhNextTickNode::~PhNextTickNode() = default;

uint64_t PhNextTickNode::pulseCount() const { return _impl->pulseCount; }

bool PhNextTickNode::needsGraphTick() const { return _impl->waiting; }

void PhNextTickNode::process() {
  auto inputPorts = inputs();
  if (!inputPorts.empty()) {
    const uint64_t inputRevision = inputPorts.front()->revision();
    if (inputRevision != 0 && inputRevision != _impl->lastInputRevision) {
      _impl->lastInputRevision = inputRevision;
      _impl->waiting = true;
      return;
    }
  }

  if (!_impl->waiting)
    return;

  _impl->waiting = false;
  ++_impl->pulseCount;
  auto outputPorts = outputs();
  if (!outputPorts.empty())
    outputPorts.front()->setValue(_impl->pulseCount);
}

void PhNextTickNode::onStart() {
  _impl->lastInputRevision = 0;
  _impl->pulseCount = 0;
  _impl->waiting = false;
}

PH_REGISTRATION {
  PhType<PhNextTickNode>("NextTickNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .readonly_property("pulseCount", &PhNextTickNode::pulseCount);
}
