#include "PhNullSoundBackend.hpp"
#include <algorithm>

PhNullSoundDevice::PhNullSoundDevice(const PhSoundFormat &format,
                                     PhSoundDirection direction,
                                     PhSoundCallback *callback)
    : _format(format), _direction(direction), _callback(callback) {}

void PhNullSoundDevice::pump(int frames) {
  if (frames <= 0 || !_callback)
    return;

  const size_t samples = static_cast<size_t>(frames) * _format.channels;
  _buffer.resize(samples);

  if (_direction == PhSoundDirection::Playback) {
    std::fill(_buffer.begin(), _buffer.end(), 0.0f);
    _callback->processAudio(nullptr, _buffer.data(), frames);
  } else {
    _callback->processAudio(_buffer.data(), nullptr, frames);
  }
}

std::unique_ptr<PhSoundDevice>
PhNullSoundBackend::openDevice(const PhSoundDeviceDesc &desc) {
  if (!desc.callback)
    return nullptr;
  return std::make_unique<PhNullSoundDevice>(desc.format, desc.direction,
                                             desc.callback);
}
