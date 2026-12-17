#include "graph/PhGraphRepublisher.hpp"

#include "graph/PhGraph.hpp"
#include "graph/PhGraphNode.hpp"

std::function<void()> phGraphRepublisher(const PhGraphNode &node) {
  const PhGraph *graph = node.getGraph();
  return graph && graph->wake() ? graph->wake() : [] {};
}
