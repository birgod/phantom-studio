#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

enum class PhSignalFilterType {
  LowPass,
  HighPass,
  BandPass,
  Notch,
  AllPass, // every frequency as loud as it was, and turned around the corner
  // These raise or lower a part by `gain`: a band, what is below the corner,
  // what is above it. A few in a row are an equaliser.
  Peak,
  LowShelf,
  HighShelf,
};

// A second-order filter, the shape every tone control is made of. Coefficients
// follow the Audio EQ Cookbook, which is the form these are published in --
// naming them anything else would only make the reference harder to check
// against.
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
