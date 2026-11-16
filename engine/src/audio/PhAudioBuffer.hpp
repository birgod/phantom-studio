#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <vector>

// A single block of streaming audio: interleaved float PCM for `channels` at
// `sampleRate`, tagged with a presentation timestamp. This is the audio analog
// of one video PhImage frame — the interchange value carried on graph "audio"
// ports (as shared_ptr<PhAudioBuffer>).
//
// Blocks flow at graph-tick rate, decoupled from the realtime audio device by a
// ring-buffer tap; they are for analysis / ML / light processing / recording,
// NOT sample-accurate realtime output (that stays in PhAudioServer).
class PH_API PhAudioBuffer {
private:
  std::vector<float> _samples; // interleaved, size == frames * channels
  int _channels = 0;
  int _sampleRate = 0;
  int64_t _ptsNs = 0;

public:
  PhAudioBuffer() = default;
  PhAudioBuffer(std::vector<float> samples, int channels, int sampleRate,
                int64_t ptsNs = 0);

  bool isValid() const { return _channels > 0 && !_samples.empty(); }

  const std::vector<float> &samples() const { return _samples; }
  int channels() const { return _channels; }
  int sampleRate() const { return _sampleRate; }
  int64_t ptsNs() const { return _ptsNs; }

  // Number of sample frames (samples / channels).
  int frameCount() const;
  double duration() const;
};
