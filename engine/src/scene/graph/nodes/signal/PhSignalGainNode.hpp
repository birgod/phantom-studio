#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhSignalGraphNode.hpp"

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

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;

  // The gain is a parameter, not part of the shape of the work, so moving it
  // does not rebuild anything -- which is why processorSignature() is left at
  // its default of zero.
  std::shared_ptr<const PhAudioParameters> parameters() const override;
};
