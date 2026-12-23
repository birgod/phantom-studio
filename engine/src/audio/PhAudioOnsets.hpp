#pragma once

#include "audio/PhAudioSpectrum.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

// Where something begins in a sound: a drum, a note, a word. Not where it is
// loud but where it gets louder, in any part of it, more than it just has been
// doing.
class PH_API PhAudioOnsets {
private:
  PhAudioSpectrum _spectrum;
  std::vector<double> _edges;
  std::vector<double> _before; // how loud each band was
  std::vector<float> _heard;   // mono, not looked at yet
  std::array<double, 40> _rises{};
  size_t _count = 0;
  double _last = 0.0; // the rise before
  double _since = 0.0;
  int _sampleRate = 0;

public:
  // How much more than usual it has to rise, 0 to 1: at 1 the faintest does.
  double sensitivity = 0.5;
  // How soon after one there can be another, in seconds.
  double gap = 0.08;

  void reset();
  // What comes next of the sound. `begin` is told of each onset in it, and how
  // strong it is: 1 is out of silence.
  void listen(std::span<const float> mono, int sampleRate,
              const std::function<void(double)> &begin);
};
