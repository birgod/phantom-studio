#include "PhAudioInputBridge.hpp"
#include "PhAudioServer.hpp"
#include "PhLog.hpp"
#include <algorithm>
#include <atomic>
#include <vector>

namespace {

// How hard to chase the target fill, and how far the read rate may stray.
// The ceiling is what keeps the correction inaudible: 0.5% is about 8 cents,
// and it only ever sits there while recovering from a stall.
constexpr double kChaseGain = 0.05;
constexpr double kMaxRatioDeviation = 0.005;
constexpr double kRingSeconds = 1.0;

// Single producer (capture thread), single consumer (output thread). Positions
// count samples and never wrap, so full and empty are not the same state and
// neither side needs a lock.
class SpscRing {
private:
  std::vector<float> _data;
  std::atomic<uint64_t> _write{0};
  std::atomic<uint64_t> _read{0};

public:
  void reset(size_t capacity) {
    _data.assign(capacity, 0.0f);
    _write.store(0, std::memory_order_relaxed);
    _read.store(0, std::memory_order_relaxed);
  }

  size_t capacity() const { return _data.size(); }

  uint64_t fill() const {
    return _write.load(std::memory_order_acquire) -
           _read.load(std::memory_order_acquire);
  }

  // Producer. Returns how many samples were stored; the rest had nowhere to go.
  size_t write(const float *src, size_t samples) {
    const uint64_t w = _write.load(std::memory_order_relaxed);
    const uint64_t r = _read.load(std::memory_order_acquire);
    const size_t space = _data.size() - static_cast<size_t>(w - r);
    const size_t n = std::min(samples, space);
    for (size_t i = 0; i < n; ++i)
      _data[(w + i) % _data.size()] = src[i];
    _write.store(w + n, std::memory_order_release);
    return n;
  }

  // Consumer. Peeking is safe because only the consumer moves the read
  // position, which is what lets the interpolator look one frame ahead.
  float peek(size_t offset) const {
    const uint64_t r = _read.load(std::memory_order_relaxed);
    return _data[(r + offset) % _data.size()];
  }

  void drop(size_t samples) {
    _read.store(_read.load(std::memory_order_relaxed) + samples,
                std::memory_order_release);
  }
};

} // namespace

struct PhAudioInputBridge::Impl {
  PhAudioServer *server = nullptr;
  std::unique_ptr<PhAudioDevice> device;
  PhAudioFormat format;

  SpscRing ring;
  std::atomic<uint64_t> overrun{0};

  double targetLatency = 0.02; // seconds
  bool primed = false;         // has the ring reached the target once
  std::atomic<double> ratio{1.0};
  double phase = 0.0; // fractional position between two input frames

  std::vector<float> frame; // one interpolated frame, output thread only

  size_t targetFillSamples() const {
    return static_cast<size_t>(targetLatency * format.sampleRate) *
           static_cast<size_t>(format.channels);
  }
};

PhAudioInputBridge::PhAudioInputBridge() : _impl(std::make_unique<Impl>()) {}

PhAudioInputBridge::~PhAudioInputBridge() { close(); }

bool PhAudioInputBridge::open(PhAudioServer &server,
                              const std::string &deviceId) {
  if (_impl->device)
    return true;

  _impl->format = server.format();
  _impl->ring.reset(
      static_cast<size_t>(kRingSeconds * _impl->format.sampleRate) *
      static_cast<size_t>(_impl->format.channels));
  _impl->frame.assign(static_cast<size_t>(_impl->format.channels), 0.0f);
  _impl->phase = 0.0;
  _impl->primed = false;
  _impl->ratio.store(1.0);
  _impl->overrun.store(0);

  PhAudioDeviceDesc desc;
  desc.direction = PhAudioDirection::Capture;
  desc.format = _impl->format;
  desc.deviceId = deviceId;
  desc.callback = this;

  _impl->device = server.openDevice(desc);
  if (!_impl->device) {
    PH_LOG_WARN("PhAudioInputBridge: no recording device");
    return false;
  }
  _impl->format = _impl->device->format();

  _impl->server = &server;
  server.addSource(this);
  return true;
}

