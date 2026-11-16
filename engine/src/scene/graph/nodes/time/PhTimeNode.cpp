#include "scene/graph/nodes/time/PhTimeNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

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
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .readonly_property("time", &PhTimeNode::time);
}
