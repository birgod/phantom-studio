#include "PhTickNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"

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
  auto outs = getOutputs();
  if (!outs.empty())
    outs.front()->setValue(_impl->tickCount);
}

void PhTickNode::onStart() { _impl->tickCount = 0; }

PH_REGISTRATION {
  PhType<PhTickNode>("PhTickNode")
      .module("Phantom.Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .readonly_property("tickCount", &PhTickNode::tickCount);
}
