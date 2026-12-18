#include "graph/nodes/flow/PhGateNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

namespace {
bool truthy(const PhVariant &value) {
  if (value.isBool())
    return value.toBool();
  if (value.isNumeric())
    return value.toReal() != 0.0;
  return false;
}
} // namespace

struct PhGateNode::Impl {
  uint64_t pulseCount = 0;
  uint64_t blockedCount = 0;
};

PhGateNode::PhGateNode() : _impl(std::make_unique<Impl>()) {
  setName("Gate");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addInput("open", "bool")->setValue(true);
  addExecOutput("out");
}

PhGateNode::~PhGateNode() = default;

uint64_t PhGateNode::pulseCount() const { return _impl->pulseCount; }
uint64_t PhGateNode::blockedCount() const { return _impl->blockedCount; }

void PhGateNode::process() {
  auto inputPorts = inputs();
  auto outputPorts = outputs();
  if (inputPorts.size() < 2 || outputPorts.empty())
    return;

  if (!truthy(inputPorts[1]->value())) {
    ++_impl->blockedCount;
    return;
  }

  outputPorts.front()->setValue(++_impl->pulseCount);
}

void PhGateNode::onStart() {
  _impl->pulseCount = 0;
  _impl->blockedCount = 0;
}

PH_REGISTRATION {
  PhType<PhGateNode>("GateNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("pulseCount", &PhGateNode::pulseCount)
      .readonly_property("blockedCount", &PhGateNode::blockedCount);
}
