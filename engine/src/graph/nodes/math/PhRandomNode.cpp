#include "graph/nodes/math/PhRandomNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <random>

struct PhRandomNode::Impl {
  std::mt19937 rng{std::random_device{}()};
  uint64_t pulseCount = 0;
  double lastValue = 0.0;
};

PhRandomNode::PhRandomNode() : _impl(std::make_unique<Impl>()) {
  setName("Random");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addInput("min", "number")->setValue(0.0);
  addInput("max", "number")->setValue(1.0);
  addOutput("value", "number");
  addExecOutput("out");
}

PhRandomNode::~PhRandomNode() = default;

uint64_t PhRandomNode::pulseCount() const { return _impl->pulseCount; }
double PhRandomNode::lastValue() const { return _impl->lastValue; }

void PhRandomNode::process() {
  auto inputPorts = inputs();
  auto outputPorts = outputs();
  if (inputPorts.size() < 3 || outputPorts.size() < 2)
    return;

  double minValue = inputPorts[1]->value().toReal();
  double maxValue = inputPorts[2]->value().toReal();
  if (maxValue < minValue)
    std::swap(minValue, maxValue);

  std::uniform_real_distribution<double> dist(minValue, maxValue);
  _impl->lastValue = dist(_impl->rng);
  outputPorts[0]->setValue(_impl->lastValue);
  outputPorts[1]->setValue(++_impl->pulseCount);
}

void PhRandomNode::onStart() {
  _impl->pulseCount = 0;
  _impl->lastValue = 0.0;
}

PH_REGISTRATION {
  PhType<PhRandomNode>("RandomNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .readonly_property("pulseCount", &PhRandomNode::pulseCount)
      .readonly_property("lastValue", &PhRandomNode::lastValue);
}
