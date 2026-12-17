#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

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
