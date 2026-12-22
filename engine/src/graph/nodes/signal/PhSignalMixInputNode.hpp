#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

// What else is on the bus the patch plays to, entering the patch: adc~ for the
// internal mix rather than a microphone. With it a patch works on the bus, and
// what reaches its Audio Output takes the place of what was there.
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
