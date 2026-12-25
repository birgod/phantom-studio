#include "pianoroll/PhNoteTone.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
constexpr double kSeconds = 0.6;
constexpr double kAttack = 0.004;
constexpr double kDecay = 0.15;
} // namespace

PhNoteTone::PhNoteTone(int number, double velocity, int sampleRate)
    : _turns(440.0 * std::pow(2.0, (number - 69) / 12.0) /
             std::max(1, sampleRate)),
      _sampleRate(std::max(1, sampleRate)),
      _level(0.25 * std::clamp(velocity, 0.0, 1.0)),
      _frames(static_cast<int>(kSeconds * _sampleRate)) {}

int PhNoteTone::read(float *out, int frames, int channels) {
  const int count = std::min(frames, _frames - _frame);
  for (int i = 0; i < count; ++i, ++_frame) {
    const double t = _frame / _sampleRate;
    const double left = (_frames - _frame) / _sampleRate;
    const double level = _level * std::exp(-t / kDecay) *
                         std::min({1.0, t / kAttack, left / kAttack});
    const double at = 2.0 * std::numbers::pi * _phase;
    // An overtone or two, for the low ones to be heard on small speakers.
    const auto value =
        static_cast<float>(level * (std::sin(at) + 0.4 * std::sin(2.0 * at) +
                                    0.15 * std::sin(3.0 * at)));
    for (int c = 0; c < channels; ++c)
      *out++ = value;
    _phase = std::fmod(_phase + _turns, 1.0);
  }
  return count;
}
