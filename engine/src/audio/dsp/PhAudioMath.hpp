#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

// What more than one processor works out the same way. Realtime-safe.

inline float phDecibelsToGain(float decibels) {
  return std::pow(10.0f, decibels / 20.0f);
}
// No quieter than -120 dB, which stands for silence.
inline float phGainToDecibels(float gain) {
  return 20.0f * std::log10(std::max(gain, 1e-6f));
}

// How much of what is left to go is gone each frame, for two thirds of the way
// to take `seconds`.
inline double phApproach(double seconds, int sampleRate) {
  return seconds > 0.0 ? 1.0 - std::exp(-1.0 / (seconds * sampleRate)) : 1.0;
}

inline float phParameter(const PhAudioProcessBlock &block, size_t index) {
  return block.params && static_cast<int>(index) < block.paramCount
             ? block.params[index]
             : 0.0f;
}

// Channel `channel` of a pin: one channel is heard on all, and one the pin does
// not have is null.
inline const float *phPinChannel(const PhAudioProcessBlock &block,
                                 const PhAudioPort &pin, int channel) {
  if (pin.channels == 1)
    channel = 0;
  return channel >= 0 && channel < pin.channels
             ? block.input[pin.first + channel]
             : nullptr;
}

// A number on its way to where it was last put, so that a setting bends the
// sound instead of breaking it. The first one it is given it has at once.
class PhAudioGlide {
private:
  double _pull = 1.0;
  double _target = 0.0;
  double _value = 0.0;
  bool _started = false;

public:
  void prepare(double seconds, int sampleRate) {
    _pull = phApproach(seconds, sampleRate);
    _started = false;
  }
  void takeOver(const PhAudioGlide &previous) {
    _target = previous._target;
    _value = previous._value;
    _started = previous._started;
  }
  void setTarget(double target) {
    _target = target;
    if (!_started)
      _value = target;
    _started = true;
  }
  double next() {
    _value += (_target - _value) * _pull;
    // There, rather than ever nearer: what is worked out from it can be kept.
    if (std::abs(_target - _value) < 1e-7 * (1.0 + std::abs(_target)))
      _value = _target;
    return _value;
  }
  double value() const { return _value; }
};
