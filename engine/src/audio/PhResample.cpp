#include "PhResample.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
// Zero crossings of the sinc on each side, at the output's bandwidth.
constexpr double kZeroCrossings = 16;
// Of the lower Nyquist: a little below it, where the window rolls off.
constexpr double kPassband = 0.95;

struct Kernel {
  double step;
  double cutoff; // cycles per input sample
  double half;   // half-width, in input samples
};

Kernel kernelFor(int fromRate, int toRate) {
  const double scale = std::min(1.0, double(toRate) / fromRate);
  return {double(fromRate) / toRate, 0.5 * scale * kPassband,
          kZeroCrossings / scale};
}

// The filtered value at input position t, from the taps that exist --
// normalized by them, so the ends keep their level.
float sampleAt(const float *samples, size_t frames, double t,
               const Kernel &kernel) {
  const auto first =
      static_cast<long long>(std::max(0.0, std::ceil(t - kernel.half)));
  const auto last = static_cast<long long>(
      std::min(double(frames) - 1, std::floor(t + kernel.half)));
  double sum = 0;
  double weight = 0;
  for (long long k = first; k <= last; ++k) {
    const double x = t - double(k);
    const double arg = 2 * kernel.cutoff * x;
    const double sinc =
        arg == 0 ? 1.0
                 : std::sin(std::numbers::pi * arg) / (std::numbers::pi * arg);
    const double w =
        sinc * 0.5 * (1 + std::cos(std::numbers::pi * x / kernel.half));
    sum += samples[k] * w;
    weight += w;
  }
  return weight != 0 ? static_cast<float>(sum / weight) : 0.0f;
}
} // namespace

std::vector<float> phResampleMono(const float *samples, size_t frames,
                                  int fromRate, int toRate) {
  if (!samples || frames == 0 || fromRate <= 0 || toRate <= 0)
    return {};
  if (fromRate == toRate)
    return std::vector<float>(samples, samples + frames);
  const Kernel kernel = kernelFor(fromRate, toRate);
  std::vector<float> out(static_cast<size_t>(std::floor(frames / kernel.step)));
  for (size_t n = 0; n < out.size(); ++n)
    out[n] = sampleAt(samples, frames, n * kernel.step, kernel);
  return out;
}

std::vector<float> phResample(const float *samples, size_t frames, int channels,
                              int fromRate, int toRate) {
  if (channels <= 1)
    return phResampleMono(samples, frames, fromRate, toRate);
  if (!samples || frames == 0)
    return {};
  std::vector<float> out;
  std::vector<float> channel(frames);
  for (int c = 0; c < channels; ++c) {
    for (size_t f = 0; f < frames; ++f)
      channel[f] = samples[f * channels + c];
    const auto resampled =
        phResampleMono(channel.data(), frames, fromRate, toRate);
    if (out.empty())
      out.resize(resampled.size() * channels);
    for (size_t f = 0; f < resampled.size(); ++f)
      out[f * channels + c] = resampled[f];
  }
  return out;
}

PhStreamResampler::PhStreamResampler(int fromRate, int toRate)
    : _from(std::max(1, fromRate)), _to(std::max(1, toRate)) {
  const Kernel kernel = kernelFor(_from, _to);
  _step = kernel.step;
  _cutoff = kernel.cutoff;
  _half = kernel.half;
}

void PhStreamResampler::push(const float *samples, size_t frames,
                             std::vector<float> &out) {
  if (!samples || frames == 0)
    return;
  if (_from == _to) {
    out.insert(out.end(), samples, samples + frames);
    return;
  }
  _input.insert(_input.end(), samples, samples + frames);
  const Kernel kernel{_step, _cutoff, _half};
  // An output waits until every tap to its right has arrived.
  while (_position + _half < double(_input.size())) {
    out.push_back(sampleAt(_input.data(), _input.size(), _position, kernel));
    _position += _step;
  }
  // Keep what the next output's left taps reach back to.
  const auto drop = static_cast<long long>(std::floor(_position - _half)) - 1;
  if (drop > 0) {
    _input.erase(_input.begin(), _input.begin() + drop);
    _position -= double(drop);
  }
}

void PhStreamResampler::reset() {
  _input.clear();
  _position = 0;
}
