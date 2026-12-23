#include "audio/dsp/PhAudioCrossover.hpp"

#include <algorithm>
#include <numbers>

void PhAudioCrossover::prepare(int channels, int bands, int sampleRate) {
  _bands = std::clamp(bands, 1, kMostBands);
  _channels = std::max(0, channels);
  _sampleRate = std::max(1, sampleRate);
  const auto corners = static_cast<size_t>(_bands - 1);
  _corners.assign(corners, {});
  _states.assign(corners * static_cast<size_t>(_channels), {});
}

void PhAudioCrossover::reset() { std::ranges::fill(_states, State{}); }

void PhAudioCrossover::takeOver(PhAudioCrossover &previous) {
  if (previous._bands == _bands && previous._channels == _channels)
    _states.swap(previous._states);
}

void PhAudioCrossover::setCorners(std::span<const double> frequencies) {
  double least = 1.0;
  for (size_t i = 0; i < std::min(frequencies.size(), _corners.size()); ++i) {
    least = std::max(least, frequencies[i]);
    Corner &corner = _corners[i];
    if (corner.frequency == least)
      continue;
    corner.frequency = least;
    // Two of these after each other are the fourth-order one, and a low and a
    // high of those added up are the all-pass.
    constexpr double kQ = std::numbers::sqrt2 / 2.0;
    using Type = PhAudioFilterType;
    const auto design = [&](Type type) {
      return PhAudioBiquad::design(type, least, kQ, 0.0, _sampleRate);
    };
    corner.low = design(Type::LowPass);
    corner.high = design(Type::HighPass);
    corner.turn = design(Type::AllPass);
  }
}

void PhAudioCrossover::split(int channel, double x, double *parts) {
  const size_t corners = _corners.size();
  State *states = _states.data() + static_cast<size_t>(channel) * corners;
  double rest = x;
  for (size_t i = 0; i < corners; ++i) {
    const Corner &corner = _corners[i];
    State &s = states[i];
    for (size_t below = 0; below < i; ++below)
      parts[below] = corner.turn.run(s.turn[below], parts[below]);
    parts[i] = corner.low.run(s.low[1], corner.low.run(s.low[0], rest));
    rest = corner.high.run(s.high[1], corner.high.run(s.high[0], rest));
  }
  parts[corners] = rest;
}
