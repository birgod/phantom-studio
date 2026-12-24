#include "audio/PhAudioRise.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>

namespace {

constexpr int kBands = 32;
constexpr double kFloor = -70.0; // dB, what is as quiet as this is silent
constexpr int kSteps = 4;        // in a window

// 1024 at 44.1 and 48 kHz, and about as long at any other rate.
size_t windowFor(int sampleRate) {
  return std::bit_ceil(static_cast<size_t>(std::max(sampleRate, 1000)) / 50);
}

} // namespace

int PhAudioRise::step(int sampleRate) {
  return static_cast<int>(windowFor(sampleRate)) / kSteps;
}

void PhAudioRise::reset() {
  const size_t window = windowFor(_sampleRate);
  _heard.assign(window - window / kSteps, 0.0f);
  _before.assign(kBands, 0.0);
}

void PhAudioRise::listen(std::span<const float> mono, int sampleRate,
                         const std::function<void(double)> &rise) {
  if (sampleRate <= 0)
    return;
  if (_sampleRate != sampleRate) {
    _sampleRate = sampleRate;
    _edges = PhAudioSpectrum::edges(kBands, 40.0,
                                    std::min(16000.0, sampleRate * 0.45));
    reset();
  }
  _heard.insert(_heard.end(), mono.begin(), mono.end());

  const size_t window = windowFor(sampleRate);
  size_t at = 0;
  for (; at + window <= _heard.size(); at += window / kSteps) {
    const std::vector<double> levels = _spectrum.measure(
        std::span(_heard).subspan(at, window), 1, sampleRate, _edges);
    double risen = 0.0;
    for (size_t band = 0; band < levels.size(); ++band) {
      const double loud =
          levels[band] > 0.0
              ? std::clamp(1.0 - 20.0 * std::log10(levels[band]) / kFloor, 0.0,
                           1.0)
              : 0.0;
      risen += std::max(0.0, loud - _before[band]);
      _before[band] = loud;
    }
    rise(risen / kBands);
  }
  _heard.erase(_heard.begin(),
               _heard.begin() + static_cast<std::ptrdiff_t>(at));
}
