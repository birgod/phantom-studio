#include "graph/nodes/time/PhTweenNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "math/PhMath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

struct PhTweenNode::Impl {
  double durationSeconds = 1.0;
  double elapsedSeconds = 0.0;
  double progress = 0.0;
  double lastValue = 0.0;
  uint64_t lastInputRevision = 0;
  uint64_t pulseCount = 0;
  uint64_t finishedCount = 0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  bool running = false;
  bool pendingSample = false;
  bool pendingFinished = false;
};

PhTweenNode::PhTweenNode() : _impl(std::make_unique<Impl>()) {
  setName("Tween");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addInput("from", "number")->setValue(0.0);
  addInput("to", "number")->setValue(1.0);
  addOutput("value", "number");
  addOutput("progress", "number");
  addExecOutput("updated");
  addExecOutput("done");
}

PhTweenNode::~PhTweenNode() = default;

double PhTweenNode::durationSeconds() const { return _impl->durationSeconds; }

void PhTweenNode::setDurationSeconds(double seconds) {
  seconds = std::max(0.0, seconds);
  if (fuzzyEqual(_impl->durationSeconds, seconds))
    return;
  _impl->durationSeconds = seconds;
  notifyPropertyChanged("durationSeconds");
}

PhTweenEasing PhTweenNode::easing() const { return _impl->easing; }

void PhTweenNode::setEasing(PhTweenEasing easing) {
  if (_impl->easing == easing)
    return;
  _impl->easing = easing;
  notifyPropertyChanged("easing");
}

bool PhTweenNode::running() const { return _impl->running; }
double PhTweenNode::progress() const { return _impl->progress; }
double PhTweenNode::lastValue() const { return _impl->lastValue; }
uint64_t PhTweenNode::pulseCount() const { return _impl->pulseCount; }
uint64_t PhTweenNode::finishedCount() const { return _impl->finishedCount; }

bool PhTweenNode::needsGraphTick() const {
  return _impl->running || _impl->pendingSample || _impl->pendingFinished;
}

void PhTweenNode::process() {
  auto inputPorts = inputs();
  if (!inputPorts.empty()) {
    const uint64_t inputRevision = inputPorts.front()->revision();
    if (inputRevision != 0 && inputRevision != _impl->lastInputRevision) {
      _impl->lastInputRevision = inputRevision;
      _impl->elapsedSeconds = 0.0;
      _impl->progress = _impl->durationSeconds <= 0.0 ? 1.0 : 0.0;
      _impl->running = _impl->durationSeconds > 0.0;
      _impl->pendingSample = true;
      _impl->pendingFinished = _impl->durationSeconds <= 0.0;
    }
  }

  if (!_impl->pendingSample && !_impl->pendingFinished)
    return;

  const double from =
      inputPorts.size() > 1 ? inputPorts[1]->value().toReal() : 0.0;
  const double to =
      inputPorts.size() > 2 ? inputPorts[2]->value().toReal() : 1.0;
  _impl->lastValue =
      PhTween::evaluate(from, to, _impl->progress, _impl->easing);

  auto outputPorts = outputs();
  if (outputPorts.size() > 0)
    outputPorts[0]->setValue(_impl->lastValue);
  if (outputPorts.size() > 1)
    outputPorts[1]->setValue(_impl->progress);

  if (_impl->pendingSample && outputPorts.size() > 2)
    outputPorts[2]->setValue(++_impl->pulseCount);
  _impl->pendingSample = false;

  if (_impl->pendingFinished && outputPorts.size() > 3)
    outputPorts[3]->setValue(++_impl->finishedCount);
  _impl->pendingFinished = false;
}

void PhTweenNode::onStart() {
  _impl->elapsedSeconds = 0.0;
  _impl->progress = 0.0;
  _impl->lastValue = 0.0;
  _impl->lastInputRevision = 0;
  _impl->pulseCount = 0;
  _impl->finishedCount = 0;
  _impl->running = false;
  _impl->pendingSample = false;
  _impl->pendingFinished = false;
}

void PhTweenNode::onUpdate(double deltaTime) {
  if (!_impl->running)
    return;

  _impl->elapsedSeconds += std::max(0.0, deltaTime);
  _impl->progress =
      _impl->durationSeconds <= 0.0
          ? 1.0
          : std::clamp(_impl->elapsedSeconds / _impl->durationSeconds, 0.0,
                       1.0);
  _impl->pendingSample = true;

  if (_impl->progress >= 1.0) {
    _impl->running = false;
    _impl->pendingFinished = true;
  }
}

PH_REGISTRATION {
  PhType<PhTweenNode>("TweenNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .property(
          "durationSeconds",
          [](const PhTweenNode &n) { return n.durationSeconds(); },
          [](PhTweenNode &n, double v) { n.setDurationSeconds(v); })
      .property(
          "easing",
          [](const PhTweenNode &n) { return static_cast<int>(n.easing()); },
          [](PhTweenNode &n, int v) {
            n.setEasing(static_cast<PhTweenEasing>(v));
          })
      .meta(PhMeta::Enum, "TweenEasing")
      .readonly_property("running", &PhTweenNode::running)
      .readonly_property("progress", &PhTweenNode::progress)
      .readonly_property("lastValue", &PhTweenNode::lastValue)
      .readonly_property("pulseCount", &PhTweenNode::pulseCount)
      .readonly_property("finishedCount", &PhTweenNode::finishedCount);
}
