#include "PhNullAudioBackend.hpp"
#include <algorithm>

PhNullAudioDevice::PhNullAudioDevice(const PhAudioFormat &format,
                                     PhAudioDirection direction,
                                     PhAudioCallback *callback)
    : _format(format), _direction(direction), _callback(callback) {}

void PhNullAudioDevice::pump(int frames) {
  if (frames <= 0 || !_callback)
    return;

  const size_t samples = static_cast<size_t>(frames) * _format.channels;
  _buffer.resize(samples);

  if (_direction == PhAudioDirection::Playback) {
    std::fill(_buffer.begin(), _buffer.end(), 0.0f);
    _callback->processAudio(nullptr, _buffer.data(), frames, _format.channels);
  } else {
    _callback->processAudio(_buffer.data(), nullptr, frames, _format.channels);
  }
}

std::unique_ptr<PhAudioDevice>
PhNullAudioBackend::openDevice(const PhAudioDeviceDesc &desc) {
  if (!desc.callback)
    return nullptr;
  return std::make_unique<PhNullAudioDevice>(desc.format, desc.direction,
                                             desc.callback);
}
