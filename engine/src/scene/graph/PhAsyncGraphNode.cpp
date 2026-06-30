#include "PhAsyncGraphNode.hpp"
#include "PhReflection.hpp"
#include <chrono>

PhAsyncGraphNode::~PhAsyncGraphNode() { waitForJob(); }

void PhAsyncGraphNode::process() {
  // Collect a finished job (future.get() synchronizes runJob -> publishResult).
  if (_pending.valid() &&
      _pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    _pending.get();
    publishResult();
    onProcessTick();
    return;
  }

  // Launch a new job only while idle.
  if (!_pending.valid() && prepareJob())
    _pending = std::async(std::launch::async, [this] { runJob(); });

  onProcessTick();
}

bool PhAsyncGraphNode::needsGraphTick() const { return _pending.valid(); }

bool PhAsyncGraphNode::detectTrigger(const PhVariant &value) {
  if (!value.isValid())
    return false;
  const std::string t = value.toString();
  bool fire = false;
  if (!_hasTrigger || t != _lastTrigger) {
    fire = _hasTrigger || !t.empty();
    _lastTrigger = t;
    _hasTrigger = true;
  }
  return fire;
}

void PhAsyncGraphNode::onStart() {
  waitForJob();
  _hasTrigger = false;
  _lastTrigger.clear();
  onAsyncReset();
}

void PhAsyncGraphNode::onStop() { waitForJob(); }

void PhAsyncGraphNode::waitForJob() {
  if (_pending.valid())
    _pending.wait();
  _pending = {};
}

PH_REGISTRATION {
  PhType<PhAsyncGraphNode>("PhAsyncGraphNode").base_class<PhGraphNode>();
}
