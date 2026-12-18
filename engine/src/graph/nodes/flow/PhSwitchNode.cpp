#include "graph/nodes/flow/PhSwitchNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhSwitchNode::Impl {
  uint64_t pulseCount = 0;
  int lastIndex = 0;
};

PhSwitchNode::PhSwitchNode() : _impl(std::make_unique<Impl>()) {
  setName("Switch");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addInput("index", "number")->setValue(0.0);
  addExecOutput("0");
  addExecOutput("1");
  addExecOutput("2");
  addExecOutput("3");
}

PhSwitchNode::~PhSwitchNode() = default;

uint64_t PhSwitchNode::pulseCount() const { return _impl->pulseCount; }
int PhSwitchNode::lastIndex() const { return _impl->lastIndex; }

void PhSwitchNode::process() {
  auto inputPorts = inputs();
  auto outputPorts = outputs();
  if (inputPorts.size() < 2 || outputPorts.empty())
    return;

  const int index =
      std::clamp(static_cast<int>(inputPorts[1]->value().toInteger()), 0,
                 static_cast<int>(outputPorts.size()) - 1);
  _impl->lastIndex = index;
  outputPorts[static_cast<size_t>(index)]->setValue(++_impl->pulseCount);
}

void PhSwitchNode::onStart() {
  _impl->pulseCount = 0;
  _impl->lastIndex = 0;
}

PH_REGISTRATION {
  PhType<PhSwitchNode>("SwitchNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .readonly_property("pulseCount", &PhSwitchNode::pulseCount)
      .readonly_property("lastIndex", &PhSwitchNode::lastIndex);
}
