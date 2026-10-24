#pragma once

#include "PhApi.hpp"
#include <cstddef>
#include <string>

// A WAV file (16-bit PCM) of interleaved float samples, in a string -- what
// a speech-to-text service takes.
PH_API std::string phEncodeWav(const float *samples, size_t frames,
                               int channels, int sampleRate);
