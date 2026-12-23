#include "audio/dsp/PhAudioLoudness.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

constexpr double kQuietest = -70.0; // what is below is no part of a programme

double loudnessOf(double power) {
  return power > 0.0 ? std::max(PhAudioLoudness::kSilence,
                                -0.691 + 10.0 * std::log10(power))
                     : PhAudioLoudness::kSilence;
}

int stepOf(double loudness, int steps) {
  return std::clamp(static_cast<int>(std::floor((loudness - kQuietest) * 10.0)),
                    0, steps - 1);
}
double loudnessAt(int step) { return kQuietest + (step + 0.5) / 10.0; }

const std::vector<double> &powers(int steps) {
  static const std::vector<double> table = [steps] {
    std::vector<double> made;
    for (int i = 0; i < steps; ++i)
      made.push_back(std::pow(10.0, (loudnessAt(i) + 0.691) / 10.0));
    return made;
  }();
  return table;
}

} // namespace

void PhAudioLoudness::prepare(int sampleRate, int channels) {
  const double rate = std::max(1000, sampleRate);
  // The head, which the high notes are louder at, and then how little of the
  // low ones is heard: the two filters of BS.1770, for any sample rate.
  {
    const double k = std::tan(std::numbers::pi * 1681.974450955533 / rate);
    const double q = 0.7071752369554196;
    const double high = std::pow(10.0, 3.999843853973347 / 20.0);
    const double band = std::pow(high, 0.4996667741545416);
    const double a0 = 1.0 + k / q + k * k;
    _shelf = {(high + band * k / q + k * k) / a0, 2.0 * (k * k - high) / a0,
              (high - band * k / q + k * k) / a0, 2.0 * (k * k - 1.0) / a0,
              (1.0 - k / q + k * k) / a0};
  }
  {
    const double k = std::tan(std::numbers::pi * 38.13547087602444 / rate);
    const double q = 0.5003270373238773;
    const double a0 = 1.0 + k / q + k * k;
    _pass = {1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0,
             (1.0 - k / q + k * k) / a0};
  }
  // A quarter, a half and three quarters of the way between two samples.
  for (size_t part = 0; part < _between.size(); ++part) {
    double sum = 0.0;
    std::array<double, 16> weights{};
    for (size_t i = 0; i < weights.size(); ++i) {
      const double x =
          static_cast<double>(i) - 7.0 - static_cast<double>(part + 1) / 4.0;
      const double sinc =
          std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
      const double fade = std::cos(std::numbers::pi * x / 17.0);
      weights[i] = sinc * fade * fade;
      sum += weights[i];
    }
    for (size_t i = 0; i < weights.size(); ++i)
      _between[part][i] = static_cast<float>(weights[i] / sum);
  }
  _tenth = std::max(1, static_cast<int>(std::lround(rate / 10.0)));
  _channels.assign(static_cast<size_t>(std::max(0, channels)), {});
  if (channels == 6) {
    _channels[3].weight = 0.0;
    _channels[4].weight = _channels[5].weight = 1.41;
  }
  powers(kSteps);
  reset();
}

void PhAudioLoudness::reset() {
  for (Channel &channel : _channels) {
    channel.state = {};
    channel.last = {};
  }
  _place = 0;
  _heard = 0;
  _power = 0.0;
  _tenths = {};
  _count = 0;
  _blocks = {};
  _shorts = {};
  _peak = 0.0f;
  _reading = {};
}

bool PhAudioLoudness::process(const float *const *input, int channels,
                              int frames) {
  channels = std::min(channels, static_cast<int>(_channels.size()));
  bool isNew = false;
  for (int f = 0; f < frames; ++f) {
    for (int c = 0; c < channels; ++c) {
      Channel &channel = _channels[static_cast<size_t>(c)];
      const float x = input[c] && std::isfinite(input[c][f]) ? input[c][f] : 0;

      channel.last[_place] = channel.last[_place + 16] = x;
      const float *last = channel.last.data() + _place + 1;
      _peak = std::max(_peak, std::abs(x));
      for (const auto &weights : _between) {
        float between = 0.0f;
        for (size_t i = 0; i < 16; ++i)
          between += last[i] * weights[i];
        _peak = std::max(_peak, std::abs(between));
      }

      auto &s = channel.state;
      const double high = _shelf.b0 * x + s[0];
      s[0] = _shelf.b1 * x - _shelf.a1 * high + s[1];
      s[1] = _shelf.b2 * x - _shelf.a2 * high;
      const double heard = _pass.b0 * high + s[2];
      s[2] = _pass.b1 * high - _pass.a1 * heard + s[3];
      s[3] = _pass.b2 * high - _pass.a2 * heard;
      _power += channel.weight * heard * heard;
    }
    _place = (_place + 1) & 15;
    if (++_heard >= _tenth) {
      endTenth();
      isNew = true;
    }
  }
  return isNew;
}

// The mean of the last so many tenths, those before the beginning being silent.
double PhAudioLoudness::powerOf(size_t tenths) const {
  double sum = 0.0;
  for (size_t i = 1; i <= tenths && i <= _count; ++i)
    sum += _tenths[(_count - i) % _tenths.size()];
  return sum / static_cast<double>(tenths);
}

void PhAudioLoudness::endTenth() {
  _tenths[_count % _tenths.size()] = _power / _heard;
  ++_count;
  _power = 0.0;
  _heard = 0;

  const double momentary = powerOf(4);
  const double shortTerm = powerOf(30);
  _reading.momentary = loudnessOf(momentary);
  _reading.shortTerm = loudnessOf(shortTerm);
  _reading.truePeak =
      std::max(kSilence, 20.0 * std::log10(std::max(1e-6f, _peak)));

  // Every stretch of 0.4 s counts, a tenth after the other, that is no pause:
  // not silent, and not 10 LU below the rest.
  if (_count >= 4 && _reading.momentary > kQuietest)
    ++_blocks[static_cast<size_t>(stepOf(_reading.momentary, kSteps))];
  if (_count >= 30 && _reading.shortTerm > kQuietest)
    ++_shorts[static_cast<size_t>(stepOf(_reading.shortTerm, kSteps))];
  const std::vector<double> &power = powers(kSteps);
  const auto meanFrom = [&](const Histogram &histogram, int from) {
    double sum = 0.0;
    double count = 0.0;
    for (auto i = static_cast<size_t>(from); i < histogram.size(); ++i) {
      sum += power[i] * histogram[i];
      count += histogram[i];
    }
    return count > 0.0 ? loudnessOf(sum / count) : kSilence;
  };
  const double all = meanFrom(_blocks, 0);
  _reading.integrated =
      all > kSilence ? meanFrom(_blocks, stepOf(all - 10.0, kSteps)) : kSilence;

  // From the tenth part of the quietest to the twentieth of the loudest, of
  // what is not 20 LU below the rest.
  const double most = meanFrom(_shorts, 0);
  if (most <= kSilence)
    return;
  const auto from = static_cast<size_t>(stepOf(most - 20.0, kSteps));
  double count = 0.0;
  for (size_t i = from; i < _shorts.size(); ++i)
    count += _shorts[i];
  const auto placeOf = [&](double part) {
    double before = 0.0;
    for (size_t i = from; i < _shorts.size(); ++i) {
      before += _shorts[i];
      if (before > part * (count - 1.0))
        return loudnessAt(static_cast<int>(i));
    }
    return loudnessAt(kSteps - 1);
  };
  _reading.range = placeOf(0.95) - placeOf(0.10);
}
