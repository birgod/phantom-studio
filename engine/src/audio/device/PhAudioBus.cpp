#include "PhAudioBus.hpp"
#include "PhAudioChain.hpp"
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

void PhAudioTap::write(const float *frames, int frameCount) {
  if (!frames || frameCount <= 0)
    return;
  const size_t channels = static_cast<size_t>(_channels);
  const size_t write = _writePos.load(std::memory_order_relaxed);
  const size_t read = _readPos.load(std::memory_order_acquire);

  size_t count = static_cast<size_t>(frameCount);
  if (count > _frames)
    // A block bigger than the whole ring: only its tail could survive anyway.
    frames += (count - _frames) * channels, count = _frames;

  for (size_t f = 0; f < count; ++f) {
    const size_t slot = ((write + f) % _frames) * channels;
    for (size_t c = 0; c < channels; ++c)
      _ring[slot + c] = frames[f * channels + c];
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

// ── PhAudioBus ──────────────────────────────────────────────────────────────

PhAudioBus::PhAudioBus(std::string name) : _name(std::move(name)) {}

PhAudioBus::~PhAudioBus() = default;

void PhAudioBus::setChain(std::unique_ptr<PhAudioChain> chain) {
  _chain = std::move(chain);
}

void PhAudioBus::addSource(PhAudioSource *source) {
  if (source && std::find(_sources.begin(), _sources.end(), source) ==
                    _sources.end())
    _sources.push_back(source);
}

void PhAudioBus::removeSource(PhAudioSource *source) {
  std::erase(_sources, source);
}

void PhAudioBus::addTap(PhAudioTap *tap) {
  if (tap && std::find(_taps.begin(), _taps.end(), tap) == _taps.end())
    _taps.push_back(tap);
}

void PhAudioBus::removeTap(PhAudioTap *tap) { std::erase(_taps, tap); }
