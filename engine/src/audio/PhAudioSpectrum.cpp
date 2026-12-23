#include "audio/PhAudioSpectrum.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <numbers>

#include <unsupported/Eigen/FFT>

struct PhAudioSpectrum::Impl {
  Eigen::FFT<double> fft;
  // Hann's, for the length of the last stretch, and what it leaves of a sound.
  std::vector<double> window;
  double windowPower = 0.0;

  std::vector<std::complex<double>> wave;
  std::vector<std::complex<double>> turned;
  // Of all the bins below: up to the lower end of each.
  std::vector<double> powerBelow;

  void prepare(size_t frames) {
    if (window.size() == frames)
      return;
    window.resize(frames);
    windowPower = 0.0;
    for (size_t i = 0; i < frames; ++i) {
      window[i] =
          0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) /
                               static_cast<double>(frames));
      windowPower += window[i] * window[i];
    }
  }

  // The power below a place among the bins, each of which reaches half a bin
  // to both sides.
  double below(double place) const {
    const double at = std::clamp(place + 0.5, 0.0,
                                 static_cast<double>(powerBelow.size() - 1));
    const auto bin = std::min(static_cast<size_t>(at), powerBelow.size() - 2);
    return std::lerp(powerBelow[bin], powerBelow[bin + 1],
                     at - static_cast<double>(bin));
  }
};

PhAudioSpectrum::PhAudioSpectrum() : _impl(std::make_unique<Impl>()) {}
PhAudioSpectrum::~PhAudioSpectrum() = default;

std::vector<double> PhAudioSpectrum::edges(int bands, double lowest,
                                           double highest) {
  bands = std::max(1, bands);
  std::vector<double> ends(static_cast<size_t>(bands) + 1);
  for (int i = 0; i <= bands; ++i)
    ends[static_cast<size_t>(i)] =
        lowest * std::pow(highest / lowest, static_cast<double>(i) / bands);
  return ends;
}

std::vector<double> PhAudioSpectrum::measure(std::span<const float> interleaved,
                                             int channels, int sampleRate,
                                             std::span<const double> edges) {
  std::vector<double> levels(edges.empty() ? 0 : edges.size() - 1, 0.0);
  const size_t frames =
      channels > 0 ? interleaved.size() / static_cast<size_t>(channels) : 0;
  if (levels.empty() || frames < 4 || sampleRate <= 0)
    return levels;

  Impl &s = *_impl;
  s.prepare(frames);
  const size_t size = std::bit_ceil(frames);
  s.powerBelow.assign(size / 2 + 2, 0.0);
  // Two channels at once, as the two parts of a complex number: what they have
  // together at a frequency is in the two bins that are as far from 0.
  for (int c = 0; c < channels; c += 2) {
    const bool pair = c + 1 < channels;
    s.wave.assign(size, {});
    const auto sound = [&](size_t frame, int channel) {
      const float x = interleaved[frame * static_cast<size_t>(channels) +
                                  static_cast<size_t>(channel)];
      return std::isfinite(x) ? static_cast<double>(x) : 0.0;
    };
    for (size_t f = 0; f < frames; ++f)
      s.wave[f] =
          std::complex(sound(f, c), pair ? sound(f, c + 1) : 0.0) * s.window[f];
    s.turned.resize(size);
    s.fft.fwd(s.turned.data(), s.wave.data(), static_cast<int>(size));
    for (size_t bin = 0; bin <= size / 2; ++bin)
      s.powerBelow[bin + 1] += (std::norm(s.turned[bin]) +
                                std::norm(s.turned[(size - bin) % size])) /
                               2.0;
  }
  for (size_t bin = 1; bin < s.powerBelow.size(); ++bin)
    s.powerBelow[bin] += s.powerBelow[bin - 1];

  // Half of a sine is below 0, and half of its square is its power.
  const double whole =
      4.0 / (static_cast<double>(size) * s.windowPower * channels);
  const double perHertz = static_cast<double>(size) / sampleRate;
  for (size_t band = 0; band < levels.size(); ++band)
    levels[band] =
        std::sqrt(whole * std::max(0.0, s.below(edges[band + 1] * perHertz) -
                                            s.below(edges[band] * perHertz)));
  return levels;
}
