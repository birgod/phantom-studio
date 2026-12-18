#include "graph/nodes/flow/PhThrottleNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhThrottleNode::Impl {
  double intervalSeconds = 1.0;
  double elapsedSeconds = 1.0;
  uint64_t lastInputRevision = 0;
  uint64_t pulseCount = 0;
  uint64_t blockedCount = 0;
};

PhThrottleNode::PhThrottleNode() : _impl(std::make_unique<Impl>()) {
  setName("Throttle");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecOutput("out");
}

PhThrottleNode::~PhThrottleNode() = default;

double PhThrottleNode::intervalSeconds() const {
  return _impl->intervalSeconds;
}

void PhThrottleNode::setIntervalSeconds(double seconds) {
  seconds = std::max(0.0, seconds);
  if (fuzzyEqual(_impl->intervalSeconds, seconds))
    return;
  _impl->intervalSeconds = seconds;
  notifyPropertyChanged("intervalSeconds");
}

uint64_t PhThrottleNode::pulseCount() const { return _impl->pulseCount; }
uint64_t PhThrottleNode::blockedCount() const { return _impl->blockedCount; }

void PhThrottleNode::process() {
  auto inputPorts = inputs();
  auto outputPorts = outputs();
  if (inputPorts.empty() || outputPorts.empty())
    return;

  const uint64_t inputRevision = inputPorts.front()->revision();
  if (inputRevision == 0 || inputRevision == _impl->lastInputRevision)
    return;
  _impl->lastInputRevision = inputRevision;

  if (_impl->elapsedSeconds < _impl->intervalSeconds) {
    ++_impl->blockedCount;
    return;
  }

  _impl->elapsedSeconds = 0.0;
  outputPorts.front()->setValue(++_impl->pulseCount);
}

void PhThrottleNode::onStart() {
  _impl->elapsedSeconds = _impl->intervalSeconds;
  _impl->lastInputRevision = 0;
  _impl->pulseCount = 0;
  _impl->blockedCount = 0;
}

void PhThrottleNode::onUpdate(double deltaTime) {
  _impl->elapsedSeconds += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhThrottleNode>("ThrottleNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .property(
          "intervalSeconds",
          [](const PhThrottleNode &n) { return n.intervalSeconds(); },
          [](PhThrottleNode &n, double v) { n.setIntervalSeconds(v); })
      .readonly_property("pulseCount", &PhThrottleNode::pulseCount)
      .readonly_property("blockedCount", &PhThrottleNode::blockedCount);
}
