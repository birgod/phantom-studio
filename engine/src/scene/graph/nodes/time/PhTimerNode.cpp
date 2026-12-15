#include "scene/graph/nodes/time/PhTimerNode.hpp"

#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <cmath>

struct PhTimerNode::Impl {
  double intervalSeconds = 1.0;
  bool repeat = true;
  double accumulator = 0.0;
  uint64_t tickCount = 0;
  bool pendingTick = false;
  bool completed = false;
  uint64_t seenRestart = 0;

  // Counting starts over, a one-shot included; a tick that was due goes too.
  // Asked at the top of a step and again when it runs, so a pulse counts from
  // the step it arrives in.
  void takeRestart(const PhGraphPort *restart) {
    if (!restart || restart->revision() == seenRestart)
      return;
    seenRestart = restart->revision();
    accumulator = 0.0;
    pendingTick = false;
    completed = false;
  }
};

PhTimerNode::PhTimerNode() : _impl(std::make_unique<Impl>()) {
  setName("Timer");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("restart");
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
  _impl->takeRestart(findInput("restart"));
  if (!_impl->pendingTick)
    return;

  ++_impl->tickCount;
  _impl->pendingTick = false;
  if (auto *tick = findOutput("tick"))
    tick->setValue(_impl->tickCount);
}

void PhTimerNode::onStart() {
  _impl->accumulator = 0.0;
  _impl->tickCount = 0;
  _impl->pendingTick = false;
  _impl->completed = false;
  if (const PhGraphPort *restart = findInput("restart"))
    _impl->seenRestart = restart->revision();
}

void PhTimerNode::onUpdate(double deltaTime) {
  _impl->takeRestart(findInput("restart"));
  if (_impl->completed)
    return;

  const double interval = _impl->intervalSeconds;
  _impl->accumulator += std::max(0.0, deltaTime);
  if (interval > 0.0 && _impl->accumulator < interval)
    return;

  _impl->pendingTick = true;
  // One tick however far behind it is (a long frame, an interval made
  // shorter): a burst of ticks on consecutive frames is not a rhythm.
  if (interval > 0.0)
    _impl->accumulator = std::fmod(_impl->accumulator - interval, interval);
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
      .type_meta(PhMeta::LiveOnly, true)
      .property(
          "intervalSeconds",
          [](const PhTimerNode &n) { return n.intervalSeconds(); },
          [](PhTimerNode &n, double v) { n.setIntervalSeconds(v); })
      .property(
          "repeat", [](const PhTimerNode &n) { return n.repeat(); },
          [](PhTimerNode &n, bool v) { n.setRepeat(v); })
      .readonly_property("tickCount", &PhTimerNode::tickCount);
}
