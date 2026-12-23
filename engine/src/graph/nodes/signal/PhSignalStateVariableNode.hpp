#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// A filter made to be swept. Four outputs give the parts it splits the sound
// into at once, and it stays steady however fast the frequency moves: what
// comes in at `modulation` moves it, in octaves. For a tone control that stays
// put, see Filter.
class PH_API PhSignalStateVariableNode : public PhSignalSettingsNode {
public:
  PhSignalStateVariableNode();

  float frequency() const { return setting(0); }
  void setFrequency(float hz) {
    setSetting(0, hz, 1.0f, 24000.0f, "frequency");
  }
  float resonance() const { return setting(1); }
  void setResonance(float q) { setSetting(1, q, 0.1f, 100.0f, "resonance"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
};
