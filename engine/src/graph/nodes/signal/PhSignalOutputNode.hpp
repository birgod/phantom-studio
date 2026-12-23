#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <string>

// Where the patch says the audio goes: dac~.
//
// The bus it names has it added to whatever else plays there. A patch that
// reads the bus as well (PhSignalMixInputNode) is an effect on it instead, and
// gives back what it made of the whole.
//
// The chain is compiled backwards from here, and a patch without one publishes
// nothing at all. That is deliberate -- if the destination were implicit,
// dropping in a single filter node would take over the engine's output, and
// nothing on screen would say it had.
class PH_API PhSignalOutputNode : public PhSignalGraphNode {
private:
  std::string _bus;
  double _latency = 0.0;

public:
  PhSignalOutputNode();

  // Which mix it is heard on (PhAudioMixSettings). Empty = master.
  const std::string &bus() const { return _bus; }
  void setBus(const std::string &bus);

  // Seconds between a sound's coming into the patch and its going out here:
  // that of the slowest way through it. Said by whoever compiles it.
  double playedLatency() const { return _latency; }
  void setPlayedLatency(double seconds);

  uint64_t processorSignature() const override;

  PhSignalRole signalRole() const override {
    return PhSignalRole::DeviceOutput;
  }
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &) const override {
    return nullptr; // it names a bus; it does no work
  }
};
