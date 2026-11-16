#include "audio/PhAudioQueueSource.hpp"

#include <algorithm>

PhAudioQueueSource::PhAudioQueueSource(int channels, size_t capacityFrames)
    : _channels(std::max(1, channels)),
      _capacity(std::max<size_t>(1, capacityFrames)),
      _ring(_capacity * static_cast<size_t>(_channels), 0.0f) {}

size_t PhAudioQueueSource::write(const float *frames, size_t count) {
  if (!frames || count == 0)
    return 0;
  const uint64_t written = _written.load(std::memory_order_relaxed);
  const uint64_t read = _read.load(std::memory_order_acquire);
  const size_t room = _capacity - static_cast<size_t>(written - read);
  const size_t n = std::min(count, room);
  for (size_t f = 0; f < n; ++f) {
    const size_t slot = static_cast<size_t>((written + f) % _capacity);
    std::copy_n(frames + f * _channels, _channels,
                _ring.data() + slot * _channels);
  }
  _written.store(written + n, std::memory_order_release);
  return n;
}

void PhAudioQueueSource::clear() {
  _clearTo.store(_written.load(std::memory_order_relaxed),
                 std::memory_order_release);
}

size_t PhAudioQueueSource::queuedFrames() const {
  const uint64_t written = _written.load(std::memory_order_relaxed);
  const uint64_t from = std::max(_read.load(std::memory_order_acquire),
                                 _clearTo.load(std::memory_order_relaxed));
  return written > from ? static_cast<size_t>(written - from) : 0;
}

int PhAudioQueueSource::read(float *out, int frames, int channels) {
  const uint64_t written = _written.load(std::memory_order_acquire);
  uint64_t read = std::max(_read.load(std::memory_order_relaxed),
                           _clearTo.load(std::memory_order_acquire));
  read = std::min(read, written);
  const int n = static_cast<int>(std::min<uint64_t>(
      static_cast<uint64_t>(std::max(frames, 0)), written - read));
  for (int f = 0; f < n; ++f) {
    const size_t slot = static_cast<size_t>((read + f) % _capacity);
    phMapAudioChannels(_ring.data() + slot * _channels, _channels,
                       out + static_cast<size_t>(f) * channels, channels, 1);
  }
  _read.store(read + n, std::memory_order_release);
  return n;
}
