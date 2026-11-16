#include "audio/device/PhAudioBus.hpp"

#include "audio/dsp/PhAudioChain.hpp"

#include <algorithm>
#include <cmath>

// ── PhAudioTap ──────────────────────────────────────────────────────────────

PhAudioTap::PhAudioTap(int sampleRate, int channels, double seconds)
    : _sampleRate(sampleRate > 0 ? sampleRate : 48000),
      _channels(channels > 0 ? channels : 2) {
  const double span = seconds > 0.0 ? seconds : 0.5;
  _frames = static_cast<size_t>(span * _sampleRate);
  if (_frames < 1)
    _frames = 1;
  _ring.assign(_frames * static_cast<size_t>(_channels), 0.0f);
}

void PhAudioTap::write(const float *frames, int frameCount, int channels) {
  if (!frames || frameCount <= 0 || channels <= 0)
    return;
  const size_t own = static_cast<size_t>(_channels);
  const size_t given = static_cast<size_t>(channels);
  const size_t shared = std::min(own, given);
  const size_t write = _writePos.load(std::memory_order_relaxed);
  const size_t read = _readPos.load(std::memory_order_acquire);

  size_t count = static_cast<size_t>(frameCount);
  if (count > _frames)
    // A block bigger than the whole ring: only its tail could survive anyway.
    frames += (count - _frames) * given, count = _frames;

  for (size_t f = 0; f < count; ++f) {
    const size_t slot = ((write + f) % _frames) * own;
    for (size_t c = 0; c < shared; ++c)
      _ring[slot + c] = frames[f * given + c];
    for (size_t c = shared; c < own; ++c)
      _ring[slot + c] = 0.0f;
  }

  const size_t next = write + count;
  _writePos.store(next, std::memory_order_release);
  // Overrun: the consumer is behind, so the oldest audio is gone. Moving its
  // read position is the only alternative to blocking the audio thread, and a
  // blocked audio thread is a dropout for everybody.
  if (next - read > _frames)
    _readPos.store(next - _frames, std::memory_order_release);
}

int PhAudioTap::read(float *out, int frameCount) {
  if (!out || frameCount <= 0)
    return 0;
  const size_t channels = static_cast<size_t>(_channels);
  const size_t read = _readPos.load(std::memory_order_relaxed);
  const size_t write = _writePos.load(std::memory_order_acquire);

  const size_t have = write - read;
  const size_t count = std::min(have, static_cast<size_t>(frameCount));
  for (size_t f = 0; f < count; ++f) {
    const size_t slot = ((read + f) % _frames) * channels;
    for (size_t c = 0; c < channels; ++c)
      out[f * channels + c] = _ring[slot + c];
  }
  _readPos.store(read + count, std::memory_order_release);
  return static_cast<int>(count);
}

int PhAudioTap::available() const {
  const size_t write = _writePos.load(std::memory_order_acquire);
  const size_t read = _readPos.load(std::memory_order_relaxed);
  return static_cast<int>(write - read);
}

// ── PhAudioMeter ────────────────────────────────────────────────────────────

void PhAudioMeter::measure(const float *frames, int frameCount, int channels,
                           int sampleRate) {
  if (!frames || frameCount <= 0 || channels <= 0)
    return;
  // Down to a tenth in a third of a second: slow enough to read, fast enough
  // that a channel that has gone quiet looks quiet.
  const float fall = std::pow(
      0.1f,
      static_cast<float>(frameCount) /
          (0.3f * static_cast<float>(sampleRate > 0 ? sampleRate : 48000)));
  const int metered = std::min(channels, kMaxChannels);
  for (int c = 0; c < metered; ++c) {
    float peak = 0.0f;
    for (int f = 0; f < frameCount; ++f)
      peak = std::max(peak, std::abs(frames[f * channels + c]));
    const float held = _peak[c].load(std::memory_order_relaxed) * fall;
    _peak[c].store(std::max(peak, held), std::memory_order_relaxed);
  }
}

std::vector<float> PhAudioMeter::levels(int channels) const {
  std::vector<float> out(
      static_cast<size_t>(std::clamp(channels, 0, kMaxChannels)), 0.0f);
  for (size_t c = 0; c < out.size(); ++c)
    out[c] = _peak[c].load(std::memory_order_relaxed);
  return out;
}

void PhAudioMeter::clear() {
  for (auto &peak : _peak)
    peak.store(0.0f, std::memory_order_relaxed);
}

// ── PhAudioBus ──────────────────────────────────────────────────────────────

PhAudioBus::PhAudioBus(std::string name) : _name(std::move(name)) {}

PhAudioBus::~PhAudioBus() = default;

void PhAudioBus::setChain(std::unique_ptr<PhAudioChain> chain) {
  _chain = std::move(chain);
}
