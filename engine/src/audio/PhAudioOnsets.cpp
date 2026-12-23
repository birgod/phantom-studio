#include "audio/PhAudioOnsets.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr size_t kWindow = 1024;
constexpr size_t kHop = 256;
constexpr int kBands = 32;
constexpr double kFloor = -70.0; // dB, what is as quiet as this is silent

} // namespace

void PhAudioOnsets::reset() {
  _heard.assign(kWindow - kHop, 0.0f);
  _before.assign(kBands, 0.0);
  _rises.fill(0.0);
  _count = 0;
  _last = 0.0;
  _since = 1e9;
}

void PhAudioOnsets::listen(std::span<const float> mono, int sampleRate,
                           const std::function<void(double)> &begin) {
  if (sampleRate <= 0)
    return;
  if (_sampleRate != sampleRate) {
    _sampleRate = sampleRate;
    _edges = PhAudioSpectrum::edges(kBands, 40.0,
                                    std::min(16000.0, sampleRate * 0.45));
    reset();
  }
  _heard.insert(_heard.end(), mono.begin(), mono.end());

  size_t at = 0;
  for (; at + kWindow <= _heard.size(); at += kHop) {
    const std::vector<double> levels = _spectrum.measure(
        std::span(_heard).subspan(at, kWindow), 1, sampleRate, _edges);
    double rise = 0.0;
    for (size_t band = 0; band < levels.size(); ++band) {
      const double loud =
          levels[band] > 0.0
              ? std::clamp(1.0 - 20.0 * std::log10(levels[band]) / kFloor, 0.0,
                           1.0)
              : 0.0;
      rise += std::max(0.0, loud - _before[band]);
      _before[band] = loud;
    }
    rise /= kBands;

    // What it has been rising by: noise and a held chord flutter all the time.
    const size_t there = std::min(_count, _rises.size());
    double usual = 0.0;
    for (size_t i = 0; i < there; ++i)
      usual += _rises[i];
    usual = there > 0 ? usual / static_cast<double>(there) : 0.0;
    _rises[_count++ % _rises.size()] = rise;

    _since += static_cast<double>(kHop) / sampleRate;
    const double needed =
        usual * 1.5 + 0.005 + 0.12 * (1.0 - std::clamp(sensitivity, 0.0, 1.0));
    // One goes on rising for as long as it takes to come into the window.
    if (rise > needed && rise > _last && _since >= gap) {
      _since = 0.0;
      begin(std::clamp(rise / 0.6, 0.0, 1.0));
    }
    _last = rise;
  }
  _heard.erase(_heard.begin(),
               _heard.begin() + static_cast<std::ptrdiff_t>(at));
}
