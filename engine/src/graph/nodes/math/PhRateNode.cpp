#include "graph/nodes/math/PhRateNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <optional>

struct PhRateNode::Impl {
  double window = 0.1;

  struct Sample {
    double time = 0.0;
    PhNumericValue value;
  };
  // What the window reaches back over, oldest first.
  std::deque<Sample> samples;
  bool moving = false;
  double now = 0.0;
  double stepBefore = 0.0;

  void add(const PhNumericValue &value) {
    if (!samples.empty() && !samples.back().value.isLike(value))
      samples.clear();
    // It was not run while nothing changed, and the value was the same until
    // the step before this one.
    if (!samples.empty() && !moving && samples.back().time < stepBefore)
      samples.push_back({stepBefore, samples.back().value});
    if (!samples.empty() && samples.back().time >= now)
      samples.back().value = value;
    else
      samples.push_back({now, value});
  }

  PhNumericValue rate() {
    PhNumericValue result = samples.back().value;
    if (result.kind == PhNumericValue::Kind::Color)
      result.kind = PhNumericValue::Kind::Vector;
    std::ranges::fill(result.numbers, 0.0);
    if (samples.size() < 2)
      return result;
    // A frame longer than the window is measured whole.
    const double from = std::clamp(now - window, samples.front().time,
                                   samples[samples.size() - 2].time);
    while (samples.size() > 2 && samples[1].time <= from)
      samples.pop_front();
    const Sample &a = samples[0];
    const Sample &b = samples[1];
    const double along = (from - a.time) / (b.time - a.time);
    for (size_t i = 0; i < result.count(); ++i) {
      const double then =
          std::lerp(a.value.numbers[i], b.value.numbers[i], along);
      result.numbers[i] =
          (samples.back().value.numbers[i] - then) / (now - from);
    }
    return result;
  }
};

PhRateNode::PhRateNode() : _impl(std::make_unique<Impl>()) {
  setName("Rate");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "any");
  addOutput("rate", "any");
  addOutput("speed", "number");
}

PhRateNode::~PhRateNode() = default;

double PhRateNode::window() const { return _impl->window; }
void PhRateNode::setWindow(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->window == seconds)
    return;
  _impl->window = seconds;
  notifyPropertyChanged("window");
}

bool PhRateNode::needsGraphTick() const { return _impl->moving; }

void PhRateNode::process() {
  Impl &s = *_impl;
  const auto value = PhNumericValue::from(findInput("value")->value());
  if (!value || value->kind == PhNumericValue::Kind::Rotation) {
    s.samples.clear();
    s.moving = false;
    findOutput("rate")->setValue(PhVariant());
    findOutput("speed")->setValue(0.0);
    return;
  }
  // No number to measure by: as if it had not come.
  if (value->isFinite())
    s.add(*value);
  else if (!s.samples.empty())
    s.add(PhNumericValue(s.samples.back().value));
  else
    return;

  const PhNumericValue rate = s.rate();
  const auto &last = s.samples.back().value.numbers;
  s.moving = std::ranges::any_of(s.samples, [&](const Impl::Sample &sample) {
    return sample.value.numbers != last;
  });
  double squares = 0.0;
  for (const double number : rate.all())
    squares += number * number;
  findOutput("rate")->setValue(rate.toVariant());
  findOutput("speed")->setValue(std::sqrt(squares));
}

void PhRateNode::onStart() {
  _impl->samples.clear();
  _impl->moving = false;
  _impl->now = 0.0;
  _impl->stepBefore = 0.0;
}

void PhRateNode::onUpdate(double deltaTime) {
  _impl->stepBefore = _impl->now;
  _impl->now += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhRateNode>("RateNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "How fast a number, a vector, a colour or each of a set of "
                "channels changes, a second.")
      .property("window", &PhRateNode::window, &PhRateNode::setWindow)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How far back it is measured: longer is steadier and later. 0: "
            "from the frame before.");
}
