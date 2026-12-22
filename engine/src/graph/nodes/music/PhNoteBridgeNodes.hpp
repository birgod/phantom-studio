#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// A note played by the graph: a pulse at `play` begins it, and it ends by
// itself after `length`, or with none at a pulse at `release`.
class PH_API PhPlayNoteNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPlayNoteNode();
  ~PhPlayNoteNode() override;

  int note() const;
  void setNote(int note);
  float velocity() const;
  void setVelocity(float velocity);
  int channel() const;
  void setChannel(int channel);
  const std::string &length() const;
  void setLength(const std::string &length);
  std::string lengthOptions() const;

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;

protected:
  void onStart() override;
  void onStop() override;
};

// Notes as pulses of the graph: one press or release a step, in order, so that
// a chord is each of its notes. It is a frame of the picture late at most.
class PH_API PhNotesToTriggerNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNotesToTriggerNode();
  ~PhNotesToTriggerNode() override;

  // Only this one; -1 is any.
  int note() const { return static_cast<int>(setting(0)); }
  void setNote(int note) {
    setSetting(0, static_cast<float>(note), -1.0f, 127.0f, "note");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
};

// Notes as signals, to play an oscillator with: how high the last one is, that
// one is held, and how hard it was hit. One note at a time: the last played
// that is still held.
class PH_API PhNotesToSignalNode : public PhSignalSettingsNode {
public:
  PhNotesToSignalNode();

  // How long it takes to go from one note to the next.
  float glide() const { return setting(0); }
  void setGlide(float seconds) { setSetting(0, seconds, 0.0f, 10.0f, "glide"); }
  // Whether a note played while another is held goes on with the same breath:
  // the gate does not close between them.
  bool legato() const { return setting(1) != 0.0f; }
  void setLegato(bool legato) {
    setSetting(1, legato ? 1.0f : 0.0f, 0.0f, 1.0f, "legato");
  }
  // How many semitones the pitch wheel is, each way.
  float bendRange() const { return setting(2); }
  void setBendRange(float semitones) {
    setSetting(2, semitones, 0.0f, 96.0f, "bendRange");
  }
  // What A4 is.
  float tuning() const { return setting(3); }
  void setTuning(float hertz) {
    setSetting(3, hertz, 100.0f, 1000.0f, "tuning");
  }

  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
