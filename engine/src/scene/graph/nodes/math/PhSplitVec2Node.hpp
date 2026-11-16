#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

// The Vec2 node the other way round: a vec2 (a stick, a position) apart into
// its x and y numbers. Nothing connected is (0, 0).
class PH_API PhSplitVec2Node : public PhGraphNode {
public:
  PhSplitVec2Node();

  void process() override;
};
