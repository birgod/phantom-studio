#pragma once

#include "audio/dsp/PhAudioLooper.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>
#include <string>

enum class PhSignalLooperStart {
  Immediately,
  Beat, // the next quarter note
  Bar,
};

// Records a loop and plays it at once, and records more on top of it while it
// plays (PhAudioLooper). `record` is the one pedal of a looper: it records,
// then plays, records over what is there, and plays again. What was recorded
// over can be taken back a layer at a time.
//
// The loop is in memory, and gone when the scene stops.
class PH_API PhSignalLooperNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  float _longest = 30.0f;
  int _undoSteps = 2;

public:
  static constexpr float kMostSeconds = 120.0f;
  static constexpr int kMostUndos = 4;

  PhSignalLooperNode();
  ~PhSignalLooperNode() override;

  // What a press waits for while the clock plays. One a little late still means
  // the beat that was, from which on it is recorded.
  PhSignalLooperStart quantize() const {
    return static_cast<PhSignalLooperStart>(
        static_cast<int>(setting(PhAudioLooper::Quantize)));
  }
  void setQuantize(PhSignalLooperStart start);
  bool isQuantized() const {
    return quantize() != PhSignalLooperStart::Immediately;
  }
  int bars() const { return static_cast<int>(setting(PhAudioLooper::Bars)); }
  void setBars(int bars) {
    setSetting(PhAudioLooper::Bars, static_cast<float>(bars), 0.0f, 256.0f,
               "bars");
  }
  float keep() const { return setting(PhAudioLooper::Keep); }
  void setKeep(float share) {
    setSetting(PhAudioLooper::Keep, share, 0.0f, 1.0f, "keep");
  }
  bool through() const { return setting(PhAudioLooper::Through) != 0.0f; }
  void setThrough(bool through) {
    setSetting(PhAudioLooper::Through, through ? 1.0f : 0.0f, 0.0f, 1.0f,
               "through");
  }
  float inputDelay() const { return setting(PhAudioLooper::Later); }
  void setInputDelay(float seconds) {
    setSetting(PhAudioLooper::Later, seconds, 0.0f,
               static_cast<float>(PhAudioLooper::kMostLater), "inputDelay");
  }
  // Memory for a loop as long as this, once and once more for each step back.
  // Another empties it.
  float longest() const { return _longest; }
  void setLongest(float seconds);
  int undoSteps() const { return _undoSteps; }
  void setUndoSteps(int steps);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  std::string whyNotVoice() const override;
  uint64_t processorSignature() const override;

protected:
  void onStart() override;
};
