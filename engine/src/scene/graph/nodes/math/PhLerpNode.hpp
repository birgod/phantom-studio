#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

// Transform node: out = a + (b - a) * t.
class PH_API PhLerpNode : public PhGraphNode {
public:
  PhLerpNode();

  void process() override;
};
