#pragma once

#include "PhApi.hpp"

/**
 * @brief Pull-based audio source mixed by PhAudioServer
 *
 * The audio device callback pulls interleaved float frames from every
 * registered source and mixes them. Implementations produce samples at the
 * server's format (PhAudioServer::kSampleRate / kChannels); resampling, when
 * needed, happens upstream (the media decoder resamples on read).
 */
class PH_API PhAudioSource {
public:
  virtual ~PhAudioSource() = default;

  // Write up to `frames` interleaved float frames (channels per frame) into
  // `out`. Return the number of valid frames produced; the server treats the
  // remainder as silence. Must be realtime-safe (no blocking, no allocation).
  virtual int read(float *out, int frames, int channels) = 0;

  // When true the server may drop this source after the next mix.
  virtual bool isFinished() const { return false; }

  void setGain(float gain) { _gain = gain; }
  float gain() const { return _gain; }

protected:
  float _gain = 1.0f;
};
