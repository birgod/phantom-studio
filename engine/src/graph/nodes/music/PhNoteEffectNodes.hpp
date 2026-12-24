#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct PhMusicalLength;

// Notes that are played by hand, put on the lines of a grid: each waits for the
// next one. One that is only a little late is played as it comes, since it
// cannot be played before.
class PH_API PhQuantizeNode : public PhSignalSettingsNode {
private:
  std::string _every = "1/16";

public:
  PhQuantizeNode();

  const std::string &every() const { return _every; }
  void setEvery(const std::string &every);
  std::string everyOptions() const;
  // How late is still on the line, of a step.
  float tolerance() const { return setting(2); }
  void setTolerance(float tolerance) {
    setSetting(2, tolerance, 0.0f, 1.0f, "tolerance");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// Notes that are all as long, however long they were held.
class PH_API PhNoteLengthNode : public PhSignalSettingsNode {
private:
  std::string _length = "1/16";

public:
  PhNoteLengthNode();

  const std::string &length() const { return _length; }
  void setLength(const std::string &length);
  std::string lengthOptions() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

enum class PhMusicalScale {
  Chromatic,
  Major,
  Minor,
  HarmonicMinor,
  Dorian,
  Mixolydian,
  MajorPentatonic,
  MinorPentatonic,
  Blues,
  WholeTone,
};
// The keys of it from its root, a bit each. From the audio thread too.
PH_API uint16_t phMusicalScaleKeys(PhMusicalScale scale);

// Notes higher or lower, and onto the notes of a scale.
class PH_API PhTransposeNode : public PhSignalSettingsNode {
public:
  PhTransposeNode();

  int semitones() const { return static_cast<int>(setting(0)); }
  void setSemitones(int semitones) {
    setSetting(0, static_cast<float>(semitones), -127.0f, 127.0f, "semitones");
  }
  PhMusicalScale scale() const {
    return static_cast<PhMusicalScale>(static_cast<int>(setting(1)));
  }
  void setScale(PhMusicalScale scale) {
    setSetting(1, static_cast<float>(scale), 0.0f, 9.0f, "scale");
  }
  // What the scale begins on: 0 is C, 11 is B.
  int root() const { return static_cast<int>(setting(2)); }
  void setRoot(int root) {
    setSetting(2, static_cast<float>(root), 0.0f, 11.0f, "root");
  }
  // How hard they are played, times this.
  float velocity() const { return setting(3); }
  void setVelocity(float velocity) {
    setSetting(3, velocity, 0.0f, 10.0f, "velocity");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