void PhAudioInputBridge::close() {
  // Unregister before dropping the device: the output thread must stop reading
  // the ring before the capture thread stops filling it.
  if (_impl->server)
    _impl->server->removeSource(this);
  _impl->server = nullptr;
  _impl->device.reset();
}

bool PhAudioInputBridge::isOpen() const { return _impl->device != nullptr; }

PhAudioDevice *PhAudioInputBridge::getInputDevice() const {
  return _impl->device.get();
}

double PhAudioInputBridge::latency() const {
  const int rate = _impl->format.sampleRate;
  const int channels = _impl->format.channels;
  if (rate <= 0 || channels <= 0)
    return 0.0;
  return static_cast<double>(_impl->ring.fill()) / channels / rate;
}

void PhAudioInputBridge::setTargetLatency(double seconds) {
  _impl->targetLatency = std::max(0.001, seconds);
}

double PhAudioInputBridge::targetLatency() const {
  return _impl->targetLatency;
}

double PhAudioInputBridge::readRatio() const { return _impl->ratio.load(); }

uint64_t PhAudioInputBridge::overrunFrames() const {
  return _impl->overrun.load();
}

void PhAudioInputBridge::processAudio(const float *input, float * /*output*/,
                                      int frames, int channels) {
  // The ring is read at the width open() recorded once the device answered.
  // Blocks that arrive before that, at a width the reader does not expect yet,
  // are dropped rather than stored as frames of the wrong shape.
  if (!input || frames <= 0 || channels != _impl->format.channels)
    return;
  const size_t samples = static_cast<size_t>(frames) * _impl->format.channels;
  const size_t stored = _impl->ring.write(input, samples);
  if (stored < samples)
    _impl->overrun.fetch_add((samples - stored) / _impl->format.channels);
}

int PhAudioInputBridge::read(float *out, int frames, int channels) {
  const int inChannels = _impl->format.channels;
  if (!out || frames <= 0 || inChannels <= 0)
    return 0;

  // Stay silent until the ring has reached the target once. Reading from an
  // empty ring would leave every session starting underrun, with only a 0.5%
  // correction to climb out of it -- tens of seconds at the wrong latency for
  // the sake of the first few milliseconds. An underrun re-primes for the same
  // reason: the buffer is what absorbs the next one.
  const size_t target = _impl->targetFillSamples();
  if (!_impl->primed) {
    if (_impl->ring.fill() < target)
      return 0;
    _impl->primed = true;
  }

  // Chase the target fill. Doing it once per block rather than per sample is
  // deliberate: the thing being corrected drifts over minutes.
  if (target > 0) {
    const double error = (static_cast<double>(_impl->ring.fill()) -
                          static_cast<double>(target)) /
                         static_cast<double>(target);
    _impl->ratio.store(std::clamp(1.0 + kChaseGain * error,
                                  1.0 - kMaxRatioDeviation,
                                  1.0 + kMaxRatioDeviation));
  }
  const double ratio = _impl->ratio.load();

  int produced = 0;
  for (int f = 0; f < frames; ++f) {
    // Two frames are needed to interpolate between, so one is never enough.
    if (_impl->ring.fill() < static_cast<uint64_t>(inChannels) * 2) {
      _impl->primed = false;
      break;
    }

    for (int c = 0; c < inChannels; ++c) {
      const float a = _impl->ring.peek(static_cast<size_t>(c));
      const float b = _impl->ring.peek(static_cast<size_t>(inChannels + c));
      _impl->frame[c] = static_cast<float>(a + (b - a) * _impl->phase);
    }
    phMapAudioChannels(_impl->frame.data(), inChannels,
                       out + static_cast<size_t>(f) * channels, channels, 1);

    _impl->phase += ratio;
    while (_impl->phase >= 1.0) {
      _impl->ring.drop(static_cast<size_t>(inChannels));
      _impl->phase -= 1.0;
    }
    ++produced;
  }
  return produced;
}
