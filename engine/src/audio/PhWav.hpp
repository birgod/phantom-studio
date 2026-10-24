#pragma once

#include "PhApi.hpp"
#include <cstddef>
#include <string>
#include <vector>

// A WAV file (16-bit PCM) of interleaved float samples, in a string -- what
// a speech-to-text service takes.
PH_API std::string phEncodeWav(const float *samples, size_t frames,
                               int channels, int sampleRate);

// A WAV file read back: interleaved float samples. 8/16/24/32-bit PCM and
// 32/64-bit float, plain or WAVE_FORMAT_EXTENSIBLE -- what a speech service
// answers with. False for anything else, saying why in `error`.
struct PhWavAudio {
  std::vector<float> samples;
  int channels = 0;
  int sampleRate = 0;
};
PH_API bool phDecodeWav(const std::string &bytes, PhWavAudio &audio,
                        std::string *error = nullptr);

// 16-bit little-endian PCM arriving a piece at a time (an HTTP body as it
// streams): pieces need not end on a sample, so an odd byte waits for the
// next one.
class PH_API PhPcm16Decoder {
public:
  // Appends to `out` the samples these bytes complete.
  void push(const char *bytes, size_t size, std::vector<float> &out);
  void reset() { _held = false; }

private:
  bool _held = false;
  unsigned char _byte = 0;
};
