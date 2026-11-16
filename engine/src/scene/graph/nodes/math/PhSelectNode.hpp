#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

// Logic node: out = cond ? a : b. Passes values through unchanged, so it works
// for any value type (numbers, vectors, ...). Pairs with PhCompareNode.
class PH_API PhSelectNode : public PhGraphNode {
public:
  PhSelectNode();

  void process() override;
};
