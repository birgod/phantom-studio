#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What a voice knows of itself, as signals.

// Which voice this is, to make each a little different: `number` from 1, and
// `position` from -1, the first, to 1, the last. Out of a Voices it is the only
// one: 1, and 0.
class PH_API PhVoiceNumberNode : public PhSignalGraphNode {
public:
  PhVoiceNumberNode();

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
};

enum class PhPlayedControl {
  Controller, // the one of `number`
  Pressure,   // of the note, or of all of its channel
  PitchBend,
};

// A knob, the pressure on a key or the pitch wheel, as a signal: 0 to 1, or -1
// to 1 of the wheel. In a Voices each note has its own.
class PH_API PhControlToSignalNode : public PhSignalSettingsNode {
private:
  PhPlayedControl _control = PhPlayedControl::Controller;

public:
  PhControlToSignalNode();

  PhPlayedControl control() const { return _control; }
  void setControl(PhPlayedControl control);
  int number() const { return static_cast<int>(setting(1)); }
  void setNumber(int number) {
    setSetting(1, static_cast<float>(number), 0.0f, 127.0f, "number");
  }
  // What it is until it is moved.
  float initial() const { return setting(2); }
  void setInitial(float value) { setSetting(2, value, -1.0f, 1.0f, "initial"); }
  // How long it takes to get to where it is put.
  float smoothing() const { return setting(3); }
  void setSmoothing(float seconds) {
    setSetting(3, seconds, 0.0f, 10.0f, "smoothing");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
};
