#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// A room. Stereo out, whatever comes in.
class PH_API PhSignalReverbNode : public PhSignalSettingsNode {
public:
  PhSignalReverbNode();

  float decay() const { return setting(0); }
  void setDecay(float seconds) { setSetting(0, seconds, 0.1f, 60.0f, "decay"); }
  float size() const { return setting(1); }
  void setSize(float size) { setSetting(1, size, 0.0f, 1.0f, "size"); }
  float damping() const { return setting(2); }
  void setDamping(float damping) {
    setSetting(2, damping, 0.0f, 1.0f, "damping");
  }
  float preDelay() const { return setting(3); }
  void setPreDelay(float seconds) {
    setSetting(3, seconds, 0.0f, 0.5f, "preDelay");
  }
  float mix() const { return setting(4); }
  void setMix(float mix) { setSetting(4, mix, 0.0f, 1.0f, "mix"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
};
