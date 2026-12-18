#include "graph/nodes/time/PhDelayNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhDelayNode::Impl {
  double delaySeconds = 1.0;
  double elapsedSeconds = 0.0;
  uint64_t lastInputRevision = 0;
  uint64_t pulseCount = 0;
  bool waiting = false;
};

PhDelayNode::PhDelayNode() : _impl(std::make_unique<Impl>()) {
  setName("Delay");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecOutput("out");
}

PhDelayNode::~PhDelayNode() = default;

double PhDelayNode::delaySeconds() const { return _impl->delaySeconds; }
void PhDelayNode::setDelaySeconds(double seconds) {
  seconds = std::max(0.0, seconds);
  if (fuzzyEqual(_impl->delaySeconds, seconds))
    return;
  _impl->delaySeconds = seconds;
  notifyPropertyChanged("delaySeconds");
}

uint64_t PhDelayNode::pulseCount() const { return _impl->pulseCount; }

bool PhDelayNode::needsGraphTick() const { return _impl->waiting; }

void PhDelayNode::process() {
  auto inputPorts = inputs();
  if (!inputPorts.empty()) {
    const uint64_t inputRevision = inputPorts.front()->revision();
    if (inputRevision != 0 && inputRevision != _impl->lastInputRevision) {
      _impl->lastInputRevision = inputRevision;
      _impl->elapsedSeconds = 0.0;
      _impl->waiting = true;
      if (_impl->delaySeconds > 0.0)
        return;
    }
  }

  if (!_impl->waiting || _impl->elapsedSeconds < _impl->delaySeconds)
    return;

  _impl->waiting = false;
  ++_impl->pulseCount;
  auto outputPorts = outputs();
  if (!outputPorts.empty())
    outputPorts.front()->setValue(_impl->pulseCount);
}

void PhDelayNode::onStart() {
  _impl->elapsedSeconds = 0.0;
  _impl->lastInputRevision = 0;
  _impl->pulseCount = 0;
  _impl->waiting = false;
}

void PhDelayNode::onUpdate(double deltaTime) {
  if (_impl->waiting)
    _impl->elapsedSeconds += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhDelayNode>("DelayNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .property(
          "delaySeconds", [](const PhDelayNode &n) { return n.delaySeconds(); },
          [](PhDelayNode &n, double v) { n.setDelaySeconds(v); })
      .readonly_property("pulseCount", &PhDelayNode::pulseCount);
}
