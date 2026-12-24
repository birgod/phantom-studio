#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "graph/nodes/music/PhNoteEffectNodes.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// A voice, or an instrument that plays one note at a time, put in tune
// (PhAudioTuner): onto the nearest note of a scale, or of those that are held
// at `notes`. It sounds as it did, but for the pitch.
class PH_API PhSignalPitchCorrectionNode : public PhSignalSettingsNode {
private:
  float _lowest = 80.0f;
  float _highest = 1000.0f;
  bool _compensate = true;

public:
  PhSignalPitchCorrectionNode();

  PhMusicalScale scale() const {
    return static_cast<PhMusicalScale>(static_cast<int>(setting(0)));
  }
  void setScale(PhMusicalScale scale) {
    setSetting(0, static_cast<float>(scale), 0.0f, 9.0f, "scale");
  }
  int root() const { return static_cast<int>(setting(1)); }
  void setRoot(int root) {
    setSetting(1, static_cast<float>(root), 0.0f, 11.0f, "root");
  }
  float amount() const { return setting(2); }
  void setAmount(float amount) { setSetting(2, amount, 0.0f, 1.0f, "amount"); }
  float time() const { return setting(3); }
  void setTime(float milliseconds) {
    setSetting(3, milliseconds, 0.0f, 2000.0f, "time");
  }
  float concertPitch() const { return setting(4); }
  void setConcertPitch(float hertz) {
    setSetting(4, hertz, 400.0f, 480.0f, "concertPitch");
  }
  float lowest() const { return _lowest; }
  void setLowest(float hertz);
  float highest() const { return _highest; }
  void setHighest(float hertz);
  // Whether what is wired around it waits for it.
  bool isCompensated() const { return _compensate; }
  void setCompensate(bool compensate);

  int latency(const PhAudioProcessSetup &setup) const override;
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};
