#pragma once

#include "audio/PhMusicalScale.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhNoteClipResource;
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
    setSetting(1, static_cast<float>(scale), 0.0f, 10.0f, "scale");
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

// Notes that swing as those of a MIDI file do: as late as the ones there are on
// each step, and as hard. What repeats is the file's bars.
//
// ⚠️ A note cannot be played before it comes: one that the file has early is
// played on time.
class PH_API PhGrooveNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGrooveNode();
  ~PhGrooveNode() override;

  PhRef<PhNoteClipResource> groove() const;
  void setGroove(PhRef<PhNoteClipResource> groove);
  // The grid that both are on.
  const std::string &every() const;
  void setEvery(const std::string &every);
  std::string everyOptions() const;
  // How much of what is late in the file.
  float timing() const { return setting(0); }
  void setTiming(float timing) { setSetting(0, timing, 0.0f, 2.0f, "timing"); }
  // How much of what is loud and soft in it.
  float velocity() const { return setting(1); }
  void setVelocity(float velocity) {
    setSetting(1, velocity, 0.0f, 2.0f, "velocity");
  }
  // Late by up to this much of a step besides, each note otherwise.
  float random() const { return setting(2); }
  void setRandom(float random) { setSetting(2, random, 0.0f, 1.0f, "random"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};
