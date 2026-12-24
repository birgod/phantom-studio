#pragma once

#include "audio/PhAudioSpectrum.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <span>
#include <vector>

// How much louder a sound gets from one moment to the next, in any part of it:
// what gets quieter meanwhile does not make up for it. It is high where
// something begins, however loud the rest goes on.
class PH_API PhAudioRise {
private:
  PhAudioSpectrum _spectrum;
  std::vector<double> _edges;
  std::vector<double> _before; // how loud each band was
  std::vector<float> _heard;   // mono, not looked at yet
  int _sampleRate = 0;

public:
  void reset();
  // What comes next of the sound. `rise` is told of each moment in it: 0 when
  // nothing got louder, 1 when all of it did, from silence to as loud as can
  // be. They are step() apart.
  void listen(std::span<const float> mono, int sampleRate,
              const std::function<void(double)> &rise);

  // In frames of a sound of that rate: some 5 ms.
  static int step(int sampleRate);
};
