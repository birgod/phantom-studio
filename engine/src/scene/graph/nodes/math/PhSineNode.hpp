#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Transform node: out = amplitude * sin(frequency * x).
class PH_API PhSineNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSineNode();
  ~PhSineNode() override;

  double amplitude() const;
  void setAmplitude(double amplitude);
  double frequency() const;
  void setFrequency(double frequency);

  void process() override;
};
