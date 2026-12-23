#pragma once

#include "audio/dsp/PhAudioFilter.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

using PhSignalFilterType = PhAudioFilterType;

// One filter (PhAudioBiquad), with a corner that can be moved while it plays.
// Several in a row, drawn as what they do together: Equalizer.
class PH_API PhSignalBiquadNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalBiquadNode();
  ~PhSignalBiquadNode() override;

  PhSignalFilterType filterType() const;
  void setFilterType(PhSignalFilterType type);
  float frequency() const;
  void setFrequency(float hz);
  float resonance() const;
  void setResonance(float q);
  // Decibels, of the types that have a gain.
  float gain() const;
  void setGain(float decibels);
  bool hasGain() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  std::shared_ptr<const PhAudioParameters> parameters() const override;
  uint64_t processorSignature() const override;
};
