#include "command/graph/PhUnpackGraphCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/nodes/graph/PhGraphReferenceNode.hpp"
#include "scene/graph/run/PhGraphConversion.hpp"

std::string PhUnpackGraphCommand::whyNotSwap(const PhGraphNode &node) const {
  const auto *part = dynamic_cast<const PhGraphReferenceNode *>(&node);
  if (!part)
    return "\"" + node.getName() + "\" is not another graph";
  return phWhyNotUnpack(*part);
}

std::shared_ptr<PhGraphNode>
PhUnpackGraphCommand::replacementFor(PhGraphNode &node) {
  return phUnpackGraph(dynamic_cast<const PhGraphReferenceNode &>(node));
}

PH_REGISTRATION {
  PhType<PhUnpackGraphCommand>("UnpackGraphCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphNode *>()
      .params({"node"})
      .type_meta(PhMeta::Description,
                 "Turns a node that is another graph into a group holding a "
                 "copy of that graph, to be edited here.");
}
