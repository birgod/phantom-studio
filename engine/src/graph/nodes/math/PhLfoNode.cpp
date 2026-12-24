#include "graph/nodes/math/PhLfoNode.hpp"

#include "core/PhShowClock.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhNumericValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

// 0 to 1 of a wave at a place in its turn, itself 0 to 1.
double wave(PhSignalWaveform waveform, double turn, double width) {
  switch (waveform) {
  case PhSignalWaveform::Sine:
    return 0.5 + 0.5 * std::sin(turn * 2.0 * std::numbers::pi);
  case PhSignalWaveform::Triangle:
    return 1.0 - std::abs(1.0 - std::fmod(2.0 * turn + 0.5, 2.0));
  case PhSignalWaveform::Sawtooth:
    return turn;
  case PhSignalWaveform::Square:
    return turn < width ? 1.0 : 0.0;
  }
  return 0.0;
}

double withinTurn(double turns) {
  const double rest = turns - std::floor(turns);
  // Of the smallest numbers below 0 that is 1.
  return rest < 1.0 ? rest : 0.0;
}

} // namespace

struct PhLfoNode::Impl {
  PhSignalWaveform waveform = PhSignalWaveform::Sine;
  double frequency = 1.0;
  double min = 0.0;
  double max = 1.0;
  double startPhase = 0.0;
  double pulseWidth = 0.5;
  int count = 1;
  double spread = 1.0;

  // How far it has turned by itself, 0 to 1.
  double turned = 0.0;
  // The time it has not turned for yet.
  double due = 0.0;
  uint64_t seenReset = 0;
};

PhLfoNode::PhLfoNode() : _impl(std::make_unique<Impl>()) {
  setName("LFO");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("phase", "any");
  addExecInput("reset");
  addOutput("out", "channels");
}

PhLfoNode::~PhLfoNode() = default;

PhSignalWaveform PhLfoNode::waveform() const { return _impl->waveform; }
void PhLfoNode::setWaveform(PhSignalWaveform waveform) {
  if (_impl->waveform == waveform)
    return;
  _impl->waveform = waveform;
  notifyPropertyChanged("waveform");
}

double PhLfoNode::frequency() const { return _impl->frequency; }
void PhLfoNode::setFrequency(double hertz) {
  hertz = std::isfinite(hertz) ? std::max(0.0, hertz) : 0.0;
  if (_impl->frequency == hertz)
    return;
  _impl->frequency = hertz;
  notifyPropertyChanged("frequency");
}

double PhLfoNode::minValue() const { return _impl->min; }
void PhLfoNode::setMinValue(double value) {
  if (_impl->min == value)
    return;
  _impl->min = value;
  notifyPropertyChanged("min");
}

double PhLfoNode::maxValue() const { return _impl->max; }
void PhLfoNode::setMaxValue(double value) {
  if (_impl->max == value)
    return;
  _impl->max = value;
  notifyPropertyChanged("max");
}

double PhLfoNode::startPhase() const { return _impl->startPhase; }
void PhLfoNode::setStartPhase(double turns) {
  if (_impl->startPhase == turns || !std::isfinite(turns))
    return;
  _impl->startPhase = turns;
  notifyPropertyChanged("startPhase");
}

double PhLfoNode::pulseWidth() const { return _impl->pulseWidth; }
void PhLfoNode::setPulseWidth(double width) {
  width = std::clamp(width, 0.0, 1.0);
  if (_impl->pulseWidth == width)
    return;
  _impl->pulseWidth = width;
  notifyPropertyChanged("pulseWidth");
}

int PhLfoNode::count() const { return _impl->count; }
void PhLfoNode::setCount(int count) {
  count = std::clamp(count, 1, kPhMostMadeChannels);
  if (_impl->count == count)
    return;
  _impl->count = count;
  notifyPropertyChanged("count");
}

double PhLfoNode::spread() const { return _impl->spread; }
void PhLfoNode::setSpread(double turns) {
  if (_impl->spread == turns || !std::isfinite(turns))
    return;
  _impl->spread = turns;
  notifyPropertyChanged("spread");
}

void PhLfoNode::process() {
  Impl &s = *_impl;
  s.turned = withinTurn(s.turned + std::exchange(s.due, 0.0) * s.frequency);
  if (const uint64_t reset = findInput("reset")->revision();
      std::exchange(s.seenReset, reset) != reset)
    s.turned = 0.0;

  const double at = s.turned + s.startPhase;
  findOutput("out")->setValue(phMakeNumbers(
      findInput("phase")->value(), s.count,
      [&](double phase, size_t index, bool spreads) {
        const double behind = spreads ? s.spread * static_cast<double>(index) /
                                            static_cast<double>(s.count)
                                      : 0.0;
        return std::lerp(
            s.min, s.max,
            wave(s.waveform, withinTurn(at + phase - behind), s.pulseWidth));
      }));
}

void PhLfoNode::onStart() {
  _impl->turned = 0.0;
  _impl->due = PhShowClock::headStart();
  _impl->seenReset = findInput("reset")->revision();
}

void PhLfoNode::onUpdate(double deltaTime) {
  _impl->due += std::max(0.0, deltaTime);
}

PH_REGISTRATION {
  PhType<PhLfoNode>("LfoNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Math")
      .typeMeta(PhMeta::Label, "LFO")
      .typeMeta(PhMeta::Description,
                "A slow wave, or a row of them each a little behind the one "
                "before. What comes in at phase is added, in turns: the "
                "clock's position there, with a frequency of 0, keeps it to "
                "the music.")
      .property("waveform", &PhLfoNode::waveform, &PhLfoNode::setWaveform)
      .property("frequency", &PhLfoNode::frequency, &PhLfoNode::setFrequency)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "How many times a second it goes round.")
      .property("min", &PhLfoNode::minValue, &PhLfoNode::setMinValue)
      .meta(PhMeta::Description, "The lowest it goes.")
      .property("max", &PhLfoNode::maxValue, &PhLfoNode::setMaxValue)
      .meta(PhMeta::Description, "The highest it goes.")
      .property("startPhase", &PhLfoNode::startPhase, &PhLfoNode::setStartPhase)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Where in its turn it starts: 0.5 is half a turn on.")
      .property("pulseWidth", &PhLfoNode::pulseWidth, &PhLfoNode::setPulseWidth)
      .meta(PhMeta::Description, "How much of a period a square is up.")
      .meta(PhMeta::EditorVisibleWhen, "waveform")
      .meta(PhMeta::EditorVisibleEquals, PhSignalWaveform::Square)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("count", &PhLfoNode::count, &PhLfoNode::setCount)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kPhMostMadeChannels)
      .meta(PhMeta::Description,
            "How many waves it gives: from 2 on they are channels.")
      .property("spread", &PhLfoNode::spread, &PhLfoNode::setSpread)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How many waves there are along the channels. 0: all go "
            "together. Below 0: they run the other way.");
}
