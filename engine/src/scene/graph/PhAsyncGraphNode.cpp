#include "PhAsyncGraphNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include <chrono>

PhAsyncGraphNode::~PhAsyncGraphNode() { waitForJob(); }

void PhAsyncGraphNode::process() {
  // Collect a finished job (future.get() synchronizes runJob -> publishResult).
  if (_pending.valid() &&
      _pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    observeTriggerWhileRunning();
    _pending.get();
    publishResult();
    onProcessTick();
    return;
  }

  if (_pending.valid()) {
    observeTriggerWhileRunning();
    onProcessTick();
    return;
  }

  // Launch a new job only while idle.
  if (prepareJob()) {
    _hasDeferredTrigger = false;
    _pending = std::async(std::launch::async, [this] { runJob(); });
  } else if (_hasDeferredTrigger) {
    _hasDeferredTrigger = false;
  }

  onProcessTick();
}

bool PhAsyncGraphNode::needsGraphTick() const {
  return _pending.valid() || _hasDeferredTrigger;
}

PhAsyncTriggerPolicy PhAsyncGraphNode::triggerPolicy() const {
  return _triggerPolicy;
}

void PhAsyncGraphNode::setTriggerPolicy(PhAsyncTriggerPolicy policy) {
  if (_triggerPolicy == policy)
    return;
  _triggerPolicy = policy;
  notifyPropertyChanged("triggerPolicy");
}

bool PhAsyncGraphNode::running() const { return _pending.valid(); }

bool PhAsyncGraphNode::deferredTriggerPending() const {
  return _hasDeferredTrigger;
}

bool PhAsyncGraphNode::detectTrigger(const PhVariant &value) {
  return _trigger.detect(value);
}

void PhAsyncGraphNode::onStart() {
  waitForJob();
  _trigger.reset();
  _hasDeferredTrigger = false;
  onAsyncReset();
}

void PhAsyncGraphNode::onStop() { waitForJob(); }

void PhAsyncGraphNode::waitForJob() {
  if (_pending.valid())
    _pending.wait();
  _pending = {};
}

PhVariant PhAsyncGraphNode::currentTriggerValue() const {
  auto inputs = getInputs();
  return inputs.empty() ? PhVariant() : inputs.front()->value();
}

void PhAsyncGraphNode::observeTriggerWhileRunning() {
  const PhVariant value = currentTriggerValue();
  if (!value.isValid() || !_trigger.observed())
    return;

  if (_triggerPolicy == PhAsyncTriggerPolicy::IgnoreWhileRunning) {
    if (_trigger.changed(value))
      _trigger.observe(value);
    _hasDeferredTrigger = false;
    return;
  }

  if (_triggerPolicy != PhAsyncTriggerPolicy::RunAfterFinish)
    return;

  _hasDeferredTrigger = _trigger.changed(value);
}

PH_REGISTRATION {
  PhType<PhAsyncGraphNode>("PhAsyncGraphNode")
      .module("Phantom.Graph")
      .base_class<PhGraphNode>()
      .begin_enum<PhAsyncTriggerPolicy>("AsyncTriggerPolicy")
      .value("IgnoreWhileRunning", PhAsyncTriggerPolicy::IgnoreWhileRunning)
      .value("RunAfterFinish", PhAsyncTriggerPolicy::RunAfterFinish)
      .end_enum()
      .property(
          "triggerPolicy",
          [](const PhAsyncGraphNode &n) {
            return static_cast<int>(n.triggerPolicy());
          },
          [](PhAsyncGraphNode &n, int v) {
            n.setTriggerPolicy(static_cast<PhAsyncTriggerPolicy>(v));
          })
      .property_meta(PhMeta::Enum, "AsyncTriggerPolicy")
      .readonly_property("running", &PhAsyncGraphNode::running)
      .readonly_property("deferredTriggerPending",
                         &PhAsyncGraphNode::deferredTriggerPending);
}
