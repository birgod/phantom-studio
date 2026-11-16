#include "audio/PhAudioBuffer.hpp"

#include "reflection/PhReflection.hpp"

PhAudioBuffer::PhAudioBuffer(std::vector<float> samples, int channels,
                             int sampleRate, int64_t ptsNs)
    : _samples(std::move(samples)), _channels(channels),
      _sampleRate(sampleRate), _ptsNs(ptsNs) {}

int PhAudioBuffer::frameCount() const {
  return _channels > 0 ? static_cast<int>(_samples.size() / _channels) : 0;
}

double PhAudioBuffer::duration() const {
  return _sampleRate > 0 ? static_cast<double>(frameCount()) / _sampleRate
                         : 0.0;
}

PH_REGISTRATION { PhType<PhAudioBuffer>("AudioBuffer").module("Audio"); }
