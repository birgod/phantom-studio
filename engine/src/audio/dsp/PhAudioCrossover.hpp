#pragma once

#include "audio/dsp/PhAudioFilter.hpp"
#include "reflection/PhApi.hpp"

#include <span>
#include <vector>

/**
 * @brief Splits a sound into bands that make it again when they are added
 *
 * Linkwitz-Riley, 24 dB an octave. Each band is also turned by the corners it
 * does not meet, so that all of them are in step: added up they are as loud as
 * what came in at every frequency, whatever the corners are.
 */
class PH_API PhAudioCrossover {
public:
  static constexpr int kMostBands = 6;

private:
  struct Corner {
    double frequency = 0.0; // what the filters are designed for
    PhAudioBiquad low;
    PhAudioBiquad high;
    PhAudioBiquad turn;
  };
  struct State {
    PhAudioBiquad::State low[2];
    PhAudioBiquad::State high[2];
    PhAudioBiquad::State turn[kMostBands]; // of each band below the corner
  };

  int _bands = 1;
  int _channels = 0;
  double _sampleRate = 48000.0;
  std::vector<Corner> _corners;
  std::vector<State> _states; // a channel's corners, then the next one's

public:
  // Control thread: allocates.
  void prepare(int channels, int bands, int sampleRate);

  // Audio thread, all below.
  void reset();
  void takeOver(PhAudioCrossover &previous);
  int bands() const { return _bands; }
  int channels() const { return _channels; }
  // One corner fewer than there are bands, upwards: one that is below the one
  // before it is where that is.
  void setCorners(std::span<const double> frequencies);
  // One sample of one channel into its `bands()` parts, the lowest first.
  void split(int channel, double x, double *parts);
};
