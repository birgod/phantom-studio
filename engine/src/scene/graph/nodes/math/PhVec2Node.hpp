#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

// Construct node: packs x/y inputs into a PhVector2f output for vector-typed
// 2D properties (e.g. a node's position/scale).
class PH_API PhVec2Node : public PhGraphNode {
public:
  PhVec2Node();

  void process() override;
};
