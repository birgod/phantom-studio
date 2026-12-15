#pragma once

#include "command/graph/PhSwapGraphNodeCommand.hpp"

#include <utility>

// Puts a node that is the graph `graph` (an asset's id or path) in a node's
// place: what is left of a group whose contents became a graph of their own,
// or of a node that is to be another graph.
class PH_API PhReplaceWithGraphCommand : public PhSwapGraphNodeCommand {
  std::string _graph;

protected:
  std::string whyNotSwap(const PhGraphNode &node) const override;
  std::shared_ptr<PhGraphNode> replacementFor(PhGraphNode &node) override;

public:
  PhReplaceWithGraphCommand(PhGraphNode *node, std::string graph)
      : PhSwapGraphNodeCommand(node), _graph(std::move(graph)) {}
  std::string getName() const override { return "Replace With Graph"; }
};
