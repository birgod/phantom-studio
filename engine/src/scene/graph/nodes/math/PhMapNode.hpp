#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Transform node: remap x from [inMin, inMax] to [outMin, outMax].
class PH_API PhMapNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMapNode();
  ~PhMapNode() override;

  double inMin() const;
  void setInMin(double v);
  double inMax() const;
  void setInMax(double v);
  double outMin() const;
  void setOutMin(double v);
  double outMax() const;
  void setOutMax(double v);

  void process() override;
};
