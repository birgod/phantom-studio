#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

// Logic node: out = cond ? a : b. Passes values through unchanged, so it works
// for any value type (numbers, vectors, ...). Pairs with PhCompareNode.
class PH_API PhSelectNode : public PhGraphNode {
public:
  PhSelectNode();

  void process() override;
};
