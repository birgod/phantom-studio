#include "graph/nodes/flow/PhCounterNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

struct PhCounterNode::Impl {
  double from = 0.0;
  bool limited = false;
  double to = 7.0;
  PhCounterEnd atEnd = PhCounterEnd::Wrap;

  double value = 0.0;
  // The first pulse gives what it starts at.
  bool begun = false;
  double direction = 1.0;
  uint64_t seenIn = 0;
  uint64_t seenReset = 0;

  void startOver() {
    value = from;
    begun = false;
    direction = 1.0;
  }

  // Whether it came to an end.
  bool count(double step) {
    if (!std::exchange(begun, true))
      return false;
    if (!std::isfinite(step))
      step = 0.0;
    value += step * direction;
    if (!limited)
      return false;
    const double low = std::min(from, to);
    const double high = std::max(from, to);
    if (value >= low && value <= high)
      return false;
    switch (atEnd) {
    case PhCounterEnd::Stop:
      value = std::clamp(value, low, high);
      break;
    case PhCounterEnd::Bounce: {
      // As far back as it went too far, however far that was.
      const double span = high - low;
      if (span <= 0.0) {
        value = low;
        break;
      }
      const double past = std::fmod(value - low, 2.0 * span);
      const double along = past < 0.0 ? past + 2.0 * span : past;
      if (std::fmod(std::floor((value - low) / span), 2.0) != 0.0)
        direction = -direction;
      value = low + (along <= span ? along : 2.0 * span - along);
      break;
    }
    case PhCounterEnd::Wrap: {
      // Whole numbers have a place for each of the ends: 7 is followed by 0.
      const bool whole = std::floor(low) == low && std::floor(high) == high &&
                         std::floor(value) == value;
      const double span = high - low + (whole ? 1.0 : 0.0);
      value =
          span > 0.0 ? value - span * std::floor((value - low) / span) : low;
      break;
    }
    }
    return true;
  }
};

PhCounterNode::PhCounterNode() : _impl(std::make_unique<Impl>()) {
  setName("Counter");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("in");
  addExecInput("reset");
  addInput("step", "number")->setValue(1.0);
  addOutput("value", "number");
  addExecOutput("out");
  addExecOutput("end");
}

PhCounterNode::~PhCounterNode() = default;

double PhCounterNode::from() const { return _impl->from; }
void PhCounterNode::setFrom(double from) {
  if (_impl->from == from || !std::isfinite(from))
    return;
  _impl->from = from;
  if (!_impl->begun)
    _impl->value = from;
  notifyPropertyChanged("from");
}

bool PhCounterNode::limited() const { return _impl->limited; }
void PhCounterNode::setLimited(bool limited) {
  if (_impl->limited == limited)
    return;
  _impl->limited = limited;
  notifyPropertyChanged("limited");
}

double PhCounterNode::to() const { return _impl->to; }
void PhCounterNode::setTo(double to) {
  if (_impl->to == to || !std::isfinite(to))
    return;
  _impl->to = to;
  notifyPropertyChanged("to");
}

PhCounterEnd PhCounterNode::atEnd() const { return _impl->atEnd; }
void PhCounterNode::setAtEnd(PhCounterEnd what) {
  if (_impl->atEnd == what)
    return;
  _impl->atEnd = what;
  notifyPropertyChanged("atEnd");
}

void PhCounterNode::process() {
  const uint64_t reset = findInput("reset")->revision();
  const uint64_t in = findInput("in")->revision();
  if (std::exchange(_impl->seenReset, reset) != reset) {
    _impl->startOver();
    findOutput("value")->setValue(_impl->value);
  }
  if (std::exchange(_impl->seenIn, in) == in)
    return;
  const bool ended = _impl->count(findInput("step")->value().toReal());
  findOutput("value")->setValue(_impl->value);
  trigger("out");
  if (ended)
    trigger("end");
}

void PhCounterNode::onStart() {
  PhGraphNode::onStart();
  _impl->startOver();
  _impl->seenIn = findInput("in")->revision();
  _impl->seenReset = findInput("reset")->revision();
  findOutput("value")->setValue(_impl->value);
}

PH_REGISTRATION {
  PhEnum<PhCounterEnd>("CounterEnd")
      .module("Graph")
      .value("Wrap", PhCounterEnd::Wrap)
      .value("Stop", PhCounterEnd::Stop)
      .value("Bounce", PhCounterEnd::Bounce);
  PhType<PhCounterNode>("CounterNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Flow")
      .typeMeta(PhMeta::Description,
                "Counts pulses. The first gives from, and each one after it is "
                "a step on: 1, any other number to add up, or one below 0 to "
                "count down.")
      .property("from", &PhCounterNode::from, &PhCounterNode::setFrom)
      .meta(PhMeta::Description, "What it starts at, and after a reset.")
      .property("limited", &PhCounterNode::limited, &PhCounterNode::setLimited)
      .meta(PhMeta::Description, "Count between from and to only.")
      .property("to", &PhCounterNode::to, &PhCounterNode::setTo)
      .meta(PhMeta::EditorVisibleWhen, "limited")
      .property("atEnd", &PhCounterNode::atEnd, &PhCounterNode::setAtEnd)
      .meta(PhMeta::EditorVisibleWhen, "limited")
      .meta(PhMeta::Description,
            "What a step beyond a limit does, as end fires: goes on from the "
            "other one, stays there, or turns back.");
}
