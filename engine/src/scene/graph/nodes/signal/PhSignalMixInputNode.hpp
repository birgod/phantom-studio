#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

// What the rest of the engine is playing, entering the patch: adc~ for the
// internal mix rather than a microphone.
//
// Media players, audio clips and the live input bridge all reach the mixer as
// sources; this is the one place a patch can get hold of that sum and treat it
// as a signal.
class PH_API PhSignalMixInputNode : public PhSignalGraphNode {
public:
  PhSignalMixInputNode();

  PhSignalRole signalRole() const override { return PhSignalRole::DeviceInput; }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return nullptr; // it names a bus; it does no work
  }
};
