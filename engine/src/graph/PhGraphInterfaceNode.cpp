#include "graph/PhGraphInterfaceNode.hpp"

#include "reflection/PhReflection.hpp"

PhGraphInterfaceNode::PhGraphInterfaceNode() : PhGraphInterfaceNode(false) {}

PhGraphInterfaceNode::PhGraphInterfaceNode(bool outputSide)
    : _outputSide(outputSide) {
  setName(outputSide ? "Group Output" : "Group Input");
}

PH_REGISTRATION {
  PhType<PhGraphInterfaceNode>("GraphInterfaceNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .property(
          "outputSide",
          [](const PhGraphInterfaceNode &n) { return n.isOutputSide(); },
          [](PhGraphInterfaceNode &n, bool v) { n.setOutputSide(v); });
}
