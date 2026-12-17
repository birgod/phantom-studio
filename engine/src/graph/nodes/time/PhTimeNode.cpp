#include "graph/nodes/time/PhTimeNode.hpp"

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

void PhTimeNode::onStart() { _impl->time = 0.0; }

void PhTimeNode::onUpdate(double deltaTime) { _impl->time += deltaTime; }

void PhTimeNode::process() {
  auto outs = getOutputs();
  if (!outs.empty())
    outs.front()->setValue(_impl->time);
}

PH_REGISTRATION {
  PhType<PhTimeNode>("TimeNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .readonly_property("time", &PhTimeNode::time);
}
