#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What moves a sound up or down.

// The same sound higher or lower, as fast as it was: a voice in another key, a
// second voice to sing along. Its spectrum is moved, a tone at a time, and so
// it is late by the length of one.
class PH_API PhSignalPitchShiftNode : public PhSignalSettingsNode {
private:
  int _size = 2048;
  bool _compensate = true;

public:
  PhSignalPitchShiftNode();

  float pitch() const { return setting(0); }
  void setPitch(float semitones) {
    setSetting(0, semitones, -48.0f, 48.0f, "pitch");
  }
  int size() const { return _size; }
  void setSize(int frames);
  // Whether what is wired around it waits for it.
  bool isCompensated() const { return _compensate; }
  void setCompensate(bool compensate);

  int latency(const PhAudioProcessSetup &) const override {
    return _compensate ? _size : 0;
  }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};

// Every frequency in a sound moved by as many hertz: what was in tune is not
// any more, like a bell or a robot, and by a few hertz it drifts.
class PH_API PhSignalFrequencyShiftNode : public PhSignalSettingsNode {
public:
  PhSignalFrequencyShiftNode();

  float shift() const { return setting(0); }
  void setShift(float hertz) {
    setSetting(0, hertz, -20000.0f, 20000.0f, "shift");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
