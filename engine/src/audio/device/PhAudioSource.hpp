#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>

/**
 * @brief Pull-based audio source mixed by PhAudioServer
 *
 * The audio device callback pulls interleaved float frames from every
 * registered source and mixes them. The device decides the sample rate and
 * channel count (PhAudioServer::format()), so a source is told the channel
 * count on every read and answers in it -- nothing may assume stereo.
 *
 * Sample rate is the one thing a source cannot adapt to on its own: it decodes
 * or resamples at the server's rate when it opens. Resampling a live stream is
 * the DSP layer's job, not every source's.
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

// Copy `frames` interleaved frames from `src` to `dst`, fitting one channel
// count to another. Sources hold material authored at some channel count and
// the device asks for its own; without this they can only go silent, which is
// what "the engine assumes stereo" looked like from the inside.
//
// Mono spreads to every channel, a mono destination sums and averages, and
// anything else pairs channels in order and leaves the remainder silent.
// Deliberately dumb: real speaker layouts (5.1 placement, ambisonic decoding)
// need to know what the channels *mean*, which is the bus layer's business.
inline void phMapAudioChannels(const float *src, int srcChannels, float *dst,
                               int dstChannels, int frames) {
  if (!src || !dst || srcChannels <= 0 || dstChannels <= 0 || frames <= 0)
    return;

  if (srcChannels == dstChannels) {
    for (int i = 0; i < frames * dstChannels; ++i)
      dst[i] = src[i];
    return;
  }

  for (int f = 0; f < frames; ++f) {
    const float *in = src + static_cast<size_t>(f) * srcChannels;
    float *out = dst + static_cast<size_t>(f) * dstChannels;

    if (srcChannels == 1) {
      for (int c = 0; c < dstChannels; ++c)
        out[c] = in[0];
      continue;
    }
    if (dstChannels == 1) {
      float sum = 0.0f;
      for (int c = 0; c < srcChannels; ++c)
        sum += in[c];
      out[0] = sum / static_cast<float>(srcChannels);
      continue;
    }
    const int shared = srcChannels < dstChannels ? srcChannels : dstChannels;
    for (int c = 0; c < shared; ++c)
      out[c] = in[c];
    for (int c = shared; c < dstChannels; ++c)
      out[c] = 0.0f;
  }
}
