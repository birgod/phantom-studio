#include "audio/PhAudioPitch.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <Eigen/Core>

namespace {

// Below this it is as good as the same: the first round that is counts, not
// the best, which may be two rounds.
constexpr float kAlike = 0.12f;

} // namespace

size_t PhAudioPitch::framesFor(double lowest, int sampleRate) {
  // As much as a round is compared with what is a round later.
  return static_cast<size_t>(std::ceil(sampleRate / std::max(1.0, lowest))) *
             2 +
         4;
}

PhAudioPitch::Found PhAudioPitch::find(std::span<const float> mono,
                                       int sampleRate, double lowest,
                                       double highest) {
  if (sampleRate <= 0 || lowest <= 0.0 || highest <= lowest)
    return {};
  const auto longest = static_cast<size_t>(
      std::min(std::ceil(sampleRate / lowest) + 1.0,
               std::max(0.0, (static_cast<double>(mono.size()) - 2.0) / 2.0)));
  const auto shortest =
      static_cast<size_t>(std::max(2.0, std::floor(sampleRate / highest)));
  if (longest <= shortest + 1)
    return {};
  const size_t width = mono.size() - longest - 1;

  using Stretch = Eigen::Map<const Eigen::ArrayXf>;
  const auto stretch = [&](size_t from) {
    return Stretch(mono.data() + from, static_cast<Eigen::Index>(width));
  };
  // The difference at each length of a round, for what it is on the average of
  // all that are shorter: 1 is as unlike as any.
  _differences.assign(longest + 2, 1.0f);
  double sum = 0.0;
  for (size_t round = 1; round <= longest + 1; ++round) {
    const float difference = (stretch(0) - stretch(round)).square().sum();
    if (!std::isfinite(difference))
      return {};
    sum += difference;
    _differences[round] =
        sum > 0.0
            ? static_cast<float>(difference * static_cast<double>(round) / sum)
            : 1.0f;
  }

  size_t best = 0;
  for (size_t round = shortest; round <= longest; ++round) {
    if (_differences[round] < kAlike) {
      best = round;
      while (best < longest && _differences[best + 1] < _differences[best])
        ++best;
      break;
    }
    if (best == 0 || _differences[round] < _differences[best])
      best = round;
  }
  // The lowest place is between the samples.
  const double before = _differences[best - 1];
  const double here = _differences[best];
  const double after = _differences[best + 1];
  const double bend = before - 2.0 * here + after;
  const double aside =
      bend > 0.0 ? std::clamp(0.5 * (before - after) / bend, -0.5, 0.5) : 0.0;
  return {sampleRate / (static_cast<double>(best) + aside),
          std::clamp(1.0 - here, 0.0, 1.0)};
}
