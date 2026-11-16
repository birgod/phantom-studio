#include "scene/graph/nodes/math/PhRandomNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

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
  auto inputs = getInputs();
  auto outputs = getOutputs();
  if (inputs.size() < 3 || outputs.size() < 2)
    return;

  double minValue = inputs[1]->value().toReal();
  double maxValue = inputs[2]->value().toReal();
  if (maxValue < minValue)
    std::swap(minValue, maxValue);

  std::uniform_real_distribution<double> dist(minValue, maxValue);
  _impl->lastValue = dist(_impl->rng);
  outputs[0]->setValue(_impl->lastValue);
  outputs[1]->setValue(++_impl->pulseCount);
}

void PhRandomNode::onStart() {
  _impl->pulseCount = 0;
  _impl->lastValue = 0.0;
}

PH_REGISTRATION {
  PhType<PhRandomNode>("RandomNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Math")
      .readonly_property("pulseCount", &PhRandomNode::pulseCount)
      .readonly_property("lastValue", &PhRandomNode::lastValue);
}
