#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

// Interior anchor for a group's interface. A group owns exactly two of these in
// its sub-graph: the input anchor (outputSide=false) exposes the group's inputs
// as output pins that internal nodes read from, and the output anchor
// (outputSide=true) exposes the group's outputs as input pins that internal
// nodes write to. Ports are managed by the owning PhGroupNode; the node itself
// never executes (it is spliced out at flatten time).
class PH_API PhGraphInterfaceNode : public PhGraphNode {
private:
  bool _outputSide = false;

public:
  PhGraphInterfaceNode();
  explicit PhGraphInterfaceNode(bool outputSide);

  bool isOutputSide() const { return _outputSide; }
  void setOutputSide(bool outputSide) { _outputSide = outputSide; }
};
