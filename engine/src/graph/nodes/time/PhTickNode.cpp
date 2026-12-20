#include "graph/nodes/time/PhTickNode.hpp"

#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

struct PhTickNode::Impl {
  uint64_t tickCount = 0;
};

PhTickNode::PhTickNode() : _impl(std::make_unique<Impl>()) {
  setName("Tick");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecOutput("tick");
}

PhTickNode::~PhTickNode() = default;

uint64_t PhTickNode::tickCount() const { return _impl->tickCount; }

void PhTickNode::process() {
  ++_impl->tickCount;
  auto outs = outputs();
  if (!outs.empty())
    outs.front()->setValue(_impl->tickCount);
}

void PhTickNode::onStart() { _impl->tickCount = 0; }

PH_REGISTRATION {
  PhType<PhTickNode>("TickNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .type_meta(PhMeta::LiveOnly)
      .readonly_property("tickCount", &PhTickNode::tickCount);
}
