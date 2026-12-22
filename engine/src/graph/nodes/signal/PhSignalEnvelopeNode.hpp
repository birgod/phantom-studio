#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// How a note rises and falls: up in `attack`, down to `sustain` in `decay`,
// held there while the gate is open, and away in `release`. It gives the shape,
// 0 to 1; Multiply gives it to a sound.
//
// The gate is opened by what is wired to it, to the sample, for as long as that
// is above 0; or from the graph, by `held`. A pulse at `trigger` is a note with
// no length: up, and away.
class PH_API PhSignalEnvelopeNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalEnvelopeNode();
  ~PhSignalEnvelopeNode() override;

  float attack() const { return setting(0); }
  void setAttack(float seconds) {
    setSetting(0, seconds, 0.0f, 60.0f, "attack");
  }
  float decay() const { return setting(1); }
  void setDecay(float seconds) { setSetting(1, seconds, 0.0f, 60.0f, "decay"); }
  float sustain() const { return setting(2); }
  void setSustain(float level) { setSetting(2, level, 0.0f, 1.0f, "sustain"); }
  float release() const { return setting(3); }
  void setRelease(float seconds) {
    setSetting(3, seconds, 0.0f, 60.0f, "release");
  }
  bool held() const { return setting(4) != 0.0f; }
  void setHeld(bool held) {
    setSetting(4, held ? 1.0f : 0.0f, 0.0f, 1.0f, "held");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
};
