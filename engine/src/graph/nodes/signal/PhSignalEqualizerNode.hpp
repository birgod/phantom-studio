#pragma once

#include "audio/dsp/PhAudioFilter.hpp"
#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Several filters in a row, set as the curve they make together: how much each
// frequency is raised or lowered. A band that is moved, switched on or taken
// away is so within a few milliseconds, and with no click.
class PH_API PhSignalEqualizerNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalEqualizerNode();
  ~PhSignalEqualizerNode() override;

  const PhAudioFilterCurve &curve() const;
  void setCurve(const PhAudioFilterCurve &curve);
  // Decibels, of all of it.
  float gain() const;
  void setGain(float decibels);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  std::shared_ptr<const PhAudioParameters> parameters() const override;
};
