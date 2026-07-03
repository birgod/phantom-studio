#pragma once

#include "PhApi.hpp"
#include <memory>
#include <vector>

// A controllable playback of a PhAudioClipResource's PCM: unlike the clip's
// fire-and-forget play(), this keeps a persistent voice registered with the
// audio server so it can be paused, stopped, sought and queried for position.
// Realtime-safe: the voice reads under atomics on the device thread; transport
// calls come from any other thread. Destroying the handle stops and
// unregisters the voice.
class PH_API PhAudioClipPlayback {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // pcm is interleaved float at `sampleRate`/`channels`. Registers a paused
  // voice with the audio server (starts at position 0).
  PhAudioClipPlayback(std::shared_ptr<const std::vector<float>> pcm,
                      int channels, int sampleRate);
  ~PhAudioClipPlayback();

  PhAudioClipPlayback(const PhAudioClipPlayback &) = delete;
  PhAudioClipPlayback &operator=(const PhAudioClipPlayback &) = delete;

  // Resume playback (rewinds first if already at the end).
  void play();
  void pause();
  // Pause and rewind to the start.
  void stop();
  // Jump to `seconds` (clamped to [0, duration]).
  void seek(double seconds);

  bool isPlaying() const;
  double position() const; // seconds
  double duration() const; // seconds
};
