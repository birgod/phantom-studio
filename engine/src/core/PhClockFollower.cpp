#include "core/PhClockFollower.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kMs = 1e6;
constexpr double kWindowNs = 20e9; // what a line is laid through
constexpr size_t kMostSamples = 128;
// Too little to tell a drift from the answers' own scatter.
constexpr double kLeastSpanNs = 4e9;
constexpr double kFastestDrift = 300e-6;
// How fast a correction is worked in, and what is too much for it.
constexpr double kSlew = 0.005;
constexpr double kJumpNs = 50 * kMs;
constexpr int kStraysToStartOver = 4;

} // namespace

void PhClockFollower::reset() { *this = PhClockFollower(); }

double PhClockFollower::shown(double hereNs) const {
  const double worked = std::max(0.0, hereNs - _shownAt) * kSlew;
  const double left = std::max(0.0, std::abs(_shownError) - worked);
  return _estimate(hereNs) + std::copysign(left, _shownError);
}

int64_t PhClockFollower::there(int64_t hereNs) const {
  return hereNs + _aheadOrigin +
         std::llround(shown(static_cast<double>(hereNs - _origin)));
}

int64_t PhClockFollower::uncertaintyNs(int64_t hereNs) const {
  const auto here = static_cast<double>(hereNs - _origin);
  return std::llround(std::abs(shown(here) - _estimate(here))) +
         _roundTripNs / 2;
}

void PhClockFollower::note(int64_t askedNs, int64_t gotNs, int64_t saidNs,
                           int64_t heardNs) {
  const int64_t roundTrip = (heardNs - askedNs) - (saidNs - gotNs);
  if (heardNs < askedNs || saidNs < gotNs || roundTrip < 0)
    return;
  const int64_t middle = askedNs + (heardNs - askedNs) / 2;
  const int64_t ahead = (gotNs - askedNs) / 2 + (saidNs - heardNs) / 2;
  if (!_known && _samples.empty()) {
    _origin = middle;
    _aheadOrigin = ahead;
  }
  Sample sample{static_cast<double>(middle - _origin),
                static_cast<double>(ahead - _aheadOrigin),
                static_cast<double>(roundTrip)};

  // One that cannot be true of the clock as it is known, however unevenly its
  // way was: once is a slip, again and again the clock is another.
  if (_known && std::abs(sample.aheadNs - _estimate(sample.hereNs)) >
                    kJumpNs + sample.roundTripNs / 2) {
    if (++_strays < kStraysToStartOver)
      return;
    reset();
    note(askedNs, gotNs, saidNs, heardNs);
    return;
  }
  _strays = 0;

  const auto now = static_cast<double>(heardNs - _origin);
  const double before = _known ? shown(now) : 0.0;
  _samples.push_back(sample);
  while (_samples.size() > kMostSamples ||
         _samples.front().hereNs < now - kWindowNs)
    _samples.pop_front();
  fit();
  const double error = before - _estimate(now);
  _shownAt = now;
  _shownError = _known && std::abs(error) < kJumpNs ? error : 0.0;
  _known = true;
}

void PhClockFollower::fit() {
  double quickest = _samples.front().roundTripNs;
  for (const Sample &sample : _samples)
    quickest = std::min(quickest, sample.roundTripNs);
  _roundTripNs = std::llround(quickest);

  // An answer that took x longer than the quickest may be x / 2 off.
  const double least = 0.01 * kMs + quickest * 0.05;
  double weights = 0.0, here = 0.0, ahead = 0.0;
  const auto weightOf = [&](const Sample &sample) {
    const double off = (sample.roundTripNs - quickest) / 2 + least;
    return (least * least) / (off * off);
  };
  for (const Sample &sample : _samples) {
    const double weight = weightOf(sample);
    weights += weight;
    here += weight * sample.hereNs;
    ahead += weight * sample.aheadNs;
  }
  here /= weights;
  ahead /= weights;

  double rate = _estimate.rate; // as it was last known
  if (_samples.back().hereNs - _samples.front().hereNs >= kLeastSpanNs) {
    double across = 0.0, along = 0.0;
    for (const Sample &sample : _samples) {
      const double weight = weightOf(sample);
      const double x = sample.hereNs - here;
      across += weight * x * x;
      along += weight * x * (sample.aheadNs - ahead);
    }
    // Quick ones all in one place tell nothing of the drift either.
    if (across / weights > kLeastSpanNs * kLeastSpanNs / 16)
      rate = std::clamp(along / across, -kFastestDrift, kFastestDrift);
  }
  _estimate = {here, ahead, rate};
}
