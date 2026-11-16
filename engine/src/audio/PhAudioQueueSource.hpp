#pragma once

#include "audio/device/PhAudioSource.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

// Sound that arrives a piece at a time -- speech as it is synthesized, audio
// off a graph port -- played in the order it came: one thread writes, the mix
// reads. Already at the mix's rate; fitting the rate is the writer's job,
// since resampling allocates and the mix must not.
//
// A ring that counts frames and never wraps its positions, so full and empty
// are different states. What does not fit stays with the writer, to be
// written once the mix has made room. clear() drops everything written so
// far without waiting for the mix: it says where hearing resumes, and the mix
// skips there on its next read.
class PH_API PhAudioQueueSource : public PhAudioSource {
public:
  PhAudioQueueSource(int channels, size_t capacityFrames);

  int channels() const { return _channels; }
  size_t capacity() const { return _capacity; }

  // Writer. Interleaved frames at channels(); returns how many fit.
  size_t write(const float *frames, size_t count);
  // Writer. What has been written is not heard.
  void clear();
  // Writer. Frames written and not yet heard.
  size_t queuedFrames() const;

  int read(float *out, int frames, int channels) override;

private:
  int _channels;
  size_t _capacity;
  std::vector<float> _ring;
  std::atomic<uint64_t> _written{0};
  std::atomic<uint64_t> _read{0};
  std::atomic<uint64_t> _clearTo{0};
};
