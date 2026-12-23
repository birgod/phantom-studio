#pragma once

#include "reflection/PhApi.hpp"

#include <memory>
#include <span>
#include <vector>

// How loud a stretch of sound is in each band of frequencies.
//
// What a band has is given as how high a sine as loud as all of it goes: a
// sine of 0.5 in a band is 0.5 there, however long the stretch and whatever the
// sample rate. Several channels are taken together as rms does it, so what is
// the same in both of a pair is as loud as in one, and never cancels out.
class PH_API PhAudioSpectrum {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioSpectrum();
  ~PhAudioSpectrum();

  // The ends of `bands` bands in hertz, each as many times as high as the one
  // before: as wide as each other to the ear.
  static std::vector<double> edges(int bands, double lowest, double highest);

  // One for each two neighbours of `edges`. There is nothing above half the
  // sample rate. The longer the sound, the closer together two notes can be
  // and still be told apart: 1 / its seconds, about, in hertz.
  std::vector<double> measure(std::span<const float> interleaved, int channels,
                              int sampleRate, std::span<const double> edges);
};
