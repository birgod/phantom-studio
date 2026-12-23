#pragma once

#include "reflection/PhApi.hpp"

#include <span>
#include <vector>

// Which note a stretch of sound is, of one voice or instrument at a time: how
// long it takes to come round to being like itself (YIN).
class PH_API PhAudioPitch {
public:
  struct Found {
    double frequency = 0.0; // Hz; 0 when it is none
    // How like itself it is one round later: 1 a steady tone, 0 noise.
    double clarity = 0.0;
  };

private:
  std::vector<float> _differences;

public:
  // How many frames it needs to hear a note as low as that.
  static size_t framesFor(double lowest, int sampleRate);

  Found find(std::span<const float> mono, int sampleRate, double lowest,
             double highest);
};
