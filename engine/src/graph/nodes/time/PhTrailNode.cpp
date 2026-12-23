#include "graph/nodes/time/PhTrailNode.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "ml/PhTensor.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <utility>
#include <vector>

struct PhTrailNode::Impl {
  double seconds = 1.0;
  int samples = 60;

  struct Sample {
    double time = 0.0;
    PhNumericValue value;
  };
  // What the time reaches back over, oldest first. What stays the same is its
  // first and its last.
  std::deque<Sample> known;
  double now = 0.0;
  uint64_t seenReset = 0;
  // What the last answer was all the way along, when it was, and of how many
  // samples.
  std::vector<double> still;
  int stillSamples = 0;

  void forget() {
    known.clear();
    still.clear();
  }

  void add(PhNumericValue value) {
    if (!known.empty() && !known.back().value.isLike(value))
      forget();
    const size_t count = known.size();
    if (count > 0 && known.back().time >= now)
      known.back().value = std::move(value);
    else if (count > 1 && known[count - 1].value.numbers == value.numbers &&
             known[count - 2].value.numbers == value.numbers)
      known.back().time = now;
    else
      known.push_back({now, std::move(value)});
    while (known.size() > 1 && known[1].time <= now - seconds)
      known.pop_front();
  }

  bool isStill() const {
    return std::ranges::all_of(known, [this](const Sample &sample) {
      return sample.value.numbers == known.back().value.numbers;
    });
  }

  PhVariant drawn() const {
    const size_t width = known.back().value.count();
    std::vector<int64_t> shape{samples};
    if (known.back().value.kind != PhNumericValue::Kind::Number)
      shape.push_back(static_cast<int64_t>(width));
    auto tensor = std::make_shared<PhTensor>(std::move(shape));
    float *out = tensor->floatData();
    size_t next = 0; // the first there is no earlier than the time drawn
    for (int i = 0; i < samples; ++i) {
      const double back =
          seconds * static_cast<double>(samples - 1 - i) / (samples - 1);
      const double time = now - back;
      while (next + 1 < known.size() && known[next].time < time)
        ++next;
      const Sample &to = known[next];
      const Sample &from = known[next > 0 ? next - 1 : 0];
      const double along =
          to.time > from.time
              ? std::clamp((time - from.time) / (to.time - from.time), 0.0, 1.0)
              : 1.0;
      for (size_t n = 0; n < width; ++n)
        *out++ = static_cast<float>(
            std::lerp(from.value.numbers[n], to.value.numbers[n], along));
    }
    return PhVariant(std::move(tensor));
  }
};

PhTrailNode::PhTrailNode() : _impl(std::make_unique<Impl>()) {
  setName("Trail");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("value", "any");
  addExecInput("reset");
  addOutput("samples", "tensor");
}

PhTrailNode::~PhTrailNode() = default;

double PhTrailNode::seconds() const { return _impl->seconds; }
void PhTrailNode::setSeconds(double seconds) {
  seconds = std::isfinite(seconds) ? std::max(0.0, seconds) : 0.0;
  if (_impl->seconds == seconds)
    return;
  _impl->seconds = seconds;
  notifyPropertyChanged("seconds");
}

int PhTrailNode::samples() const { return _impl->samples; }
void PhTrailNode::setSamples(int samples) {
  samples = std::clamp(samples, 2, 4096);
  if (_impl->samples == samples)
    return;
  _impl->samples = samples;
  notifyPropertyChanged("samples");
}

void PhTrailNode::process() {
  Impl &s = *_impl;
  if (const uint64_t reset = findInput("reset")->revision();
      std::exchange(s.seenReset, reset) != reset)
    s.forget();
  auto value = PhNumericValue::from(findInput("value")->value());
  if (!value) {
    s.forget();
    findOutput("samples")->setValue(PhVariant());
    return;
  }
  // No number to draw: as if it had not come.
  if (!value->isFinite()) {
    if (s.known.empty())
      return;
    value = s.known.back().value;
  }
  s.add(std::move(*value));

  // Nothing downstream has to run for the same line again.
  if (s.isStill()) {
    const std::vector<double> &all = s.known.back().value.numbers;
    if (s.still == all && s.stillSamples == s.samples)
      return;
    s.still = all;
    s.stillSamples = s.samples;
  } else {
    s.still.clear();
  }
  findOutput("samples")->setValue(s.drawn());
}

void PhTrailNode::onStart() {
  _impl->forget();
  _impl->now = 0.0;
  _impl->seenReset = findInput("reset")->revision();
}

void PhTrailNode::onUpdate(double deltaTime) {
  _impl->now += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhTrailNode>("TrailNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Time")
      .typeMeta(PhMeta::Description,
                "Where a number, a vector, a colour or channels have been "
                "over the last while, as a tensor, the oldest first.")
      .property("seconds", &PhTrailNode::seconds, &PhTrailNode::setSeconds)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.5)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description, "How far back it reaches.")
      .property("samples", &PhTrailNode::samples, &PhTrailNode::setSamples)
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, 4096)
      .meta(PhMeta::Description,
            "How many numbers that is, as far apart from each other in time.");
}
