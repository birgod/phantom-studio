#pragma once

#include "core/PhGradient.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Gives the colour of a gradient at `x`, from 0 to 1: a level as a lamp's
// colour. Below and above, the first and the last are held.
class PH_API PhGradientMapNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGradientMapNode();
  ~PhGradientMapNode() override;

  const PhGradient &gradient() const;
  void setGradient(const PhGradient &gradient);

  void process() override;
};
