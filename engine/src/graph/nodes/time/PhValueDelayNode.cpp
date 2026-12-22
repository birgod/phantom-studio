#include "graph/nodes/time/PhValueDelayNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <utility>

struct PhValueDelayNode::Impl {
  double delay = 0.5;

  struct Sample {
    double time = 0.0;
    PhVariant value;
  };
  std::deque<Sample> waiting; // oldest first
  bool first = true;          // nothing was read since the start
  uint64_t lastRevision = 0;
  double now = 0.0;
};

PhValueDelayNode::PhValueDelayNode() : _impl(std::make_unique<Impl>()) {
  setName("Value Delay");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "any");
  addOutput("out", "any");
}

PhValueDelayNode::~PhValueDelayNode() = default;

double PhValueDelayNode::delay() const { return _impl->delay; }
void PhValueDelayNode::setDelay(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->delay == seconds)
    return;
  _impl->delay = seconds;
  notifyPropertyChanged("delay");
}

bool PhValueDelayNode::needsGraphTick() const {
  return !_impl->waiting.empty();
}

void PhValueDelayNode::process() {
  Impl &s = *_impl;
  const PhGraphPort &input = *findInput("value");
  PhGraphPort &output = *findOutput("out");
  if (s.first) {
    s.first = !input.value().isValid();
    s.lastRevision = input.revision();
    output.setValue(input.value());
    return;
  }
  // It also runs for what is waiting, with nothing new.
  if (std::exchange(s.lastRevision, input.revision()) != input.revision()) {
    if (!s.waiting.empty() && s.waiting.back().time >= s.now)
      s.waiting.back().value = input.value();
    else
      s.waiting.push_back({s.now, input.value()});
  }
  // A step's worth of rounding is not a step late.
  const double due = s.now - s.delay + 1e-6;
  while (!s.waiting.empty() && s.waiting.front().time <= due) {
    output.setValue(std::move(s.waiting.front().value));
    s.waiting.pop_front();
  }
}

void PhValueDelayNode::onStart() {
  _impl->waiting.clear();
  _impl->first = true;
  _impl->now = 0.0;
}

void PhValueDelayNode::onUpdate(double deltaTime) {
  _impl->now += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhValueDelayNode>("ValueDelayNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Time")
      .typeMeta(PhMeta::Description,
                "Gives its value, of any type, as it was a while ago.")
      .property("delay", &PhValueDelayNode::delay, &PhValueDelayNode::setDelay)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long ago. The values in between are kept in memory.");
}
