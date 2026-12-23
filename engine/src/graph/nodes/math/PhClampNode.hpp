#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Transform node: out = clamp(x, min, max); of channels and the like, each of
// them.
class PH_API PhClampNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhClampNode();
  ~PhClampNode() override;

  double minValue() const;
  void setMinValue(double v);
  double maxValue() const;
  void setMaxValue(double v);

  void process() override;
};
