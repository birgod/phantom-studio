#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <cstddef>
#include <vector>

enum class PhAudioFilterType {
  LowPass,
  HighPass,
  BandPass,
  Notch,
  AllPass, // every frequency as loud as it was, and turned around the corner
  // These raise or lower a part by a gain: a band, what is below the corner,
  // what is above it. A few in a row are an equaliser.
  Peak,
  LowShelf,
  HighShelf,
};

inline bool phFilterHasGain(PhAudioFilterType type) {
  return type == PhAudioFilterType::Peak ||
         type == PhAudioFilterType::LowShelf ||
         type == PhAudioFilterType::HighShelf;
}

/**
 * @brief A second-order filter, the shape every tone control is made of
 *
 * Coefficients follow the Audio EQ Cookbook, which is the form these are
 * published in -- naming them anything else would only make the reference
 * harder to check against. What it does to a sound and what is drawn of it
 * come from the same numbers.
 */
struct PH_API PhAudioBiquad {
  // Direct form I, already normalised by a0. As it stands it changes nothing.
  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

  // `gain` in decibels, of the types that have one. Realtime-safe.
  static PhAudioBiquad design(PhAudioFilterType type, double frequency,
                              double q, double gain, double sampleRate);

  // What of the past it needs, for one channel.
  struct State {
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
  };
  double run(State &s, double x) const {
    const double y = b0 * x + b1 * s.x1 + b2 * s.x2 - a1 * s.y1 - a2 * s.y2;
    s.x2 = s.x1;
    s.x1 = x;
    s.y2 = s.y1;
    s.y1 = y;
    return y;
  }

  // How much louder it makes a frequency.
  double decibels(double frequency, double sampleRate) const;
};

// One of the filters an equaliser is made of.
struct PH_API PhAudioFilterBand {
  PhAudioFilterType type = PhAudioFilterType::Peak;
  float frequency = 1000.0f;
  float gain = 0.0f; // decibels, of the types that have one
  float q = 1.0f;
  // Decibels an octave, of a LowPass and a HighPass: 12, 24, 36 or 48.
  int slope = 12;
  bool enabled = true;

  bool operator==(const PhAudioFilterBand &) const = default;

  // The second-order ones it takes, and how many of them. Realtime-safe.
  static constexpr size_t kMostSections = 4;
  size_t design(std::array<PhAudioBiquad, kMostSections> &sections,
                double sampleRate) const;
  // On or off: this is what it would do.
  double decibels(double frequency, double sampleRate) const;
};

// What an equaliser does to each frequency, as the filters a sound goes
// through one after the other.
class PH_API PhAudioFilterCurve {
public:
  static constexpr size_t kMostBands = 12;

private:
  std::vector<PhAudioFilterBand> _bands;

public:
  PhAudioFilterCurve() = default;
  explicit PhAudioFilterCurve(std::vector<PhAudioFilterBand> bands);

  const std::vector<PhAudioFilterBand> &bands() const { return _bands; }
  // Each number held to what a filter can be made of, and no more than
  // kMostBands of them.
  void setBands(std::vector<PhAudioFilterBand> bands);

  // Of those that are on, together.
  double decibels(double frequency, double sampleRate) const;

  bool operator==(const PhAudioFilterCurve &) const = default;
};
