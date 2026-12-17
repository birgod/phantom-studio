#include "command/graph/PhReplaceWithGraphCommand.hpp"

#include "PhEngine.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "graph/run/PhGraphLibrary.hpp"
#include "graph/run/PhGraphRunServer.hpp"
#include "reflection/PhReflection.hpp"

std::string
PhReplaceWithGraphCommand::whyNotSwap(const PhGraphNode & /*node*/) const {
  return PhEngine::getInstance()
      .getSubsystem<PhGraphRunServer>()
      .library()
      .latest(_graph)
      ->error;
}

std::shared_ptr<PhGraphNode>
PhReplaceWithGraphCommand::replacementFor(PhGraphNode &node) {
  auto part = std::make_shared<PhGraphPartNode>();
  part->setName(node.getName());
  // It plays as what it takes the place of: a group is spliced in, what runs
  // apart is started.
  if (const auto *former = dynamic_cast<const PhGraphPartNode *>(&node))
    part->setMode(former->isEmbedded() ? PhGraphPartMode::Started
                                       : former->mode());
  else if (const auto *group = dynamic_cast<const PhGroupNode *>(&node))
    part->setMode(group->runsApart() ? PhGraphPartMode::Started
                                     : PhGraphPartMode::Always);
  part->setAsset(_graph);
  part->readPins();
  return part;
}

PH_REGISTRATION {
  PhType<PhReplaceWithGraphCommand>("ReplaceWithGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphNode *, std::string>()
      .params({"node", "graph"})
      .type_meta(PhMeta::Description,
                 "Puts a node that is the graph `graph` (an asset's id or "
                 "path) in a node's place, on its wires by the pins' names.");
}
