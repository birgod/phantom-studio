#include "core/PhArrivalClock.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Samples to take the period from before following it.
constexpr int kSettleSamples = 16;
// How quickly the phase gives way: about a second to follow a change at 60 Hz,
// and a twentieth of a sample's jitter reaches the answer.
constexpr double kPhaseGain = 0.05;
// A stream this far from where it should be has stopped and started again.
constexpr double kMostMissedSamples = 30.0;

} // namespace

void PhArrivalClock::reset() {
  _timeNs = 0.0;
  _periodNs = 0.0;
  _startNs = 0.0;
  _ticks = 0.0;
}

double PhArrivalClock::rateHz() const {
  return _ticks >= kSettleSamples && _periodNs > 0.0 ? 1e9 / _periodNs : 0.0;
}

int64_t PhArrivalClock::note(int64_t arrivalNs) {
  const auto arrival = static_cast<double>(arrivalNs);
  const bool lost =
      _ticks > 0.0 && (_periodNs <= 0.0 || std::abs(arrival - _timeNs) >
                                               kMostMissedSamples * _periodNs);
  if (_startNs == 0.0 || lost) {
    reset();
    _startNs = arrival;
    _timeNs = arrival;
    return arrivalNs;
  }
  if (_ticks < kSettleSamples) {
    // Too few to tell a late sample from a slow stream: the arrival as it is.
    ++_ticks;
    _periodNs = (arrival - _startNs) / _ticks;
    _timeNs = std::max(_timeNs + 1.0, arrival);
    return static_cast<int64_t>(_timeNs);
  }
  // Samples lost count whole; one that came early is still the next one.
  const double due = std::max(1.0, std::round((arrival - _timeNs) / _periodNs));
  _ticks += due;
  // Over the whole run, so each arrival's error is divided by all of them and
  // the period settles on the stream's own rate: 59.94 is not 60.
  _periodNs = (arrival - _startNs) / _ticks;
  const double predicted = _timeNs + due * _periodNs;
  _timeNs = predicted + kPhaseGain * (arrival - predicted);
  return static_cast<int64_t>(_timeNs);
}
