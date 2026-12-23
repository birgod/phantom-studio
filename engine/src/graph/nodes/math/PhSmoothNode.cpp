#include "graph/nodes/math/PhSmoothNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {

// e^-3 is 0.05: what is left of the way after the time that is set.
constexpr double kTimeConstants = 3.0;
// So near, of the value or of 1, is there.
constexpr double kArrived = 1e-6;

} // namespace

struct PhSmoothNode::Impl {
  double riseTime = 0.3;
  double fallTime = 0.3;

  std::optional<PhNumericValue> current;
  bool moving = false;
  // The time `current` has not moved for yet.
  double due = 0.0;
};

PhSmoothNode::PhSmoothNode() : _impl(std::make_unique<Impl>()) {
  setName("Smooth");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "any");
  addOutput("out", "any");
}

PhSmoothNode::~PhSmoothNode() = default;

double PhSmoothNode::riseTime() const { return _impl->riseTime; }
void PhSmoothNode::setRiseTime(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->riseTime == seconds)
    return;
  _impl->riseTime = seconds;
  notifyPropertyChanged("riseTime");
}

double PhSmoothNode::fallTime() const { return _impl->fallTime; }
void PhSmoothNode::setFallTime(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->fallTime == seconds)
    return;
  _impl->fallTime = seconds;
  notifyPropertyChanged("fallTime");
}

bool PhSmoothNode::needsGraphTick() const { return _impl->moving; }

void PhSmoothNode::process() {
  Impl &s = *_impl;
  const PhVariant &value = findInput("value")->value();
  const auto target = PhNumericValue::from(value);
  const double seconds = std::exchange(s.due, 0.0);
  s.moving = false;
  if (!target) {
    s.current.reset();
    findOutput("out")->setValue(value);
    return;
  }
  // Not a place to go to: it stays where it is.
  if (!target->isFinite())
    return;

  if (s.current && s.current->isLike(*target)) {
    s.current->turnTowards(*target);
    for (size_t i = 0; i < target->count(); ++i) {
      double &at = s.current->numbers[i];
      const double to = target->numbers[i];
      const double time = to > at ? s.riseTime : s.fallTime;
      if (time > 0.0)
        at += (to - at) * -std::expm1(-kTimeConstants * seconds / time);
      else
        at = to;
      if (std::abs(to - at) > kArrived * std::max(1.0, std::abs(to)))
        s.moving = true;
    }
  }
  if (!s.moving)
    s.current = target;
  findOutput("out")->setValue(s.current->toVariant());
}

void PhSmoothNode::onStart() {
  _impl->current.reset();
  _impl->moving = false;
  _impl->due = 0.0;
}

void PhSmoothNode::onUpdate(double deltaTime) {
  // One that rests has no time to make up for, but this step's own: a value
  // that comes now has moved by the end of it.
  if (!_impl->moving)
    _impl->due = 0.0;
  _impl->due += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhSmoothNode>("SmoothNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Follows a number, a vector, a colour, a rotation or a set of "
                "channels a little behind, so that one that jumps glides.")
      .property("riseTime", &PhSmoothNode::riseTime, &PhSmoothNode::setRiseTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it takes to go up, to within 5 % of the way. 0: at once.")
      .property("fallTime", &PhSmoothNode::fallTime, &PhSmoothNode::setFallTime)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it takes to go down, to within 5 % of the way. 0: at "
            "once.");
}
