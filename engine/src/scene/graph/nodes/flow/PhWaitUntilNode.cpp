#include "scene/graph/nodes/flow/PhWaitUntilNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cstdint>
#include <format>

struct PhWaitUntilNode::Impl {
  double timeout = 0.0;
  bool waiting = false;
  double waited = 0.0;
  uint64_t lastStart = 0;
};

PhWaitUntilNode::PhWaitUntilNode() : _impl(std::make_unique<Impl>()) {
  setName("Wait Until");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("start");
  addInput("condition", "bool");
  addExecOutput("done");
  addExecOutput("failed");
}

PhWaitUntilNode::~PhWaitUntilNode() = default;

double PhWaitUntilNode::timeout() const { return _impl->timeout; }
void PhWaitUntilNode::setTimeout(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
}

bool PhWaitUntilNode::waiting() const { return _impl->waiting; }
bool PhWaitUntilNode::needsGraphTick() const { return _impl->waiting; }

std::string PhWaitUntilNode::failureMessage() const {
  return std::format("still waiting after {} s", _impl->timeout);
}

void PhWaitUntilNode::process() {
  const uint64_t start = findInput("start")->revision();
  if (start != _impl->lastStart) {
    _impl->lastStart = start;
    _impl->waiting = true;
    _impl->waited = 0.0;
  }
  if (!_impl->waiting)
    return;
  const PhVariant &condition = findInput("condition")->value();
  const bool holds = condition.isBool()
                         ? condition.toBool()
                         : condition.isNumeric() && condition.toReal() != 0.0;
  if (!holds && (_impl->timeout <= 0.0 || _impl->waited < _impl->timeout))
    return;
  _impl->waiting = false;
  trigger(holds ? "done" : "failed");
}

void PhWaitUntilNode::onStart() {
  _impl->waiting = false;
  _impl->waited = 0.0;
  _impl->lastStart = findInput("start")->revision();
}

void PhWaitUntilNode::onUpdate(double deltaTime) {
  if (_impl->waiting)
    _impl->waited += deltaTime;
}

PH_REGISTRATION {
  PhType<PhWaitUntilNode>("WaitUntilNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta("label", std::string("Wait Until"))
      .type_meta(PhMeta::Description,
                 "Started, waits for its condition to hold, then goes on: the "
                 "arm is there, the door is open.")
      .property("timeout", &PhWaitUntilNode::timeout,
                &PhWaitUntilNode::setTimeout)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it waits before it fails; 0 waits for as long as it "
            "takes.")
      .readonly_property("waiting", &PhWaitUntilNode::waiting);
}
