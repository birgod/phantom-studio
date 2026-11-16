#include "audio/dsp/PhAudioClockBridge.hpp"

#include <algorithm>

namespace {

// How hard to chase the target fill, and how far the read rate may stray.
// The ceiling is what keeps the correction inaudible: 0.5% is about 8 cents,
// and it only ever sits there while recovering from a stall.
constexpr double kChaseGain = 0.05;
constexpr double kMaxRatioDeviation = 0.005;
constexpr double kRingSeconds = 1.0;

} // namespace

void PhAudioClockBridge::reset(int sampleRate, int channels,
                               double targetLatency) {
  _sampleRate = std::max(1, sampleRate);
  _channels = std::max(1, channels);
  _ring.assign(static_cast<size_t>(kRingSeconds * _sampleRate) *
                   static_cast<size_t>(_channels),
               0.0f);
  _write.store(0);
  _read.store(0);
  _overrun.store(0);
  _ratio.store(1.0);
  _primed = false;
  _phase = 0.0;
  setTargetLatency(targetLatency);
}

void PhAudioClockBridge::setTargetLatency(double seconds) {
  // No more than half the ring: a target the ring cannot hold is never reached,
  // and a reader waiting for it never starts.
  _targetLatency.store(std::clamp(seconds, 0.001, kRingSeconds * 0.5));
}

double PhAudioClockBridge::latency() const {
  return static_cast<double>(fill()) / _channels / _sampleRate;
}

int PhAudioClockBridge::write(const float *frames, int frameCount) {
  if (!frames || frameCount <= 0 || _ring.empty())
    return 0;
  const size_t samples = static_cast<size_t>(frameCount) * _channels;
  const uint64_t w = _write.load(std::memory_order_relaxed);
  const uint64_t r = _read.load(std::memory_order_acquire);
  const size_t space = _ring.size() - static_cast<size_t>(w - r);
  // Whole frames only: half a frame stored would shift every channel after it.
  const size_t stored = std::min(samples, space) / _channels * _channels;
  for (size_t i = 0; i < stored; ++i)
    _ring[(w + i) % _ring.size()] = frames[i];
  _write.store(w + stored, std::memory_order_release);
  if (stored < samples)
    _overrun.fetch_add((samples - stored) / _channels);
  return static_cast<int>(stored / _channels);
}

int PhAudioClockBridge::read(float *out, int frameCount) {
  if (!out || frameCount <= 0 || _ring.empty())
    return 0;
  const size_t channels = static_cast<size_t>(_channels);

  // Stay silent until the ring has reached the target once. Reading from an
  // empty ring would leave every session starting underrun, with only a 0.5%
  // correction to climb out of it -- tens of seconds at the wrong latency for
  // the sake of the first few milliseconds. An underrun re-primes for the same
  // reason: the buffer is what absorbs the next one.
  const size_t target =
      static_cast<size_t>(_targetLatency.load() * _sampleRate) * channels;
  if (!_primed) {
    if (fill() < target)
      return 0;
    _primed = true;
  }

  // Chase the target fill. Doing it once per block rather than per sample is
  // deliberate: the thing being corrected drifts over minutes.
  if (target > 0) {
    const double error =
        (static_cast<double>(fill()) - static_cast<double>(target)) /
        static_cast<double>(target);
    _ratio.store(std::clamp(1.0 + kChaseGain * error, 1.0 - kMaxRatioDeviation,
                            1.0 + kMaxRatioDeviation));
  }
  const double ratio = _ratio.load();

  int produced = 0;
  for (int f = 0; f < frameCount; ++f) {
    // Two frames are needed to interpolate between, so one is never enough.
    if (fill() < channels * 2) {
      _primed = false;
      break;
    }
    float *frame = out + static_cast<size_t>(f) * channels;
    for (size_t c = 0; c < channels; ++c) {
      const float a = peek(c);
      const float b = peek(channels + c);
      frame[c] = static_cast<float>(a + (b - a) * _phase);
    }

    _phase += ratio;
    while (_phase >= 1.0) {
      _read.store(_read.load(std::memory_order_relaxed) + channels,
                  std::memory_order_release);
      _phase -= 1.0;
    }
    ++produced;
  }
  return produced;
}

void PhAudioClockBridge::drain() {
  _read.store(_write.load(std::memory_order_acquire),
              std::memory_order_release);
  _primed = false;
  _phase = 0.0;
  _ratio.store(1.0);
}
