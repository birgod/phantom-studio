#include "graph/nodes/math/PhIntegrateNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace {

// 0 to `length`, going round.
double around(double x, double length) {
  const double rest = x - std::floor(x / length) * length;
  return rest >= 0.0 && rest < length ? rest : 0.0;
}

} // namespace

struct PhIntegrateNode::Impl {
  double start = 0.0;
  PhIntegrateLimit limit = PhIntegrateLimit::None;
  double min = 0.0;
  double max = 1.0;

  std::optional<PhNumericValue> before; // the last speed
  std::optional<PhNumericValue> total;
  // The time that is not added yet.
  double due = 0.0;
  uint64_t seenReset = 0;

  // What a total is kept as, so that one that goes round for a week is as exact
  // as on its first turn. To and fro is a round of twice the way.
  double kept(double x) const {
    const double low = std::min(min, max);
    const double way = std::max(min, max) - low;
    switch (limit) {
    case PhIntegrateLimit::None:
      return x;
    case PhIntegrateLimit::Clamp:
      return std::clamp(x, low, low + way);
    case PhIntegrateLimit::Loop:
      return way > 0.0 ? low + around(x - low, way) : low;
    case PhIntegrateLimit::PingPong:
      return way > 0.0 ? low + around(x - low, 2.0 * way) : low;
    }
    return x;
  }
  double shown(double x) const {
    if (limit != PhIntegrateLimit::PingPong)
      return x;
    const double high = std::max(min, max);
    return x > high ? 2.0 * high - x : x;
  }
};

PhIntegrateNode::PhIntegrateNode() : _impl(std::make_unique<Impl>()) {
  setName("Integrate");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("value", "any");
  addExecInput("reset");
  addOutput("out", "any");
}

PhIntegrateNode::~PhIntegrateNode() = default;

double PhIntegrateNode::start() const { return _impl->start; }
void PhIntegrateNode::setStart(double value) {
  if (_impl->start == value || !std::isfinite(value))
    return;
  _impl->start = value;
  notifyPropertyChanged("start");
}

PhIntegrateLimit PhIntegrateNode::limit() const { return _impl->limit; }
void PhIntegrateNode::setLimit(PhIntegrateLimit limit) {
  if (_impl->limit == limit)
    return;
  _impl->limit = limit;
  notifyPropertyChanged("limit");
}

double PhIntegrateNode::minValue() const { return _impl->min; }
void PhIntegrateNode::setMinValue(double value) {
  if (_impl->min == value || !std::isfinite(value))
    return;
  _impl->min = value;
  notifyPropertyChanged("min");
}

double PhIntegrateNode::maxValue() const { return _impl->max; }
void PhIntegrateNode::setMaxValue(double value) {
  if (_impl->max == value || !std::isfinite(value))
    return;
  _impl->max = value;
  notifyPropertyChanged("max");
}

void PhIntegrateNode::process() {
  Impl &s = *_impl;
  auto speed = PhNumericValue::from(findInput("value")->value());
  if (speed && speed->kind == PhNumericValue::Kind::Rotation)
    speed.reset();
  // No speed: as if it had not come.
  if (speed && !speed->isFinite())
    speed = s.before;

  const uint64_t reset = findInput("reset")->revision();
  const bool startsOver = std::exchange(s.seenReset, reset) != reset;
  const double seconds = std::exchange(s.due, 0.0);
  if (!speed) {
    s.before.reset();
    if (startsOver)
      s.total.reset();
    if (!s.total)
      findOutput("out")->setValue(s.shown(s.kept(s.start)));
    return;
  }

  if (!s.before || !s.before->isLike(*speed))
    s.before = speed;
  if (!s.total || !s.total->isLike(*speed)) {
    s.total = speed;
    std::ranges::fill(s.total->numbers, s.start);
  }
  PhNumericValue shown = *speed;
  for (size_t i = 0; i < speed->count(); ++i) {
    double &total = s.total->numbers[i];
    const double gone =
        (s.before->numbers[i] + speed->numbers[i]) / 2.0 * seconds;
    total = s.kept(startsOver ? s.start : total + gone);
    shown.numbers[i] = s.shown(total);
  }
  s.before = std::move(speed);
  findOutput("out")->setValue(shown.toVariant());
}

void PhIntegrateNode::onStart() {
  _impl->before.reset();
  _impl->total.reset();
  _impl->due = 0.0;
  _impl->seenReset = findInput("reset")->revision();
}

void PhIntegrateNode::onUpdate(double deltaTime) {
  _impl->due += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhEnum<PhIntegrateLimit>("IntegrateLimit")
      .module("Graph")
      .value("None", PhIntegrateLimit::None)
      .value("Clamp", PhIntegrateLimit::Clamp)
      .value("Loop", PhIntegrateLimit::Loop)
      .value("PingPong", PhIntegrateLimit::PingPong);

  PhType<PhIntegrateNode>("IntegrateNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "Adds a number, a vector, a colour or each of a set of "
                "channels up over time, as so much a second: a speed becomes a "
                "way.")
      .property("start", &PhIntegrateNode::start, &PhIntegrateNode::setStart)
      .meta(PhMeta::Description, "What it starts from, and is reset to.")
      .property("limit", &PhIntegrateNode::limit, &PhIntegrateNode::setLimit)
      .meta(PhMeta::Description,
            "What it does at the ends of its range: goes on, stops there, goes "
            "on from the other end, or turns back.")
      .property("min", &PhIntegrateNode::minValue,
                &PhIntegrateNode::setMinValue)
      .meta(PhMeta::Description, "The lowest it goes, when it has a limit.")
      .property("max", &PhIntegrateNode::maxValue,
                &PhIntegrateNode::setMaxValue)
      .meta(PhMeta::Description, "The highest it goes, when it has a limit.");
}
