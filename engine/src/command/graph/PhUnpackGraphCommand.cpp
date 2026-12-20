#include "command/graph/PhUnpackGraphCommand.hpp"

#include "graph/PhGroupNode.hpp"
#include "graph/nodes/graph/PhGraphPartNode.hpp"
#include "graph/run/PhGraphConversion.hpp"
#include "reflection/PhReflection.hpp"

std::string PhUnpackGraphCommand::whyNotSwap(const PhGraphNode &node) const {
  const auto *part = dynamic_cast<const PhGraphPartNode *>(&node);
  if (!part)
    return "\"" + node.name() + "\" is not another graph";
  return phWhyNotUnpack(*part);
}

std::shared_ptr<PhGraphNode>
PhUnpackGraphCommand::replacementFor(PhGraphNode &node) {
  return phUnpackGraph(dynamic_cast<const PhGraphPartNode &>(node));
}

PH_REGISTRATION {
  PhType<PhUnpackGraphCommand>("UnpackGraphCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Graph")
      .base<PhCommand>()
      .constructor<PhGraphNode *>()
      .params({"node"})
      .typeMeta(PhMeta::Description,
                "Turns a node that is another graph into a group holding a "
                "copy of that graph, to be edited here.");
}
