#pragma once

#include "PhApi.hpp"
#include "PhSignalGraphNode.hpp"
#include <memory>

// Scales what passes through it.
//
// Ramps to the value it is given rather than jumping: a gain change applied
// between one sample and the next is a step in the waveform, and a step is a
// click. The ramp is the shortest thing that is not one.
class PH_API PhSignalGainNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalGainNode();
  ~PhSignalGainNode() override;

  float gain() const;
  void setGain(float gain);

  std::unique_ptr<PhAudioProcessor> createProcessor() const override;
  uint64_t processorSignature() const override;
};
