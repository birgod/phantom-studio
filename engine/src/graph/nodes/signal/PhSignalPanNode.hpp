#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Puts a sound between left and right. A mono one is as loud wherever it is
// put; of a stereo one the other side is turned down.
class PH_API PhSignalPanNode : public PhSignalSettingsNode {
public:
  PhSignalPanNode();

  float pan() const { return setting(0); }
  void setPan(float pan) { setSetting(0, pan, -1.0f, 1.0f, "pan"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
};
