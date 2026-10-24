#include "PhResample.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace {
// Zero crossings of the sinc on each side, at the output's bandwidth.
constexpr double kZeroCrossings = 16;
// Of the lower Nyquist: a little below it, where the window rolls off.
constexpr double kPassband = 0.95;
} // namespace

std::vector<float> phResampleMono(const float *samples, size_t frames,
                                  int fromRate, int toRate) {
  if (!samples || frames == 0 || fromRate <= 0 || toRate <= 0)
    return {};
  if (fromRate == toRate)
    return std::vector<float>(samples, samples + frames);

  const double step = double(fromRate) / toRate; // input samples per output
  const double scale = std::min(1.0, double(toRate) / fromRate);
  const double cutoff = 0.5 * scale * kPassband; // cycles per input sample
  const double half = kZeroCrossings / scale;    // kernel half-width
  const auto outFrames = static_cast<size_t>(std::floor(frames / step));

  std::vector<float> out(outFrames);
  for (size_t n = 0; n < outFrames; ++n) {
    const double t = n * step;
    const auto first =
        static_cast<long long>(std::max(0.0, std::ceil(t - half)));
    const auto last = static_cast<long long>(
        std::min(double(frames - 1), std::floor(t + half)));
    double sum = 0;
    double weight = 0;
    for (long long k = first; k <= last; ++k) {
      const double x = t - double(k);
      const double arg = 2 * cutoff * x;
      const double sinc = arg == 0 ? 1.0
                                   : std::sin(std::numbers::pi * arg) /
                                         (std::numbers::pi * arg);
      const double window =
          0.5 * (1 + std::cos(std::numbers::pi * x / half)); // Hann
      const double w = sinc * window;
      sum += samples[k] * w;
      weight += w;
    }
    // Normalized by the taps it had, so the ends keep their level.
    out[n] = weight != 0 ? static_cast<float>(sum / weight) : 0.0f;
  }
  return out;
}
