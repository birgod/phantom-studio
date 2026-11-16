#include "audio/device/PhNullAudioBackend.hpp"

#include <algorithm>

PhNullAudioDevice::PhNullAudioDevice(const PhAudioFormat &format,
                                     PhAudioDirection direction,
                                     PhAudioCallback *callback,
                                     int inputChannels)
    : _format(format),
      _inputChannels(direction == PhAudioDirection::Duplex && inputChannels > 0
                         ? inputChannels
                         : format.channels),
      _direction(direction), _callback(callback) {}

void PhNullAudioDevice::pump(int frames) {
  if (frames <= 0 || !_callback)
    return;

  const size_t samples = static_cast<size_t>(frames) * _format.channels;
  _buffer.resize(samples);

  PhAudioBlock block;
  block.frames = frames;
  if (_direction != PhAudioDirection::Capture) {
    std::fill(_buffer.begin(), _buffer.end(), 0.0f);
    block.output = _buffer.data();
    block.outputChannels = _format.channels;
  }
  if (_direction == PhAudioDirection::Capture) {
    block.input = _buffer.data();
    block.inputChannels = _format.channels;
  } else if (_direction == PhAudioDirection::Duplex) {
    _input.resize(static_cast<size_t>(frames) * _inputChannels);
    block.input = _input.data();
    block.inputChannels = _inputChannels;
  }
  _callback->processAudio(block);
}

std::unique_ptr<PhAudioDevice>
PhNullAudioBackend::openDevice(const PhAudioDeviceDesc &desc) {
  if (!desc.callback)
    return nullptr;
  // No hardware to say how wide it is, so it is as wide as it was asked to be.
  PhAudioFormat format = desc.format;
  if (format.channels <= 0)
    format.channels = PhAudioFormat{}.channels;
  return std::make_unique<PhNullAudioDevice>(format, desc.direction,
                                             desc.callback);
}
