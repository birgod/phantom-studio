#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

// Construct node: packs x/y/z inputs into a PhVector3f output, so vector-typed
// properties (e.g. a node's scale/position) can be driven from the graph.
class PH_API PhVec3Node : public PhGraphNode {
public:
  PhVec3Node();

  void process() override;
};
