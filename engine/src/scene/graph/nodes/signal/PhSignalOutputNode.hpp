#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

// Where the patch says the audio goes: dac~.
//
// The chain is compiled backwards from here, and a patch without one publishes
// nothing at all. That is deliberate -- if the destination were implicit,
// dropping in a single filter node would take over the engine's output, and
// nothing on screen would say it had.
class PH_API PhSignalOutputNode : public PhSignalGraphNode {
public:
  PhSignalOutputNode();

  PhSignalRole signalRole() const override {
    return PhSignalRole::DeviceOutput;
  }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return nullptr; // it names a bus; it does no work
  }
};
