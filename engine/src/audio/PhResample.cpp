#include "audio/PhResample.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace {
// Zero crossings of the sinc on each side, at the output's bandwidth.
constexpr double kZeroCrossings = 16;
// Of the lower Nyquist: a little below it, where the window rolls off.
constexpr double kPassband = 0.95;
// Past this many weights the table is not worth its memory, and a rate pair
// that needs it (one with no common factor to speak of) is worked out per
// output instead.
constexpr size_t kMostWeights = size_t(1) << 18;

// One change of rate. Output n is at input position n * down / up, the
// ratio in lowest terms, so it falls on one of `up` phases between two input
// samples -- and a phase's weights are the same each time it comes round.
// Worked out per output, a sin and a cos per tap cost 22ms for each second of
// a voice going into an Audio Out, on the graph's thread; worked out once per
// phase, they are a table read.
class Filter {
public:
  Filter(int fromRate, int toRate) {
    const int common = std::gcd(fromRate, toRate);
    _up = toRate / common;
    _down = fromRate / common;
    const double scale = std::min(1.0, double(toRate) / fromRate);
    _cutoff = 0.5 * scale * kPassband;
    _half = kZeroCrossings / scale;
    // Every phase's taps lie in [ceil(-half), floor(1 + half)) of its whole
    // sample; outside its own reach a phase's weight is 0.
    _firstTap = static_cast<int>(std::ceil(-_half));
    _width = static_cast<int>(std::floor(1 + _half)) - _firstTap;
    if (size_t(_up) * size_t(_width) > kMostWeights)
      return;
    _weights.resize(size_t(_up) * size_t(_width));
    for (int phase = 0; phase < _up; ++phase) {
      float *weights = _weights.data() + size_t(phase) * size_t(_width);
      double sum = 0;
      for (int i = 0; i < _width; ++i) {
        const double x = double(phase) / _up - (_firstTap + i);
        weights[i] = std::abs(x) <= _half ? static_cast<float>(weight(x)) : 0;
        sum += weights[i];
      }
      for (int i = 0; i < _width; ++i)
        weights[i] = static_cast<float>(weights[i] / sum);
    }
  }

  int up() const { return _up; }
  int down() const { return _down; }
  double half() const { return _half; }

  // The filtered value at whole + phase / up.
  float at(const float *samples, size_t frames, long long whole,
           int phase) const {
    const long long from = whole + _firstTap;
    if (!_weights.empty() && from >= 0 &&
        from + _width <= static_cast<long long>(frames)) {
      const float *weights = _weights.data() + size_t(phase) * size_t(_width);
      const float *taps = samples + from;
      float sum = 0;
      for (int i = 0; i < _width; ++i)
        sum += taps[i] * weights[i];
      return sum;
    }
    return direct(samples, frames, double(whole) + double(phase) / _up);
  }

private:
  int _up = 1;
  int _down = 1;
  double _cutoff = 0;          // cycles per input sample
  double _half = 0;            // half-width, in input samples
  int _firstTap = 0;           // of a phase, from its whole sample
  int _width = 0;              // taps a phase has room for
  std::vector<float> _weights; // _up rows of _width, each summing to 1

  double weight(double x) const {
    const double arg = 2 * _cutoff * x;
    const double sinc =
        arg == 0 ? 1.0
                 : std::sin(std::numbers::pi * arg) / (std::numbers::pi * arg);
    return sinc * 0.5 * (1 + std::cos(std::numbers::pi * x / _half));
  }

  // From the taps that exist -- normalized by them, so the ends keep their
  // level. What the table cannot answer: the ends, and a table not made.
  float direct(const float *samples, size_t frames, double t) const {
    const auto first =
        static_cast<long long>(std::max(0.0, std::ceil(t - _half)));
    const auto last = static_cast<long long>(
        std::min(double(frames) - 1, std::floor(t + _half)));
    double sum = 0;
    double total = 0;
    for (long long k = first; k <= last; ++k) {
      const double w = weight(t - double(k));
      sum += samples[k] * w;
      total += w;
    }
    return total != 0 ? static_cast<float>(sum / total) : 0.0f;
  }
};
} // namespace

struct PhStreamResampler::Filter : ::Filter {
  using ::Filter::Filter;
};

std::vector<float> phResampleMono(const float *samples, size_t frames,
                                  int fromRate, int toRate) {
  if (!samples || frames == 0 || fromRate <= 0 || toRate <= 0)
    return {};
  if (fromRate == toRate)
    return std::vector<float>(samples, samples + frames);
  const Filter filter(fromRate, toRate);
  std::vector<float> out(frames * size_t(filter.up()) / size_t(filter.down()));
  long long whole = 0;
  int phase = 0;
  for (float &sample : out) {
    sample = filter.at(samples, frames, whole, phase);
    phase += filter.down();
    whole += phase / filter.up();
    phase %= filter.up();
  }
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
    : _from(std::max(1, fromRate)), _to(std::max(1, toRate)),
      _filter(std::make_shared<const Filter>(_from, _to)) {}

void PhStreamResampler::push(const float *samples, size_t frames,
                             std::vector<float> &out) {
  if (!samples || frames == 0)
    return;
  if (_from == _to) {
    out.insert(out.end(), samples, samples + frames);
    return;
  }
  _input.insert(_input.end(), samples, samples + frames);
  const Filter &filter = *_filter;
  const auto position = [&] {
    return double(_whole) + double(_phase) / filter.up();
  };
  // An output waits until every tap to its right has arrived.
  while (position() + filter.half() < double(_input.size())) {
    out.push_back(filter.at(_input.data(), _input.size(), _whole, _phase));
    _phase += filter.down();
    _whole += _phase / filter.up();
    _phase %= filter.up();
  }
  // Keep what the next output's left taps reach back to.
  const auto drop =
      static_cast<long long>(std::floor(position() - filter.half())) - 1;
  if (drop > 0) {
    _input.erase(_input.begin(), _input.begin() + drop);
    _whole -= drop;
  }
}

void PhStreamResampler::reset() {
  _input.clear();
  _whole = 0;
  _phase = 0;
}

PhStereoResampler::PhStereoResampler(int toRate) : _to(std::max(1, toRate)) {}

size_t PhStereoResampler::push(const float *interleaved, int frames,
                               int channels, int sampleRate,
                               std::vector<float> &out) {
  out.clear();
  if (!interleaved || frames <= 0 || channels <= 0 || sampleRate <= 0)
    return 0;
  if (_from != sampleRate) {
    _from = sampleRate;
    _resamplers.clear();
    if (sampleRate != _to)
      for (int c = 0; c < 2; ++c)
        _resamplers.emplace_back(sampleRate, _to);
  }
  for (int c = 0; c < 2; ++c) {
    const int source = std::min(c, channels - 1);
    _planar[c].resize(static_cast<size_t>(frames));
    for (int f = 0; f < frames; ++f)
      _planar[c][f] = interleaved[static_cast<size_t>(f) * channels + source];
    _resampled[c].clear();
    if (_resamplers.empty())
      _resampled[c].swap(_planar[c]);
    else
      _resamplers[c].push(_planar[c].data(), _planar[c].size(), _resampled[c]);
  }
  const size_t count = std::min(_resampled[0].size(), _resampled[1].size());
  out.resize(count * 2);
  for (size_t f = 0; f < count; ++f) {
    out[f * 2] = _resampled[0][f];
    out[f * 2 + 1] = _resampled[1][f];
  }
  return count;
}

void PhStereoResampler::reset() {
  for (auto &r : _resamplers)
    r.reset();
}
