#include "audio/PhAudioClip.hpp"

PhAudioClip::PhAudioClip(std::shared_ptr<const std::vector<float>> samples,
                         int channels, int sampleRate)
    : _samples(std::move(samples)), _channels(channels),
      _sampleRate(sampleRate) {}

void PhAudioClip::clear() {
  _samples.reset();
  _channels = 0;
  _sampleRate = 0;
}

bool PhAudioClip::isValid() const {
  return _samples && !_samples->empty() && _channels > 0;
}

int PhAudioClip::frameCount() const {
  return _samples && _channels > 0
             ? static_cast<int>(_samples->size() / _channels)
             : 0;
}

double PhAudioClip::duration() const {
  return _sampleRate > 0 ? static_cast<double>(frameCount()) / _sampleRate
                         : 0.0;
}
