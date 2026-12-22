#pragma once

#include "core/PhRef.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhMicrophoneResource;

// A microphone or a line, straight into the patch: it is heard only where the
// patch sends it. The Microphone node gives the same input to the graph, a
// frame at a time; Audio Mix Input gives what else is on the bus.
class PH_API PhSignalDeviceInputNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalDeviceInputNode();
  ~PhSignalDeviceInputNode() override;

  PhRef<PhMicrophoneResource> input() const;
  void setInput(PhRef<PhMicrophoneResource> input);
  // Seconds kept in hand when the input is another device than the output.
  float latency() const;
  void setLatency(float seconds);

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
  uint64_t processorSignature() const override;

protected:
  void onStop() override;
};
