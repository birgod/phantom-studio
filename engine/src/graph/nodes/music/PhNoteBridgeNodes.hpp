#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "graph/nodes/music/PhVoiceSignalNodes.hpp"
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

// Notes that are played together, as one: a pulse for the whole chord, once it
// is known to be whole, and what is in it from the lowest up.
class PH_API PhNotesToChordNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNotesToChordNode();
  ~PhNotesToChordNode() override;

  // How long after the first the others may come.
  float window() const { return setting(0); }
  void setWindow(float seconds) {
    setSetting(0, seconds, 0.001f, 2.0f, "window");
  }
  // Fewer than this are none.
  int atLeast() const { return static_cast<int>(setting(1)); }
  void setAtLeast(int count) {
    setSetting(1, static_cast<float>(count), 1.0f, 64.0f, "atLeast");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
};

// A number of the graph as a knob, a pressure or the pitch wheel, for whatever
// plays the notes: the other way round from Control to Signal.
class PH_API PhControlToNotesNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhControlToNotesNode();
  ~PhControlToNotesNode() override;

  PhPlayedControl control() const;
  void setControl(PhPlayedControl control);
  int number() const { return static_cast<int>(setting(1)); }
  void setNumber(int number) {
    setSetting(1, static_cast<float>(number), 0.0f, 127.0f, "number");
  }
  int channel() const { return static_cast<int>(setting(2)); }
  void setChannel(int channel) {
    setSetting(2, static_cast<float>(channel), 1.0f, 16.0f, "channel");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;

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
