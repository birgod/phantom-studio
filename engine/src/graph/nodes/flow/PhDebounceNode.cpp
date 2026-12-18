#include "graph/nodes/flow/PhDebounceNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhDebounceNode::Impl {
  double delaySeconds = 0.25;
  double elapsedSeconds = 0.0;
  uint64_t lastInputRevision = 0;
  uint64_t pulseCount = 0;
  bool waiting = false;
};

PhDebounceNode::PhDebounceNode() : _impl(std::make_unique<Impl>()) {
  setName("Debounce");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecOutput("out");
}

PhDebounceNode::~PhDebounceNode() = default;

double PhDebounceNode::delaySeconds() const { return _impl->delaySeconds; }

void PhDebounceNode::setDelaySeconds(double seconds) {
  seconds = std::max(0.0, seconds);
  if (fuzzyEqual(_impl->delaySeconds, seconds))
    return;
  _impl->delaySeconds = seconds;
  notifyPropertyChanged("delaySeconds");
}

uint64_t PhDebounceNode::pulseCount() const { return _impl->pulseCount; }
bool PhDebounceNode::waiting() const { return _impl->waiting; }

bool PhDebounceNode::needsGraphTick() const { return _impl->waiting; }

void PhDebounceNode::process() {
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
  auto outputPorts = outputs();
  if (!outputPorts.empty())
    outputPorts.front()->setValue(++_impl->pulseCount);
}

void PhDebounceNode::onStart() {
  _impl->elapsedSeconds = 0.0;
  _impl->lastInputRevision = 0;
  _impl->pulseCount = 0;
  _impl->waiting = false;
}

void PhDebounceNode::onUpdate(double deltaTime) {
  if (_impl->waiting)
    _impl->elapsedSeconds += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhDebounceNode>("DebounceNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .property(
          "delaySeconds",
          [](const PhDebounceNode &n) { return n.delaySeconds(); },
          [](PhDebounceNode &n, double v) { n.setDelaySeconds(v); })
      .readonly_property("pulseCount", &PhDebounceNode::pulseCount)
      .readonly_property("waiting", &PhDebounceNode::waiting);
}
