#include "graph/nodes/math/PhNoiseNode.hpp"

#include "core/PhShowClock.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "math/PhNoise.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace {
constexpr int kMostOctaves = 8;
}

struct PhNoiseNode::Impl {
  double frequency = 1.0;
  bool smooth = true;
  int octaves = 1;
  double min = 0.0;
  double max = 1.0;
  int seed = 0;
  int count = 1;

  // How many places it has been to by itself.
  double gone = 0.0;
  // The time it has not gone on for yet.
  double due = 0.0;
  uint64_t seenReset = 0;

  // 0 to 1.
  double at(double place, size_t channel) const {
    const uint64_t own =
        (static_cast<uint64_t>(static_cast<uint32_t>(seed)) << 32) +
        channel * kMostOctaves;
    if (!smooth)
      return PhNoise::random(std::floor(place), own);
    double sum = 0.0;
    double whole = 0.0;
    double size = 1.0;
    for (int octave = 0; octave < octaves; ++octave) {
      const uint64_t part = own + static_cast<uint64_t>(octave);
      // Each is slowest at its places: they are not at the same time.
      sum += size *
             PhNoise::smooth(place / size + PhNoise::random(-1.0, part), part);
      whole += size;
      size *= 0.5;
    }
    return 0.5 + 0.5 * sum / whole;
  }
};

PhNoiseNode::PhNoiseNode() : _impl(std::make_unique<Impl>()) {
  setName("Noise");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("offset", "any");
  addExecInput("reset");
  addOutput("out", "channels");
}

PhNoiseNode::~PhNoiseNode() = default;

double PhNoiseNode::frequency() const { return _impl->frequency; }
void PhNoiseNode::setFrequency(double hertz) {
  hertz = std::isfinite(hertz) ? std::max(0.0, hertz) : 0.0;
  if (_impl->frequency == hertz)
    return;
  _impl->frequency = hertz;
  notifyPropertyChanged("frequency");
}

bool PhNoiseNode::smooth() const { return _impl->smooth; }
void PhNoiseNode::setSmooth(bool smooth) {
  if (_impl->smooth == smooth)
    return;
  _impl->smooth = smooth;
  notifyPropertyChanged("smooth");
}

int PhNoiseNode::octaves() const { return _impl->octaves; }
void PhNoiseNode::setOctaves(int octaves) {
  octaves = std::clamp(octaves, 1, kMostOctaves);
  if (_impl->octaves == octaves)
    return;
  _impl->octaves = octaves;
  notifyPropertyChanged("octaves");
}

double PhNoiseNode::minValue() const { return _impl->min; }
void PhNoiseNode::setMinValue(double value) {
  if (_impl->min == value)
    return;
  _impl->min = value;
  notifyPropertyChanged("min");
}

double PhNoiseNode::maxValue() const { return _impl->max; }
void PhNoiseNode::setMaxValue(double value) {
  if (_impl->max == value)
    return;
  _impl->max = value;
  notifyPropertyChanged("max");
}

int PhNoiseNode::seed() const { return _impl->seed; }
void PhNoiseNode::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  notifyPropertyChanged("seed");
}

int PhNoiseNode::count() const { return _impl->count; }
void PhNoiseNode::setCount(int count) {
  count = std::clamp(count, 1, kPhMostMadeChannels);
  if (_impl->count == count)
    return;
  _impl->count = count;
  notifyPropertyChanged("count");
}

void PhNoiseNode::process() {
  Impl &s = *_impl;
  s.gone += std::exchange(s.due, 0.0) * s.frequency;
  if (const uint64_t reset = findInput("reset")->revision();
      std::exchange(s.seenReset, reset) != reset)
    s.gone = 0.0;

  findOutput("out")->setValue(phMakeNumbers(
      findInput("offset")->value(), s.count,
      [&](double offset, size_t index, bool) {
        return std::lerp(s.min, s.max, s.at(s.gone + offset, index));
      }));
}

void PhNoiseNode::onStart() {
  _impl->gone = 0.0;
  _impl->due = PhShowClock::headStart();
  _impl->seenReset = findInput("reset")->revision();
}

void PhNoiseNode::onUpdate(double deltaTime) {
  _impl->due += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhNoiseNode>("NoiseNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Description,
                "A number that wanders, or many of them, the same way every "
                "time the scene plays.")
      .property("frequency", &PhNoiseNode::frequency,
                &PhNoiseNode::setFrequency)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description,
            "How many times a second it has another place to go to.")
      .property("smooth", &PhNoiseNode::smooth, &PhNoiseNode::setSmooth)
      .meta(PhMeta::Description,
            "Off, it jumps there and stays until the next.")
      .property("octaves", &PhNoiseNode::octaves, &PhNoiseNode::setOctaves)
      .meta(PhMeta::EditorVisibleWhen, "smooth")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMostOctaves)
      .meta(PhMeta::Description,
            "How much finer movement there is on top: each is twice as quick "
            "and half as large.")
      .property("min", &PhNoiseNode::minValue, &PhNoiseNode::setMinValue)
      .meta(PhMeta::Description, "The lowest it goes.")
      .property("max", &PhNoiseNode::maxValue, &PhNoiseNode::setMaxValue)
      .meta(PhMeta::Description, "The highest it goes.")
      .property("seed", &PhNoiseNode::seed, &PhNoiseNode::setSeed)
      .meta(PhMeta::Description, "Another one goes another way.")
      .property("count", &PhNoiseNode::count, &PhNoiseNode::setCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kPhMostMadeChannels)
      .meta(PhMeta::Description,
            "How many it gives, each its own: from 2 on they are channels.");
}
