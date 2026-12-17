#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

// Transform node: out = a + (b - a) * t.
class PH_API PhLerpNode : public PhGraphNode {
public:
  PhLerpNode();

  void process() override;
};
