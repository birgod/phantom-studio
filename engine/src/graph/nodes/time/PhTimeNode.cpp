#include "graph/nodes/time/PhTimeNode.hpp"

#include "core/PhShowClock.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhTimeNode::Impl {
  double time = 0.0;
};

PhTimeNode::PhTimeNode() : _impl(std::make_unique<Impl>()) {
  setName("Time");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("time", "number");
}

PhTimeNode::~PhTimeNode() = default;

double PhTimeNode::time() const { return _impl->time; }

void PhTimeNode::onStart() { _impl->time = PhShowClock::headStart(); }

void PhTimeNode::onUpdate(double deltaTime) { _impl->time += deltaTime; }

void PhTimeNode::process() {
  auto outs = outputs();
  if (!outs.empty())
    outs.front()->setValue(_impl->time);
}

PH_REGISTRATION {
  PhType<PhTimeNode>("TimeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Time")
      .readOnlyProperty("time", &PhTimeNode::time);
}
