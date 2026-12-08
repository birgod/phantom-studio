#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <vector>

// Mono PCM at another rate. A windowed-sinc low-pass at the lower of the two
// Nyquist frequencies, so going down (48 kHz to the 16 kHz a speech model
// takes) does not fold the top of the spectrum back into the band it hears.

// A whole recording.
PH_API std::vector<float> phResampleMono(const float *samples, size_t frames,
                                         int fromRate, int toRate);

// A whole interleaved recording, each channel through the same filter.
PH_API std::vector<float> phResample(const float *samples, size_t frames,
                                     int channels, int fromRate, int toRate);

// A stream, a block at a time: the same filter, carried across the blocks.
// Output sample n is input position n * fromRate / toRate, so the two can be
// lined up by counting; it arrives half a kernel (about a millisecond) late.
class PH_API PhStreamResampler {
public:
  PhStreamResampler(int fromRate, int toRate);

  int fromRate() const { return _from; }
  int toRate() const { return _to; }
  // Appends to `out` what these samples make at the new rate.
  void push(const float *samples, size_t frames, std::vector<float> &out);
  void reset();

private:
  struct Filter;

  int _from;
  int _to;
  std::shared_ptr<const Filter> _filter;
  std::vector<float> _input; // what the kernel still needs
  // The next output's position in _input: a whole sample, and how far past
  // it in steps of the ratio's phases.
  long long _whole = 0;
  int _phase = 0;
};

// A stream of interleaved sound in any channel count and rate as interleaved
// stereo at one rate -- what an encoder of a stream wants (AAC, Opus). Stereo
// is the first two channels, or a single channel on both sides. The rate may
// change between blocks; the filter then starts over.
class PH_API PhStereoResampler {
public:
  explicit PhStereoResampler(int toRate);

  int toRate() const { return _to; }
  // Replaces `out` with what these frames make; returns its frame count.
  size_t push(const float *interleaved, int frames, int channels,
              int sampleRate, std::vector<float> &out);
  void reset();

private:
  int _to;
  int _from = 0;
  std::vector<PhStreamResampler>
      _resamplers; // one a side; none at the same rate
  std::vector<float> _planar[2];
  std::vector<float> _resampled[2];
};
