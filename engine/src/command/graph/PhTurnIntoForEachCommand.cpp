#include "command/graph/PhTurnIntoForEachCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGroupNode.hpp"
#include "scene/graph/nodes/flow/PhForEachNode.hpp"

std::string
PhTurnIntoForEachCommand::whyNotSwap(const PhGraphNode &node) const {
  const auto *group = dynamic_cast<const PhGroupNode *>(&node);
  if (!group || !group->ownsContents())
    return "\"" + node.getName() + "\" is not a group";
  return group->runsApart() ? "\"" + node.getName() + "\" is a For Each already"
                            : std::string();
}

std::shared_ptr<PhGraphNode>
PhTurnIntoForEachCommand::replacementFor(PhGraphNode &node) {
  return phForEachOf(dynamic_cast<const PhGroupNode &>(node), _pins);
}

PhGraphPort *
PhTurnIntoForEachCommand::counterpart(const PhGraphNode &next,
                                      const PhGraphPort &pin) const {
  const auto &names = pin.isInput() ? _pins.inputs : _pins.outputs;
  const auto name = names.find(pin.getName());
  if (name == names.end())
    return nullptr;
  return pin.isInput() ? next.findInput(name->second)
                       : next.findOutput(name->second);
}

PH_REGISTRATION {
  PhType<PhTurnIntoForEachCommand>("TurnIntoForEachCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphNode *>()
      .params({"group"})
      .type_meta(PhMeta::Description,
                 "Makes a group a For Each: what is in it runs once for each "
                 "element of the list on its input. An output becomes the "
                 "list of what each gave.");
}
