#include "PhTimerNode.hpp"
#include "PhGraphPort.hpp"
#include "PhMath.hpp"
#include "PhReflection.hpp"
#include <algorithm>

struct PhTimerNode::Impl {
  double intervalSeconds = 1.0;
  bool repeat = true;
  double accumulator = 0.0;
  uint64_t tickCount = 0;
  bool pendingTick = false;
  bool completed = false;
};

PhTimerNode::PhTimerNode() : _impl(std::make_unique<Impl>()) {
  setName("Timer");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecOutput("tick");
}

PhTimerNode::~PhTimerNode() = default;

double PhTimerNode::intervalSeconds() const { return _impl->intervalSeconds; }
void PhTimerNode::setIntervalSeconds(double seconds) {
  seconds = std::max(0.0, seconds);
  if (fuzzyEqual(_impl->intervalSeconds, seconds))
    return;
  _impl->intervalSeconds = seconds;
  notifyPropertyChanged("intervalSeconds");
}

bool PhTimerNode::repeat() const { return _impl->repeat; }
void PhTimerNode::setRepeat(bool repeat) {
  if (_impl->repeat == repeat)
    return;
  _impl->repeat = repeat;
  // A one-shot that has fired goes on ticking once it is told to repeat,
  // rather than waiting for the scene to start again.
  if (repeat)
    _impl->completed = false;
  notifyPropertyChanged("repeat");
}

uint64_t PhTimerNode::tickCount() const { return _impl->tickCount; }

void PhTimerNode::process() {
  if (!_impl->pendingTick)
    return;

  ++_impl->tickCount;
  _impl->pendingTick = false;
  auto outs = getOutputs();
  if (!outs.empty())
    outs.front()->setValue(_impl->tickCount);
}

void PhTimerNode::onStart() {
  _impl->accumulator = 0.0;
  _impl->tickCount = 0;
  _impl->pendingTick = false;
  _impl->completed = false;
}

void PhTimerNode::onUpdate(double deltaTime) {
  if (_impl->completed)
    return;

  const double interval = _impl->intervalSeconds;
  _impl->accumulator += std::max(0.0, deltaTime);
  if (interval > 0.0 && _impl->accumulator < interval)
    return;

  _impl->pendingTick = true;
  if (interval > 0.0)
    _impl->accumulator -= interval;
  else
    _impl->accumulator = 0.0;

  if (!_impl->repeat)
    _impl->completed = true;
}

PH_REGISTRATION {
  PhType<PhTimerNode>("TimerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .property(
          "intervalSeconds",
          [](const PhTimerNode &n) { return n.intervalSeconds(); },
          [](PhTimerNode &n, double v) { n.setIntervalSeconds(v); })
      .property(
          "repeat", [](const PhTimerNode &n) { return n.repeat(); },
          [](PhTimerNode &n, bool v) { n.setRepeat(v); })
      .readonly_property("tickCount", &PhTimerNode::tickCount);
}
