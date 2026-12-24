#include "audio/PhAudioOnsets.hpp"

#include <algorithm>

void PhAudioOnsets::reset() {
  _rise.reset();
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
    reset();
  }
  _rise.listen(mono, sampleRate, [&](double rise) {
    // What it has been rising by: noise and a held chord flutter all the time.
    const size_t there = std::min(_count, _rises.size());
    double usual = 0.0;
    for (size_t i = 0; i < there; ++i)
      usual += _rises[i];
    usual = there > 0 ? usual / static_cast<double>(there) : 0.0;
    _rises[_count++ % _rises.size()] = rise;

    _since += static_cast<double>(PhAudioRise::step(sampleRate)) / sampleRate;
    const double needed =
        usual * 1.5 + 0.005 + 0.12 * (1.0 - std::clamp(sensitivity, 0.0, 1.0));
    // One goes on rising for as long as it takes to come into the window.
    if (rise > needed && rise > _last && _since >= gap) {
      _since = 0.0;
      begin(std::clamp(rise / 0.6, 0.0, 1.0));
    }
    _last = rise;
  });
}
