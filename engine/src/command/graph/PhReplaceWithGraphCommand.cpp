#include "command/graph/PhReplaceWithGraphCommand.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"
#include "scene/graph/run/PhGraphLibrary.hpp"
#include "scene/graph/run/PhGraphRunServer.hpp"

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
  auto part = std::make_shared<PhGraphReferenceNode>();
  part->setName(node.getName());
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
